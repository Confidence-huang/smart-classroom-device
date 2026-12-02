/* UniKnect ST7735 shield: SPI1 PA5 SCK/PA7 MOSI, PF12 DC, PD14 CS.
 * Reset is wired to board NRST; use software reset, never drive NRST.
 */
#include "main.h"
#include "app_lcd.h"
#include "lcd_view.h"
#include "app_net.h"
#include "app_control.h"
#include "app_tts.h"
#include "app_nav.h"       /* Presses are sampled by the ADC owner in the environment task. */
#include "app_ac_demo.h"   /* Display whether the local UART5 module is ready. */
#include <stdio.h>
static SPI_HandleTypeDef spi;
static uint8_t framebuffer[LCD_VIEW_BYTES];
static bool ready,has_drawn;
static uint32_t last_frame_hash;
typedef enum { DASHBOARD, CONTROLS, NET_DIAG } LcdPage;
static LcdPage page,return_page;       /* Closing the menu returns to the page that opened it. */
static NetDiagSnapshot net_diag;     /* Only the LCD task writes its copy. */
static LcdControlRow selected;
static bool panel_busy; /* A second setting cannot overwrite one still applying. */
static const ControlPanelItem control_items[] = {
    CONTROL_PANEL_MODE, CONTROL_PANEL_FAN, CONTROL_PANEL_LIGHT, CONTROL_PANEL_AC,
};

static uint32_t hash_frame(const uint8_t *data,size_t len) {
    uint32_t h=2166136261U;
    for(size_t i=0;i<len;i+=4U) {
        uint32_t w=(uint32_t)data[i]|((uint32_t)data[i+1U]<<8)|
                   ((uint32_t)data[i+2U]<<16)|((uint32_t)data[i+3U]<<24);
        h^=w;
        h*=16777619U;
    }
    return h;
}
static bool transfer(const uint8_t *bytes,uint16_t size) {
    return !size || HAL_SPI_Transmit(&spi,(uint8_t *)bytes,size,150U)==HAL_OK;
}
static bool command(uint8_t cmd,const uint8_t *data,uint16_t count) {
    HAL_GPIO_WritePin(GPIOD,GPIO_PIN_14,GPIO_PIN_RESET);
    HAL_GPIO_WritePin(GPIOF,GPIO_PIN_12,GPIO_PIN_RESET);
    bool ok=transfer(&cmd,1);
    HAL_GPIO_WritePin(GPIOF,GPIO_PIN_12,GPIO_PIN_SET);
    if(ok) ok=transfer(data,count);
    HAL_GPIO_WritePin(GPIOD,GPIO_PIN_14,GPIO_PIN_SET);
    return ok;
}
bool AppLcd_Init(void) {
    ready=false;has_drawn=false;last_frame_hash=0U;
    page=DASHBOARD;return_page=DASHBOARD;selected=LCD_CONTROL_MODE;panel_busy=false;
    __HAL_RCC_GPIOA_CLK_ENABLE();__HAL_RCC_GPIOD_CLK_ENABLE();__HAL_RCC_GPIOF_CLK_ENABLE();
    __HAL_RCC_SPI1_CLK_ENABLE();
    HAL_GPIO_WritePin(GPIOD,GPIO_PIN_14,GPIO_PIN_SET);
    HAL_GPIO_WritePin(GPIOF,GPIO_PIN_12,GPIO_PIN_RESET);
    GPIO_InitTypeDef pin={0};
    pin.Mode=GPIO_MODE_OUTPUT_PP;pin.Speed=GPIO_SPEED_FREQ_VERY_HIGH;pin.Pull=GPIO_NOPULL;
    pin.Pin=GPIO_PIN_14;HAL_GPIO_Init(GPIOD,&pin);
    pin.Pin=GPIO_PIN_12;HAL_GPIO_Init(GPIOF,&pin);
    pin.Mode=GPIO_MODE_AF_PP;pin.Alternate=GPIO_AF5_SPI1;pin.Pin=GPIO_PIN_5|GPIO_PIN_7;
    HAL_GPIO_Init(GPIOA,&pin);
    spi.Instance=SPI1;spi.Init.Mode=SPI_MODE_MASTER;spi.Init.Direction=SPI_DIRECTION_1LINE;
    spi.Init.DataSize=SPI_DATASIZE_8BIT;spi.Init.CLKPolarity=SPI_POLARITY_LOW;
    spi.Init.CLKPhase=SPI_PHASE_1EDGE;spi.Init.NSS=SPI_NSS_SOFT;
    /* APB2=96 MHz / 8 = 12 MHz (within ST7735S 15 MHz write clock limit, 2x faster than /16). */
    spi.Init.BaudRatePrescaler=SPI_BAUDRATEPRESCALER_8;spi.Init.FirstBit=SPI_FIRSTBIT_MSB;
    spi.Init.TIMode=SPI_TIMODE_DISABLE;spi.Init.CRCCalculation=SPI_CRCCALCULATION_DISABLE;
    spi.Init.CRCPolynomial=7;
    if(HAL_SPI_Init(&spi)!=HAL_OK) return false;
    if(!command(0x01,0,0)) return false;
    HAL_Delay(150);
    if(!command(0x11,0,0)) return false;
    HAL_Delay(120);
    static const uint8_t init[][18]={
        {0xb1,3,0x01,0x2c,0x2d},{0xb2,3,0x01,0x2c,0x2d},{0xb3,6,0x01,0x2c,0x2d,0x01,0x2c,0x2d},
        {0xb4,1,0x07},{0xc0,3,0xa2,0x02,0x84},{0xc1,1,0xc5},{0xc2,2,0x0a,0x00},
        {0xc3,2,0x8a,0x2a},{0xc4,2,0x8a,0xee},{0xc5,1,0x0e},
        {0x3a,1,0x05},{0x36,1,0xa8},
        {0xe0,16,0x02,0x1c,0x07,0x12,0x37,0x32,0x29,0x2d,0x29,0x25,0x2b,0x39,0x00,0x01,0x03,0x10},
        {0xe1,16,0x03,0x1d,0x07,0x06,0x2e,0x2c,0x29,0x2d,0x2e,0x2e,0x37,0x3f,0x00,0x00,0x02,0x10}
    };
    for(unsigned i=0;i<sizeof init/sizeof init[0];i++) if(!command(init[i][0],init[i]+2,init[i][1])) return false;
    if(!command(0x20,0,0) || !command(0x13,0,0) || !command(0x29,0,0)) return false;
    HAL_Delay(20);ready=true;
    return AppLcd_Show(false,false,0,0);
}

