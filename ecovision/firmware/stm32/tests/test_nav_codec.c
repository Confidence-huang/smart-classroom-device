/* Verify ladder tolerances and press/release timing independently of the STM32 ADC. */
#include "nav_codec.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    static const struct { uint16_t low, nominal, high; NavKey key; } keys[] = {
        {45U, 88U, 155U, NAV_LEFT}, {575U, 738U, 920U, NAV_DOWN},
        {1080U, 1309U, 1550U, NAV_CENTER}, {1770U, 2048U, 2290U, NAV_RIGHT},
        {3090U, 3377U, 3620U, NAV_UP},
    };
    Nav nav = {0};
    for (unsigned i = 0U; i < sizeof keys / sizeof keys[0]; ++i) {
        assert(Nav_Decode(keys[i].low - 1U) == NAV_NONE && Nav_Decode(keys[i].high + 1U) == NAV_NONE);
        assert(Nav_Decode(keys[i].low) == keys[i].key && Nav_Decode(keys[i].high) == keys[i].key);
        const uint16_t press = keys[i].nominal;
        for (unsigned j = 0U; j < 5U; ++j) assert(Nav_Sample(&nav, press) == NAV_NONE);
        assert(Nav_Sample(&nav, 4095U) == NAV_NONE && Nav_Sample(&nav, 3730U) == NAV_NONE);
        assert(Nav_Sample(&nav, 3730U) == NAV_NONE); /* Three released samples arm the next press. */
        assert(Nav_Sample(&nav, press) == NAV_NONE);
        assert(Nav_Sample(&nav, 1600U) == NAV_NONE); /* A gap clears the candidate count. */
        assert(Nav_Sample(&nav, press) == NAV_NONE && Nav_Sample(&nav, press) == NAV_NONE);
        assert(Nav_Sample(&nav, press) == keys[i].key);
        for (unsigned j = 0U; j < 10U; ++j) assert(Nav_Sample(&nav, press) == NAV_NONE);
        assert(Nav_Sample(&nav, 4095U) == NAV_NONE && Nav_Sample(&nav, 4095U) == NAV_NONE);
        assert(Nav_Sample(&nav, UINT16_MAX) == NAV_NONE); /* Failed conversion never rearms. */
    }
    puts("PASS: five NAV windows, three-sample debounce, idle and single-shot press");
}
