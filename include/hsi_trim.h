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

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "config.h"

struct hsi_trim_status {
	uint8_t trim;          /* current HSITRIM */
	uint8_t cal;           /* current HSICAL (factory value + trim) */
	uint8_t trim_reset;    /* HSITRIM at start */
	bool valid;            /* at least one measurement done */
	bool locked;           /* last error within the dead band */
	int32_t err_ppm;       /* last measured HSI16 error, + = fast */
	bool held;             /* HSICAL didn't follow a trim write: adjusting stopped */
	bool step_measured;    /* step_ppm learned from a step (else the initial guess) */
	int32_t step_ppm;      /* estimated effect of one trim step */
	uint32_t adjustments;  /* trim changes since start */
	uint32_t boundary;     /* steps refused or undone at a calibration boundary */
	uint32_t measured_tick; /* HAL tick of the last measurement */
};

#ifdef CONFIG_HSI_TRIM
void hsi_trim_sof(void);
void hsi_trim_poll(void);
void hsi_trim_get_status(struct hsi_trim_status *status);
#else
static inline void hsi_trim_sof(void)
{
}

static inline void hsi_trim_poll(void)
{
}
#endif
