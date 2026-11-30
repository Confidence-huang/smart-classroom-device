#include "lcd_view.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
static uint8_t guarded[LCD_VIEW_BYTES+2], previous[LCD_VIEW_BYTES];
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
    assert(LcdView_RenderControls(guarded+1,LCD_VIEW_BYTES,LCD_CONTROL_AC,values,"APPLYING"));
    const size_t selected = 1U + ((19U + LCD_CONTROL_AC * 14U) * LCD_VIEW_WIDTH + 2U) * 2U;
    assert(guarded[selected] == 0x19U && guarded[selected+1U] == 0x8AU);
    assert(LcdView_RenderControls(guarded+1,LCD_VIEW_BYTES,LCD_CONTROL_IMU,values,"KEEP STILL"));
    assert(guarded[selected] == 0U && guarded[selected+1U] == 0U);
    assert(guarded[0]==0xA5 && guarded[LCD_VIEW_BYTES+1]==0xA5);
    puts("PASS: six-row LCD menu keeps glyphs in bounds and moves the highlighted row");
    return 0;
}
