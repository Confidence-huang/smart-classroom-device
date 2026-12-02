#include "tts_codec.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_ucs2_hardware_vector(void)
{
    /* Exact UTF-8 bytes of the proven EC200U speaker bench phrase (2026-11-24-speaker-tts.log). */
    static const char phrase[] =
        "\xE7\xBB\xBF\xE6\x99\xBA\xE5\xBE\xAE\xE8\xA7\x86\xEF\xBC\x8C"
        "\xE8\xAF\xAD\xE9\x9F\xB3\xE6\xB5\x8B\xE8\xAF\x95";
    char hex[128];
    char cmd[160];

    int n = Tts_Utf8ToUcs2Hex(phrase, hex, sizeof(hex));
    assert(n == 36);
    assert(strcmp(hex, "7EFF667A5FAE89C6FF0C8BED97F36D4B8BD5") == 0);

    int m = Tts_FormatAtCommand(phrase, cmd, sizeof(cmd));
    assert(m > 0);
    assert(strcmp(cmd, "AT+QTTS=1,\"7EFF667A5FAE89C6FF0C8BED97F36D4B8BD5\"") == 0);

    /* Reject malformed UTF-8 and too-small output buffer. */
    assert(Tts_Utf8ToUcs2Hex("\xFF", hex, sizeof(hex)) < 0);
    assert(Tts_Utf8ToUcs2Hex(phrase, hex, 10U) < 0);
    assert(Tts_FormatAtCommand("", cmd, sizeof(cmd)) < 0);
}

static void test_dynamic_phrases_and_ir_scenes(void)
{
    char utf8[128];
    char cmd[256];

    /* IR key 9: rainbow colorful flowing light */
    TtsActionRequest r = {.type = TTS_ACT_IR_RAINBOW};
    assert(Tts_FormatActionUtf8(&r, utf8, sizeof(utf8)) > 0);
    assert(Tts_FormatAtCommand(utf8, cmd, sizeof(cmd)) > 0);
    assert(strcmp(cmd, "AT+QTTS=1,\"5DF25F00542F5F6982726D4152A8706F5149\"") == 0);

    /* Remote AC set to 26 C (COOL) and OFF, plus mode switch */
    TtsActionRequest ac_on = {.type = TTS_ACT_REMOTE_AC, .value = 26U, .aux = 1U};
    assert(Tts_FormatActionUtf8(&ac_on, utf8, sizeof(utf8)) > 0);
    assert(Tts_FormatAtCommand(utf8, cmd, sizeof(cmd)) > 0);

    TtsActionRequest ac_mode = {.type = TTS_ACT_REMOTE_AC, .value = 0xFFU, .aux = 2U};
    assert(Tts_FormatActionUtf8(&ac_mode, utf8, sizeof(utf8)) > 0);
    assert(Tts_FormatAtCommand(utf8, cmd, sizeof(cmd)) > 0);

    TtsActionRequest ir_mode = {.type = TTS_ACT_IR_AC, .value = 0xFFU, .aux = 1U};
    assert(Tts_FormatActionUtf8(&ir_mode, utf8, sizeof(utf8)) > 0);
    assert(Tts_FormatAtCommand(utf8, cmd, sizeof(cmd)) > 0);

    TtsActionRequest ac_off = {.type = TTS_ACT_REMOTE_AC, .value = 0U};
    assert(Tts_FormatActionUtf8(&ac_off, utf8, sizeof(utf8)) > 0);
    assert(Tts_FormatAtCommand(utf8, cmd, sizeof(cmd)) > 0);

    TtsActionRequest vacant_lock = {.type = TTS_ACT_VACANT_LOCKED};
    assert(Tts_FormatActionUtf8(&vacant_lock, utf8, sizeof(utf8)) > 0);
    assert(Tts_FormatAtCommand(utf8, cmd, sizeof(cmd)) > 0);

    /* Module acceptance and lost confirmation play distinct phrases without claiming F103 feedback. */
    TtsActionRequest ac_feedback = {.type = TTS_ACT_AC_SENT};
    assert(Tts_FormatActionUtf8(&ac_feedback, utf8, sizeof(utf8)) > 0);
    assert(Tts_FormatAtCommand(utf8, cmd, sizeof(cmd)) > 0);
    assert(strcmp(cmd, "AT+QTTS=1,\"7A7A8C0363074EE45DF253D19001FF0C8BF767E5770B5B9E673A\"") == 0);
    ac_feedback.type = TTS_ACT_AC_UNCONFIRMED;
    assert(Tts_FormatActionUtf8(&ac_feedback, utf8, sizeof(utf8)) > 0);
    assert(Tts_FormatAtCommand(utf8, cmd, sizeof(cmd)) > 0);
    assert(strcmp(cmd, "AT+QTTS=1,\"7A7A8C0363074EE4672A83B7786E8BA4FF0C8BF767E5770B5B9E673A\"") == 0);

    /* Remote fan+LED diff phrasing: LED only, fan only, both, all off */
    TtsActionRequest led_only = {.type = TTS_ACT_REMOTE_FAN_LED, .value = 2U, .aux = 1U, .prev_val = 2U, .prev_aux = 0U};
    assert(Tts_FormatActionUtf8(&led_only, utf8, sizeof(utf8)) > 0);

    TtsActionRequest fan_only = {.type = TTS_ACT_REMOTE_FAN_LED, .value = 4U, .aux = 1U, .prev_val = 2U, .prev_aux = 1U};
    assert(Tts_FormatActionUtf8(&fan_only, utf8, sizeof(utf8)) > 0);

    TtsActionRequest all_off = {.type = TTS_ACT_REMOTE_FAN_LED, .value = 0U, .aux = 0U, .prev_val = 4U, .prev_aux = 1U};
    assert(Tts_FormatActionUtf8(&all_off, utf8, sizeof(utf8)) > 0);
}

