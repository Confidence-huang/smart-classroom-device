#include "app_sgp30.h"
#include "cmsis_os.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t clock_ms;
static unsigned commands, reads;
static uint16_t last_cmd;
static uint16_t last_addr;
static uint8_t last_tx[8];
static uint16_t last_tx_len;
static bool tx_failed, rx_failed;
static uint8_t reply[] = {0x01U, 0x90U, 0x4cU, 0x00U, 0x00U, 0x81U};

uint32_t HAL_GetTick(void) { return clock_ms; }

int32_t osDelay(uint32_t ticks)
{
    assert(ticks >= 13U && ticks <= 20U);
    clock_ms += ticks;
    return 0;
}

HAL_StatusTypeDef HAL_I2C_Master_Transmit(I2C_HandleTypeDef *bus, uint16_t addr,
    uint8_t *data, uint16_t length, uint32_t timeout)
{
    assert(bus && timeout <= 10U);
    if (addr == 0x00U) {
        assert(length == 1U && data[0] == 0x06U);
    } else {
        assert(addr == (0x58U << 1) && (length == 2U || length == 5U || length == 8U));
        last_cmd = (uint16_t)((data[0] << 8) | data[1]);
    }
    last_addr = addr;
    last_tx_len = length;
    memcpy(last_tx, data, length);
    ++commands;
    return tx_failed ? HAL_ERROR : HAL_OK;
}

HAL_StatusTypeDef HAL_I2C_Master_Receive(I2C_HandleTypeDef *bus, uint16_t addr,
    uint8_t *data, uint16_t length, uint32_t timeout)
{
    assert(bus && addr == (0x58U << 1) && length == sizeof reply && timeout <= 10U);
    ++reads;
    if (rx_failed) return HAL_ERROR;
    memcpy(data, reply, sizeof reply);
    return HAL_OK;
}

int main(void)
{
    I2C_HandleTypeDef bus = {0};
    Sgp30_Context ctx = {0};
    Sgp30_Sample sample = {0};

    clock_ms = UINT32_MAX - 4000U;
    uint32_t start = clock_ms;
    assert(Sgp30_Poll(&ctx, &bus, &sample) == SGP30_WARMING_UP);
    assert(last_cmd == 0x2003U && reads == 0U);

    for (uint32_t second = 1; second < 15U; ++second) {
        clock_ms = start + second * 1000U;
        assert(Sgp30_Poll(&ctx, &bus, &sample) == SGP30_WARMING_UP);
        assert(last_cmd == 0x2008U);
    }
    clock_ms = start + 15000U;
    assert(Sgp30_Poll(&ctx, &bus, &sample) == SGP30_OK);
    assert(sample.eco2_ppm == 400U && sample.tvoc_ppb == 0U && reads == 15U);

    const uint8_t measured[] = {0x02U, 0x58U, 0x9fU, 0x01U, 0x2cU, 0x8eU};
    memcpy(reply, measured, sizeof reply);
    reply[5] ^= 1U;
    clock_ms = start + 16000U;
    assert(Sgp30_Poll(&ctx, &bus, &sample) == SGP30_BAD_CRC);
    reply[5] ^= 1U;
    reply[2] ^= 1U;
    clock_ms = start + 17000U;
    assert(Sgp30_Poll(&ctx, &bus, &sample) == SGP30_BAD_CRC);
    reply[2] ^= 1U;
    clock_ms = start + 18000U;
    assert(Sgp30_Poll(&ctx, &bus, &sample) == SGP30_OK);
    assert(sample.eco2_ppm == 600U && sample.tvoc_ppb == 300U);

    reply[0] = reply[1] = 0xffU;
    reply[2] = 0xacU;
    clock_ms = start + 19000U;
    assert(Sgp30_Poll(&ctx, &bus, &sample) == SGP30_OUT_OF_RANGE);
    assert(sample.eco2_ppm == 600U && sample.tvoc_ppb == 300U);

    rx_failed = true;
    clock_ms = start + 20000U;
    assert(Sgp30_Poll(&ctx, &bus, &sample) == SGP30_IO_ERROR);
    unsigned before = commands;
    clock_ms = start + 21000U;
    assert(Sgp30_Poll(&ctx, &bus, &sample) == SGP30_IO_ERROR);
    assert(commands == before);
    rx_failed = false;
    clock_ms = start + 26000U;
    assert(Sgp30_Poll(&ctx, &bus, &sample) == SGP30_WARMING_UP);
    assert(last_cmd == 0x2003U);
    clock_ms = start + 28000U;
    assert(Sgp30_Poll(&ctx, &bus, &sample) == SGP30_WARMING_UP);
    assert(last_cmd == 0x2003U);

    ctx = (Sgp30_Context){0};
    tx_failed = true;
    assert(Sgp30_Poll(&ctx, &bus, &sample) == SGP30_IO_ERROR);

    /* Absolute humidity compensation math & 0x2061 frame. */
    uint16_t ah25 = Sgp30_AbsoluteHumidity88(2500, 5000); /* 11.52 g/m^3 -> ~2948 */
    assert(ah25 >= 2935U && ah25 <= 2965U);
    assert(Sgp30_AbsoluteHumidity88(2500, 0) == 0U);
    tx_failed = false;
    ctx.initialized = true;
    assert(Sgp30_SetHumidity(&ctx, &bus, 2500, 5000));
    assert(last_cmd == 0x2061U);

    /* Baseline get (0x2015), set (0x201E in TVOC-then-eCO2 wire order), and soft reset (0x00/0x06). */
    const uint8_t base_reply[] = {0x8AU, 0xB2U, 0x76U, 0x91U, 0x23U, 0xB1U};
    /* Use valid CRC-8 vector from measured[] above (0x0258 -> 0x9F, 0x012C -> 0x8E). */
    (void)base_reply;
    memcpy(reply, measured, sizeof reply);
    uint16_t eb = 0U, tb = 0U;
    assert(Sgp30_GetBaseline(&ctx, &bus, &eb, &tb));
    assert(last_cmd == 0x2015U && eb == 0x0258U && tb == 0x012CU);
    assert(Sgp30_SetBaseline(&ctx, &bus, eb, tb));
    assert(last_cmd == 0x201EU && last_tx_len == 8U);
    assert(last_tx[2] == 0x01U && last_tx[3] == 0x2CU && last_tx[4] == 0x8EU);
    assert(last_tx[5] == 0x02U && last_tx[6] == 0x58U && last_tx[7] == 0x9FU);
    assert(Sgp30_SoftReset(&bus));
    assert(last_addr == 0x00U && last_tx_len == 1U && last_tx[0] == 0x06U);

    puts("PASS: SGP30 startup, 1 s measurements, warm-up, CRC, range, retry, tick wrap, humidity, baseline and soft reset");
    return 0;
}
