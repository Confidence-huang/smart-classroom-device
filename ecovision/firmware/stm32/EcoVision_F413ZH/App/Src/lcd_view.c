#include "lcd_view.h"
#include <string.h>
#include <stdio.h>
static const char alphabet[]="0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ:-/ .%";
static const uint8_t glyph[][5]={
 {0x3e,0x51,0x49,0x45,0x3e},{0,0x42,0x7f,0x40,0},{0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4b,0x31},
 {0x18,0x14,0x12,0x7f,0x10},{0x27,0x45,0x45,0x45,0x39},{0x3c,0x4a,0x49,0x49,0x30},{1,0x71,9,5,3},
 {0x36,0x49,0x49,0x49,0x36},{6,0x49,0x49,0x29,0x1e},
 {0x7e,0x11,0x11,0x11,0x7e},{0x7f,0x49,0x49,0x49,0x36},{0x3e,0x41,0x41,0x41,0x22},{0x7f,0x41,0x41,0x22,0x1c},
 {0x7f,0x49,0x49,0x49,0x41},{0x7f,9,9,9,1},{0x3e,0x41,0x49,0x49,0x7a},{0x7f,8,8,8,0x7f},
 {0,0x41,0x7f,0x41,0},{0x20,0x40,0x41,0x3f,1},{0x7f,8,0x14,0x22,0x41},{0x7f,0x40,0x40,0x40,0x40},
 {0x7f,2,0x0c,2,0x7f},{0x7f,4,8,0x10,0x7f},{0x3e,0x41,0x41,0x41,0x3e},{0x7f,9,9,9,6},
 {0x3e,0x41,0x51,0x21,0x5e},{0x7f,9,0x19,0x29,0x46},{0x46,0x49,0x49,0x49,0x31},{1,1,0x7f,1,1},
 {0x3f,0x40,0x40,0x40,0x3f},{0x1f,0x20,0x40,0x20,0x1f},{0x3f,0x40,0x38,0x40,0x3f},{0x63,0x14,8,0x14,0x63},
 {7,8,0x70,8,7},{0x61,0x51,0x49,0x45,0x43},{0,0x36,0x36,0,0},{8,8,8,8,8},{0x20,0x10,8,4,2},{0,0,0,0,0},
 {0,0x60,0x60,0,0},{0x63,0x13,8,0x64,0x63}
};
static void text(uint8_t *pixels,unsigned x,unsigned y,const char *s,unsigned scale,uint16_t color) {
    for(;*s;s++,x+=6U*scale) {
        const char *found=strchr(alphabet,*s);
        if(!found) continue;
        const uint8_t *g=glyph[(size_t)(found-alphabet)];
        for(unsigned col=0;col<5;col++) for(unsigned row=0;row<7;row++) if(g[col]&(1U<<row)) {
            for(unsigned dx=0;dx<scale;dx++) for(unsigned dy=0;dy<scale;dy++) {
                unsigned px=x+col*scale+dx,py=y+row*scale+dy;
                if(px<LCD_VIEW_WIDTH && py<LCD_VIEW_HEIGHT) {
                    size_t at=((size_t)py*LCD_VIEW_WIDTH+px)*2;
                    pixels[at]=(uint8_t)(color>>8);pixels[at+1]=(uint8_t)color;
                }
            }
        }
    }
}
static char network_state[13]="NOTINIT";
static char system_mode[12]="";
static uint8_t system_fan;
static bool system_led,system_muted;
void LcdView_SetNetworkState(const char *state) {
    (void)snprintf(network_state,sizeof network_state,"%.12s",state?state:"UNKNOWN");
}
void LcdView_SetSystemState(const char *mode,uint8_t fan_level,bool led_on,bool tts_muted) {
    (void)snprintf(system_mode,sizeof system_mode,"%.11s",mode?mode:"");
    system_fan=fan_level;
    system_led=led_on;
    system_muted=tts_muted;
}
bool LcdView_Render(uint8_t *pixels,size_t size,bool linked,bool valid,uint8_t count,uint32_t seq) {
    return LcdView_RenderDashboard(pixels,size,linked,valid,count,seq,0);
}
static void fixed_one(char *out,size_t size,const char *label,int32_t value,const char *unit) {
    uint32_t magnitude=(uint32_t)(value<0?-(int64_t)value:value);
    uint32_t tenths=(magnitude+5U)/10U;
    (void)snprintf(out,size,"%s%s%lu.%lu%s",label,value<0?"-":"",(unsigned long)(tenths/10U),(unsigned long)(tenths%10U),unit);
}
static const char *air_quality_label(const EnvironmentSnapshot *env,uint16_t *color) {
    if(!env || !env->air_valid) {
        *color=0xfd20;
        return (env && env->air_status==1)?"WARM":"ERR";
    }
    if(env->eco2_ppm>=2000U || env->tvoc_ppb>=660U) {
        *color=0xf800;
        return "POOR";
    }
    if(env->eco2_ppm>=1000U || env->tvoc_ppb>=220U) {
        *color=0xffe0;
        return "FAIR";
    }
    *color=0x07e0;
    return "GOOD";
}
bool LcdView_RenderDashboard(uint8_t *pixels,size_t size,bool linked,bool valid,uint8_t count,uint32_t seq,const EnvironmentSnapshot *env) {
    (void)seq;
    if(!pixels || size<LCD_VIEW_BYTES) return false;
    memset(pixels,0,LCD_VIEW_BYTES);
    bool good=linked && valid && count<=20;
    char line[32];
    if(good) (void)snprintf(line,sizeof line,"PEOPLE: %u",(unsigned)count);
    else (void)snprintf(line,sizeof line,"PEOPLE: %s",linked?"--":"WAIT");
    text(pixels,4,2,line,2,good?0x07e0:0xfd20);
    (void)snprintf(line,sizeof line,"NET: %.8s",network_state);
    text(pixels,4,19,line,2,!strcmp(network_state,"ONLINE")?0x07e0:0xfd20);
    bool th=env && env->th_valid && env->temp_x100>=-4000 && env->temp_x100<=8500 && env->humi_x100>=0 && env->humi_x100<=10000;
    if(th) fixed_one(line,sizeof line,"TEMP: ",env->temp_x100," C");
    else (void)snprintf(line,sizeof line,"TEMP: -- C");
    text(pixels,4,36,line,2,th?0xffff:0xfd20);
    if(th) fixed_one(line,sizeof line,"RH: ",env->humi_x100," %");
    else (void)snprintf(line,sizeof line,"RH: -- %%");
    text(pixels,4,53,line,2,th?0xffff:0xfd20);
    uint16_t air_color=0xfd20;
    const char *air_label=air_quality_label(env,&air_color);
    bool air=env && env->air_valid;
    (void)snprintf(line,sizeof line,"AIR: %s",air_label);
    text(pixels,4,70,line,2,air_color);
    if(air) (void)snprintf(line,sizeof line,"ECO2:%u  TVOC:%u",(unsigned)env->eco2_ppm,(unsigned)env->tvoc_ppb);
    else (void)snprintf(line,sizeof line,"ECO2:--  TVOC:--");
    text(pixels,4,87,line,1,air_color);
    const bool adc_light=env && env->light_valid;
    const bool lux_fallback=!adc_light && env && env->lux_valid;
    if(adc_light) {
        const unsigned pct=(unsigned)(((uint32_t)env->light_raw16*100U+32767U)/65535U);
        (void)snprintf(line,sizeof line,"LIGHT: %u%%",pct);
    } else if(lux_fallback) {
        (void)snprintf(line,sizeof line,"LUX: %lu",(unsigned long)(env->lux_x100/100U));
    } else {
        (void)snprintf(line,sizeof line,"LIGHT: --");
    }
    text(pixels,4,97,line,2,(adc_light || lux_fallback)?0xffff:0xfd20);
    if(system_mode[0]) {
        for(unsigned x=0;x<LCD_VIEW_WIDTH;++x) {
            size_t at=((size_t)114U*LCD_VIEW_WIDTH+x)*2U;
            pixels[at]=0x42U;pixels[at+1U]=0x08U;
        }
        const char *short_mode=!strcmp(system_mode,"LOCAL_OFF")?"LOCK":
                               !strcmp(system_mode,"REMOTE")?"REM":"AUTO";
        uint16_t mode_color=!strcmp(system_mode,"LOCAL_OFF")?0xf800:
                            !strcmp(system_mode,"REMOTE")?0xffe0:0x07ff;
        (void)snprintf(line,sizeof line,"%-4s F:%u L:%s %s",
            short_mode,(unsigned)system_fan,system_led?"1":"0",system_muted?"MUTE":"TTS ");
        text(pixels,4,118,line,1,mode_color);
    }
    return true;
}

