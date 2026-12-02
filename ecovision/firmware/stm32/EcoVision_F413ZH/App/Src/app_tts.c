/* Producer tasks only enqueue lightweight voice events; networkTask owns UART6 AT+QTTS. */
#include "app_tts.h"
#include "app_net.h" /* Reuse the confirmed sensor edges, independent of whether speech is muted. */
#include "cmsis_os.h"
#include "main.h"

static TtsPolicy tts_policy;
static uint32_t tts_init_at;

void AppTts_Init(bool watchdog_reset)
{
    taskENTER_CRITICAL();
    tts_init_at = HAL_GetTick();
    TtsPolicy_Init(&tts_policy, watchdog_reset);
    taskEXIT_CRITICAL();
}

void AppTts_SpeakAction(const TtsActionRequest *req, bool interrupt)
{
    if (!req)
    {
        return;
    }
    taskENTER_CRITICAL();
    TtsPolicy_PostAction(&tts_policy, req, interrupt);
    taskEXIT_CRITICAL();
}

void AppTts_SpeakAuto(TtsAutoType auto_event)
{
    const uint32_t now = HAL_GetTick();
    taskENTER_CRITICAL();
    TtsPolicy_PostAuto(&tts_policy, auto_event, now);
    taskEXIT_CRITICAL();
}

void AppTts_SetMovement(bool moved)
{
    const uint32_t now = HAL_GetTick();
    taskENTER_CRITICAL();
    TtsPolicy_SetMovement(&tts_policy, now, moved); /* Mute and queue use the same lock. */
    taskEXIT_CRITICAL();
}

/* Network edges use the same mute and dispatch lock as local alerts. */
void AppTts_SetNetwork(bool online)
{
    const uint32_t now = HAL_GetTick();
    taskENTER_CRITICAL();
    TtsPolicy_SetNetwork(&tts_policy, now, online);
    taskEXIT_CRITICAL();
}

void AppTts_UpdateFaults(uint8_t raw_fault_mask)
{
    const uint32_t now = HAL_GetTick();
    /* Allow sensors and K230 to finish booting before triggering non-emergency fault alarms. */
    uint8_t filtered = raw_fault_mask;
    if ((uint32_t)(now - tts_init_at) < TTS_STARTUP_GRACE_MS)
    {
        filtered &= (uint8_t)TTS_FAULT_LOCAL_LOCK;
    }
    taskENTER_CRITICAL();
    const uint8_t previous = tts_policy.active_faults;
    TtsPolicy_UpdateFaults(&tts_policy, now, filtered);
    const uint8_t active = tts_policy.active_faults, changed = previous ^ active;
    taskEXIT_CRITICAL();
    if (changed & TTS_FAULT_SENSOR) {
        AppNet_RecordEvent(active & TTS_FAULT_SENSOR ? NET_EVENT_SENSOR_FAULT : NET_EVENT_SENSOR_RECOVER,
                           NET_EVENT_AHT20, false);
    }
    if (changed & TTS_FAULT_VISION) {
        AppNet_RecordEvent(active & TTS_FAULT_VISION ? NET_EVENT_SENSOR_FAULT : NET_EVENT_SENSOR_RECOVER,
                           NET_EVENT_K230, false);
    }
}

bool AppTts_ToggleMute(void)
{
    bool muted = false;
    taskENTER_CRITICAL();
    muted = TtsPolicy_ToggleMute(&tts_policy);
    taskEXIT_CRITICAL();
    return muted;
}

bool AppTts_IsMuted(void)
{
    bool muted = false;
    taskENTER_CRITICAL();
    muted = tts_policy.muted;
    taskEXIT_CRITICAL();
    return muted;
}

uint8_t AppTts_GetActiveFaults(void)
{
    uint8_t faults = 0U;
    taskENTER_CRITICAL();
    faults = tts_policy.active_faults;
    taskEXIT_CRITICAL();
    return faults;
}

bool AppTts_PollDispatch(bool modem_playing, TtsDispatch *out)
{
    if (!out)
    {
        return false;
    }
    const uint32_t now = HAL_GetTick();
    bool ready = false;
    taskENTER_CRITICAL();
    ready = TtsPolicy_Poll(&tts_policy, now, modem_playing, out);
    taskEXIT_CRITICAL();
    return ready;
}
