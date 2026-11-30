/* Board accelerometer: initialize on I2C1, then poll fresh XYZ samples in mg. */
#ifndef APP_LIS2DH12_H
#define APP_LIS2DH12_H

#include "motion.h"              /* Shared acceleration sample for the detector. */
#include "stm32f4xx_hal.h"       /* I2C1 is owned by the environment task. */

typedef enum {
    LIS2DH12_IO_ERROR = -1,      /* Back off on transport failure. */
    LIS2DH12_NOT_READY = 0,      /* No new XYZ sample since the last read. */
    LIS2DH12_OK = 1
} Lis2dh12_Result;

/* Starts with identified=false. NOT_READY means WHO_AM_I passed; call again next slot. */
Lis2dh12_Result Lis2dh12_Init(I2C_HandleTypeDef *bus, bool *identified);
Lis2dh12_Result Lis2dh12_Read(I2C_HandleTypeDef *bus, MotionAcceleration *sample);

#endif
