/* Offline events are data records. AppNet is the only consumer and owns their MQTT delivery. */
#ifndef NET_EVENT_LOG_H
#define NET_EVENT_LOG_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { NET_EVENT_CAPACITY = 24 };
typedef enum {
    NET_EVENT_B1_LOCK, NET_EVENT_B1_UNLOCK, NET_EVENT_SENSOR_FAULT,
    NET_EVENT_SENSOR_RECOVER, NET_EVENT_LOCAL_OUTPUT_CHANGE
} NetEventKind;
typedef enum { NET_EVENT_AHT20, NET_EVENT_K230 } NetEventSensor;

typedef struct {
    uint32_t seq;           /* Stable identity with device_id and boot_id, including retransmissions. */
    uint32_t uptime_ms;
    uint32_t ts_utc;        /* Unix seconds, valid only when time_valid is set. */
    NetEventKind kind;
    uint8_t value;          /* Sensor enum or applied fan level, according to kind. */
    bool led;
    bool time_valid;
} NetEvent;
typedef struct {
    NetEvent entries[NET_EVENT_CAPACITY];
    uint32_t next_seq, dropped;
    uint8_t start, count;
} NetEventLog;

/* Caller serializes producer and consumer operations. Zero initialization is sufficient. */
bool NetEventLog_Push(NetEventLog *log, NetEvent event);
bool NetEventLog_Peek(const NetEventLog *log, NetEvent *out);
bool NetEventLog_Confirm(NetEventLog *log, uint32_t seq);
int NetEvent_Format(char *out, size_t size, const char *device, const char *boot,
                    const NetEvent *event, uint32_t dropped);

#endif