/* Handle page navigation here. The actuator task owns every change to hardware outputs. */
bool AppLcd_NeedsRefresh(uint32_t elapsed_ms) {
    const NavKey key = AppNav_Take();
    if (key == NAV_NONE) return elapsed_ms >= (page == CONTROLS ? 150U : 1000U);
    if (page == NET_DIAG && key == NAV_UP) {
        AppNet_RequestDiagUpload();
        return true;
    }
    if (key == NAV_CENTER) {
        panel_busy = false;
        if (page != CONTROLS) {
            return_page = page;
            page = CONTROLS;
        } else if (selected == LCD_CONTROL_IMU) {
            (void)AppEnvironment_RecalibrateImu();  /* The IMU row still uses CENTER to recalibrate. */
        } else {
            page = return_page;
        }
        return true;
    }
    if (page != CONTROLS) {
        if (key != NAV_LEFT && key != NAV_RIGHT) return false;
        page = page == DASHBOARD ? NET_DIAG : DASHBOARD;
        return true;
    }
    if (key == NAV_UP || key == NAV_DOWN) {
        panel_busy = false;
        const unsigned step = key == NAV_UP ? LCD_CONTROL_ROWS - 1U : 1U;
        selected = (LcdControlRow)(((unsigned)selected + step) % LCD_CONTROL_ROWS);
    } else if (selected == LCD_CONTROL_VOICE) {
        (void)AppTts_ToggleMute(); /* Both horizontal directions toggle the same global mute. */
    } else if (selected < LCD_CONTROL_VOICE) {
        panel_busy = !AppControl_QueuePanel(control_items[selected], key == NAV_RIGHT);
    }
    return true;
}

