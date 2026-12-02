#ifndef LCD_VIEW_H
#define LCD_VIEW_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "app_environment.h"
#include "net_diag.h"  /* The diagnostic page only needs the shared measurement snapshot. */
enum {LCD_VIEW_WIDTH=160,LCD_VIEW_HEIGHT=128,LCD_VIEW_BYTES=160*128*2};
typedef enum {
    LCD_CONTROL_MODE, LCD_CONTROL_FAN, LCD_CONTROL_LIGHT, LCD_CONTROL_AC,
    LCD_CONTROL_VOICE, LCD_CONTROL_IMU, LCD_CONTROL_ROWS
} LcdControlRow;
void LcdView_SetNetworkState(const char *state);
void LcdView_SetSystemState(const char *mode,uint8_t fan_level,bool led_on,bool tts_muted);
bool LcdView_Render(uint8_t *pixels,size_t size,bool linked,bool valid,uint8_t count,uint32_t seq);
bool LcdView_RenderDashboard(uint8_t *pixels,size_t size,bool linked,bool valid,uint8_t count,uint32_t seq,const EnvironmentSnapshot *env);
bool LcdView_RenderControls(uint8_t *pixels, size_t size, LcdControlRow selected,
                            const char *const values[LCD_CONTROL_ROWS], const char *status);
bool LcdView_RenderNetDiag(uint8_t *pixels,size_t size,const NetDiagSnapshot *diag,uint32_t now);
#endif
