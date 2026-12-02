/* The network task samples EC200U; the LCD reads a copy of these values. */
#ifndef NET_DIAG_H
#define NET_DIAG_H

#include <stdbool.h>
#include <stdint.h>

enum { NET_DIAG_CSQ_UNKNOWN = 99 };  /* EC200U uses 99 when RSSI is unavailable. */
typedef enum { NET_UPLOAD_IDLE, NET_UPLOAD_WAIT, NET_UPLOAD_OK, NET_UPLOAD_FAIL } NetUploadState;

typedef struct {
    uint32_t last_puback_tick;       /* HAL tick in milliseconds, valid if has_puback is true. */
    float sinr_db;                   /* EC200U reports SINR in half-decibel steps. */
    int16_t rsrp_dbm;
    int16_t rsrq_db;
    bool qeng_supported;            /* Start enabled; explicit modem rejections can disable it. */
    bool lte_registered;            /* Last known LTE registration, independent of MQTT. */
    bool signal_valid;              /* RSRP, RSRQ and SINR came from a complete LTE sample. */
    uint8_t csq_rssi;                 /* AT+CSQ index 0..31, or NET_DIAG_CSQ_UNKNOWN. */
    bool mqtt_connected;
    bool mqtt_reconnecting;
    bool has_puback;                 /* At least one formal telemetry publish was acknowledged. */
    NetUploadState upload;           /* LCD feedback from the last manual HTTPS action. */
} NetDiagSnapshot;

/* Both parsers take exactly one modem line, without the trailing OK.
 * QENG true means a recognized response, even when LTE is unavailable.
 * Neither parser changes the MQTT or PUBACK fields. */
bool NetDiag_ParseServingCell(const char *line, NetDiagSnapshot *out);
bool NetDiag_ParseCsq(const char *line, NetDiagSnapshot *out);

#endif