static bool show_controls(const ControlOutput *ctrl, const EnvironmentSnapshot *env, bool muted,
                          ControlPanelResult result) {
    char fan[8], ac[12];
    (void)snprintf(fan, sizeof fan, "%u / 5", (unsigned)ctrl->fan_level);
    bool ac_on;
    uint8_t temperature, ac_mode;
    AppControl_GetAcState(&ac_on, &temperature, &ac_mode);
    if (ac_on) (void)snprintf(ac, sizeof ac, "%u C %s", (unsigned)temperature, ac_mode == 2U ? "HEAT" : "COOL");
    const char *const imu_states[] = { NULL, "KEEP STILL", "REFERENCE SET", "CAL TIMEOUT" };
    const char *const panel_states[] = {
        [CONTROL_PANEL_IDLE] = "",
        [CONTROL_PANEL_PENDING] = "APPLYING",
        [CONTROL_PANEL_APPLIED] = "APPLIED",
        [CONTROL_PANEL_LOCKED] = "CONTROL LOCKED",
        [CONTROL_PANEL_STALE] = "STATE CHANGED: RETRY",
        [CONTROL_PANEL_AC_UNAVAILABLE] = "AC UNAVAILABLE",
        [CONTROL_PANEL_AC_UNKNOWN] = "AC ACK UNKNOWN",
        [CONTROL_PANEL_AC_SENT] = "IR SENT: CHECK AC",
        [CONTROL_PANEL_VACANT] = "VACANT: AC BLOCKED",
        [CONTROL_PANEL_UNCHANGED] = "NO CHANGE",
    };
    const char *const values[] = {
        ctrl->mode == CONTROL_LOCAL_OFF ? "B1 LOCKED" : ctrl->mode == CONTROL_REMOTE ? "MANUAL" : "AUTO",
        fan, ctrl->led ? "ON" : "OFF",
        !AppAcDemo_Ready() ? "NO LINK" : ac_on ? ac : "OFF",
        muted ? "MUTE" : "ON",
        env->imu_calibration == IMU_CAL_COLLECTING ? "WAIT" : !env->imu_valid ? "OFFLINE" :
            env->device_moved ? "MOVED" : "READY",
    };
    const char *status = "";
    if (selected == LCD_CONTROL_IMU) status = imu_states[env->imu_calibration];
    else if (selected == LCD_CONTROL_VOICE) status = "L/R: TOGGLE VOICE";
    else {
        /* Keep a result attached to the row that issued it, even if the user navigates away. */
        status = panel_busy && result != CONTROL_PANEL_PENDING ? "BUSY: RETRY" : panel_states[result];
    }
    return LcdView_RenderControls(framebuffer, sizeof framebuffer, selected, values, status ? status : "");
}

bool AppLcd_Show(bool linked,bool valid,uint8_t count,uint32_t seq) {
    if(!ready) return false;
    LcdView_SetNetworkState(AppNet_State());
    bool rendered;
    if (page == NET_DIAG) {
        /* Reads no modem UART and leaves all control/menu interactions in their own page. */
        AppNet_GetDiag(&net_diag);
        rendered = LcdView_RenderNetDiag(framebuffer,sizeof framebuffer,&net_diag,HAL_GetTick());
    } else {
        ControlOutput ctrl;
        ControlPanelResult result = CONTROL_PANEL_IDLE;
        if (page == CONTROLS && selected < LCD_CONTROL_VOICE) {
            result = AppControl_GetPanelResult(control_items[selected], &ctrl);
        } else {
            AppControl_GetSnapshot(&ctrl);
        }
        const bool muted=AppTts_IsMuted();
        LcdView_SetSystemState(Control_ModeName(ctrl.mode),ctrl.fan_level,ctrl.led,muted);
        EnvironmentSnapshot env;
        AppEnvironment_GetSnapshot(&env);
        rendered = page == CONTROLS ? show_controls(&ctrl, &env, muted, result) :
            LcdView_RenderDashboard(framebuffer,sizeof framebuffer,linked,valid,count,seq,&env);
    }
    if(!rendered) return false;
    uint32_t frame_hash=hash_frame(framebuffer,sizeof framebuffer);
    if(has_drawn && frame_hash==last_frame_hash) return true;
    const uint8_t cols[]={0,0,0,159},rows[]={0,0,0,127};
    if(!command(0x2a,cols,4) || !command(0x2b,rows,4) || !command(0x2c,0,0)) return false;
    HAL_GPIO_WritePin(GPIOD,GPIO_PIN_14,GPIO_PIN_RESET);
    HAL_GPIO_WritePin(GPIOF,GPIO_PIN_12,GPIO_PIN_SET);
    bool ok=transfer(framebuffer,(uint16_t)sizeof framebuffer);
    HAL_GPIO_WritePin(GPIOD,GPIO_PIN_14,GPIO_PIN_SET);
    if(ok){has_drawn=true;last_frame_hash=frame_hash;}
    return ok;
}
