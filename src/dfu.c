/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2016 Hubert Denkmair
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

#include <stdint.h>

#include "dfu.h"
#include "gpio.h"

#define RESET_TO_BOOTLOADER_MAGIC_CODE 0xDEADBEEF

#define SYSMEM_STM32F042			   0x1FFFC400
#define SYSMEM_STM32F072			   0x1FFFC800
#define SYSMEM_STM32G0B1			   0x1FFF0000
#define SYSMEM_STM32G431			   0x1FFF0000

static uint32_t dfu_reset_to_bootloader_magic;

static void dfu_hack_boot_pin_f042(void)
{
	__HAL_RCC_GPIOF_CLK_ENABLE();

	GPIO_InitTypeDef GPIO_InitStruct = {
		.Pin = GPIO_PIN_11,
		.Mode = GPIO_MODE_OUTPUT_PP,
		.Pull = GPIO_PULLUP,
		.Speed = GPIO_SPEED_FREQ_LOW,
	};
	HAL_GPIO_Init(GPIOF, &GPIO_InitStruct);

	HAL_GPIO_WritePin(GPIOF, GPIO_PIN_11, GPIO_PIN_SET);
}

static void dfu_jump_to_bootloader(uint32_t sysmem_base)
{
	/*
	 * Prevent a cyclic jump back to bootloader after a firmware upgrade, in case the STM bootloader
	 * does not reset this memory address.
	 */
	dfu_reset_to_bootloader_magic = 0;
	__DSB();

	/* Re-enable the interrupts as they are disabled first in Reset_Handler for DFU cleanup reasons. */
	__enable_irq();

	void (*bootloader)(void) = (void (*)(void))(*((uint32_t *)(sysmem_base + 4)));

	__set_MSP(*(__IO uint32_t*)sysmem_base);
	bootloader();

	while (42) {
	}
}

void __initialize_hardware_early(void)
{
	if (dfu_reset_to_bootloader_magic == RESET_TO_BOOTLOADER_MAGIC_CODE) {
		switch (HAL_GetDEVID()) {
			case 0x445: // STM32F04x
				dfu_hack_boot_pin_f042();
				dfu_jump_to_bootloader(SYSMEM_STM32F042);
				break;

			case 0x448: // STM32F07x
				dfu_jump_to_bootloader(SYSMEM_STM32F072);
				break;

			case 0x467: // STM32G0B1
				dfu_jump_to_bootloader(SYSMEM_STM32G0B1);
				break;

			case 0x468: // STM32G431/G441
				dfu_jump_to_bootloader(SYSMEM_STM32G431);
				break;
		}
	}

/*
 * Cortex-M3/M4 always have VTOR, but their CMSIS headers don't define
 * __VTOR_PRESENT. After the ROM bootloader's "leave DFU" jump (no reset)
 * VTOR still points at the ROM, so set it on those cores too.
 */
#if (defined(__VTOR_PRESENT) && __VTOR_PRESENT) || (defined(__CORTEX_M) && (__CORTEX_M >= 3U))
	/*
	 * If SCB->VTOR is configured to be not located at FLASH_BASE, this will be overwritten by
	 * `SystemInit()`.
	 */
	SCB->VTOR = FLASH_BASE;
#endif

	/*
	 * After the ROM bootloader's "leave DFU" jump (no reset), its interrupt
	 * enables and SysTick may still be active. Clear them before enabling
	 * interrupts below; a normal reset has them clear anyway.
	 */
	SysTick->CTRL = 0;
	for (unsigned int i = 0; i < sizeof(NVIC->ICER) / sizeof(NVIC->ICER[0]); i++) {
		NVIC->ICER[i] = 0xFFFFFFFF;
		NVIC->ICPR[i] = 0xFFFFFFFF;
	}

	__DSB();
	__ISB();

	SystemInit();

	/*
	 * Re-enable the interrupts as they are disabled first in Reset_Handler for DFU cleanup
	 * reasons.
	 */
	__enable_irq();
}

void dfu_run_bootloader(void)
{
	dfu_reset_to_bootloader_magic = RESET_TO_BOOTLOADER_MAGIC_CODE;
	NVIC_SystemReset();
}