/* --- Render the standalone 4G page using the existing uppercase glyphs --- */
bool LcdView_RenderNetDiag(uint8_t *pixels,size_t size,const NetDiagSnapshot *diag,uint32_t now) {
    if(!pixels || size<LCD_VIEW_BYTES) return false;
    memset(pixels,0,LCD_VIEW_BYTES);
    text(pixels,4U,2U,"4G DIAG",2U,0x07FFU);

    /* The network stage uses underscores in logs; LCD glyphs use spaces. */
    char line[24];
    (void)snprintf(line,sizeof line,"%.12s",network_state);
    for(char *letter=line;*letter;++letter) {
        if(*letter=='_') *letter=' ';
    }
    text(pixels,4U,20U,line,1U,0xFD20U);

    if(diag->signal_valid) (void)snprintf(line,sizeof line,"SIG: %dDBM",(int)diag->rsrp_dbm);
    else if(diag->csq_rssi<=31U) (void)snprintf(line,sizeof line,"SIG: CSQ %u",(unsigned)diag->csq_rssi);
    else (void)snprintf(line,sizeof line,"SIG: --");
    text(pixels,4U,33U,line,2U,0xFFFFU);

    /* LTE can stay registered after MQTT disconnects, so render their states independently. */
    text(pixels,4U,51U,diag->lte_registered?"LTE: REG":"LTE: NO REG",2U,diag->lte_registered?0x07E0U:0xFD20U);
    const char *mqtt=diag->mqtt_connected?"MQTT: UP":diag->mqtt_reconnecting?"MQTT: RETRY":"MQTT: DOWN";
    text(pixels,4U,69U,mqtt,2U,diag->mqtt_connected?0x07E0U:0xFD20U);

    /* Unsigned subtraction keeps the age valid across a tick wrap. Use small type for long gaps. */
    if(diag->has_puback) (void)snprintf(line,sizeof line,"PUB: %luS AGO",(unsigned long)((now-diag->last_puback_tick)/1000U));
    else (void)snprintf(line,sizeof line,"PUB: NONE");
    text(pixels,4U,87U,line,strlen(line)<=13U?2U:1U,0xFFFFU);
    const char *upload=diag->upload==NET_UPLOAD_OK?"UPLOAD OK":diag->upload==NET_UPLOAD_FAIL?"UPLOAD FAIL":
        diag->upload==NET_UPLOAD_WAIT?"UPLOAD WAIT":"UP: UPLOAD";
    text(pixels,4U,105U,upload,1U,0xFFFFU);
    text(pixels,4U,118U,"L/R: PAGE   OK: MENU",1U,0xFFFFU);
    return true;
}

