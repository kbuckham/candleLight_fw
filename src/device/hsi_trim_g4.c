/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 AppLocation
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 *
 */

/*
 * Trim HSI16 against the USB start-of-frame (SOF).
 *
 * Boards without a crystal clock FDCAN from HSI16 via the PLL, so the CAN
 * bit rate is only as accurate as HSI16 (about +-1%). The host sends a SOF
 * every 1.000 ms (+-0.05% by the USB spec), with an 11-bit frame number.
 *
 * TIM2 counts 1 us ticks derived from SYSCLK, i.e. from HSI16. In the SOF
 * interrupt we record (frame number, TIM2). Over a window of N frames, TIM2
 * should advance by N * 1000; the difference is the HSI16 error:
 *
 *   err_ppm = (ticks - N * 1000) * 1000 / N        (+ = HSI16 runs fast)
 *
 * Interrupt latency only affects the two end samples, so the error from it
 * shrinks with the window length. A delayed boundary sample makes two
 * neighbouring windows disagree (one +d, one -d), so we act only when two
 * windows in a row agree.
 *
 * Correction: HSITRIM moves HSI16 in steps of a few tenths of a percent.
 * Step one trim unit at a time while the error is more than half a step, and
 * learn the size and direction of a step from what it actually did, using
 * the first pair of agreeing windows after the step. The direction is only
 * reversed when two steps in a row say so.
 *
 * Trim discontinuity: the datasheet gives a step of 0.2-0.4%, except where
 * the effective calibration code (HSICAL, factory value plus HSITRIM) is a
 * multiple of 64: there one step moves HSI16 4-8% the other way. So:
 * - never let HSICAL leave the block of 64 it started in: don't step if
 *   HSICAL + step would cross (HSICAL follows HSITRIM one for one, RM0440);
 * - after each write, read HSICAL back. If it isn't exactly the expected
 *   value, the prediction above can't be trusted: undo the step and stop
 *   adjusting for this boot (status "held"; the trim stays where it was);
 * - as a second line of defence, undo any step whose measured effect is
 *   implausibly large, and don't try that direction again from there;
 * - an error so large it can't be a sane HSI16 (> MAX_ERR_PPM) is never
 *   acted on; if the trim has been moved, go back to the start value (a
 *   discontinuity the checks above missed, e.g. after a long gap). The trim
 * stays within MAX_OFFSET units of its start value, so a bad measurement can't
 * detune the clock far.
 *
 * Everything except hsi_trim_sof() runs in the main loop.
 */

#include "config.h"

#ifdef CONFIG_HSI_TRIM

#include <stdlib.h>

#include "hal_include.h"
#include "hsi_trim.h"
#include "timer.h"
#include "util.h"

#define FN_MASK			   0x7FF  /* 11-bit USB frame number */

#define WINDOW_FAST		   256    /* frames (ms) per window until first lock */
#define WINDOW_SLOW		   1024   /* frames per window once locked */
#define SOF_TIMEOUT_MS	   20     /* no SOF for this long: start over */
#define WINDOW_TIMEOUT_MS  1900   /* a window must not exceed the 2048 frame wrap */

#define AGREE_PPM		   500    /* two windows must agree within this */
#define MARGIN_PPM		   300    /* added to half a step for the dead band */
#define STEP_INIT_PPM	   3000   /* initial guess for one HSITRIM step */
#define STEP_MIN_PPM	   500
#define STEP_MAX_PPM	   8000
#define MAX_OFFSET		   8      /* trim units away from the start value */
#define STEP_STALE_MS	   10000  /* learn from a step only within this time */
#define MAX_ERR_PPM		   30000  /* +-3%: beyond this a measurement is unusable */
#define CAL_BLOCK		   64     /* HSICAL discontinuity at multiples of this */

static volatile struct {
	uint32_t seq;
	uint32_t ticks;
	uint16_t fn;
} sof;

static struct {
	bool init;
	bool have_start;
	bool have_prev;
	bool step_pending;
	int8_t direction;           /* +1: a higher trim makes HSI16 faster */
	uint8_t trim_reset;
	uint32_t seen_seq;
	uint32_t seen_tick;
	uint32_t start_seq;
	uint32_t start_tick;
	uint32_t start_ticks;
	uint16_t start_fn;
	int32_t prev_err;
	int32_t err_before_step;
	int8_t last_step;
	uint32_t step_tick;
	uint8_t flip_votes;
	uint8_t cal_block;          /* HSICAL / CAL_BLOCK at start */
	uint8_t trim_min;           /* allowed HSITRIM range, narrowed when a */
	uint8_t trim_max;           /* step turns out to be bad */
	struct hsi_trim_status status;
} st;

/* copy of st.status for the USB interrupt (diagnostics), updated atomically */
static struct hsi_trim_status published;

static uint8_t hsi_trim_read(void)
{
	return (RCC->ICSCR & RCC_ICSCR_HSITRIM) >> RCC_ICSCR_HSITRIM_Pos;
}

