#include "lcd_view.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
static uint8_t guarded[LCD_VIEW_BYTES+2], previous[LCD_VIEW_BYTES];

/* The renderer writes RGB565 in SPI byte order, after one guard byte. */
static uint16_t pixel(unsigned x, unsigned y) {
    const size_t at = 1U + (y * LCD_VIEW_WIDTH + x) * 2U;
    return (uint16_t)(((uint16_t)guarded[at] << 8U) | guarded[at + 1U]);
}

static void assert_focus(unsigned focused, const char *const values[LCD_CONTROL_ROWS]) {
    assert(LcdView_RenderControls(guarded + 1, LCD_VIEW_BYTES, (LcdControlRow)focused, values, "APPLYING"));
    for (unsigned row = 0U; row < LCD_CONTROL_ROWS; ++row) {
        const unsigned y = 19U + row * 14U;
        const uint16_t band = row == focused ? 0xFFFFU : 0U;
        assert(pixel(2U, y) == band && pixel(157U, y + 11U) == band);
        assert(pixel(1U, y) == 0U && pixel(158U, y + 11U) == 0U);
        assert(pixel(2U, y + 12U) == 0U); /* Keep the gap between adjacent rows black. */
    }
    const unsigned y = 19U + focused * 14U + 2U;
    assert(pixel(5U, y) == 0U && pixel(7U, y + 7U) == 0U && pixel(8U, y) == 0xFFFFU);
    bool label = false, value = false;
    for (unsigned glyph_y = y; glyph_y < y + 7U; ++glyph_y) {
        for (unsigned col = 0U; col < 5U; ++col) {
            label |= pixel(13U + col, glyph_y) == 0U;
            value |= pixel(83U + col, glyph_y) == 0U;
        }
    }
    assert(label && value); /* Foreground must be inverted in both columns. */
}

/* --- Cover each diagnostic row, the fallback display, and uptime wrap --- */
static void assert_diag(void) {
    NetDiagSnapshot diag={.csq_rssi=NET_DIAG_CSQ_UNKNOWN};
    assert(!LcdView_RenderNetDiag(guarded+1,LCD_VIEW_BYTES-1,&diag,0U));
    LcdView_SetNetworkState("AT_WAIT");
    assert(LcdView_RenderNetDiag(guarded+1,LCD_VIEW_BYTES,&diag,0U));
    assert(pixel(4U,9U)==0x07FFU);    /* Lead glyph of the title at scale 2. */
    assert(pixel(4U,21U)==0xFD20U);   /* Stage abbreviation at scale 1. */
    assert(pixel(4U,35U)==0xFFFFU && pixel(4U,51U)==0xFD20U);
    assert(pixel(4U,69U)==0xFD20U && pixel(4U,87U)==0xFFFFU);
    assert(pixel(4U,118U)==0xFFFFU);  /* Footer stays inside the final seven rows. */
    memcpy(previous,guarded+1,LCD_VIEW_BYTES);

    diag.csq_rssi=20U;
    assert(LcdView_RenderNetDiag(guarded+1,LCD_VIEW_BYTES,&diag,0U));
    const size_t signal_offset=33U*LCD_VIEW_WIDTH*2U;
    const size_t signal_bytes=14U*LCD_VIEW_WIDTH*2U;
    assert(memcmp(previous+signal_offset,guarded+1+signal_offset,signal_bytes)!=0);
    memcpy(previous,guarded+1,LCD_VIEW_BYTES);

    diag.signal_valid=true;diag.rsrp_dbm=-98;diag.lte_registered=true;
    diag.mqtt_connected=true;diag.has_puback=true;diag.last_puback_tick=UINT32_MAX-499U;
    assert(LcdView_RenderNetDiag(guarded+1,LCD_VIEW_BYTES,&diag,17500U));
    assert(memcmp(previous+signal_offset,guarded+1+signal_offset,signal_bytes)!=0);
    assert(pixel(4U,51U)==0x07E0U && pixel(4U,69U)==0x07E0U);
    memcpy(previous,guarded+1,LCD_VIEW_BYTES);
    diag.last_puback_tick=0U;
    assert(LcdView_RenderNetDiag(guarded+1,LCD_VIEW_BYTES,&diag,18000U));
    assert(memcmp(previous,guarded+1,LCD_VIEW_BYTES)==0); /* Both ages are exactly 18 seconds. */
    assert(LcdView_RenderNetDiag(guarded+1,LCD_VIEW_BYTES,&diag,UINT32_MAX));
    assert(memcmp(previous,guarded+1,LCD_VIEW_BYTES)!=0);

    diag.mqtt_connected=false;diag.mqtt_reconnecting=true;
    assert(LcdView_RenderNetDiag(guarded+1,LCD_VIEW_BYTES,&diag,20000U));
    assert(pixel(4U,51U)==0x07E0U && pixel(4U,69U)==0xFD20U);
    assert(guarded[0]==0xA5 && guarded[LCD_VIEW_BYTES+1]==0xA5);
}

