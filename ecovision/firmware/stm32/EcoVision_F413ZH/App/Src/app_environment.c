#include "main.h"
#include "app_environment.h"
#ifdef ECOVISION_DAYLIGHT_SHADOW
#include "app_control.h"
#endif
#include "app_aht20.h"
#include "environment_codec.h"
#include "app_log.h"
#include "app_light.h"
#include "app_bh1750.h"
#include "app_sgp30.h"
#include "app_lis2dh12.h" /* Optional board accelerometer on the same I2C1 bus. */
#include "app_tts.h"      /* Queue a movement warning without accessing UART6. */
#include "app_nav.h"      /* Own both the regular light ADC and the injected NAV rank. */
#include "app_alert.h"
#include "cmsis_os.h"
#include <string.h>

typedef struct {
    int32_t buf[3];
    uint8_t count, idx;
} Median3;

static void median3_reset(Median3 *m) {
    m->count = 0U;
    m->idx = 0U;
}

static int32_t median3_push(Median3 *m, int32_t v) {
    m->buf[m->idx] = v;
    m->idx = (uint8_t)((m->idx + 1U) % 3U);
    if (m->count < 3U) {
        ++m->count;
        return v;
    }
    int32_t a = m->buf[0], b = m->buf[1], c = m->buf[2], t;
    if (a > b) { t = a; a = b; b = t; }
    if (b > c) { t = b; b = c; c = t; }
    if (a > b) { t = a; a = b; b = t; }
    return b;
}
static EnvironmentSnapshot latest;
static bool imu_recalibrate;      /* LCD requests; only the environment task may change Motion. */
extern I2C_HandleTypeDef hi2c1;

#define IMU_POLL_MS        50U    /* 20 Hz host polling, with 25 Hz sensor output. */
#define IMU_SETTLE_MS      300U   /* Allow seven 25 Hz periods for high-resolution settling. */
#define IMU_RETRY_MS       5000U  /* An unavailable device uses at most one probe per 5 s. */
#define IMU_FAIL_LIMIT     3U
#define NAV_POLL_MS        25U    /* Three stable readings take about 50–75 ms. */

typedef struct {
    Motion motion;               /* Owned by the environment task, never read by network code. */
    uint32_t next_poll;          /* Kernel tick for the next probe, warm-up cutoff or sample. */
    uint32_t last_sample;        /* Freshness anchor while waiting for data-ready. */
    unsigned failures;          /* Consecutive missing or unreadable samples. */
    bool identified, initialized;
} EnvironmentImu;