static void test_fault_debounce_repeat_round_robin_and_recovery(void)
{
    TtsPolicy p;
    TtsDispatch d;
    TtsPolicy_Init(&p, false);

    /* Consume initial boot greeting. */
    assert(TtsPolicy_Poll(&p, 2000U, false, &d));
    assert(strcmp(d.tag, "BOOT") == 0);
    assert(!d.interrupt);

    /* Transient 5 s vision glitch must NOT trigger alarm. */
    TtsPolicy_UpdateFaults(&p, 5000U, TTS_FAULT_VISION);
    TtsPolicy_UpdateFaults(&p, 10000U, TTS_FAULT_VISION);
    assert(!TtsPolicy_Poll(&p, 10000U, false, &d));
    TtsPolicy_UpdateFaults(&p, 11000U, 0U);
    assert(!TtsPolicy_Poll(&p, 11000U, false, &d));

    /* Sustained 10 s vision + sensor fault triggers immediate P0 warning and cycles every 18 s. */
    TtsPolicy_UpdateFaults(&p, 20000U, TTS_FAULT_VISION | TTS_FAULT_SENSOR);
    TtsPolicy_UpdateFaults(&p, 29999U, TTS_FAULT_VISION | TTS_FAULT_SENSOR);
    assert(!TtsPolicy_Poll(&p, 29999U, false, &d));

    TtsPolicy_UpdateFaults(&p, 30000U, TTS_FAULT_VISION | TTS_FAULT_SENSOR);
    assert(TtsPolicy_Poll(&p, 30000U, true, &d)); /* New fault interrupts ongoing audio. */
    assert(strcmp(d.tag, "FAULT_VISION") == 0);
    assert(d.interrupt);

    /* Must not repeat before 18 s elapsed. */
    assert(!TtsPolicy_Poll(&p, 47999U, false, &d));
    /* At +18 s, round-robins to FAULT_SENSOR (does not interrupt active speech). */
    assert(!TtsPolicy_Poll(&p, 48000U, true, &d));
    assert(TtsPolicy_Poll(&p, 48000U, false, &d));
    assert(strcmp(d.tag, "FAULT_SENSOR") == 0);
    assert(!d.interrupt);

    /* At +36 s, cycles back to FAULT_VISION. */
    assert(TtsPolicy_Poll(&p, 66000U, false, &d));
    assert(strcmp(d.tag, "FAULT_VISION") == 0);

    /* Clearing all faults announces recovery once. */
    TtsPolicy_UpdateFaults(&p, 70000U, 0U);
    assert(TtsPolicy_Poll(&p, 70000U, false, &d));
    assert(strcmp(d.tag, "FAULT_RECOVERED") == 0);
    assert(!TtsPolicy_Poll(&p, 95000U, false, &d));
}

