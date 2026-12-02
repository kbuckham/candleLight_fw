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

/* Host simulation of src/device/hsi_trim_g4.c, run by tests/hsi_trim/run.sh */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "hal_include.h"
#include "hsi_trim.h"

RCC_TypeDef sim_rcc;
USB_TypeDef sim_usb;

static double ticks;          /* TIM2 ticks: us of HSI16 time */
static double e0, step_true;  /* HSI16 error at trim 64, error per trim unit (fractions) */
static double drift;          /* HSI16 drift per second of true time (fraction) */
static int factory_cal;       /* HSICAL at HSITRIM 64 */
static double jump;           /* step reversal at a multiple of 64 (fraction) */
static int cal_visible;       /* 0: HSICAL readback doesn't change (worst case) */

static int code(int trim) { return factory_cal + trim - 64; }

void sim_trim_write(uint32_t trim)
{
	const int cal = cal_visible ? code((int)trim) : code(64);
	RCC->ICSCR = (trim << 24) | ((uint32_t)(cal & 0xff) << 16);
}

uint32_t timer_get(void) { return (uint32_t)ticks; }
uint32_t HAL_GetTick(void) { return (uint32_t)(ticks / 1000.0); }

static int trim(void) { return (RCC->ICSCR >> 24) & 0x7f; }
static int block(int c) { return c >= 0 ? c / 64 : -1 - (-c - 1) / 64; }

/* linear steps, plus a reversal of "jump" each time the code crosses a multiple of 64 */
static double freq(double t)
{
	const double sign = step_true >= 0 ? 1.0 : -1.0;
	const int crossings = block(code(trim())) - block(code(64));

	return 1.0 + e0 + drift * t / 1e6 + (trim() - 64) * step_true - sign * jump * crossings;
}

static double uniform(void) { return rand() / (double)RAND_MAX; }

/*
 * args: e0_ppm step_ppm jitter_us outlier_p seconds seed
 *       [drift_ppm_per_s] [burst_every_ms] [burst_us] [host_ppm] [poll_us]
 *       [gap_every_ms] [gap_ms]   (no SOFs for gap_ms, e.g. a suspend)
 *       [factory_cal] [jump_ppm] [cal_visible]
 *       [gap_after_ms]   (first gap starts here; default gap_every_ms - gap_ms)
 * Prints the final state and the worst HSI16 error (vs the true clock) over
 * the second half of the run.
 */
