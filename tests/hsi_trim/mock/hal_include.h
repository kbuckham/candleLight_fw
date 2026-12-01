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
#define __HAL_RCC_HSI_CALIBRATIONVALUE_ADJUST(v) (RCC->ICSCR = (RCC->ICSCR & ~RCC_ICSCR_HSITRIM) | ((uint32_t)(v) << RCC_ICSCR_HSITRIM_Pos))
uint32_t HAL_GetTick(void);