static void test_action_overwrite_auto_cooldown_and_mute(void)
{
    TtsPolicy p;
    TtsDispatch d;
    TtsPolicy_Init(&p, true);

    /* Watchdog reset startup warning fires with interrupt=true. */
    assert(TtsPolicy_Poll(&p, 1000U, false, &d));
    assert(strcmp(d.tag, "WATCHDOG") == 0 && d.interrupt);

    /* Rapid IR presses overwrite stale action; only latest speaks after min interrupt gap. */
    TtsActionRequest k7 = {.type = TTS_ACT_IR_WHITE};
    TtsActionRequest k8 = {.type = TTS_ACT_IR_KTV};
    TtsPolicy_PostAction(&p, &k7, true);
    TtsPolicy_PostAction(&p, &k8, true);
    assert(!TtsPolicy_Poll(&p, 1200U, true, &d));
    assert(TtsPolicy_Poll(&p, 1400U, true, &d));
    assert(strcmp(d.tag, "IR_KTV") == 0 && d.interrupt);

    /* P2 auto hint respects 15 s cooldown and waits for idle modem. */
    TtsPolicy_PostAuto(&p, TTS_AUTO_DAYLIGHT_OFF, 5000U);
    assert(!TtsPolicy_Poll(&p, 5000U, true, &d));
    assert(TtsPolicy_Poll(&p, 5000U, false, &d));
    assert(strcmp(d.tag, "AUTO_DAYLIGHT") == 0 && !d.interrupt);
    TtsPolicy_PostAuto(&p, TTS_AUTO_VACANT_OFF, 10000U);
    assert(!TtsPolicy_Poll(&p, 10000U, false, &d));
    TtsPolicy_PostAuto(&p, TTS_AUTO_VACANT_OFF, 21000U);
    assert(TtsPolicy_Poll(&p, 21000U, false, &d));
    assert(strcmp(d.tag, "AUTO_VACANT") == 0);

    /* TEST key mute: announces mute once, then silences actions and faults until unmuted. */
    assert(TtsPolicy_ToggleMute(&p) == true);
    assert(TtsPolicy_Poll(&p, 22000U, true, &d));
    assert(strcmp(d.tag, "MUTE_ON") == 0 && d.interrupt);

    const TtsActionRequest panel_ac = {.type = TTS_ACT_AC_SENT};
    TtsPolicy_PostAction(&p, &panel_ac, true); /* Hardware feedback follows the same mute state. */
    TtsPolicy_UpdateFaults(&p, 25000U, TTS_FAULT_LOCAL_LOCK);
    assert(!TtsPolicy_Poll(&p, 26000U, false, &d));

    /* Unmute announces recovery and resumes fault warnings. */
    assert(TtsPolicy_ToggleMute(&p) == false);
    assert(TtsPolicy_Poll(&p, 27000U, false, &d));
    assert(strcmp(d.tag, "MUTE_OFF") == 0 && d.interrupt);
    assert(TtsPolicy_Poll(&p, 30000U, false, &d));
    assert(strcmp(d.tag, "FAULT_LOCK") == 0);
}