/* --- Poll the optional IMU only when the existing sensors are idle --- */
static void poll_imu(EnvironmentImu *imu, uint32_t now)
{
    taskENTER_CRITICAL();
    const bool recalibrate = imu_recalibrate;
    imu_recalibrate = false;
    taskEXIT_CRITICAL();
    if (recalibrate) Motion_Recalibrate(&imu->motion, now);
    if (Motion_CheckCalibrationTimeout(&imu->motion, now)) {
        taskENTER_CRITICAL();
        latest.imu_calibration = IMU_CAL_FAILED; /* The old reference and alarm remain available. */
        taskEXIT_CRITICAL();
        AppLog_Printf("[IMU] calibration timed out; previous reference retained\r\n");
    }
    if ((int32_t)(now - imu->next_poll) < 0) return;
    if (!imu->initialized) {
        const Lis2dh12_Result init = Lis2dh12_Init(&hi2c1, &imu->identified);
        imu->initialized = init == LIS2DH12_OK;
        imu->failures = 0U;
        imu->next_poll = now + (init == LIS2DH12_IO_ERROR ? IMU_RETRY_MS :
            imu->initialized ? IMU_SETTLE_MS : IMU_POLL_MS);
        imu->last_sample = imu->next_poll; /* Wait to expect fresh data until after settling. */
        return;
    }

    MotionAcceleration sample;
    const bool was_calibrating = imu->motion.recalibrating;
    const Lis2dh12_Result result = Lis2dh12_Read(&hi2c1, &sample);
    imu->next_poll = now + IMU_POLL_MS;    /* Schedule from this attempt, skipping missed slots. */
    if (result == LIS2DH12_OK) {
        imu->failures = 0U;
        imu->last_sample = now;
        Motion_Sample(&imu->motion, sample, now);
    } else {
        if (result == LIS2DH12_NOT_READY && now - imu->last_sample <= MOTION_MAX_GAP_MS) return;
        Motion_Interrupt(&imu->motion);    /* A sample gap cannot satisfy a dwell timer. */
        if (++imu->failures >= IMU_FAIL_LIMIT) {
            imu->identified = imu->initialized = false;
            imu->next_poll = now + IMU_RETRY_MS; /* Retry only this chip, outside shared bus recovery. */
        }
    }

    const bool valid = imu->initialized && imu->motion.calibrated &&
        !imu->motion.recalibrating && now - imu->last_sample <= MOTION_MAX_GAP_MS;
    const bool moved = imu->motion.moved;  /* Keep the alarm latched through a sensor outage. */
    const bool edge = latest.device_moved != moved;
    const bool changed = latest.imu_valid != valid || edge;
    taskENTER_CRITICAL();
    latest.imu_valid = valid;
    latest.imu_sampled_at = imu->last_sample;
    latest.device_moved = moved;
    const bool calibrated = was_calibrating && !imu->motion.recalibrating;
    if (calibrated) latest.imu_calibration = IMU_CAL_DONE;
    taskEXIT_CRITICAL();
    if (edge) AppTts_SetMovement(moved); /* Clearing the latch also cancels unsent speech. */
    if (changed) AppLog_Printf("[IMU] imu_valid=%u device_moved=%u\r\n", valid ? 1U : 0U, moved ? 1U : 0U);
    if (calibrated) AppLog_Printf("[IMU] new installation reference accepted\r\n");
}

/* --- Use idle time without displacing the existing 1 Hz environment deadline --- */
static void poll_imu_until(EnvironmentImu *imu, uint32_t cycle_at)
{
    uint32_t now = osKernelGetTickCount();
    /* Leave a full 50 ms slot for the final transfer before the next environment cycle. */
    while ((int32_t)(cycle_at - now) > (int32_t)IMU_POLL_MS) {
        poll_imu(imu, now);
        AppNav_Poll(); /* The light ADC is idle between environment cycles. */
        (void)osDelayUntil(now + NAV_POLL_MS);
        now = osKernelGetTickCount();
    }
}
static void i2c1_delay_us(void) {
    for(volatile unsigned i=0;i<200U;++i) {}
}
static void i2c1_recover_bus(void) {
    (void)HAL_I2C_DeInit(&hi2c1);
    __HAL_RCC_GPIOB_CLK_ENABLE();
    GPIO_InitTypeDef pin={0};
    pin.Pin=GPIO_PIN_8|GPIO_PIN_9;
    pin.Mode=GPIO_MODE_OUTPUT_OD;
    pin.Pull=GPIO_NOPULL;
    pin.Speed=GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_WritePin(GPIOB,GPIO_PIN_8|GPIO_PIN_9,GPIO_PIN_SET);
    HAL_GPIO_Init(GPIOB,&pin);
    i2c1_delay_us();
    unsigned scl_before=(HAL_GPIO_ReadPin(GPIOB,GPIO_PIN_8)==GPIO_PIN_SET)?1U:0U;
    unsigned sda_before=(HAL_GPIO_ReadPin(GPIOB,GPIO_PIN_9)==GPIO_PIN_SET)?1U:0U;
    for(unsigned i=0;i<9U;++i) {
        HAL_GPIO_WritePin(GPIOB,GPIO_PIN_8,GPIO_PIN_RESET);
        i2c1_delay_us();
        HAL_GPIO_WritePin(GPIOB,GPIO_PIN_8,GPIO_PIN_SET);
        i2c1_delay_us();
    }
    HAL_GPIO_WritePin(GPIOB,GPIO_PIN_9,GPIO_PIN_RESET);
    i2c1_delay_us();
    HAL_GPIO_WritePin(GPIOB,GPIO_PIN_8,GPIO_PIN_SET);
    i2c1_delay_us();
    HAL_GPIO_WritePin(GPIOB,GPIO_PIN_9,GPIO_PIN_SET);
    i2c1_delay_us();
    unsigned scl_after=(HAL_GPIO_ReadPin(GPIOB,GPIO_PIN_8)==GPIO_PIN_SET)?1U:0U;
    unsigned sda_after=(HAL_GPIO_ReadPin(GPIOB,GPIO_PIN_9)==GPIO_PIN_SET)?1U:0U;
    __HAL_RCC_I2C1_FORCE_RESET();
    i2c1_delay_us();
    __HAL_RCC_I2C1_RELEASE_RESET();
    (void)HAL_I2C_Init(&hi2c1);
    unsigned busy=(__HAL_I2C_GET_FLAG(&hi2c1,I2C_FLAG_BUSY)!=RESET)?1U:0U;
    AppLog_Printf("[I2C1] recover before=scl:%u,sda:%u after=scl:%u,sda:%u busy=%u\r\n",
        scl_before,sda_before,scl_after,sda_after,busy);
}
void AppEnvironment_GetSnapshot(EnvironmentSnapshot *out) {
    taskENTER_CRITICAL();*out=latest;taskEXIT_CRITICAL();
    if((uint32_t)(HAL_GetTick()-out->sampled_at)>=10000U) {
        out->th_valid=false;out->light_valid=false;out->lux_valid=false;
    }
    if ((uint32_t)(HAL_GetTick()-out->air_sampled_at)>=10000U) out->air_valid=false;
    if (osKernelGetTickCount() - out->imu_sampled_at > MOTION_MAX_GAP_MS) out->imu_valid = false;
}