int main(int argc, char **argv)
{
	if (argc < 7) {
		fprintf(stderr, "usage: %s e0_ppm step_ppm jitter_us outlier_p seconds seed "
				"[drift_ppm_per_s burst_every_ms burst_us host_ppm poll_us "
				"gap_every_ms gap_ms factory_cal jump_ppm cal_visible gap_after_ms]\n", argv[0]);
		return 2;
	}
	e0 = atof(argv[1]) / 1e6;
	step_true = atof(argv[2]) / 1e6;
	const double jitter_us = atof(argv[3]);
	const double outlier_p = atof(argv[4]);
	const int seconds = atoi(argv[5]);
	srand(atoi(argv[6]));
	drift = (argc > 7 ? atof(argv[7]) : 0) / 1e6;
	const double burst_every_ms = argc > 8 ? atof(argv[8]) : 0;   /* EP0-style ISR blocking */
	const double burst_us = argc > 9 ? atof(argv[9]) : 0;
	const double host = (argc > 10 ? atof(argv[10]) : 0) / 1e6;   /* host SOF period error */
	const double poll_us = argc > 11 ? atof(argv[11]) : 100;
	const double gap_every_ms = argc > 12 ? atof(argv[12]) : 0;
	const double gap_ms = argc > 13 ? atof(argv[13]) : 0;
	factory_cal = argc > 14 ? atoi(argv[14]) : 100;
	jump = (argc > 15 ? atof(argv[15]) : 60000) / 1e6;
	cal_visible = argc > 16 ? atoi(argv[16]) : 1;
	/* by default the first gap ends the first period, as before this option */
	const double gap_after_ms = argc > 17 ? atof(argv[17]) : gap_every_ms - gap_ms;

	sim_trim_write(64);

	const double sof_period = 1000.0 * (1.0 + host);
	double t = 0;                 /* true time, us */
	uint16_t fn = 0;
	double next_sof = sof_period, next_poll = 0, pending_sof = -1;
	double next_burst = burst_every_ms > 0 ? burst_every_ms * 1000 : -1, burst_end = -1;
	double worst = 0, peak = 0, over_us = 0;
	double gap_start = -1;
	int stale_lock = 0;           /* status still says locked well into a SOF gap */
	const double initial = fabs((freq(0) * (1.0 + host) - 1.0) * 1e6);

	while (t < seconds * 1e6) {
		const double dt = 10;
		t += dt;
		ticks += dt * freq(t);

		if (next_burst > 0 && t >= next_burst) {
			burst_end = t + burst_us;
			next_burst += burst_every_ms * 1000;
		}
		const bool in_gap = gap_every_ms > 0 && t / 1000.0 >= gap_after_ms &&
							fmod(t / 1000.0 - gap_after_ms, gap_every_ms) < gap_ms;
		if (t >= next_sof) {
			fn = (fn + 1) & 0x7ff;
			sim_usb.FNR = fn;
			next_sof += sof_period;
			double lat = jitter_us * uniform();
			if (uniform() < outlier_p) {
				lat = 1500;
			}
			if (!in_gap) {
				pending_sof = t + lat;
			}
		}
		if (!in_gap) {
			gap_start = -1;
		} else if (gap_start < 0) {
			gap_start = t;
		} else if (t - gap_start > 50000 && fmod(t, 1000.0) < dt) {
			/* 50 ms into a gap (SOF timeout 20 ms) the published lock must be off */
			struct hsi_trim_status gs;
			hsi_trim_get_status(&gs);
			if (gs.locked) {
				stale_lock++;
			}
		}
		/* the SOF interrupt can't run while the ISR is busy with a burst */
		if (pending_sof >= 0 && t >= pending_sof && t >= burst_end) {
			hsi_trim_sof();
			pending_sof = -1;
		}
		if (t >= next_poll) {
			hsi_trim_poll();
			next_poll += poll_us;
		}
		/* error relative to the host's idea of time, which is what the trim targets */
		const double e = fabs((freq(t) * (1.0 + host) - 1.0) * 1e6);
		if (e > peak) {
			peak = e;
		}
		/*
		 * time spent clearly worse than at the start (beyond two wrong-way
		 * steps), counted only while SOFs flow: in a gap (USB suspend) the
		 * firmware has CAN paused, off the bus
		 */
		if (e > initial + 6600 && !in_gap) {
			over_us += dt;
		}
		if (t > seconds * 1e6 / 2 && e > worst) {
			worst = e;
		}
	}

	/*
	 * Best error reachable at the end: trims within +-8 of 64 whose
	 * calibration code stays in the starting block of 64 (the firmware's
	 * rules), relative to the host.
	 */
	const int saved = trim();
	double best = 1e9;
	for (int tr = 56; tr <= 72; tr++) {
		if (block(code(tr)) != block(code(64))) {
			continue;
		}
		sim_rcc.ICSCR = (uint32_t)tr << 24;
		const double e = fabs((freq(t) * (1.0 + host) - 1.0) * 1e6);
		if (e < best) {
			best = e;
		}
	}
	sim_rcc.ICSCR = (uint32_t)saved << 24;
	sim_trim_write((uint32_t)saved);

	struct hsi_trim_status s;
	hsi_trim_get_status(&s);
	printf("worst2nd=%.0f ppm best=%.0f peak=%.0f initial=%.0f over=%.0fms trim=%d adj=%u bnd=%u lock=%d held=%d step=%d%s stalelock=%d\n",
		   worst, best, peak, initial, over_us / 1000, s.trim, s.adjustments, s.boundary, s.locked,
		   s.held, s.step_ppm, s.step_measured ? "" : "~", stale_lock);
	return 0;
}
