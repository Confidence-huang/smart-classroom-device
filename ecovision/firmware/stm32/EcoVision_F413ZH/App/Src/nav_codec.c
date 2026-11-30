/* Decode the TFT shield Rev 1.0 NAV ladder at a nominal 3.3 V ADC reference.
 * R7 pulls up through 1 kΩ. One key connects NAV to ground through R2–R6.
 * R8–R12 belong to the SD card. The gaps reject ambiguous/intermediate voltages.
 */
#include "nav_codec.h"

enum { NAV_IDLE_MIN = 3730U, NAV_ADC_MAX = 4095U, NAV_STABLE_SAMPLES = 3U };

NavKey Nav_Decode(uint16_t raw)
{
    static const struct { uint16_t low, high; NavKey key; } windows[] = {
        {   45U,  155U, NAV_LEFT   }, /* R4 22 Ω: nominal 88. */
        {  575U,  920U, NAV_DOWN   }, /* R2 220 Ω: nominal 738. */
        { 1080U, 1550U, NAV_CENTER }, /* R3 470 Ω: nominal 1309. */
        { 1770U, 2290U, NAV_RIGHT  }, /* R6 1 kΩ: nominal 2048. */
        { 3090U, 3620U, NAV_UP     }, /* R5 4.7 kΩ: nominal 3377. */
    };
    for (unsigned i = 0U; i < sizeof windows / sizeof windows[0]; ++i) {
        if (raw >= windows[i].low && raw <= windows[i].high) return windows[i].key;
    }
    return NAV_NONE;
}

NavKey Nav_Sample(Nav *nav, uint16_t raw)
{
    const NavKey key = Nav_Decode(raw);
    const bool idle = raw >= NAV_IDLE_MIN && raw <= NAV_ADC_MAX;
    if ((!idle && key == NAV_NONE) || key != nav->candidate) nav->count = 0U;
    nav->candidate = key;
    if (!idle && key == NAV_NONE) return NAV_NONE; /* A gap or failed conversion is not a release. */
    if (nav->count < NAV_STABLE_SAMPLES) ++nav->count;
    if (nav->count < NAV_STABLE_SAMPLES) return NAV_NONE;
    if (idle) nav->armed = true;
    if (key == NAV_NONE || !nav->armed) return NAV_NONE;
    nav->armed = false; /* A held key or slide to another direction cannot retrigger. */
    return key;
}
