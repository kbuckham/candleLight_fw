/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2024 Phil Greenland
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
 * STM32G4 device-specific code.
 *
 * Clock setup follows candleLight PR #176 (pgreenland/candleLight_fw,
 * branch multichannel), which has been used on the MKS CANable V2.0.
 */

#include <stdbool.h>

#include "config.h"
#include "device.h"
#include "hal_include.h"

/* RCC_CSR reset flags of this boot, saved before HAL_RCC_DeInit() clears them */
static uint32_t reset_flags;

/*
 * FLASH_OPTR as loaded at this boot, saved before anything writes it: a
 * write changes what OPTR reads back right away, but the chip keeps booting
 * with the loaded values until the next option-byte reload.
 */
static uint32_t boot_optr;

uint32_t device_reset_flags(void)
{
	return reset_flags;
}

/*
 * HSI16 -> PLL (M=2, N=40): PLL input 8 MHz, VCO 320 MHz
 *   R=/2 -> SYSCLK 160 MHz
 *   Q=/4 -> FDCAN kernel clock 80 MHz (CAN_CLOCK_SPEED)
 * HSI48 -> USB, trimmed against the host's USB start-of-frame by the CRS.
 *
 * These boards have no crystal, so the CAN clock is only as accurate as
 * HSI16 (about +-1% over temperature, see the datasheet).
 */
void device_sysclock_config(void)
{
	reset_flags = RCC->CSR & (RCC_CSR_LPWRRSTF | RCC_CSR_WWDGRSTF | RCC_CSR_IWDGRSTF |
							  RCC_CSR_SFTRSTF | RCC_CSR_BORRSTF | RCC_CSR_PINRSTF |
							  RCC_CSR_OBLRSTF);
	boot_optr = FLASH->OPTR;

	/*
	 * Start from the reset clock state (HSI16, PLL off). After "dfu-util
	 * ...:leave" the ROM bootloader jumps here without a reset and may leave
	 * the PLL running as SYSCLK, and then the PLL can't be reconfigured.
	 * This also clears the reset flags, so the next boot sees only its own.
	 */
	HAL_RCC_DeInit();

	__HAL_RCC_SYSCFG_CLK_ENABLE();
	__HAL_RCC_PWR_CLK_ENABLE();

	/* Range 1 boost mode is needed above 150 MHz. */
	HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE1_BOOST);

	RCC_OscInitTypeDef RCC_OscInitStruct = {
		.OscillatorType = RCC_OSCILLATORTYPE_HSI | RCC_OSCILLATORTYPE_HSI48,
		.HSIState = RCC_HSI_ON,
		.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT,
		.HSI48State = RCC_HSI48_ON,
		.PLL.PLLState = RCC_PLL_ON,
		.PLL.PLLSource = RCC_PLLSOURCE_HSI,
		/*
		 * PLL input HSI16/2 = 8 MHz: well inside the 2.66-16 MHz input
		 * range even with HSI16 a few % fast (factory error, trim).
		 */
		.PLL.PLLM = RCC_PLLM_DIV2,
#ifdef APPLOCATION_BENCH_80MHZ
		/*
		 * Bench only: VCO 160 MHz, SYSCLK and FDCAN 80 MHz. With HSI16
		 * up to ~9% fast (factory error plus a calibration boundary)
		 * everything stays within its rating (PLL input 16, VCO 344,
		 * SYSCLK 170 MHz).
		 */
		.PLL.PLLN = 20,
		.PLL.PLLP = RCC_PLLP_DIV2,
		.PLL.PLLQ = RCC_PLLQ_DIV2,
		.PLL.PLLR = RCC_PLLR_DIV2,
#else
		.PLL.PLLN = 40,
		.PLL.PLLP = RCC_PLLP_DIV2,
		.PLL.PLLQ = RCC_PLLQ_DIV4,
		.PLL.PLLR = RCC_PLLR_DIV2,
#endif
	};
	HAL_RCC_OscConfig(&RCC_OscInitStruct);

	RCC_ClkInitTypeDef RCC_ClkInitStruct = {
		.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK |
					 RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2,
		.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK,
		.AHBCLKDivider = RCC_SYSCLK_DIV2,
		.APB1CLKDivider = RCC_HCLK_DIV1,
		.APB2CLKDivider = RCC_HCLK_DIV1,
	};
	HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_4);

	/*
	 * RM0440 7.2.7: when switching to a SYSCLK above 80 MHz, run with AHB /2
	 * for at least 1 us before going to /1. HAL_RCC_ClockConfig() goes
	 * straight to /1, so switch at /2 and finish here. The loop takes well
	 * over 1 us at 80 MHz (at least 4 cycles per iteration).
	 */
	for (volatile uint32_t i = 0; i < 100; i++) {
	}
	MODIFY_REG(RCC->CFGR, RCC_CFGR_HPRE, RCC_SYSCLK_DIV1);
	/*
	 * SysTick was set up for HCLK/2 by HAL_RCC_ClockConfig(); it is set
	 * up again for the full HCLK (160 MHz, bench build 80 MHz) from
	 * SystemCoreClock at the end of this
	 * function (HAL_SYSTICK_Config()).
	 */
	SystemCoreClockUpdate();

	RCC_PeriphCLKInitTypeDef PeriphClkInit = {
		.PeriphClockSelection = RCC_PERIPHCLK_USB | RCC_PERIPHCLK_FDCAN,
		.UsbClockSelection = RCC_USBCLKSOURCE_HSI48,
		.FdcanClockSelection = RCC_FDCANCLKSOURCE_PLL,
	};
	HAL_RCCEx_PeriphCLKConfig(&PeriphClkInit);

	/*
	 * The main loop polls the FDCAN registers even while no channel is
	 * started, so clock the peripheral from the start.
	 */
	__HAL_RCC_FDCAN_CLK_ENABLE();

	/*
	 * Keep HSI48 locked to the USB start-of-frame (exactly 1 kHz from the
	 * host), as the F0 targets do. Without this, HSI48 drifts with
	 * temperature.
	 */
	__HAL_RCC_CRS_CLK_ENABLE();
	RCC_CRSInitTypeDef RCC_CRSInitStruct = {
		.Prescaler = RCC_CRS_SYNC_DIV1,
		.Source = RCC_CRS_SYNC_SOURCE_USB,
		.Polarity = RCC_CRS_SYNC_POLARITY_RISING,
		.ReloadValue = __HAL_RCC_CRS_RELOADVALUE_CALCULATE(48000000, 1000),
		.ErrorLimitValue = RCC_CRS_ERRORLIMIT_DEFAULT,
		.HSI48CalibrationValue = RCC_CRS_HSI48CALIBRATION_DEFAULT,
	};
	HAL_RCCEx_CRSConfig(&RCC_CRSInitStruct);

	HAL_SYSTICK_Config(HAL_RCC_GetHCLKFreq() / 1000);

	HAL_SYSTICK_CLKSourceConfig(SYSTICK_CLKSOURCE_HCLK);

	/* SysTick_IRQn interrupt configuration */
	HAL_NVIC_SetPriority(SysTick_IRQn, 0, 0);
}