static uint8_t hsi_cal_read(void)
{
	return (RCC->ICSCR & RCC_ICSCR_HSICAL_Msk) >> RCC_ICSCR_HSICAL_Pos;
}

static void hsi_trim_write(uint8_t trim)
{
	__HAL_RCC_HSI_CALIBRATIONVALUE_ADJUST((uint32_t)trim);
}

/*
 * HSICAL reads `expected`. RM0440 doesn't say how soon HSICAL follows a
 * HSITRIM write; allow 1000 reads (tens of us, many HSI16 cycles; only
 * this long if it never matches).
 */
static bool hsi_cal_is(uint8_t expected)
{
	for (unsigned int i = 0; i < 1000; i++) {
		if (hsi_cal_read() == expected) {
			return true;
		}
	}

	return false;
}

/* Called from the USB interrupt on every SOF. */
void hsi_trim_sof(void)
{
	sof.ticks = timer_get();
	sof.fn = USB->FNR & USB_FNR_FN;
	sof.seq++;
}

/* Called from the USB interrupt, which the main loop can't preempt. */
void hsi_trim_get_status(struct hsi_trim_status *status)
{
	*status = published;
	status->trim = hsi_trim_read();
	status->cal = hsi_cal_read();
}

static void hsi_trim_publish(void)
{
	bool was_irq_enabled = disable_irq();
	published = st.status;
	restore_irq(was_irq_enabled);
}

/*
 * Narrowing the allowed range never excludes the start value, so going back
 * to it is always allowed and trim_min <= trim_reset <= trim_max holds.
 */
static void hsi_trim_keep_start_in_range(void)
{
	if (st.trim_min > st.trim_reset) {
		st.trim_min = st.trim_reset;
	}
	if (st.trim_max < st.trim_reset) {
		st.trim_max = st.trim_reset;
	}
}

/* start a new measurement window (e.g. after a trim change) */
static void hsi_trim_restart(void)
{
	st.have_start = false;
	st.have_prev = false;
}

/*
 * SOFs stopped or a window ran too long: start a new window, and measure
 * afresh with short windows before claiming lock again (HSI16 may have
 * drifted during the gap). A pending step is kept, since the trim didn't
 * change during the gap; dropping it would stop the loop from ever learning
 * its direction if gaps are frequent. It is dropped only when stale, see
 * hsi_trim_evaluate().
 */
static void hsi_trim_abort(void)
{
	hsi_trim_restart();
	if (st.status.locked) {
		st.status.locked = false;
		hsi_trim_publish();
	}
}

/*
 * A measurement says HSI16 is more than MAX_ERR_PPM off although we moved
 * the trim: go back to the start value and don't go that way again.
 */
static void hsi_trim_back_to_start(void)
{
	const uint8_t trim = hsi_trim_read();

	if (trim > st.trim_reset) {
		st.trim_max = st.trim_reset;
	} else {
		st.trim_min = st.trim_reset;
	}
	hsi_trim_keep_start_in_range();

	hsi_trim_write(st.trim_reset);
	st.step_pending = false;
	st.flip_votes = 0;
	st.status.boundary++;
	hsi_trim_restart();
}

/* Undo the last step, and don't step that way from here again. */
static void hsi_trim_undo_step(void)
{
	const uint8_t trim = hsi_trim_read();
	const uint8_t back = (uint8_t)(trim - st.last_step);

	hsi_trim_write(back);
	if (st.last_step > 0) {
		st.trim_max = back;
	} else {
		st.trim_min = back;
	}
	hsi_trim_keep_start_in_range();

	st.step_pending = false;
	st.flip_votes = 0;
	st.status.boundary++;
	hsi_trim_restart();
}

static void hsi_trim_step(int32_t err)
{
	/* err > 0: HSI16 too fast, so move against "direction" */
	const int8_t step = (err > 0) ? -st.direction : st.direction;
	const uint8_t old_trim = hsi_trim_read();
	const int32_t trim = (int32_t)old_trim + step;
	const int32_t cal = (int32_t)hsi_cal_read() + step;

	if (trim < st.trim_min || trim > st.trim_max) {
		return;
	}

	/* would cross into another block of 64 calibration codes */
	if (cal < 0 || cal > 255 || cal / CAL_BLOCK != st.cal_block) {
		if (step > 0) {
			st.trim_max = (uint8_t)(trim - 1);
		} else {
			st.trim_min = (uint8_t)(trim + 1);
		}
		hsi_trim_keep_start_in_range();
		st.status.boundary++;
		return;
	}

	hsi_trim_write((uint8_t)trim);
	st.status.adjustments++;

	/*
	 * HSICAL must have moved by exactly the step. If not, the boundary
	 * prediction can't be trusted (and the step may have crossed one):
	 * undo it and stop adjusting.
	 */
	if (!hsi_cal_is((uint8_t)cal)) {
		hsi_trim_write(old_trim);
		st.status.held = true;
		st.step_pending = false;
		st.flip_votes = 0;
		hsi_trim_restart();
		return;
	}

	st.err_before_step = err;
	st.last_step = step;
	st.step_tick = HAL_GetTick();
	st.step_pending = true;

	/* the current window straddles the change, measure afresh */
	hsi_trim_restart();
}

