#ifndef APP_NET_H
#define APP_NET_H
#include "main.h"
#include "net_diag.h"  /* Read-only modem and MQTT snapshot for other tasks. */
#include "net_event_log.h"
void AppNet_Run(void *argument);
void AppNet_RxBytes(const uint8_t *data, uint16_t length, uint32_t at);
void AppNet_RxError(UART_HandleTypeDef *uart);
const char *AppNet_State(void);
void AppNet_GetDiag(NetDiagSnapshot *out);
void AppNet_RequestDiagUpload(void); /* Post one request. Only the network task accesses AT. */
/* Local producers enqueue edges only during a confirmed outage. This never writes UART. */
void AppNet_RecordEvent(NetEventKind kind, uint8_t value, bool led);
#endif
