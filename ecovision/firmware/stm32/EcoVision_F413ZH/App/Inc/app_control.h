#ifndef APP_CONTROL_H
#define APP_CONTROL_H
#include "control_policy.h"

#ifdef ECOVISION_DAYLIGHT_SHADOW
void AppControl_LogDaylight(void);
#endif

typedef enum {
    CONTROL_APPLIED, CONTROL_EXPIRED, CONTROL_EPOCH_MISMATCH, CONTROL_LOCAL_LOCKED,
    CONTROL_AC_ACCEPTED, CONTROL_AC_REJECTED, CONTROL_AC_UNKNOWN
} ControlResult;

/* Single command in flight. The output task reads B1 before it handles the command. */
typedef struct {
    uint32_t epoch;
    uint32_t expires_at; /* Local monotonic deadline, computed from the trusted clock. */
    uint16_t hold_s;
    uint8_t fan_level; /* Absolute setting from the validated network command. */
    bool led;
    bool ac_demo;
    uint8_t ac_temp_c; /* Absolute demo setting: 0=off, 16-30=on, 0xFF=unchanged. */
    uint8_t ac_mode;   /* 0=unchanged, 1=COOL, 2=HEAT. */
    char id[65];
} ControlCommand;

typedef struct {
    ControlResult result;
    ControlOutput output; /* Driver-confirmed snapshot associated with this command. */
} ControlReply;

/* Local panel sends a direction. The output task resolves the new value against current state. */
typedef enum { CONTROL_PANEL_MODE, CONTROL_PANEL_FAN, CONTROL_PANEL_LIGHT, CONTROL_PANEL_AC } ControlPanelItem;
typedef enum {
    CONTROL_PANEL_IDLE, CONTROL_PANEL_PENDING, CONTROL_PANEL_APPLIED,
    CONTROL_PANEL_LOCKED, CONTROL_PANEL_STALE, CONTROL_PANEL_AC_UNAVAILABLE,
    CONTROL_PANEL_AC_UNKNOWN, CONTROL_PANEL_AC_SENT, CONTROL_PANEL_VACANT,
    CONTROL_PANEL_UNCHANGED
} ControlPanelResult;

bool AppControl_QueuePanel(ControlPanelItem item, bool increase);
/* Read a row's result and optional actuator snapshot in the same critical section. */
ControlPanelResult AppControl_GetPanelResult(ControlPanelItem item, ControlOutput *snapshot);
bool AppControl_Queue(const ControlCommand *command);
bool AppControl_TakeReply(ControlReply *reply);
void AppControl_GetRemoteSnapshot(ControlOutput *output, char last_command[65]);
void AppControl_Init(void);
ControlOutput AppControl_Poll(void);
void AppControl_PublishApplied(const ControlOutput *output);
void AppControl_GetSnapshot(ControlOutput *output);
void AppControl_SafetyOff(void);
bool AppControl_ApplyLocalIr(uint8_t cmd);
uint8_t AppControl_GetLastIrAcTarget(void);
uint8_t AppControl_GetLastIrAcMode(void);
void AppControl_GetAcState(bool *on, uint8_t *temp_c, uint8_t *mode);
bool AppControl_IsLocalLocked(void);
#endif
