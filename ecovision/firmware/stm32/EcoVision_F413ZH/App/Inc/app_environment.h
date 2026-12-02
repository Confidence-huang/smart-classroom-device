#ifndef APP_ENVIRONMENT_H
#define APP_ENVIRONMENT_H
#include <stdbool.h>
#include <stdint.h>
typedef enum {
    IMU_CAL_IDLE, IMU_CAL_COLLECTING, IMU_CAL_DONE, IMU_CAL_FAILED
} ImuCalibration;
typedef struct {
    bool th_valid,light_valid;
    int32_t temp_x100,humi_x100;
    uint16_t light_raw12,light_raw16;
    uint32_t sampled_at;
    int sensor_error;
    uint32_t aht20_errors;          /* Failed AHT20 samples in this boot, including init failures. */
    bool lux_valid;
    uint16_t bh1750_raw;
    uint32_t lux_x100;
    int light_error;
    bool air_valid;
    uint16_t eco2_ppm, tvoc_ppb;
    uint32_t air_sampled_at;
    int air_status;
    bool imu_valid;                  /* Calibrated, fresh acceleration is available. */
    bool device_moved;               /* Last latched movement alarm, even across IMU outages. */
    uint32_t imu_sampled_at;         /* Most recent fresh XYZ sample, in kernel milliseconds. */
    ImuCalibration imu_calibration;  /* LCD feedback for a locally requested rebaseline. */
} EnvironmentSnapshot;
void AppEnvironment_Run(void *argument);
void AppEnvironment_GetSnapshot(EnvironmentSnapshot *out);
bool AppEnvironment_RecalibrateImu(void);
#endif
