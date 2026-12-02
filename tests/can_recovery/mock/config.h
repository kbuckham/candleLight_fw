/* Host test of src/can_common.c: a single M_CAN channel, G431 features. */
#pragma once
#define CONFIG_M_CAN	   1
#define CONFIG_CANFD	   1
#define CONFIG_CAN_RESUME  1
#define NUM_CAN_CHANNEL	   1
#define CAN_INTERFACE	   FDCAN1
#define CAN_CLOCK_SPEED	   80000000
#define CAN_QUEUE_SIZE	   4
#define USB_INTERRUPT	   0
