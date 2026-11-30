/* Emulate the LIS2DH12 register transactions and failures on the shared bus. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "app_lis2dh12.h" /* Run the target driver against the host HAL declarations. */

static unsigned reads, writes;
static uint8_t part = 0x33U, sample_ready;
static bool read_timeout;

HAL_StatusTypeDef HAL_I2C_Mem_Read(I2C_HandleTypeDef *bus, uint16_t addr, uint16_t reg,
                                  uint16_t width, uint8_t *data, uint16_t size, uint32_t timeout)
{
    assert(addr == 0x32U && width == I2C_MEMADD_SIZE_8BIT && timeout == 10U);
    ++reads;
    if (read_timeout) {
        bus->flags = I2C_FLAG_MSL;    /* Emulate HAL timing out after acquiring the bus. */
        return HAL_TIMEOUT;
    }
    if (reg == 0x0FU) {
        assert(size == 1U);
        *data = part;                 /* WHO_AM_I responds even for the wrong chip. */
    } else {
        assert(reg == 0xA7U && size == 7U); /* One auto-increment status + XYZ burst. */
        const uint8_t xyz[] = { sample_ready, 0x00, 0x80, 0xF0, 0x7F, 0x80, 0x3E };
        memcpy(data, xyz, sizeof xyz);     /* -2048, +2047 and +1000 mg. */
    }
    return HAL_OK;
}

HAL_StatusTypeDef HAL_I2C_Mem_Write(I2C_HandleTypeDef *bus, uint16_t addr, uint16_t reg,
                                   uint16_t width, uint8_t *data, uint16_t size, uint32_t timeout)
{
    (void)bus;
    assert(addr == 0x32U && width == I2C_MEMADD_SIZE_8BIT && timeout == 10U);
    const uint8_t settings[] = { 0x37U, 0U, 0U, 0x88U };
    assert(reg == 0xA0U && size == sizeof settings && memcmp(data, settings, size) == 0);
    ++writes;
    return HAL_OK;
}

int main(void)
{
    I2C_TypeDef instance = {0};
    I2C_HandleTypeDef bus = { &instance, I2C_FLAG_BUSY };
    bool identified = false;
    assert(Lis2dh12_Init(&bus, &identified) == LIS2DH12_IO_ERROR && reads == 0U);
    assert(instance.CR1 == 0U);        /* A pre-existing BUSY condition is left alone. */

    bus.flags = 0U;
    part = 0x32U;
    assert(Lis2dh12_Init(&bus, &identified) == LIS2DH12_IO_ERROR && writes == 0U);
    part = 0x33U;
    assert(Lis2dh12_Init(&bus, &identified) == LIS2DH12_NOT_READY && writes == 0U);
    assert(Lis2dh12_Init(&bus, &identified) == LIS2DH12_OK && writes == 1U);

    MotionAcceleration sample = {{0, 0, 0}};
    assert(Lis2dh12_Read(&bus, &sample) == LIS2DH12_NOT_READY && sample.axis[2] == 0);
    sample_ready = 0x08U;
    assert(Lis2dh12_Read(&bus, &sample) == LIS2DH12_OK);
    assert(sample.axis[0] == -2048 && sample.axis[1] == 2047 && sample.axis[2] == 1000);

    read_timeout = true;
    assert(Lis2dh12_Read(&bus, &sample) == LIS2DH12_IO_ERROR);
    assert(instance.CR1 == I2C_CR1_STOP && sample.axis[2] == 1000);
    puts("LIS2DH12 I2C driver tests passed");
}