/* The six menu rows fit on the existing 160 x 128 screen without scrolling. */
bool LcdView_RenderControls(uint8_t *pixels, size_t size, LcdControlRow selected,
                            const char *const values[LCD_CONTROL_ROWS], const char *status)
{
    if (!pixels || size < LCD_VIEW_BYTES || (unsigned)selected >= LCD_CONTROL_ROWS) return false;
    static const char *const labels[] = {"MODE", "FAN LEVEL", "LIGHT", "DEMO AC", "VOICE", "IMU CAL"};
    memset(pixels, 0, LCD_VIEW_BYTES);
    text(pixels, 5U, 2U, "LOCAL CONTROL", 2U, 0x07FFU);
    for (unsigned i = 0U; i < LCD_CONTROL_ROWS; ++i) {
        const unsigned y = 19U + i * 14U;
        const bool focused = i == (unsigned)selected;
        if (focused) {
            /* White RGB565 across both columns keeps the selection visible even in grayscale. */
            for (unsigned row = y; row < y + 12U; ++row) {
                const size_t at = ((size_t)row * LCD_VIEW_WIDTH + 2U) * 2U;
                memset(pixels + at, 0xFF, (LCD_VIEW_WIDTH - 4U) * 2U);
            }
            /* A permanent left marker makes focus easy to track across all six rows. */
            for (unsigned row = y + 2U; row < y + 10U; ++row) {
                const size_t marker = ((size_t)row * LCD_VIEW_WIDTH + 5U) * 2U;
                memset(pixels + marker, 0, 3U * 2U);
            }
        }
        const uint16_t ink = focused ? 0x0000U : 0xFFFFU;
        text(pixels, 13U, y + 2U, labels[i], 1U, ink); /* Keep both columns aligned while moving focus. */
        text(pixels, 83U, y + 2U, values[i], 1U, ink);
    }
    text(pixels, 5U, 106U, status, 1U, 0xFD20U);
    text(pixels, 5U, 118U, selected == LCD_CONTROL_IMU ? "CENTER: SET REFERENCE" : "L/R: SET  CENTER: BACK", 1U, 0xFFFFU);
    return true;
}
