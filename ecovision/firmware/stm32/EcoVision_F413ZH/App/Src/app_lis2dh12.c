/* QADP V1.1 onboard LIS2DH12TR, polled on the existing Arduino I2C1 bus.
 * The environment task calls Init, allows the output to settle, then calls Read.
 */
#include "app_lis2dh12.h"        /* HAL interface and acceleration in mg. */

/* QADP schematic p.5: CS is pulled high by R524. R525 (SA0 to GND) is NM,
 * so the LIS2DH12's default internal pull-up selects 0x19. HAL wants it shifted.
 */
#define LIS2DH12_ADDRESS        (0x19U << 1)
#define LIS2DH12_TIMEOUT_MS     10U   /* At 50 kHz the seven-byte burst takes < 3 ms. */
#define LIS2DH12_WHO_AM_I       0x0FU
#define LIS2DH12_ID             0x33U
#define LIS2DH12_CTRL1          0x20U
#define LIS2DH12_XYZ_25HZ       0x37U /* 25 Hz, low-power off, X/Y/Z enabled. */
#define LIS2DH12_HR_2G_BDU      0x88U /* 12-bit, +/-2 g, little-endian, block update. */
#define LIS2DH12_STATUS         0x27U
#define LIS2DH12_XYZ_READY      0x08U
#define LIS2DH12_AUTO_INCREMENT 0x80U

/* --- Transfer one register block within an environment-task idle slot --- */
static bool transfer(I2C_HandleTypeDef *bus, uint16_t reg, uint8_t *data,
                     uint16_t length, bool write)
{
    /* Skip a pre-existing BUSY bus before HAL enters its own 25 ms wait. */
    if (__HAL_I2C_GET_FLAG(bus, I2C_FLAG_BUSY) != RESET) return false;
    HAL_StatusTypeDef status = write
        ? HAL_I2C_Mem_Write(bus, LIS2DH12_ADDRESS, reg, I2C_MEMADD_SIZE_8BIT, data, length, LIS2DH12_TIMEOUT_MS)
        : HAL_I2C_Mem_Read(bus, LIS2DH12_ADDRESS, reg, I2C_MEMADD_SIZE_8BIT, data, length, LIS2DH12_TIMEOUT_MS);
    /* Some HAL timeout exits leave the master mid-transfer. End only our transfer.
     * The environment task retains ownership of full bus recovery.
     */
    if (status != HAL_OK && __HAL_I2C_GET_FLAG(bus, I2C_FLAG_MSL) != RESET) {
        SET_BIT(bus->Instance->CR1, I2C_CR1_STOP);
    }
    return status == HAL_OK;
}

/* --- Identify the part before enabling acceleration conversions --- */
Lis2dh12_Result Lis2dh12_Init(I2C_HandleTypeDef *bus, bool *identified)
{
    if (!*identified) {
        uint8_t id = 0U;
        *identified = transfer(bus, LIS2DH12_WHO_AM_I, &id, 1U, false) && id == LIS2DH12_ID;
        return *identified ? LIS2DH12_NOT_READY : LIS2DH12_IO_ERROR;
    }

    /* CTRL1 through CTRL4: keep unfiltered gravity and disable INT1 routing. */
    uint8_t settings[] = { LIS2DH12_XYZ_25HZ, 0U, 0U, LIS2DH12_HR_2G_BDU };
    if (transfer(bus, LIS2DH12_CTRL1 | LIS2DH12_AUTO_INCREMENT, settings, sizeof settings, true)) return LIS2DH12_OK;
    *identified = false;  /* Re-check WHO_AM_I on the next retry. */
    return LIS2DH12_IO_ERROR;
}

/* --- Read status and all three axes in one auto-incrementing transaction --- */
Lis2dh12_Result Lis2dh12_Read(I2C_HandleTypeDef *bus, MotionAcceleration *sample)
{
    uint8_t bytes[7];  /* STATUS followed by low/high bytes for X, Y and Z. */
    if (!transfer(bus, LIS2DH12_STATUS | LIS2DH12_AUTO_INCREMENT, bytes, sizeof bytes, false)) return LIS2DH12_IO_ERROR;
    if ((bytes[0] & LIS2DH12_XYZ_READY) == 0U) return LIS2DH12_NOT_READY;

    for (unsigned axis = 0; axis < 3U; ++axis) {
        /* Remove the four padding bits and sign-extend the 12-bit sample (1 mg/LSB). */
        int32_t raw = ((int32_t)bytes[2U + axis * 2U] << 4) | (bytes[1U + axis * 2U] >> 4);
        sample->axis[axis] = (int16_t)(raw >= 2048 ? raw - 4096 : raw);
    }
    return LIS2DH12_OK;
}