/*
 * Called by HAL_FDCAN_Init() the first time a channel is started.
 *
 * On the STM32G431 in LQFP48 with USB in use, FDCAN1 can only be on PB8 (RX)
 * and PB9 (TX). Until then the pins stay in their reset (analog) state; the
 * transceiver's TXD pull-up keeps the bus recessive.
 */
void HAL_FDCAN_MspInit(FDCAN_HandleTypeDef *hfdcan)
{
	if (hfdcan->Instance != FDCAN1) {
		return;
	}

	__HAL_RCC_FDCAN_CLK_ENABLE();
	__HAL_RCC_GPIOB_CLK_ENABLE();

	GPIO_InitTypeDef GPIO_InitStruct = {
		.Pin = GPIO_PIN_8 | GPIO_PIN_9,
		.Mode = GPIO_MODE_AF_PP,
		.Pull = GPIO_NOPULL,
		.Speed = GPIO_SPEED_FREQ_HIGH,
		.Alternate = GPIO_AF9_FDCAN1,
	};
	HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);
}

/*
 * True if the option bytes this boot runs with make every reset boot this
 * firmware: BOOT0 taken from nBOOT0 (not the PB8 pin) and nBOOT0 = 1. Only
 * then is it safe to reset on a hang or fault; otherwise a reset while the
 * transceiver holds PB8 high would start the ROM bootloader and leave the
 * adapter offline.
 *
 * Uses the values loaded at boot, not the live register: a failed
 * programming attempt (device_boot0_from_option_bytes()) can leave the
 * wanted values in OPTR without them being in effect. A successful one ends
 * in an option-byte reload, i.e. a new boot.
 */
bool device_reset_is_safe(void)
{
	return !(boot_optr & FLASH_OPTR_nSWBOOT0) && (boot_optr & FLASH_OPTR_nBOOT0);
}

