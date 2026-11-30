/* Convert fresh XYZ samples into a latched movement alarm. The original
 * installation is learned once per boot and preserved over sensor outages.
 */
#include "motion.h"             /* Pure detector state is shared by the target and host tests. */

#define CALIBRATION_SAMPLES    25U
#define CALIBRATION_DELTA_MG  50   /* Consecutive vectors must stay near the first quiet sample. */
#define TILT_COS2_X10000    9568   /* cos²(12 degrees), rounded. */
#define RETURN_COS2_X10000  9806   /* cos²(8 degrees), for clearance hysteresis. */
#define TILT_MS             2000U  /* Leaves time for the filter in the 3 s bench check. */
#define MOVE_MS             1000U  /* Reject short taps before latching. */
#define RETURN_MS           5000U  /* Require continuous quiet at the installed angle. */
#define HOLD_MS            30000U  /* Span multiple normal 5 s MQTT reports. */

static int32_t dot(MotionAcceleration a, MotionAcceleration b)
{
    /* 12-bit axis values fit in int32_t after multiplying and summing. */
    return (int32_t)a.axis[0] * b.axis[0] + (int32_t)a.axis[1] * b.axis[1] +
           (int32_t)a.axis[2] * b.axis[2];
}

/* --- Restart time/filter evidence after missing data --- */
void Motion_Interrupt(Motion *motion)
{
    motion->count = motion->next = 0U;       /* Old ring values will be overwritten before use. */
    motion->sum[0] = motion->sum[1] = motion->sum[2] = 0;
    motion->tilt.active = motion->movement.active = motion->recovery.active = false;
}

void Motion_Recalibrate(Motion *motion, uint32_t now)
{
    Motion_Interrupt(motion);     /* Keep the previous reference and alarm until a quiet run finishes. */
    motion->recalibrate_at = now;
    motion->recalibrating = true;
}

bool Motion_CheckCalibrationTimeout(Motion *motion, uint32_t now)
{
    if (!motion->recalibrating || now - motion->recalibrate_at < MOTION_RECALIBRATE_MS) return false;
    motion->recalibrating = false;
    Motion_Interrupt(motion);     /* Resume normal detection using the previous reference. */
    return true;
}

/* --- Collect a quiet 25-sample gravity reference --- */
static void calibrate(Motion *motion, MotionAcceleration sample)
{
    const int32_t length2 = dot(sample, sample);
    if (length2 < 900 * 900 || length2 > 1100 * 1100) {
        Motion_Interrupt(motion);          /* Reject samples outside the static gravity band. */
        return;
    }
    if (motion->count == 0U) motion->calibration_start = sample;
    MotionAcceleration delta;
    for (unsigned i = 0; i < 3U; ++i) delta.axis[i] = sample.axis[i] - motion->calibration_start.axis[i];
    if (dot(delta, delta) > CALIBRATION_DELTA_MG * CALIBRATION_DELTA_MG) {
        Motion_Interrupt(motion);          /* A new quiet run must start after motion. */
        return;
    }
    for (unsigned i = 0; i < 3U; ++i) motion->sum[i] += sample.axis[i];
    if (++motion->count < CALIBRATION_SAMPLES) return;
    for (unsigned i = 0; i < 3U; ++i) motion->reference.axis[i] = motion->sum[i] / (int32_t)CALIBRATION_SAMPLES;
    motion->calibrated = true;
    if (motion->recalibrating) {
        motion->recalibrating = false;     /* Swap the reference only after the full quiet run. */
        motion->moved = false;             /* Explicit local recalibration clears the alarm. */
    }
    Motion_Interrupt(motion);              /* Reuse the sum for the now-empty moving average. */
}

/* --- Measure how long a condition has remained continuously true --- */
static uint32_t elapsed(MotionWindow *window, bool condition, uint32_t now)
{
    if (!window->active) window->since = now;
    window->active = condition;
    return condition ? now - window->since : 0U; /* Unsigned ticks also handle wraparound. */
}

/* --- Compare vectors without acos, square root, or floating-point libraries --- */
static bool within_angle(MotionAcceleration a, MotionAcceleration reference, int32_t cos2)
{
    const int32_t projection = dot(a, reference);
    /* Reject the opposite hemisphere before squaring the cosine. */
    return projection > 0 && 10000LL * projection * projection >=
           (int64_t)cos2 * dot(a, a) * dot(reference, reference);
}

/* --- Update the filter and apply two independent dwell timers --- */
void Motion_Sample(Motion *motion, MotionAcceleration sample, uint32_t now)
{
    if (now - motion->sampled_at > MOTION_MAX_GAP_MS) Motion_Interrupt(motion);
    motion->sampled_at = now;
    if (!motion->calibrated || motion->recalibrating) {
        calibrate(motion, sample);
        return;
    }

    MotionAcceleration average;
    for (unsigned i = 0; i < 3U; ++i) {
        /* Only subtract a ring value once all ten positions hold fresh samples. */
        if (motion->count == MOTION_AVERAGE_SAMPLES) motion->sum[i] -= motion->samples[motion->next].axis[i];
        motion->sum[i] += sample.axis[i];
        average.axis[i] = motion->sum[i] / (int32_t)MOTION_AVERAGE_SAMPLES;
    }
    motion->samples[motion->next] = sample;
    motion->next = (motion->next + 1U) % MOTION_AVERAGE_SAMPLES;
    if (motion->count < MOTION_AVERAGE_SAMPLES && ++motion->count < MOTION_AVERAGE_SAMPLES) return;

    const int32_t raw2 = dot(sample, sample);
    const int32_t mean2 = dot(average, average);
    /* | |a| - 1 g | > 153 mg (about 1.5 m/s²). Apply it to each fresh sample
     * so a moving average cannot hide sustained acceleration.
     */
    const bool accelerating = raw2 < 847 * 847 || raw2 > 1153 * 1153;
    const bool gravity_like = mean2 >= 847 * 847 && mean2 <= 1153 * 1153;
    const bool tilted = gravity_like && !within_angle(average, motion->reference, TILT_COS2_X10000);
    const uint32_t tilt_ms = elapsed(&motion->tilt, tilted, now);
    const uint32_t move_ms = elapsed(&motion->movement, accelerating, now);
    if (!motion->moved && (tilt_ms >= TILT_MS || move_ms >= MOVE_MS)) {
        motion->moved = true;
        motion->triggered_at = now;
    }

    /* Use the calibrated magnitude for recovery so part-to-part bias cannot
     * prevent a quiet device from clearing. The 50 mg band tolerates small vibration.
     */
    const int32_t reference2 = dot(motion->reference, motion->reference);
    const bool quiet = raw2 >= reference2 * 90 / 100 && raw2 <= reference2 * 110 / 100;
    const bool returned = motion->moved && quiet && within_angle(average, motion->reference, RETURN_COS2_X10000);
    if (elapsed(&motion->recovery, returned, now) >= RETURN_MS && now - motion->triggered_at >= HOLD_MS) {
        motion->moved = false;              /* Fresh quiet evidence and minimum MQTT visibility both hold. */
    }
}
