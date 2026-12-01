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

#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "hal_include.h"
#include "hsi_trim.h"
RCC_TypeDef sim_rcc; USB_TypeDef sim_usb;
static double ticks;          /* TIM2 ticks (us of HSI time) */
static double e0, step_true;  /* HSI error at trim 64, error per trim unit */
uint32_t timer_get(void) { return (uint32_t)ticks; }
uint32_t HAL_GetTick(void) { return (uint32_t)(ticks / 1000.0); }
static int trim(void) { return (RCC->ICSCR >> 24) & 0x7f; }
static double freq(void) { return 1.0 + e0 + (trim() - 64) * step_true; }
int main(int argc, char **argv)
{
	e0 = atof(argv[1]) / 1e6; step_true = atof(argv[2]) / 1e6;
	double jitter_us = atof(argv[3]); double outlier_p = atof(argv[4]);
	int seconds = atoi(argv[5]);
	srand(atoi(argv[6]));
	RCC->ICSCR = 64u << 24;
	double t = 0; /* true time, us */
	uint16_t fn = 0; double next_sof = 1000; double next_poll = 0;
	double pending_sof = -1;
	int printed = 0;
	while (t < seconds * 1e6) {
		double dt = 10; t += dt; ticks += dt * freq();
		if (t >= next_sof) { fn = (fn + 1) & 0x7ff; sim_usb.FNR = fn; next_sof += 1000;
			double lat = jitter_us * rand() / (double)RAND_MAX;
			if (rand() / (double)RAND_MAX < outlier_p) lat = 1500;
			pending_sof = t + lat; }
		if (pending_sof >= 0 && t >= pending_sof) { hsi_trim_sof(); pending_sof = -1; }
		if (t >= next_poll) { hsi_trim_poll(); next_poll += 100; }
		if ((int)(t / 1e6) > printed) { printed = (int)(t/1e6);
			struct hsi_trim_status s; hsi_trim_get_status(&s);
			if (printed <= 10 || printed % 10 == 0)
			printf("t=%3ds trim=%d err_meas=%+6d real=%+7.0f step=%d lock=%d adj=%u\n", printed, s.trim, s.err_ppm, (freq()-1)*1e6, s.step_ppm, s.locked, s.adjustments); }
	}
	struct hsi_trim_status s; hsi_trim_get_status(&s);
	printf("FINAL real=%+.0f ppm trim=%d adj=%u\n", (freq()-1)*1e6, s.trim, s.adjustments);
	return 0;
}
