/* Fixed-point tamper detection for a stationary installation. Feed fresh samples
 * with the HAL millisecond tick. Read moved for the latched alarm state.
 */
#ifndef MOTION_H
#define MOTION_H

#include <stdbool.h>
#include <stdint.h>

#define MOTION_AVERAGE_SAMPLES 10U  /* About half a second at a 50 ms poll interval. */
#define MOTION_MAX_GAP_MS      250U  /* Allow the normal AHT20/SGP30 measurement gap. */
#define MOTION_RECALIBRATE_MS 10000U /* Retain the previous reference if quiet samples never arrive. */

typedef struct {
    int16_t axis[3];                /* X/Y/Z in mg, each within the 12-bit sensor range. */
} MotionAcceleration;

typedef struct {
    bool active;                    /* True from the first consecutive qualifying sample. */
    uint32_t since;                 /* Millisecond tick of that sample, including tick zero. */
} MotionWindow;

typedef struct {
    MotionAcceleration reference;                        /* Installed gravity direction. */
    MotionAcceleration calibration_start;                /* First sample of a quiet run. */
    MotionAcceleration samples[MOTION_AVERAGE_SAMPLES];    /* Ring of fresh XYZ samples. */
    int32_t sum[3];                 /* Calibration sum, then rolling filter sum in mg. */
    uint32_t sampled_at;            /* Last fresh sample, for detecting gaps. */
    uint32_t triggered_at;          /* Alarm latch timestamp. */
    uint32_t recalibrate_at;        /* Start tick of a locally requested calibration. */
    MotionWindow tilt, movement, recovery;
    uint8_t count, next;            /* Calibration/filter count, then next ring position. */
    bool calibrated, moved, recalibrating;
} Motion;

void Motion_Sample(Motion *motion, MotionAcceleration sample, uint32_t now);
void Motion_Interrupt(Motion *motion); /* Clear time evidence while retaining baseline and latch. */
void Motion_Recalibrate(Motion *motion, uint32_t now);
bool Motion_CheckCalibrationTimeout(Motion *motion, uint32_t now);

#endif