/* Returns false if the step was undone. */
static bool hsi_trim_learn(int32_t err_after)
{
	/* change in error per +1 trim unit */
	const int32_t effect = (err_after - st.err_before_step) * st.last_step;
	const int32_t size = abs(effect);
	const int8_t direction = (effect > 0) ? 1 : -1;

	if (size > STEP_MAX_PPM) {
		/* far more than a normal step: a discontinuity, undo it */
		hsi_trim_undo_step();
		return false;
	}

	st.step_pending = false;

	if (size < STEP_MIN_PPM) {
		st.flip_votes = 0;
		return true; /* too small to learn from, probably disturbed */
	}

	if (direction != st.direction) {
		if (++st.flip_votes < 2) {
			return true; /* reverse only if the next step agrees */
		}
		st.direction = direction;
	}
	st.flip_votes = 0;
	st.status.step_ppm = (st.status.step_ppm + size) / 2;
	st.status.step_measured = true;

	return true;
}

static void hsi_trim_evaluate(int32_t err)
{
	st.status.err_ppm = err;
	st.status.valid = true;
	st.status.measured_tick = HAL_GetTick();

	if (!st.have_prev || abs(err - st.prev_err) > AGREE_PPM) {
		st.prev_err = err;
		st.have_prev = true;
		return;
	}

	const int32_t avg = (err + st.prev_err) / 2;
	st.prev_err = err;

	/*
	 * Learn from an agreeing pair of windows, never from a single one. After
	 * a long gap (drift may have moved HSI16) forget the step and the votes.
	 */
	if (st.step_pending && HAL_GetTick() - st.step_tick > STEP_STALE_MS) {
		st.step_pending = false;
		st.flip_votes = 0;
	}
	if (st.step_pending && !hsi_trim_learn(avg)) {
		st.status.locked = false;
		return; /* step undone, measure again */
	}

	if (abs(avg) > MAX_ERR_PPM) {
		st.status.locked = false;
		if (hsi_trim_read() != st.trim_reset) {
			hsi_trim_back_to_start();
		}
		return; /* not a sane HSI16 error: don't act on it */
	}

	if (abs(avg) <= st.status.step_ppm / 2 + MARGIN_PPM) {
		st.status.locked = true;
		return;
	}

	st.status.locked = false;
	if (!st.status.held) {
		hsi_trim_step(avg);
	}
}

void hsi_trim_poll(void)
{
	const uint32_t now = HAL_GetTick();

	if (!st.init) {
		st.init = true;
		st.direction = 1;
		st.trim_reset = hsi_trim_read();
		st.status.trim_reset = st.trim_reset;
		st.cal_block = hsi_cal_read() / CAL_BLOCK;
		st.trim_min = (st.trim_reset > MAX_OFFSET) ? st.trim_reset - MAX_OFFSET : 0;
		st.trim_max = (st.trim_reset + MAX_OFFSET < 127) ? st.trim_reset + MAX_OFFSET : 127;
		st.status.step_ppm = STEP_INIT_PPM;
		st.seen_tick = now;
		hsi_trim_publish();
	}

	bool was_irq_enabled = disable_irq();
	const uint32_t seq = sof.seq;
	const uint32_t ticks = sof.ticks;
	const uint16_t fn = sof.fn;
	restore_irq(was_irq_enabled);

	if (seq != st.seen_seq) {
		st.seen_seq = seq;
		st.seen_tick = now;
	} else if (now - st.seen_tick > SOF_TIMEOUT_MS) {
		/* no SOFs: not configured, suspended or unplugged */
		hsi_trim_abort();
		return;
	}

	if (!st.have_start) {
		if (seq == st.start_seq) {
			return; /* wait for a fresh SOF sample */
		}
		st.have_start = true;
		st.start_seq = seq;
		st.start_tick = now;
		st.start_ticks = ticks;
		st.start_fn = fn;
		return;
	}

	if (now - st.start_tick > WINDOW_TIMEOUT_MS) {
		hsi_trim_abort(); /* frame number may have wrapped */
		return;
	}

	const uint32_t frames = (uint32_t)(fn - st.start_fn) & FN_MASK;
	const uint32_t window = st.status.locked ? WINDOW_SLOW : WINDOW_FAST;

	if (frames < window) {
		return;
	}

	const int32_t delta = (int32_t)(ticks - st.start_ticks) - (int32_t)(frames * 1000);
	const int32_t err = delta * 1000 / (int32_t)frames;

	/* the end of this window starts the next one */
	st.start_seq = seq;
	st.start_tick = now;
	st.start_ticks = ticks;
	st.start_fn = fn;

	hsi_trim_evaluate(err);
	hsi_trim_publish();
}

#endif /* CONFIG_HSI_TRIM */
