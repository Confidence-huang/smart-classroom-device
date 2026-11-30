/* Environment task samples Arduino A3, LCD task consumes debounced press events. */
#ifndef APP_NAV_H
#define APP_NAV_H

#include "nav_codec.h"

void AppNav_Init(void);
void AppNav_Poll(void);
NavKey AppNav_Take(void);

#endif
