#pragma once

/*

The MIT License (MIT)

Copyright (c) 2022 fenugrec

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.

*/

#include "can.h"
#include "hal_include.h"

void device_can_init(can_data_t *channel, const struct board_channel_config *channel_config);

void device_sysclock_config(void);

#if defined(STM32G4)
uint32_t device_reset_flags(void);
bool device_reset_is_safe(void);
#else
/* BOOT0 is a separate pin on the other targets */
static inline bool device_reset_is_safe(void)
{
	return true;
}
#endif

#ifdef CONFIG_BOOT0_FROM_OPTION_BYTES
void device_boot0_from_option_bytes(void);
#else
static inline void device_boot0_from_option_bytes(void)
{
}
#endif
