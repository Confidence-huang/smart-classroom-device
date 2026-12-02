/* Format the report for the modem and trial versioned settings without touching flash. */
#include "net_diag_upload.h"
#include "net_codec.h"
#include <stdio.h>
#include <string.h>

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool ascii_alnum(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

bool NetDiag_ReadEndpoint(const uint8_t *record, size_t size, NetDiagEndpoint *out) {
    memset(out, 0, sizeof *out);  /* An absent record keeps legacy deployments working. */
    if (!record || size < NET_DIAG_ENDPOINT_BYTES || memcmp(record, "EVDIAG1", 8) ||
        le32(record + 8) != 257U || le32(record + 12) != Net_Crc32(record + 16, 257U)) return false;

    const char *host = (const char *)(record + 16), *token = host + 128;
    const char *host_end = memchr(host, 0, 128), *token_end = memchr(token, 0, 129);
    if (!host_end || !token_end || token_end - token < 32 || host_end == host ||
        !ascii_alnum(*host) || !ascii_alnum(host_end[-1]) || !strchr(host, '.')) return false;
    for (const char *p = host; p < host_end; ++p) {
        if (!ascii_alnum(*p) && *p != '.' && *p != '-') return false;
    }
    for (const char *p = token; p < token_end; ++p) {
        if (!ascii_alnum(*p) && *p != '-' && *p != '_') return false;
    }
    memcpy(out->host, host, (size_t)(host_end - host));
    memcpy(out->token, token, (size_t)(token_end - token));
    return true;
}

void NetDiag_AddMilestone(NetDiagTimeline *timeline, const char *reason, const char *event, uint32_t elapsed_ms) {
    timeline->items[timeline->next] = (NetDiagMilestone){ reason, event, elapsed_ms };
    timeline->next = (timeline->next + 1U) % NET_DIAG_MILESTONES;
    if (timeline->count < NET_DIAG_MILESTONES) ++timeline->count;
}

int NetDiag_Report(char *out, size_t capacity, const char *device, const char *boot, const char *reset,
                   uint32_t uptime_ms, uint32_t aht20_errors, uint32_t vision_errors,
                   uint32_t config_version, uint32_t config_seen_version, const NetDiagTimeline *timeline) {
    int header = snprintf(out, capacity,
        "{\"v\":\"1.0.0\",\"device_id\":\"%s\",\"boot_id\":\"%s\",\"uptime_ms\":%lu,\"reset\":\"%s\","
        "\"sensor_errors\":{\"aht20\":%lu,\"vision\":%lu},\"config_version\":%lu,\"config_seen_version\":%lu,\"timeline\":[",
        device, boot, (unsigned long)uptime_ms, reset, (unsigned long)aht20_errors,
        (unsigned long)vision_errors, (unsigned long)config_version, (unsigned long)config_seen_version);
    if (header < 0 || (size_t)header >= capacity) return -1;
    size_t used = (size_t)header;
    unsigned oldest = (timeline->next + NET_DIAG_MILESTONES - timeline->count) % NET_DIAG_MILESTONES;
    for (unsigned i = 0; i < timeline->count; ++i) {
        const NetDiagMilestone *item = &timeline->items[(oldest + i) % NET_DIAG_MILESTONES];
        int item_length = snprintf(out + used, capacity - used,
            "%s{\"reason\":\"%s\",\"event\":\"%s\",\"dt_ms\":%lu}",
            i ? "," : "", item->reason, item->event, (unsigned long)item->elapsed_ms);
        if (item_length < 0 || (size_t)item_length >= capacity - used) return -1;
        used += (size_t)item_length;
    }
    if (capacity - used < 3U) return -1;
    memcpy(out + used, "]}", 3U);
    return (int)(used + 2U);
}

int NetDiag_HttpRequest(char *out, size_t capacity, const NetDiagEndpoint *endpoint, const char *device,
                        const char *json, size_t json_length) {
    const int header = snprintf(out, capacity, "POST " NET_DIAG_HTTP_PATH " HTTP/1.1\r\n"
        "Host: %s\r\nX-Device-ID: %s\r\nAuthorization: Bearer %s\r\nContent-Type: application/json\r\n"
        "Content-Length: %u\r\nConnection: close\r\n\r\n",
        endpoint->host, device, endpoint->token, (unsigned)json_length);
    if (header < 0 || (size_t)header >= capacity || json_length >= capacity - (size_t)header) return -1;
    memcpy(out + header, json, json_length);
    out[(size_t)header + json_length] = 0;
    return header + (int)json_length;
}

static void skip_space(const char **cursor) {
    while (**cursor == ' ' || **cursor == '\r' || **cursor == '\n' || **cursor == '\t') ++*cursor;
}

static bool consume(const char **cursor, const char *literal) {
    skip_space(cursor);
    size_t length = strlen(literal);
    if (strncmp(*cursor, literal, length)) return false;
    *cursor += length;
    return true;
}

static bool number(const char **cursor, uint32_t *result) {
    skip_space(cursor);
    const char *p = *cursor;
    if (*p < '0' || *p > '9' || (*p == '0' && p[1] >= '0' && p[1] <= '9')) return false;
    uint32_t n = 0;
    while (*p >= '0' && *p <= '9') {
        unsigned digit = (unsigned)(*p++ - '0');
        if (n > (UINT32_MAX - digit) / 10U) return false;
        n = n * 10U + digit;
    }
    *cursor = p;
    *result = n;
    return true;
}

static bool decode_settings(const char *json, NetDiagSettings *settings) {
    const char *p = json;
    unsigned seen = 0;
    if (!consume(&p, "{")) return false;
    for (unsigned i = 0; i < 3U; ++i) {
        if (i && !consume(&p, ",")) return false;
        if (!(seen & 1U) && consume(&p, "\"version\"")) {
            if (!consume(&p, ":") || !number(&p, &settings->version) || !settings->version) return false;
            seen |= 1U;
        } else if (!(seen & 2U) && consume(&p, "\"log_level\"")) {
            if (!consume(&p, ":")) return false;
            settings->quiet = consume(&p, "\"quiet\"");
            if (!settings->quiet && !consume(&p, "\"normal\"")) return false;
            seen |= 2U;
        } else if (!(seen & 4U) && consume(&p, "\"diag_interval_s\"")) {
            uint32_t seconds;
            if (!consume(&p, ":") || !number(&p, &seconds) || seconds < 12U || seconds > 120U) return false;
            settings->interval_ms = seconds * 1000U;
            seen |= 4U;
        } else return false;
    }
    if (!consume(&p, "}")) return false;
    skip_space(&p);
    return !*p;
}

bool NetDiag_TrySettings(NetDiagSettingsTrial *settings, const char *json, uint32_t now) {
    NetDiagSettings next = {0};
    if (!decode_settings(json, &next) || next.version <= settings->newest_version) return false;
    /* A newer offer during a trial retains the last confirmed baseline. */
    if (!settings->trial) settings->previous = settings->active;
    settings->active = next;
    settings->newest_version = next.version;
    settings->trial_started = now;
    settings->trial = true;
    return true;
}

bool NetDiag_CheckSettings(NetDiagSettingsTrial *settings, uint32_t now, bool observed, bool healthy) {
    if (!settings->trial) return false;
    if (observed && healthy) { settings->trial = false; return false; }
    if (!observed && now - settings->trial_started < settings->active.interval_ms + 15000U) return false;
    settings->active = settings->previous;
    settings->trial = false;
    return true;
}
