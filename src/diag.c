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
 * Example: "ovf=0 up=1234s trim=66/64 cal=98 err=+812@0s step=3100 lock=1 adj=2 bnd=0 rst=PIN,SFT"
 * With the trim off (cmake -DAPPLOCATION_HSI_TRIM=OFF): "... trim=off cal=96 rst=..."
 *
 * rst:  reset cause(s) of this boot (SFT alone = fault reset)
 * up:   seconds since boot
 * trim: HSITRIM now / at start; cal: HSICAL (factory value + trim); err: last HSI16 error in ppm (+ = fast)
 *       and how many seconds ago it was measured;
 * step: learned ppm per trim unit ("~" before it: not learned yet, the initial
 *       guess); lock: error within the dead band, "hold" if adjusting stopped
 *       because HSICAL didn't follow a trim write;
 * adj:  trim changes since boot; bnd: steps refused or undone at a
 *       calibration boundary
 * ovf:  CAN RX FIFO overflows since boot (all channels)
 */

#include "config.h"

#ifdef CONFIG_DIAG_STRING

#if !defined(STM32G4)
#error CONFIG_DIAG_STRING is only implemented for the STM32G4
#endif

#include <stdbool.h>
#include <stdint.h>

#include "device.h"
#include "diag.h"
#include "hal_include.h"
#include "hsi_trim.h"

struct out {
	char *buf;
	size_t size;
	size_t len;
};

static void out_str(struct out *o, const char *s)
{
	while (*s && o->len + 1 < o->size) {
		o->buf[o->len++] = *s++;
	}
	o->buf[o->len] = '\0';
}

static void out_int(struct out *o, int32_t v, bool plus)
{
	char tmp[12];
	char *p = &tmp[sizeof(tmp) - 1];
	const bool neg = v < 0;
	uint32_t u = neg ? (uint32_t)0 - (uint32_t)v : (uint32_t)v;

	*p = '\0';
	do {
		*--p = (char)('0' + u % 10);
		u /= 10;
	} while (u);

	if (neg) {
		*--p = '-';
	} else if (plus) {
		*--p = '+';
	}

	out_str(o, p);
}

static void out_reset_flags(struct out *o, uint32_t flags)
{
	static const struct {
		uint32_t bit;
		const char *name;
	} names[] = {
		{ RCC_CSR_LPWRRSTF, "LPWR" },
		{ RCC_CSR_WWDGRSTF, "WWDG" },
		{ RCC_CSR_IWDGRSTF, "IWDG" },
		{ RCC_CSR_SFTRSTF, "SFT" },
		{ RCC_CSR_BORRSTF, "BOR" },
		{ RCC_CSR_PINRSTF, "PIN" },
		{ RCC_CSR_OBLRSTF, "OBL" },
	};
	bool first = true;

	out_str(o, "rst=");
	for (unsigned int i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		if (flags & names[i].bit) {
			if (!first) {
				out_str(o, ",");
			}
			out_str(o, names[i].name);
			first = false;
		}
	}
	if (first) {
		out_str(o, "none");
	}
}

void diag_format(char *buf, size_t size, const USBD_GS_CAN_HandleTypeDef *hcan)
{
	struct out o = { .buf = buf, .size = size, .len = 0 };
	uint32_t overflows = 0;

	if (size == 0) {
		return;
	}
	buf[0] = '\0';

	for (unsigned int i = 0; i < NUM_CAN_CHANNEL; i++) {
		overflows += hcan->channels[i].rx_overflows;
	}

	/* most important first; the reset flags (longest) last, so a cut only hits them */
	out_str(&o, "ovf=");
	out_int(&o, (int32_t)overflows, false);
	out_str(&o, " up=");
	out_int(&o, (int32_t)(HAL_GetTick() / 1000), false);
	out_str(&o, "s");
#ifdef CONFIG_HSI_TRIM
	struct hsi_trim_status trim;

	hsi_trim_get_status(&trim);
	out_str(&o, " trim=");
	out_int(&o, trim.trim, false);
	out_str(&o, "/");
	out_int(&o, trim.trim_reset, false);
	out_str(&o, " cal=");
	out_int(&o, trim.cal, false);
	out_str(&o, " err=");
	if (trim.valid) {
		out_int(&o, trim.err_ppm, true);
		out_str(&o, "@");
		out_int(&o, (int32_t)((HAL_GetTick() - trim.measured_tick) / 1000), false);
		out_str(&o, "s");
	} else {
		out_str(&o, "?");
	}
	out_str(&o, trim.step_measured ? " step=" : " step=~");
	out_int(&o, trim.step_ppm, false);
	if (trim.held) {
		out_str(&o, " lock=hold");
	} else {
		out_str(&o, " lock=");
		out_int(&o, trim.locked, false);
	}
	out_str(&o, " adj=");
	out_int(&o, (int32_t)trim.adjustments, false);
	out_str(&o, " bnd=");
	out_int(&o, (int32_t)trim.boundary, false);
#else
	out_str(&o, " trim=off cal=");
	out_int(&o, (int32_t)((RCC->ICSCR & RCC_ICSCR_HSICAL_Msk) >> RCC_ICSCR_HSICAL_Pos), false);
#endif
	out_str(&o, " ");
	out_reset_flags(&o, device_reset_flags());
}

#endif
