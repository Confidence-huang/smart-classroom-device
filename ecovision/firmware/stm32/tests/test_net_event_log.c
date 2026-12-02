/* Exercise queue overflow, retransmission identity, FIFO wrap and the event wire shape. */
#include "net_event_log.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    NetEventLog log = {0};
    NetEvent input = {.kind=NET_EVENT_B1_LOCK,.uptime_ms=123U}, head;
    assert(!NetEventLog_Peek(&log,&head));
    for (unsigned i=0;i<NET_EVENT_CAPACITY;++i) assert(NetEventLog_Push(&log,input));
    assert(NetEventLog_Peek(&log,&head) && head.seq==1U);
    assert(!NetEventLog_Push(&log,input) && log.dropped==1U);
    assert(!NetEventLog_Confirm(&log,2U));
    assert(NetEventLog_Peek(&log,&head) && head.seq==1U); /* Timeout/retry keeps identity. */
    assert(NetEventLog_Confirm(&log,1U));
    assert(NetEventLog_Push(&log,(NetEvent){.kind=NET_EVENT_SENSOR_RECOVER,.value=NET_EVENT_AHT20}));
    for (unsigned seq=2U;seq<=NET_EVENT_CAPACITY;++seq) {
        assert(NetEventLog_Peek(&log,&head) && head.seq==seq);
        assert(NetEventLog_Confirm(&log,seq));
    }
    assert(NetEventLog_Peek(&log,&head) && head.seq==NET_EVENT_CAPACITY+1U);
    assert(head.kind==NET_EVENT_SENSOR_RECOVER);
    char json[256];
    assert(NetEvent_Format(json,sizeof json,"f413","0000000000000000",&head,log.dropped)>0);
    assert(strstr(json,"\"kind\":\"SENSOR_RECOVER\"") && strstr(json,"\"sensor\":\"AHT20\""));
    assert(strstr(json,"\"time_valid\":false,\"ts_utc\":null,\"dropped_total\":1"));
    head=(NetEvent){.kind=NET_EVENT_LOCAL_OUTPUT_CHANGE,.value=5,.led=true,
                    .time_valid=true,.ts_utc=1796191200U,.uptime_ms=42U,.seq=head.seq};
    assert(NetEvent_Format(json,sizeof json,"f413","0000000000000000",&head,0U)>0);
    assert(strstr(json,"\"uptime_ms\":42,\"time_valid\":true,\"ts_utc\":1796191200"));
    assert(strstr(json,"\"fan_level\":5,\"led_out\":1"));
    assert(NetEvent_Format(json,20U,"f413","0000000000000000",&head,0U)==-1);
    assert(NetEventLog_Confirm(&log,head.seq) && !NetEventLog_Peek(&log,&head));
    puts("PASS: offline event FIFO capacity, drops, retry/ACK identity, wrap and timestamp encoding");
    return 0;
}
