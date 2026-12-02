/* Network diagnostics use a separate private record and a bounded HTTPS report. */
#ifndef NET_DIAG_UPLOAD_H
#define NET_DIAG_UPLOAD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NET_DIAG_ENDPOINT_OFFSET 6144U
#define NET_DIAG_ENDPOINT_BYTES 273U
#define NET_DIAG_HTTP_PATH "/api/device/diag-report"
enum { NET_DIAG_UPLOAD_BODY_MAX = 96, NET_DIAG_MILESTONES = 8 };

typedef struct {
    char host[128];  /* HTTPS DNS name, port 443. */
    char token[129]; /* Per-device bearer value from private provisioning. */
} NetDiagEndpoint;

typedef struct {
    const char *reason; /* BOOT or RECONNECT, from the network state machine. */
    const char *event;  /* A fixed milestone name, never raw AT output. */
    uint32_t elapsed_ms;
} NetDiagMilestone;

typedef struct {
    NetDiagMilestone items[NET_DIAG_MILESTONES];
    unsigned count, next;
} NetDiagTimeline;

typedef struct {
    uint32_t version;
    uint32_t interval_ms;
    bool quiet;
} NetDiagSettings;

typedef struct {
    NetDiagSettings active, previous;
    uint32_t newest_version;  /* Avoid reapplying a rejected version on the same boot. */
    uint32_t trial_started;
    bool trial;
} NetDiagSettingsTrial;

bool NetDiag_ReadEndpoint(const uint8_t *record, size_t size, NetDiagEndpoint *out);
void NetDiag_AddMilestone(NetDiagTimeline *timeline, const char *reason, const char *event, uint32_t elapsed_ms);
int NetDiag_Report(char *out, size_t capacity, const char *device, const char *boot, const char *reset,
                   uint32_t uptime_ms, uint32_t aht20_errors, uint32_t vision_errors,
                   uint32_t config_version, uint32_t config_seen_version, const NetDiagTimeline *timeline);
int NetDiag_HttpRequest(char *out, size_t capacity, const NetDiagEndpoint *endpoint, const char *device,
                        const char *json, size_t json_length);
bool NetDiag_TrySettings(NetDiagSettingsTrial *settings, const char *json, uint32_t now);
bool NetDiag_CheckSettings(NetDiagSettingsTrial *settings, uint32_t now, bool observed, bool healthy);

#endif