#ifdef CONFIG_BOOT0_FROM_OPTION_BYTES
/*
 * On MKS-style boards PB8 is both BOOT0 and FDCAN1_RX, and the transceiver
 * drives it high (recessive) whenever its I/O supply is on. The boards delay
 * that supply with an RC circuit so a cold power-up boots normally, but a
 * quick replug or a reset while powered finds BOOT0 high and starts the ROM
 * bootloader instead of this firmware.
 *
 * Fix: tell the chip to ignore the pin (nSWBOOT0 = 0) and always boot from
 * main flash (nBOOT0 = 1). This is done once; the option bytes then persist.
 *
 * Consequences:
 * - Firmware updates still work: the DFU detach request jumps to the ROM
 *   bootloader in software (see dfu.c), which does not use BOOT0.
 * - The BOOT0 jumper/pads no longer start the bootloader. If an update is
 *   interrupted and leaves no working firmware, recovery needs SWD
 *   (e.g. an ST-Link), because the G4 has no "empty flash" boot check.
 *
 * No reset loop if programming does not stick: an attempt ends with an
 * option-byte reload, which sets OBLRSTF, and a boot with OBLRSTF set skips
 * the attempt. So it is retried at most once per other reset (power-up,
 * watchdog, ...).
 *
 * Never touch option bytes that are not in a known good state:
 * - OPTVERR: the option bytes failed to load (e.g. a power cut during an
 *   earlier write) and the chip runs on fallback values. Writing now would
 *   store those fallbacks. Leave the chip alone for SWD recovery.
 * - RDP other than level 0: someone protected the part on purpose.
 */
/*
 * Bench-only fault injection (cmake -DAPPLOCATION_BENCH_OB=...), to test
 * the failure paths on a board. Never in a release build.
 * - error:    programming fails after OPTR was written, as the HAL leaves
 *             it when its final wait reports an error. Nothing is stored.
 * - noreload: programming succeeds (the option bytes ARE stored) but the
 *             reload is skipped, so this boot runs on the old values.
 * - mark:     normal, but the Work LED (PA0) turns on right before
 *             programming starts and stays on until the reload resets the
 *             chip: a scope trigger for the power-cut test.
 */
#if defined(APPLOCATION_BENCH_OB_ERROR)
static HAL_StatusTypeDef ob_program(FLASH_OBProgramInitTypeDef __maybe_unused *ob)
{
	MODIFY_REG(FLASH->OPTR, FLASH_OPTR_nSWBOOT0 | FLASH_OPTR_nBOOT0,
			   OB_BOOT0_FROM_OB | OB_nBOOT0_SET);
	return HAL_ERROR;
}
#elif defined(APPLOCATION_BENCH_OB_MARK)
static HAL_StatusTypeDef ob_program(FLASH_OBProgramInitTypeDef *ob)
{
	__HAL_RCC_GPIOA_CLK_ENABLE();
	GPIO_InitTypeDef gpio = {
		.Pin = LEDRX_Pin,
		.Mode = GPIO_MODE_OUTPUT_PP,
		.Pull = GPIO_NOPULL,
		.Speed = GPIO_SPEED_FREQ_LOW,
	};
	HAL_GPIO_WritePin(LEDRX_GPIO_Port, LEDRX_Pin, GPIO_PIN_RESET); /* LED on */
	HAL_GPIO_Init(LEDRX_GPIO_Port, &gpio);

	return HAL_FLASHEx_OBProgram(ob);
}
#else
#define ob_program HAL_FLASHEx_OBProgram
#endif

void device_boot0_from_option_bytes(void)
{
	const uint32_t optr = boot_optr;

	if (device_reset_is_safe()) {
		return; /* already set */
	}

	if (reset_flags & RCC_CSR_OBLRSTF) {
		return; /* tried already this power-up */
	}

	if (FLASH->SR & FLASH_SR_OPTVERR) {
		return;
	}

	if ((optr & FLASH_OPTR_RDP) != OB_RDP_LEVEL_0) {
		return;
	}

	FLASH_OBProgramInitTypeDef ob = {
		.OptionType = OPTIONBYTE_USER,
		.USERType = OB_USER_nSWBOOT0 | OB_USER_nBOOT0,
		.USERConfig = OB_BOOT0_FROM_OB | OB_nBOOT0_SET,
	};

	if (HAL_FLASH_Unlock() != HAL_OK) {
		return;
	}

	/*
	 * A stale error flag makes HAL_FLASHEx_OBProgram() fail without writing.
	 * OPTVERR is known clear here (checked above).
	 */
	__HAL_FLASH_CLEAR_FLAG(FLASH_FLAG_ALL_ERRORS & ~FLASH_FLAG_OPTVERR);

	if (HAL_FLASH_OB_Unlock() == HAL_OK) {
		if (ob_program(&ob) == HAL_OK) {
#ifndef APPLOCATION_BENCH_OB_NORELOAD
			/* Reloads the option bytes and resets the chip. */
			HAL_FLASH_OB_Launch();
#endif
		}
		/*
		 * Still here: programming failed (or the reload didn't happen).
		 * The HAL wrote the wanted values into OPTR before it failed; put
		 * the loaded ones back, so OPTR doesn't claim a boot setting that
		 * isn't in effect. RM0440 says a system reset copies the loaded
		 * values back into OPTR anyway; this doesn't rely on it. It only
		 * writes the register (no OPTSTRT): flash option bytes and RDP
		 * are not touched.
		 */
		FLASH->OPTR = optr;
		HAL_FLASH_OB_Lock();
	}

	HAL_FLASH_Lock();
}
#endif
