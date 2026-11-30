/* Decode the 12-bit NAV divider and emit one event per physical press. */
#ifndef NAV_CODEC_H
#define NAV_CODEC_H

#include <stdbool.h>
#include <stdint.h>

typedef enum { NAV_NONE, NAV_UP, NAV_DOWN, NAV_LEFT, NAV_RIGHT, NAV_CENTER } NavKey;

typedef struct {
    NavKey candidate; /* Direction currently being confirmed. */
    uint8_t count;    /* Consecutive samples in the current voltage window. */
    bool armed;       /* A confirmed idle release is required before a press. */
} Nav;

NavKey Nav_Decode(uint16_t raw);
NavKey Nav_Sample(Nav *nav, uint16_t raw);

#endif