int main(void) {
    EnvironmentSnapshot env={0};
    memset(guarded,0xA5,sizeof guarded);
    assert(!LcdView_Render(guarded+1,LCD_VIEW_BYTES-1,true,true,12,3));
    assert(guarded[1]==0xA5);
    assert(LcdView_Render(guarded+1,LCD_VIEW_BYTES,true,true,0,3));
    memcpy(previous,guarded+1,LCD_VIEW_BYTES);
    assert(LcdView_Render(guarded+1,LCD_VIEW_BYTES,true,true,12,3));
    assert(memcmp(previous,guarded+1,LCD_VIEW_BYTES)!=0);
    memcpy(previous,guarded+1,LCD_VIEW_BYTES);
    assert(LcdView_Render(guarded+1,LCD_VIEW_BYTES,true,false,0,3));
    assert(memcmp(previous,guarded+1,LCD_VIEW_BYTES)!=0);
    memcpy(previous,guarded+1,LCD_VIEW_BYTES);
    assert(LcdView_Render(guarded+1,LCD_VIEW_BYTES,true,true,255,3));
    assert(memcmp(previous,guarded+1,LCD_VIEW_BYTES)==0);
    assert(LcdView_Render(guarded+1,LCD_VIEW_BYTES,false,false,0,3));
    assert(memcmp(previous,guarded+1,LCD_VIEW_BYTES)!=0);
    for(uint8_t n=0;n<=20;n++) assert(LcdView_Render(guarded+1,LCD_VIEW_BYTES,true,true,n,0xffffffffU));
    assert(guarded[0]==0xA5 && guarded[LCD_VIEW_BYTES+1]==0xA5);
    env.th_valid=true;env.light_valid=true;env.temp_x100=2510;env.humi_x100=5030;env.light_raw16=23029;
    env.air_valid=true;env.eco2_ppm=403;env.tvoc_ppb=2;
    assert(LcdView_RenderDashboard(guarded+1,LCD_VIEW_BYTES,true,true,12,583,&env));
    /* CI writes to its temporary directory, while the desktop script keeps its preview path. */
    const char *preview_path=getenv("ECOVISION_LCD_PREVIEW");
    FILE *preview=fopen(preview_path ? preview_path : "firmware/stm32/environment-evidence/dashboard-preview.ppm","wb");
    assert(preview!=NULL);
    (void)fprintf(preview,"P6\n160 128\n255\n");
    for(size_t at=1;at<LCD_VIEW_BYTES+1;at+=2) {
        uint16_t color=(uint16_t)(((uint16_t)guarded[at]<<8)|guarded[at+1]);
        uint8_t rgb[3]={(uint8_t)(((color>>11)&31U)*255U/31U),(uint8_t)(((color>>5)&63U)*255U/63U),(uint8_t)((color&31U)*255U/31U)};
        (void)fwrite(rgb,1,3,preview);
    }
    (void)fclose(preview);
    memcpy(previous,guarded+1,LCD_VIEW_BYTES);
    env.eco2_ppm=1500;env.tvoc_ppb=300;
    assert(LcdView_RenderDashboard(guarded+1,LCD_VIEW_BYTES,true,true,12,583,&env));
    assert(memcmp(previous,guarded+1,LCD_VIEW_BYTES)!=0);
    memcpy(previous,guarded+1,LCD_VIEW_BYTES);
    env.eco2_ppm=2500;env.tvoc_ppb=800;
    assert(LcdView_RenderDashboard(guarded+1,LCD_VIEW_BYTES,true,true,12,583,&env));
    assert(memcmp(previous,guarded+1,LCD_VIEW_BYTES)!=0);
    memcpy(previous,guarded+1,LCD_VIEW_BYTES);
    env.air_valid=false;env.air_status=1;
    assert(LcdView_RenderDashboard(guarded+1,LCD_VIEW_BYTES,true,true,12,583,&env));
    assert(memcmp(previous,guarded+1,LCD_VIEW_BYTES)!=0);
    memset(&env,0,sizeof env);
    assert(LcdView_RenderDashboard(guarded+1,LCD_VIEW_BYTES,true,true,12,3,&env));
    memcpy(previous,guarded+1,LCD_VIEW_BYTES);
    env.th_valid=true;env.light_valid=true;env.temp_x100=0;env.humi_x100=0;env.light_raw16=0;
    assert(LcdView_RenderDashboard(guarded+1,LCD_VIEW_BYTES,true,true,12,3,&env));
    assert(memcmp(previous,guarded+1,LCD_VIEW_BYTES)!=0);
    env.temp_x100=-40;env.humi_x100=10000;env.light_raw16=65535;
    assert(LcdView_RenderDashboard(guarded+1,LCD_VIEW_BYTES,true,true,20,0xffffffffU,&env));
    memcpy(previous,guarded+1,LCD_VIEW_BYTES);
    LcdView_SetSystemState("REMOTE",3U,true,false);
    assert(LcdView_RenderDashboard(guarded+1,LCD_VIEW_BYTES,true,true,20,0xffffffffU,&env));
    assert(memcmp(previous,guarded+1,LCD_VIEW_BYTES)!=0);
    memcpy(previous,guarded+1,LCD_VIEW_BYTES);
    LcdView_SetSystemState("LOCAL_OFF",0U,false,true);
    assert(LcdView_RenderDashboard(guarded+1,LCD_VIEW_BYTES,true,true,20,0xffffffffU,&env));
    assert(memcmp(previous,guarded+1,LCD_VIEW_BYTES)!=0);
    assert(guarded[0]==0xA5 && guarded[LCD_VIEW_BYTES+1]==0xA5);
    puts("PASS: LCD render bounds, valid zero, count 12, invalid placeholder, wait state, out-of-range suppression, status bar, 0..20 and uint32 seq");
    const char *const values[] = {"MANUAL", "5 / 5", "ON", "26 C COOL", "MUTE", "MOVED"};
    assert(!LcdView_RenderControls(guarded+1,LCD_VIEW_BYTES-1,LCD_CONTROL_AC,values,"APPLYING"));
    for (unsigned row = 0U; row < LCD_CONTROL_ROWS; ++row) assert_focus(row, values);
    assert(guarded[0]==0xA5 && guarded[LCD_VIEW_BYTES+1]==0xA5);
    puts("PASS: six-row LCD menu keeps glyphs in bounds and moves the highlighted row");
    assert_diag();
    puts("PASS: 4G DIAG rows, LTE and CSQ signal, MQTT retry, PUBACK age and framebuffer bounds");
    return 0;
}