bool AppEnvironment_RecalibrateImu(void)
{
    taskENTER_CRITICAL();
    const bool available = latest.imu_valid && latest.imu_calibration != IMU_CAL_COLLECTING &&
        osKernelGetTickCount() - latest.imu_sampled_at <= MOTION_MAX_GAP_MS;
    if (available) {
        latest.imu_calibration = IMU_CAL_COLLECTING;
        imu_recalibrate = true;
    }
    taskEXIT_CRITICAL();
    return available;
}
void AppEnvironment_Run(void *argument) {
    (void)argument;osDelay(700U);
    AppLight_Init();
    AppNav_Init();
    bool initialized=false;
    Bh1750_Context bh1750={0};
    Sgp30_Context sgp30={0};
    static EnvironmentImu imu;             /* Keep the sample ring off the task stack. */
    imu.next_poll = osKernelGetTickCount();
    Median3 temp_flt={0}, humi_flt={0}, eco2_flt={0}, tvoc_flt={0};
    uint32_t cycle_at=osKernelGetTickCount();
    uint32_t previous_log=HAL_GetTick()-5000U;
    uint32_t last_recover=HAL_GetTick()-5000U;
    uint32_t last_hum_comp=HAL_GetTick()-60000U;
    uint32_t last_baseline_save=HAL_GetTick();
    unsigned bus_fail_streak=0U, sgp30_fail_streak=0U;
    uint32_t aht20_errors=0U;
    bool have_baseline=false, baseline_restore_pending=false;
    uint16_t saved_eco2_base=0U, saved_tvoc_base=0U;
    if(__HAL_I2C_GET_FLAG(&hi2c1,I2C_FLAG_BUSY)!=RESET) {
        i2c1_recover_bus();
        last_recover=HAL_GetTick();
    }
    for(;;) {
        AppHealth_Beat(HEALTH_ENVIRONMENT);
        EnvironmentSnapshot next;memset(&next,0,sizeof next);
        Sgp30_Sample air={0};
        bool sgp30_was_init=sgp30.initialized;
        next.air_status=Sgp30_Poll(&sgp30,&hi2c1,&air);
        if (!sgp30_was_init && sgp30.initialized && have_baseline) {
            baseline_restore_pending=true;
        }
        if (baseline_restore_pending && sgp30.initialized) {
            if (Sgp30_SetBaseline(&sgp30,&hi2c1,saved_eco2_base,saved_tvoc_base)) {
                baseline_restore_pending=false;
                AppLog_Printf("[AIR] SGP30 baseline restored eco2=0x%04X tvoc=0x%04X\r\n",
                    (unsigned)saved_eco2_base,(unsigned)saved_tvoc_base);
            }
        }
        if (next.air_status==SGP30_OK) {
            sgp30_fail_streak=0U;
            next.air_valid=true;
            next.air_sampled_at=HAL_GetTick();
            next.eco2_ppm=(uint16_t)median3_push(&eco2_flt,(int32_t)air.eco2_ppm);
            next.tvoc_ppb=(uint16_t)median3_push(&tvoc_flt,(int32_t)air.tvoc_ppb);
            if ((uint32_t)(next.air_sampled_at-last_baseline_save)>=300000U) {
                uint16_t eb=0U, tb=0U;
                if (Sgp30_GetBaseline(&sgp30,&hi2c1,&eb,&tb)) {
                    saved_eco2_base=eb;saved_tvoc_base=tb;have_baseline=true;
                    last_baseline_save=next.air_sampled_at;
                    AppLog_Printf("[AIR] SGP30 baseline cached eco2=0x%04X tvoc=0x%04X\r\n",
                        (unsigned)eb,(unsigned)tb);
                }
            }
        } else if (next.air_status==SGP30_BAD_CRC && latest.air_valid &&
                   (uint32_t)(HAL_GetTick()-latest.air_sampled_at)<10000U) {
            ++sgp30_fail_streak;
            next.air_valid=true;
            next.air_sampled_at=latest.air_sampled_at;
            next.eco2_ppm=latest.eco2_ppm;
            next.tvoc_ppb=latest.tvoc_ppb;
        } else {
            if (next.air_status==SGP30_IO_ERROR || next.air_status==SGP30_BAD_CRC) {
                ++sgp30_fail_streak;
            } else {
                sgp30_fail_streak=0U;
            }
            if (next.air_status!=SGP30_BAD_CRC) {
                median3_reset(&eco2_flt);
                median3_reset(&tvoc_flt);
            }
        }
        if (sgp30_fail_streak>=10U) {
            sgp30_fail_streak=0U;
            /* Never reset I2C1 or touch AHT20/BH1750 when only SGP30 fails; preserve last_raw for logs. */
            sgp30.initialized=false;
            sgp30.attempted=false;
            AppLog_Printf("[AIR] SGP30 re-init after 10x error (last_raw=%02X%02X%02X_%02X%02X%02X)\r\n",
                sgp30.last_raw[0],sgp30.last_raw[1],sgp30.last_raw[2],
                sgp30.last_raw[3],sgp30.last_raw[4],sgp30.last_raw[5]);
        }
        Bh1750_Sample light={0};
        next.light_error=Bh1750_Poll(&bh1750,&hi2c1,&light);
        next.lux_valid=next.light_error==BH1750_OK;
        next.bh1750_raw=light.raw;next.lux_x100=light.lux_x100;
        if(!initialized) initialized=AHT20_Init()==AHT20_OK;
        AHT20_SampleTypeDef sample;
        next.sensor_error=initialized?AHT20_Read(&sample):AHT20_ERR_NACK;
        if(next.sensor_error!=AHT20_OK && aht20_errors<UINT32_MAX)++aht20_errors;
        next.aht20_errors=aht20_errors;
        if(next.sensor_error==AHT20_OK) {
            next.th_valid=true;
            next.temp_x100=median3_push(&temp_flt,sample.temp_x100);
            next.humi_x100=median3_push(&humi_flt,sample.humi_x100);
            bus_fail_streak=0U;
            if (next.air_valid && (uint32_t)(HAL_GetTick()-last_hum_comp)>=60000U) {
                if (Sgp30_SetHumidity(&sgp30,&hi2c1,next.temp_x100,next.humi_x100)) {
                    last_hum_comp=HAL_GetTick();
                    uint16_t ah=Sgp30_AbsoluteHumidity88(next.temp_x100,next.humi_x100);
                    AppLog_Printf("[AIR] SGP30 hum_comp ah_x256=0x%04X (%u.%02u g/m3)\r\n",
                        (unsigned)ah,(unsigned)(ah>>8),(unsigned)(((ah&0xFFU)*100U)/256U));
                }
            }
        } else {
            initialized=false;
            median3_reset(&temp_flt);
            median3_reset(&humi_flt);
            if(!next.lux_valid && !next.air_valid) {
                ++bus_fail_streak;
                if(bus_fail_streak>=2U && (uint32_t)(HAL_GetTick()-last_recover)>=5000U) {
                    i2c1_recover_bus();
                    last_recover=HAL_GetTick();
                    bus_fail_streak=0U;
                    memset(&bh1750,0,sizeof bh1750);
                    memset(&sgp30,0,sizeof sgp30);
                }
            } else {
                bus_fail_streak=0U;
            }
        }
        next.light_valid=AppLight_ReadRaw12(&next.light_raw12);
        if(next.light_valid) next.light_raw16=Environment_Adc12ToU16(next.light_raw12);
        next.sampled_at=HAL_GetTick();
        taskENTER_CRITICAL();
        /* The faster IMU poll publishes independently of the 1 Hz measurements. */
        next.imu_valid = latest.imu_valid;
        next.device_moved = latest.device_moved;
        next.imu_sampled_at = latest.imu_sampled_at;
        next.imu_calibration = latest.imu_calibration;
        latest=next;
        taskEXIT_CRITICAL();
#ifdef ECOVISION_DAYLIGHT_SHADOW
        AppControl_LogDaylight();
#endif
        if(next.sampled_at-previous_log>=5000U) {
            AppLog_Printf("[ENV] th_valid=%u temp_x100=%ld rh_x100=%ld adc_valid=%u adc12=%u adc16=%u err=%d\r\n",
                next.th_valid?1U:0U,(long)next.temp_x100,(long)next.humi_x100,next.light_valid?1U:0U,
                next.light_raw12,next.light_raw16,next.sensor_error);
            previous_log=next.sampled_at;
            AppLog_Printf("[LIGHT] source=BH1750 addr=0x%02X valid=%u raw=%u lux=%lu.%02lu status=%d\r\n",
                (unsigned)bh1750.address7,next.lux_valid?1U:0U,(unsigned)next.bh1750_raw,
                (unsigned long)(next.lux_x100/100U),(unsigned long)(next.lux_x100%100U),next.light_error);
            if (next.air_valid) {
                AppLog_Printf("[AIR] source=SGP30 valid=1 tvoc_ppb=%u eco2_ppm=%u\r\n",
                    (unsigned)next.tvoc_ppb,(unsigned)next.eco2_ppm);
            } else {
                AppLog_Printf("[AIR] source=SGP30 valid=0 status=%d raw=%02X%02X%02X_%02X%02X%02X\r\n",
                    next.air_status,sgp30.last_raw[0],sgp30.last_raw[1],sgp30.last_raw[2],
                    sgp30.last_raw[3],sgp30.last_raw[4],sgp30.last_raw[5]);
            }
            AppLog_Printf("[IMU] imu_valid=%u device_moved=%u\r\n",
                next.imu_valid && osKernelGetTickCount() - next.imu_sampled_at <= MOTION_MAX_GAP_MS ? 1U : 0U,
                next.device_moved ? 1U : 0U);
        }
        cycle_at+=1000U;
        poll_imu_until(&imu, cycle_at); /* I2C1 stays single-owner through both polling rates. */
        if (osDelayUntil(cycle_at)!=osOK) {
            osDelay(1U);
            cycle_at=osKernelGetTickCount();
        }
    }
}
