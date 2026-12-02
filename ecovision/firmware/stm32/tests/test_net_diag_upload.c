#include "net_diag_upload.h"
#include "net_codec.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void write_u32(uint8_t *p, uint32_t n) {
    for (unsigned i = 0; i < 4U; ++i) p[i] = (uint8_t)(n >> (i * 8U));
}

int main(void) {
    NetDiagEndpoint endpoint;
    uint8_t private_record[NET_DIAG_ENDPOINT_BYTES] = {0};
    assert(!NetDiag_ReadEndpoint(private_record, sizeof private_record, &endpoint));
    memcpy(private_record, "EVDIAG1", 8);
    write_u32(private_record + 8, 257U);
    memcpy(private_record + 16, "diag.example.invalid", sizeof "diag.example.invalid");
    memset(private_record + 144, 't', 32U);
    write_u32(private_record + 12, Net_Crc32(private_record + 16, 257U));
    assert(NetDiag_ReadEndpoint(private_record, sizeof private_record, &endpoint));
    private_record[17] = '\r';    /* Even a correctly checksummed credential record cannot add headers. */
    write_u32(private_record + 12, Net_Crc32(private_record + 16, 257U));
    NetDiagEndpoint rejected;
    assert(!NetDiag_ReadEndpoint(private_record, sizeof private_record, &rejected));

    NetDiagTimeline timeline = {0};
    for (unsigned i = 0; i < 10U; ++i) NetDiag_AddMilestone(&timeline, "BOOT", "LTE_REG", i);
    char json[1024], request[1536];
    const int n = NetDiag_Report(json, sizeof json, "unit1", "01234567", "WATCHDOG", 12345U, 1U, 2U, 0U, 3U, &timeline);
    assert(n > 0 && n == (int)strlen(json));
    assert(!strstr(json, "\"dt_ms\":1}") && strstr(json, "\"dt_ms\":2}") && strstr(json, "\"dt_ms\":9}"));
    assert(strstr(json, "\"reset\":\"WATCHDOG\""));
    assert(strstr(json, "\"config_version\":0,\"config_seen_version\":3"));
    const int request_size = NetDiag_HttpRequest(request, sizeof request, &endpoint, "unit1", json, (size_t)n);
    assert(request_size > n && request_size == (int)strlen(request));
    char content_length[40];
    snprintf(content_length, sizeof content_length, "Content-Length: %d\r\n", n);
    assert(strstr(request, "POST /api/device/diag-report HTTP/1.1\r\n"));
    assert(strstr(request, content_length));
    assert(!strcmp(strstr(request, "\r\n\r\n") + 4, json));
    assert(NetDiag_Report(json, 40, "unit1", "01234567", "WATCHDOG", 0, 0, 0, 0, 0, &timeline) == -1);
    assert(NetDiag_HttpRequest(request, 30, &endpoint, "unit1", "{}", 2U) == -1);

    NetDiagSettingsTrial config = {.active = {.interval_ms = 12000U}};
    const char first[] = "{\"version\":1,\"log_level\":\"quiet\",\"diag_interval_s\":24}";
    assert(NetDiag_TrySettings(&config, first, 0U));
    assert(config.active.quiet && config.active.interval_ms == 24000U);
    assert(!NetDiag_CheckSettings(&config, 1000U, false, false));
    assert(NetDiag_CheckSettings(&config, 25000U, true, false));
    assert(config.active.version == 0U && config.active.interval_ms == 12000U);
    assert(!NetDiag_TrySettings(&config, first, 30000U));
    assert(!NetDiag_TrySettings(&config, "{\"version\":2,\"log_level\":\"normal\",\"diag_interval_s\":121}", 0U));
    assert(!NetDiag_TrySettings(&config, "{\"version\":2,\"version\":3,\"diag_interval_s\":12}", 0U));
    assert(!NetDiag_TrySettings(&config, "{\"version\":4294967296,\"log_level\":\"normal\",\"diag_interval_s\":12}", 0U));
    assert(NetDiag_TrySettings(&config, "{ \"diag_interval_s\": 12, \"version\": 2, \"log_level\": \"normal\" }", 0U));
    assert(!NetDiag_CheckSettings(&config, 50U, true, true));
    assert(config.active.version == 2U && !config.trial);
    assert(NetDiag_TrySettings(&config, "{\"version\":3,\"log_level\":\"quiet\",\"diag_interval_s\":12}", UINT32_MAX - 1000U));
    assert(NetDiag_CheckSettings(&config, 26000U, false, false));
    assert(config.active.version == 2U && !config.active.quiet);
    puts("HTTPS diagnostics: report, endpoint, configuration trial and rollback passed");
    return 0;
}
