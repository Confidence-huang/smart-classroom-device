/* Only the blocking HAL surface used by app_lis2dh12.c. No bus reset API is available. */
#ifndef LIS2DH12_HOST_HAL_H
#define LIS2DH12_HOST_HAL_H

#include <stdint.h>

typedef struct { uint32_t CR1; } I2C_TypeDef;
typedef struct { I2C_TypeDef *Instance; uint32_t flags; } I2C_HandleTypeDef;
typedef enum { HAL_OK, HAL_ERROR, HAL_BUSY, HAL_TIMEOUT } HAL_StatusTypeDef;

#define RESET 0U
#define I2C_FLAG_BUSY 2U
#define I2C_FLAG_MSL 1U
#define I2C_CR1_STOP 0x0200U
#define I2C_MEMADD_SIZE_8BIT 1U
#define __HAL_I2C_GET_FLAG(bus, flag) ((bus)->flags & (flag))
#define SET_BIT(reg, bit) ((reg) |= (bit))

HAL_StatusTypeDef HAL_I2C_Mem_Read(I2C_HandleTypeDef *, uint16_t, uint16_t, uint16_t, uint8_t *, uint16_t, uint32_t);
HAL_StatusTypeDef HAL_I2C_Mem_Write(I2C_HandleTypeDef *, uint16_t, uint16_t, uint16_t, uint8_t *, uint16_t, uint32_t);

#endif
