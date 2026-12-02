/* A fixed FIFO preserves the head while a QoS 1 publish is awaiting its PUBACK. */
#include "net_event_log.h"
#include <stdio.h>

bool NetEventLog_Push(NetEventLog *log, NetEvent event)
{
    if (log->count == NET_EVENT_CAPACITY) {
        if (log->dropped < UINT32_MAX) ++log->dropped; /* Drop newest, never an in-flight head. */
        return false;
    }
    event.seq = ++log->next_seq;
    log->entries[(log->start + log->count) % NET_EVENT_CAPACITY] = event;
    ++log->count;
    return true;
}

bool NetEventLog_Peek(const NetEventLog *log, NetEvent *out)
{
    if (!log->count) return false;
    *out = log->entries[log->start]; /* Leave the record in place until its matching PUBACK. */
    return true;
}

bool NetEventLog_Confirm(NetEventLog *log, uint32_t seq)
{
    if (!log->count || log->entries[log->start].seq != seq) return false;
    log->start = (uint8_t)((log->start + 1U) % NET_EVENT_CAPACITY);
    --log->count;
    return true;
}

/* Network config and boot RNG already validate the two JSON identifiers. */
int NetEvent_Format(char *out, size_t size, const char *device, const char *boot,
                    const NetEvent *event, uint32_t dropped)
{
    static const char *const kinds[] = {
        "B1_LOCK", "B1_UNLOCK", "SENSOR_FAULT", "SENSOR_RECOVER", "LOCAL_OUTPUT_CHANGE"
    };
    char timestamp[11] = "null"; /* uint32 UTC fits in 10 decimal digits. */
    if (event->time_valid) (void)snprintf(timestamp,sizeof timestamp,"%lu",(unsigned long)event->ts_utc);
    char detail[40] = "";
    if (event->kind == NET_EVENT_LOCAL_OUTPUT_CHANGE) {
        (void)snprintf(detail,sizeof detail,",\"fan_level\":%u,\"led_out\":%u",
                       (unsigned)event->value,event->led ? 1U : 0U);
    } else if (event->kind == NET_EVENT_SENSOR_FAULT || event->kind == NET_EVENT_SENSOR_RECOVER) {
        (void)snprintf(detail,sizeof detail,",\"sensor\":\"%s\"",event->value == NET_EVENT_K230 ? "K230" : "AHT20");
    }
    const int n = snprintf(out,size,
        "{\"v\":\"1.0.0\",\"device_id\":\"%s\",\"boot_id\":\"%s\",\"seq\":%lu,\"kind\":\"%s\","
        "\"uptime_ms\":%lu,\"time_valid\":%s,\"ts_utc\":%s,\"dropped_total\":%lu%s}",
        device,boot,(unsigned long)event->seq,kinds[event->kind],(unsigned long)event->uptime_ms,
        event->time_valid ? "true" : "false",timestamp,(unsigned long)dropped,detail);
    return n >= 0 && (size_t)n < size ? n : -1;
}
