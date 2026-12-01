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
 * Independent watchdog (IWDG), clocked by the LSI (about 32 kHz).
 *
 * The main loop kicks it. If the loop stops for about a second (a hang, or
 * a stuck interrupt), the chip resets.
 *
 * A system reset stops the IWDG (software watchdog mode, the default option
 * byte), so the DFU detach path (reset, then jump to the ROM bootloader in
 * dfu.c) is not interrupted by it.
 */

#include "config.h"

#ifdef CONFIG_WATCHDOG

#include "hal_include.h"
#include "watchdog.h"

#define IWDG_KEY_RELOAD	   0xAAAA
#define IWDG_KEY_ENABLE	   0xCCCC
#define IWDG_KEY_WRITE	   0x5555

#define IWDG_PRESCALER_32  0x3 /* LSI / 32: about 1 kHz */
#define IWDG_RELOAD_1S	   999

#define IWDG_SETUP_TIMEOUT 50  /* ms, the registers update within a few LSI cycles */

void watchdog_init(void)
{
#ifdef DBGMCU_APB1FZR1_DBG_IWDG_STOP
	/* don't reset while halted in a debugger */
	DBGMCU->APB1FZR1 |= DBGMCU_APB1FZR1_DBG_IWDG_STOP;
#endif

	IWDG->KR = IWDG_KEY_ENABLE;
	IWDG->KR = IWDG_KEY_WRITE;
	IWDG->PR = IWDG_PRESCALER_32;
	IWDG->RLR = IWDG_RELOAD_1S;

	const uint32_t start = HAL_GetTick();
	while ((IWDG->SR & (IWDG_SR_PVU | IWDG_SR_RVU)) &&
		   (HAL_GetTick() - start) < IWDG_SETUP_TIMEOUT) {
	}

	IWDG->KR = IWDG_KEY_RELOAD;
}

void watchdog_kick(void)
{
	IWDG->KR = IWDG_KEY_RELOAD;
}

#endif
