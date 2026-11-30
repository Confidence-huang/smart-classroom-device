/* Feed the real detector fresh XYZ vectors at the nominal 50 ms polling interval. */
#include <assert.h>
#include <stdio.h>
#include "motion.h" /* Target-independent detector used by the environment task. */

static const MotionAcceleration level = {{0, 0, 1000}};
static const MotionAcceleration tilted = {{276, 0, 961}}; /* About 16 degrees, still 1 g. */
static const MotionAcceleration moving = {{0, 0, 1200}};  /* About 1.96 m/s² above gravity. */

static void feed(Motion *motion, MotionAcceleration input, uint32_t *now, unsigned samples)
{
    for (unsigned i = 0; i < samples; ++i) {
        Motion_Sample(motion, input, *now); /* Each vector represents a new hardware conversion. */
        *now += 50U;
    }
}

int main(void)
{
    Motion motion = {0};
    uint32_t now = UINT32_MAX - 1000U;  /* Calibration spans a tick wrap. */
    feed(&motion, moving, &now, 30);
    assert(!motion.calibrated);         /* Sustained acceleration cannot become the reference. */
    for (unsigned i = 0; i < 26; ++i) {
        feed(&motion, i % 2U ? level : tilted, &now, 1);
    }
    assert(!motion.calibrated);         /* Motion at 1 g also interrupts calibration. */
    feed(&motion, level, &now, 35);
    assert(motion.calibrated && !motion.moved);

    /* ±8 mg approximates the observed ±0.08 m/s² noise. Add repeated vibration and isolated knocks. */
    for (unsigned i = 0; i < 400; ++i) {
        const int16_t sway = i % 2U ? -35 : 35;
        const int16_t noise = i % 3U ? 8 : -8;
        const MotionAcceleration jitter = {{sway, noise, 1000 + noise}};
        feed(&motion, i % 40U < 3U ? moving : jitter, &now, 1);
        assert(!motion.moved);
    }

    feed(&motion, tilted, &now, 25);
    assert(!motion.moved);             /* A short tilt has not satisfied the 2 s dwell. */
    now += MOTION_MAX_GAP_MS + 1U;
    feed(&motion, tilted, &now, 25);
    assert(!motion.moved);             /* Missing samples cannot bridge two tilt intervals. */
    feed(&motion, level, &now, 20);
    for (unsigned i = 0; i < 50; ++i) {
        feed(&motion, tilted, &now, 1);
        if (i % 18U == 0U) now += 150U; /* Emulate the environment task's sensor work. */
    }
    assert(motion.moved);              /* A physical tilt above 15 degrees within a 3 s window. */

    feed(&motion, level, &now, 400);
    assert(motion.moved);              /* Early return still holds the alarm for MQTT. */
    feed(&motion, tilted, &now, 220);
    assert(motion.moved);              /* Staying tilted cannot clear after the hold expires. */
    feed(&motion, level, &now, 80);
    assert(motion.moved);              /* Four seconds of quiet are insufficient. */
    Motion_Interrupt(&motion);
    assert(motion.moved);              /* Losing the sensor cannot clear the alarm. */
    feed(&motion, level, &now, 120);
    assert(!motion.moved);             /* Five fresh quiet seconds clear at the original angle. */

    feed(&motion, moving, &now, 19);
    assert(!motion.moved);
    feed(&motion, moving, &now, 4);
    assert(motion.moved);              /* Sustained change of magnitude triggers without an angle change. */

    Motion_Recalibrate(&motion, now);
    feed(&motion, tilted, &now, 24);
    assert(motion.recalibrating && motion.moved && motion.reference.axis[0] == 0);
    feed(&motion, tilted, &now, 1);
    assert(!motion.recalibrating && !motion.moved && motion.reference.axis[0] == tilted.axis[0]);
    feed(&motion, tilted, &now, 60);
    assert(!motion.moved);             /* The new installed orientation is now the reference. */

    feed(&motion, level, &now, 65);
    assert(motion.moved);
    Motion_Recalibrate(&motion, now);
    feed(&motion, moving, &now, 35);    /* Motion cannot be accepted as calibration evidence. */
    assert(!Motion_CheckCalibrationTimeout(&motion, now));
    assert(Motion_CheckCalibrationTimeout(&motion, now + MOTION_RECALIBRATE_MS));
    assert(!motion.recalibrating && motion.moved && motion.reference.axis[0] == tilted.axis[0]);
    puts("LIS2DH12 motion tests passed");
}
