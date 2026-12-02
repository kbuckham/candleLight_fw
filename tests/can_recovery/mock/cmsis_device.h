#pragma once
#include <stddef.h>
#include <stdint.h>
/* PRIMASK and the USB interrupt mask, as counters the test can check */
extern uint32_t mock_primask;
extern int mock_usb_irq_masked;
static inline uint32_t __get_PRIMASK(void) { return mock_primask; }
static inline void __disable_irq(void) { mock_primask = 1; }
static inline void __enable_irq(void) { mock_primask = 0; }
static inline void __ISB(void) { }
static inline void __DSB(void) { }
static inline void NVIC_DisableIRQ(int irq) { (void)irq; mock_usb_irq_masked++; }
static inline void NVIC_EnableIRQ(int irq) { (void)irq; mock_usb_irq_masked--; }