static void test_movement_one_shot(void)
{
    TtsPolicy policy;
    TtsDispatch dispatch;
    TtsPolicy_Init(&policy, false);
    assert(TtsPolicy_Poll(&policy, 0U, false, &dispatch)); /* Consume startup speech. */
    TtsPolicy_SetMovement(&policy, 2000U, true);
    assert(!TtsPolicy_Poll(&policy, 2000U, true, &dispatch)); /* Busy modem is left alone. */
    assert(TtsPolicy_Poll(&policy, 3000U, false, &dispatch));
    assert(!dispatch.interrupt && strcmp(dispatch.tag, "DEVICE_MOVED") == 0);
    assert(strcmp(dispatch.command, "AT+QTTS=1,\"8B66544AFF0C68C06D4B52308BBE590788AB79FB52A8\"") == 0);

    TtsPolicy_SetMovement(&policy, 4000U, false);
    TtsPolicy_SetMovement(&policy, 32999U, true);
    assert(!TtsPolicy_Poll(&policy, 32999U, false, &dispatch)); /* Less than 30 s. */
    TtsPolicy_SetMovement(&policy, 60000U, true);
    assert(!TtsPolicy_Poll(&policy, 60000U, false, &dispatch)); /* Continuing tilt is silent. */

    TtsPolicy_SetMovement(&policy, 61000U, false);
    TtsPolicy_SetMovement(&policy, 62000U, true);
    TtsPolicy_SetMovement(&policy, 62100U, false);
    assert(!TtsPolicy_Poll(&policy, 63000U, false, &dispatch)); /* A cleared alarm is no longer queued. */

    assert(TtsPolicy_ToggleMute(&policy));
    assert(TtsPolicy_Poll(&policy, 64000U, false, &dispatch)); /* Consume the mute confirmation. */
    TtsPolicy_SetMovement(&policy, 65000U, true);
    assert(!TtsPolicy_Poll(&policy, 66000U, false, &dispatch));
    assert(!TtsPolicy_ToggleMute(&policy));
    assert(TtsPolicy_Poll(&policy, 67000U, false, &dispatch)); /* Consume the unmute confirmation. */
    assert(!TtsPolicy_Poll(&policy, 69000U, false, &dispatch));
    TtsPolicy_SetMovement(&policy, 70000U, false);
    TtsPolicy_SetMovement(&policy, 71000U, true);
    assert(TtsPolicy_Poll(&policy, 71000U, false, &dispatch));
    assert(strcmp(dispatch.tag, "DEVICE_MOVED") == 0);
}

static void test_network_edges(void)
{
    TtsPolicy p;
    TtsDispatch d;
    TtsPolicy_Init(&p, false);
    assert(TtsPolicy_Poll(&p, 0U, false, &d));
    TtsPolicy_SetNetwork(&p, 1000U, false);
    TtsPolicy_SetNetwork(&p, 3000U, true);
    assert(!TtsPolicy_Poll(&p, 3000U, false, &d)); /* Boot and first connection are silent. */
    TtsPolicy_SetNetwork(&p, 4000U, false);
    assert(!TtsPolicy_Poll(&p, 4000U, true, &d));
    assert(TtsPolicy_Poll(&p, 4200U, false, &d));
    assert(strcmp(d.tag,"NET_LOST")==0 && !d.interrupt);
    TtsPolicy_SetNetwork(&p, 6500U, false);
    assert(!TtsPolicy_Poll(&p, 6500U, false, &d));
    TtsPolicy_SetNetwork(&p, 6600U, true);
    assert(TtsPolicy_Poll(&p, 6600U, false, &d));
    assert(strcmp(d.tag,"NET_RESTORED")==0 && !d.interrupt);
    assert(strcmp(d.command,"AT+QTTS=1,\"7F517EDC5DF26062590D\"")==0);
    TtsPolicy_SetNetwork(&p, 10000U, false);
    assert(!TtsPolicy_Poll(&p, 10000U, false, &d)); /* Fast flap respects cooldown. */
    TtsPolicy_SetNetwork(&p, 11000U, true);
    TtsPolicy_SetNetwork(&p, 22000U, false);
    assert(TtsPolicy_ToggleMute(&p));
    assert(TtsPolicy_Poll(&p, 23000U, false, &d));
    assert(!TtsPolicy_ToggleMute(&p));
    assert(TtsPolicy_Poll(&p, 24000U, false, &d));
    assert(!TtsPolicy_Poll(&p, 28000U, false, &d)); /* No stale offline prompt after unmute. */
}

int main(void)
{
    test_ucs2_hardware_vector();
    test_dynamic_phrases_and_ir_scenes();
    test_fault_debounce_repeat_round_robin_and_recovery();
    test_action_overwrite_auto_cooldown_and_mute();
    test_movement_one_shot();
    test_network_edges();
    puts("PASS: TTS network edges, idle dispatch, cooldown, mute and startup");
    puts("PASS: TTS UCS2-BE hardware vector, dynamic phrases, 18s fault repeat/round-robin, recovery, and mute toggle");
    return 0;
}
