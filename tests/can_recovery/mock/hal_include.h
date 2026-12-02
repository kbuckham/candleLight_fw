#pragma once
#include <stddef.h>
#include <stdint.h>
typedef struct { uint32_t CCCR, ECR, PSR; } FDCAN_GlobalTypeDef;
typedef struct { FDCAN_GlobalTypeDef *Instance; } FDCAN_HandleTypeDef;
uint32_t HAL_GetTick(void);
