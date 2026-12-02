#pragma once
#include <stddef.h>
#include <stdint.h>
typedef struct { int dummy; } USBD_HandleTypeDef;
typedef struct { int dummy; } USBD_ClassTypeDef;
typedef struct { uint8_t bmRequest, bRequest; uint16_t wValue, wIndex, wLength; } USBD_SetupReqTypedef;
typedef enum { USBD_OK = 0, USBD_BUSY, USBD_FAIL } USBD_StatusTypeDef;
