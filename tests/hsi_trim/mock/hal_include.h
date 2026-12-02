#pragma once
#include <stdint.h>
#include <stdbool.h>
typedef struct { volatile uint32_t ICSCR; } RCC_TypeDef;
typedef struct { volatile uint16_t FNR; } USB_TypeDef;
extern RCC_TypeDef sim_rcc; extern USB_TypeDef sim_usb;
#define RCC (&sim_rcc)
#define USB (&sim_usb)
#define USB_FNR_FN 0x07FFU
#define RCC_ICSCR_HSITRIM_Pos 24U
#define RCC_ICSCR_HSITRIM_Msk (0x7FUL << RCC_ICSCR_HSITRIM_Pos)
#define RCC_ICSCR_HSITRIM RCC_ICSCR_HSITRIM_Msk
#define RCC_ICSCR_HSICAL_Pos 16U
#define RCC_ICSCR_HSICAL_Msk (0xFFUL << RCC_ICSCR_HSICAL_Pos)
/* the simulation recomputes HSICAL (factory value + trim) on every write */
void sim_trim_write(uint32_t trim);
#define __HAL_RCC_HSI_CALIBRATIONVALUE_ADJUST(v) sim_trim_write((uint32_t)(v))
uint32_t HAL_GetTick(void);
