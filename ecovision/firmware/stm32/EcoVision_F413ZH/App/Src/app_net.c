/* EC200U network waits run only in this task; no credential or AT echo logging. */
#include "app_net.h"
#include "app_alert.h"
#include "app_tts.h"
#include "app_uart_dma.h"
#include "net_codec.h"
#include "net_command.h"
#include "net_diag_upload.h"
#include "net_publish.h"
#include "net_recovery.h"
#include "app_log.h"
#include "app_environment.h"
#include "app_vision.h"
#include "app_fan.h"
#include "app_led.h"
#include "app_control.h"
#include "app_ac_demo.h"
#include "cmsis_os.h"
#include "FreeRTOS.h"
#include "task.h"       /* Copy the LCD snapshot under the same lock as the writer. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

extern UART_HandleTypeDef huart6;
enum {RX_CAP=4096, COMMAND_QUEUE=4, COMMAND_CACHE=32};
static volatile uint16_t head,tail;
static volatile bool rx_fault;
static volatile uint32_t received_bytes;
static volatile uint32_t receive_arm_failures,receive_errors,last_receive_error;
static uint8_t ring[RX_CAP];
static NetAtParser parser;
static NetConfig config;
static char command_buffer[640],payload[1501],topic[96],boot[33];
static char pdp_profile[384];
static const char * volatile state="INIT";
static uint16_t message_id;
static uint32_t sequence,status_sequence,utc_base,utc_tick;
static bool clock_valid;
static char matched_line[512];
static char command_topic[55],ack_topic[55];
static bool receive_commands,command_subscribed;
static uint32_t subscription_utc;
static bool modem_at_ready,tts_playing;
static uint32_t tts_started_at;
static TtsDispatch tts_pending;
static uint32_t tts_clip, tts_clip_start;
static bool tts_trace_active; /* Diagnostic correlation only. UART ownership stays here. */
/* Optional AT diagnostics wait for confirmed publish and speech boundaries. */
static bool diag_publish_idle,diag_tts_busy,diag_reply_pending;
static uint32_t diag_sample_tick;
static unsigned qeng_rejections;
static bool diag_try_csq;
static NetDiagSnapshot diag={.qeng_supported=true,.csq_rssi=NET_DIAG_CSQ_UNKNOWN};
static NetDiagSnapshot diag_sample; /* Parse outside the critical section and off the task stack. */
enum { DIAG_TIMEOUT_MS=500U, UPLOAD_QUEUE_MS=180000U };
static NetDiagEndpoint diag_endpoint;
static NetDiagTimeline diag_timeline;
static NetDiagSettingsTrial diag_settings={.active={.interval_ms=12000U}};
static NetUploadState upload_state;
static uint32_t upload_requested_at;
static char http_request[1536];                         /* Includes a private header; never log it. */
static char http_body[NET_DIAG_UPLOAD_BODY_MAX+1U];      /* Only the compact configuration is read. */

/* Relative to each attempt, including its backoff. Last telemetry ACK survives retries. */
static uint32_t reconnect_t0;
static const char *timeline_reason="BOOT";
static bool first_puback,first_cmd_applied,working_in_session;
/* Static FIFO is shared with local producer tasks. Only this task can confirm its head. */
static NetEventLog offline_events;
static NetEvent event_to_publish;
static bool recording_outage,event_clock_valid,event_retry_pending;
static uint32_t event_retry_tick;
enum { EVENT_CLOCK_MAX_AGE_MS=86400000U, EVENT_RETRY_MS=30000U, EVENT_IDLE_MS=4000U };
static uint8_t working_prev_fan;
static bool working_prev_led;

/* Queue modem deliveries independently of AT replies; the network task owns both. */
typedef struct {
 NetCommand command;
 NetCommandParse parsed;
 uint32_t utc,tick,tts_at_receive;
} ReceivedCommand;
static ReceivedCommand inbox[COMMAND_QUEUE],working;
static unsigned inbox_start,inbox_size;
static bool awaiting_output;

/* Cache successful applications and attempted IR sends so duplicates never repeat an action. */
typedef struct {
 ReceivedCommand received;
 ControlOutput output;
 const char *reason;
} AppliedCommand;
static AppliedCommand applied_cache[COMMAND_CACHE];
static unsigned reserved_cache;

static uint32_t utc_now(void);

static void receive_command(char *line) {
 if(!command_subscribed)return;
 char *json=Net_CommandUrc(line,command_topic);
 if(!json)return;
 if(inbox_size==COMMAND_QUEUE){AppLog_Printf("[NET] command inbox full\r\n");return;}

 ReceivedCommand *item=&inbox[(inbox_start+inbox_size)%COMMAND_QUEUE];
 item->parsed=Net_ParseCommand(json,&item->command);
 /* Reply only to this device and a command id that can safely be correlated. */
 if(strcmp(item->command.device,config.device)!=0 || !Net_CommandId(item->command.id))return;
 item->utc=clock_valid?utc_now():0;
 item->tick=HAL_GetTick();
 item->tts_at_receive=tts_trace_active?tts_clip:0U;
 inbox_size++;
}

static bool at_error(const char *line) {
 return !strcmp(line,"ERROR") || !strncmp(line,"+CME ERROR",10) || !strncmp(line,"+CMS ERROR",10);
}

/* Record one completion per started clip. A timeout is distinct from a modem completion URC. */
static void finish_tts_trace(const char *reason) {
 if(!tts_trace_active)return;
 const uint32_t now=HAL_GetTick();
 tts_trace_active=false;
 AppLog_Printf("[TTS_TL] event=END clip=%lu tick_ms=%lu elapsed_ms=%lu reason=%s\r\n",
               (unsigned long)tts_clip,(unsigned long)now,(unsigned long)(now-tts_clip_start),reason);
}

/* Preserve complete and partial downlink frames between ordinary AT commands. */
static bool drain_online_uart(void) {
 if(rx_fault)return false;
 while(tail!=head && !rx_fault) {
  uint8_t byte=ring[tail];__DMB();tail=(uint16_t)((tail+1U)%RX_CAP);
  NetAtEvent event=NetAt_Feed(&parser,byte);
  if(event==NET_AT_DROPPED)return false;
  if(event!=NET_AT_LINE)continue;
  if(!strncmp(parser.line,"+QMTSTAT:",9))return false;
  if(!strncmp(parser.line,"+QTTS:",6)){tts_playing=false;diag_tts_busy=false;finish_tts_trace("URC");continue;}
  /* A timed-out RF query still owns its eventual final result. */
  if(diag_reply_pending && (!strcmp(parser.line,"OK") || at_error(parser.line))) {
   diag_reply_pending=false;
   continue;
  }
  receive_command(parser.line);
 }
 return !rx_fault;
}

const char *AppNet_State(void){return state;}
static void stage(const char *value){state=value;AppLog_Printf("[NET] state=%s\r\n",value);}

/* --- Share an atomic view of the link with the LCD --- */
void AppNet_GetDiag(NetDiagSnapshot *out) {
 taskENTER_CRITICAL();
 *out=diag;
 out->upload=upload_state;
 taskEXIT_CRITICAL();
}

void AppNet_RequestDiagUpload(void) {
 const uint32_t now=HAL_GetTick();
 taskENTER_CRITICAL();
 if(upload_state!=NET_UPLOAD_WAIT) {
  upload_requested_at=now;
  upload_state=NET_UPLOAD_WAIT;
 }
 taskEXIT_CRITICAL();
}

/* Capture event time at occurrence, using the most recent trusted UTC across reconnects. */
void AppNet_RecordEvent(NetEventKind kind, uint8_t value, bool led) {
 const uint32_t now=HAL_GetTick();
 taskENTER_CRITICAL();
 if(recording_outage) {
  const uint32_t age=now-utc_tick;
  const bool trusted=event_clock_valid && age<EVENT_CLOCK_MAX_AGE_MS;
  (void)NetEventLog_Push(&offline_events,(NetEvent){
   .kind=kind,.value=value,.led=led,.uptime_ms=now,.time_valid=trusted,
   .ts_utc=trusted?utc_base+age/1000U:0U
  });
 }
 taskEXIT_CRITICAL();
}

static void timeline(const char *event,uint32_t at) {
 NetDiag_AddMilestone(&diag_timeline,timeline_reason,event,at-reconnect_t0);
 AppLog_Printf("[NET_TL] reason=%s event=%s dt_ms=%lu\r\n",
               timeline_reason,event,(unsigned long)(at-reconnect_t0));
}

static void arm(void){if(!AppUartDma_Start(&huart6)){receive_arm_failures++;rx_fault=true;}}
/* Feed the existing AT/MQTT queue in batches while its task owns parsing. */
void AppNet_RxBytes(const uint8_t *data,uint16_t length,uint32_t at) {
 (void)at;
 received_bytes+=length;
 for(uint16_t i=0;i<length && !rx_fault;i++) {
  const uint16_t next=(uint16_t)((head+1U)%RX_CAP);
  if(next==tail){rx_fault=true;return;}
  ring[head]=data[i];__DMB();head=next;
 }
}
void AppNet_RxError(UART_HandleTypeDef *uart){if(uart==&huart6){last_receive_error=uart->ErrorCode;receive_errors++;rx_fault=true;}}
static void discard(void) {
 AppUartDma_Stop(&huart6);
 tail=head;rx_fault=false;
 memset(&parser,0,sizeof parser);
 arm();
}
/* Long normal modem waits keep reporting progress to the existing monitor. */
static void network_delay(uint32_t ticks) {
 while(ticks) {
  const uint32_t slice=ticks>500U?500U:ticks;
  AppHealth_Beat(HEALTH_NETWORK);
  osDelay(slice);
  ticks-=slice;
 }
}
static bool transmit_bounded(const void *p,size_t n,uint32_t timeout) {
 return n<=65535U && HAL_UART_Transmit(&huart6,(uint8_t *)p,(uint16_t)n,timeout)==HAL_OK;
}
static bool transmit(const void *p,size_t n) {
 return transmit_bounded(p,n,600U);
}
typedef enum { AT_STANDARD, AT_DIAGNOSTIC, AT_SYNC_AFTER_DIAG, AT_TTS_START, AT_HTTP_BODY } AtTransaction;

/* A text result is accepted only together with final OK; asynchronous MQTT URCs
 * may precede or follow OK. RF queries and the recovery fence have ordered replies. */
static int transact(const char *command,const char *expected,uint32_t timeout,AtTransaction kind) {
 const uint32_t started=HAL_GetTick();
 uint32_t received_before=received_bytes;
 const bool diagnostic=kind==AT_DIAGNOSTIC;
 bool ok=false,match=expected==NULL,link_lost=false;
 bool prompt=expected && !strcmp(expected,">");
 if(command) {
  if(command_subscribed || diagnostic) {
   if(!drain_online_uart())return -5;
  } else discard();
  if(diagnostic) {
   /* Diagnostic literals include CR. Bound TX and RX with one 500 ms budget. */
   if(HAL_GetTick()-started>=timeout-20U)return -6;
   diag_reply_pending=true;
   if(!transmit_bounded(command,strlen(command),20U))return -4;
  } else {
   /* Arm after draining old URCs, so a previous clip cannot clear the new flight. */
   if(kind==AT_TTS_START) {
    finish_tts_trace("REPLACED");
    diag_tts_busy=true;
    if(++tts_clip==0U)++tts_clip;
    tts_trace_active=true;tts_clip_start=HAL_GetTick();
    AppLog_Printf("[TTS_TL] event=START clip=%lu tick_ms=%lu tag=%s\r\n",
                  (unsigned long)tts_clip,(unsigned long)tts_clip_start,tts_pending.tag);
   }
   if(!transmit(command,strlen(command))||!transmit("\r",1))return -4;
  }
 }
 matched_line[0]=0;const uint32_t start=diagnostic?started:HAL_GetTick();
 while((uint32_t)(HAL_GetTick()-start)<timeout) {
  if(rx_fault){discard();return -3;}
  while(tail!=head && !rx_fault && (!diagnostic || HAL_GetTick()-start<timeout)) {
   uint8_t byte=ring[tail];__DMB();tail=(uint16_t)((tail+1U)%RX_CAP);
   NetAtEvent event=NetAt_Feed(&parser,byte);
   if(event==NET_AT_DROPPED)return -3;
   if(event==NET_AT_PROMPT && prompt)return 0;
   if(event!=NET_AT_LINE)continue;
   if(!strncmp(parser.line,"+QMTRECV:",9)) {
    receive_command(parser.line);
    continue;
   }
   if(!strncmp(parser.line,"+QTTS:",6)) {
    tts_playing=false;diag_tts_busy=false;
    finish_tts_trace("URC");
    continue;
   }
   const char *line=parser.line;
   if(kind==AT_HTTP_BODY && line[0]=='{') {
    if(http_body[0] || strlen(line)>NET_DIAG_UPLOAD_BODY_MAX)return -3;
    memcpy(http_body,line,strlen(line)+1U);
    continue;
   }
   if(!strncmp(line,"+QMTSTAT:",9)) {
    if(!diagnostic){AppLog_Printf("[NET] modem result=%s\r\n",line);return -5;}
    link_lost=true; /* Finish draining the RF reply before reporting the asynchronous loss. */
    continue;
   }
   const bool rejected=at_error(line);
   if(rejected || !strcmp(line,"OK")) {
    if(kind==AT_SYNC_AFTER_DIAG && !match)continue; /* Discard any late RF final result. */
    if(diagnostic) {
     diag_reply_pending=false;
     if(link_lost)return -5;
     if(!rejected)return match?0:-6; /* Bare OK is a malformed query reply. */
     /* Generic ERROR is the fallback on modem revisions without extended error text. */
     return (!strcmp(line,"ERROR") || !strcmp(line,"+CME ERROR: 4") ||
             !strcmp(line,"+CME ERROR: operation not supported"))?-1:-6;
    }
    if(rejected){AppLog_Printf("[NET] modem result=%s\r\n",line);return -1;}
    ok=true;
   }
   if(expected && strncmp(line,expected,strlen(expected))==0) {
    match=true;(void)snprintf(matched_line,sizeof matched_line,"%s",line);
    if(!strcmp(expected,"CONNECT"))return 0;
   }
   if(ok && match && !prompt)return 0;
  }
  if(diagnostic && HAL_GetTick()-start>=timeout)break;
  network_delay(diagnostic?1U:2U);
 }
 if(diagnostic)return link_lost?-5:-2; /* Report RF availability without dumping modem replies. */
 AppLog_Printf("[NET] timeout expect=%s ok=%u match=%u rx=%lu SR=%lx CR1=%lx err=%lx used=%u drop=%u\r\n",expected?expected:"OK",ok?1U:0U,match?1U:0U,(unsigned long)(received_bytes-received_before),(unsigned long)huart6.Instance->SR,(unsigned long)huart6.Instance->CR1,(unsigned long)huart6.ErrorCode,(unsigned)parser.used,parser.dropping?1U:0U);
 AppLog_Printf("[NET] UART baud=%lu brr=%lx CR3=%lx RxState=%lx RxCount=%u irq=%u arm_fail=%lu errors=%lu last_err=%lx\r\n",(unsigned long)huart6.Init.BaudRate,(unsigned long)huart6.Instance->BRR,(unsigned long)huart6.Instance->CR3,(unsigned long)huart6.RxState,(unsigned)huart6.RxXferCount,(unsigned)NVIC_GetEnableIRQ(USART6_IRQn),(unsigned long)receive_arm_failures,(unsigned long)receive_errors,(unsigned long)last_receive_error);
 return -2;
}
static int transaction(const char *command,const char *expected,uint32_t timeout) {
 return transact(command,expected,timeout,AT_STANDARD);
}

static void check_diag_settings(uint32_t now,bool attempted,bool healthy) {
 if(NetDiag_CheckSettings(&diag_settings,now,attempted,healthy))
  AppLog_Printf("[NET_DIAG] config rollback active=%lu\n",(unsigned long)diag_settings.active.version);
}

/* --- Sample RF only when the network task owns a confirmed idle AT channel --- */
static bool sample_diag(uint32_t until) {
 const uint32_t now=HAL_GetTick();
 check_diag_settings(now,false,false);
 if(!modem_at_ready || !diag_publish_idle || tts_playing || diag_tts_busy || diag_reply_pending ||
    parser.used || parser.dropping || (int32_t)(until-now)<DIAG_TIMEOUT_MS ||
    now-diag_sample_tick<diag_settings.active.interval_ms)return true;

 diag_sample_tick=now;
 diag_sample=diag; /* The network task is the sole writer. */
 bool parsed;
 if(!diag.qeng_supported || diag_try_csq) {
  const int result=transact("AT+CSQ\r","+CSQ:",DIAG_TIMEOUT_MS,AT_DIAGNOSTIC);
  parsed=NetDiag_ParseCsq(result==0?matched_line:NULL,&diag_sample);
  check_diag_settings(HAL_GetTick(),true,parsed);
  if(result==-5)return false;
  diag_try_csq=false; /* With QENG available, return to LTE sampling on the next slot. */
 } else {
  const int result=transact("AT+QENG=\"servingcell\"\r","+QENG:",DIAG_TIMEOUT_MS,AT_DIAGNOSTIC);
  parsed=result==0 && NetDiag_ParseServingCell(matched_line,&diag_sample);
  check_diag_settings(HAL_GetTick(),true,parsed);
  if(result==-5)return false;
  if(!parsed) { /* Only a valid serving-cell reply may override CEREG registration. */
   diag_sample.lte_registered=diag.lte_registered;
   diag_sample.signal_valid=false;
  }
  qeng_rejections=result==-1?qeng_rejections+1U:0U; /* A timeout or invalid LTE data is not an AT rejection. */
  if(qeng_rejections>=2U)diag_sample.qeng_supported=false;
  diag_try_csq=!diag_sample.signal_valid;
  if(diag_sample.signal_valid)diag_sample.csq_rssi=NET_DIAG_CSQ_UNKNOWN;
 }

 taskENTER_CRITICAL();
 diag=diag_sample;
 taskEXIT_CRITICAL();
 return true;
}

static bool simple(const char *cmd){return transaction(cmd,NULL,5000U)==0;}
static bool configure_at_rate(uint32_t baud) {
 AppUartDma_Stop(&huart6);huart6.Init.BaudRate=baud;
 if(HAL_UART_Init(&huart6)!=HAL_OK) {
  AppLog_Printf("[NET] UART reconfigure failed baud=%lu\r\n",(unsigned long)baud);return false;
 }
 return true;
}
static void configure_at(void *context,uint32_t baud) {
 (void)context;(void)configure_at_rate(baud);
}
static int probe_at(void *context,uint32_t baud) {
 (void)context;if(!configure_at_rate(baud))return -4;
 uint32_t before=received_bytes;
 /* After an unfinished diagnostic, a bare OK could still belong to that query. */
 int result=diag_reply_pending?transact("AT+CMEE?","+CMEE:",1800U,AT_SYNC_AFTER_DIAG):
                               transaction("AT",NULL,1800U);
 if(result==-2 && baud==115200U) {
  /* If MCU reset occurred mid-QMTPUBEX '>' data prompt, send ESC (0x1B) to abort prompt. */
  static const uint8_t esc_abort[2]={0x1BU,'\r'};
  (void)transmit(esc_abort,sizeof esc_abort);
  network_delay(120U);
  result=diag_reply_pending?transact("AT+CMEE?","+CMEE:",1800U,AT_SYNC_AFTER_DIAG):
                            transaction("AT",NULL,1800U);
 }
 if(result==0)diag_reply_pending=false;
 AppLog_Printf("[NET] AT probe baud=%lu result=%d rx_bytes=%lu rx_pin=%u\r\n",(unsigned long)baud,result,(unsigned long)(received_bytes-before),(unsigned)HAL_GPIO_ReadPin(GPIOG,GPIO_PIN_9));
 return result;
}
static bool escape_initial_ppp(void *context) {
 (void)context;
 /* Compatibility with the original MicroPython PPP entry is startup-only. */
 network_delay(1200U);(void)transmit("+++",3);network_delay(1500U);
 int result=transaction("AT",NULL,1800U);
 AppLog_Printf("[NET] initial guarded data-mode escape result=%d\r\n",result);
 if(!result){(void)transaction("ATH",NULL,3000U);return true;}
 return false;
}
static bool find_at(void) {
 static NetAtLink link={false,115200U};
 const NetRecoveryIo io={NULL,probe_at,escape_initial_ppp,configure_at};
 return Net_FindAt(&link,&io);
}
static bool wait_result(const char *cmd,const char *prefix,size_t count,uint32_t timeout,int *v) {
 return transaction(cmd,prefix,timeout)==0 && Net_Result(matched_line,prefix,v,count);
}

/* HTTPS uses SSL context 1; context 0 and the active MQTT socket remain owned by MQTT. */
static bool configure_http(void) {
 static const char *const settings[]={
  "AT+QSSLCFG=\"sslversion\",1,3","AT+QSSLCFG=\"seclevel\",1,1",
  "AT+QSSLCFG=\"cacert\",1,\"UFS:ev-http-ca.pem\"","AT+QSSLCFG=\"sni\",1,1",
  "AT+QSSLCFG=\"ignorelocaltime\",1,0","AT+QSSLCFG=\"ignoreinvalidcertsign\",1,0",
  "AT+QSSLCFG=\"ignorecertitem\",1,0","AT+QHTTPCFG=\"contextid\",1",
  "AT+QHTTPCFG=\"sslctxid\",1","AT+QHTTPCFG=\"requestheader\",1","AT+QHTTPCFG=\"responseheader\",0"
 };
 for(unsigned i=0;i<sizeof settings/sizeof settings[0];i++) {
  if(transaction(settings[i],NULL,600U))return false; /* Fail closed on unsupported validation settings. */
 }
 return true;
}

static bool send_diag_report(void) {
 EnvironmentSnapshot env;AppEnvironment_GetSnapshot(&env);
 EvVision vis;AppVision_GetSnapshot(&vis);
 int body=NetDiag_Report(payload,sizeof payload,config.device,boot,AppAlert_ResetReason(),HAL_GetTick(),
                         env.aht20_errors,vis.errors,diag_settings.active.version,diag_settings.newest_version,&diag_timeline);
 if(body<0)return false;
 const int bytes=NetDiag_HttpRequest(http_request,sizeof http_request,&diag_endpoint,config.device,payload,(size_t)body);
 if(bytes<0 || !configure_http())return false;

 /* The module accepts exactly the declared data-mode length; no trailing CR is transmitted. */
 const int url=snprintf(payload,sizeof payload,"https://%s" NET_DIAG_HTTP_PATH,diag_endpoint.host);
 (void)snprintf(command_buffer,sizeof command_buffer,"AT+QHTTPURL=%d,2",url);
 if(transaction(command_buffer,"CONNECT",2500U) || !transmit(payload,(size_t)url) ||
    transaction(NULL,NULL,2500U))return false;
 (void)snprintf(command_buffer,sizeof command_buffer,"AT+QHTTPPOST=%d,2,4",bytes);
 if(transaction(command_buffer,"CONNECT",4500U) || !transmit(http_request,(size_t)bytes) ||
    transaction(NULL,"+QHTTPPOST:",4800U))return false;

 int result[3]={0,0,-1};
 if(!Net_Result(matched_line,"+QHTTPPOST:",result,3U) &&
    !Net_Result(matched_line,"+QHTTPPOST:",result,2U))return false;
 if(result[0]!=0 || (result[1]!=200 && result[1]!=204))return false;
 if(result[1]==204)return true;

 /* The report was accepted. A malformed or stale settings offer never changes the active values. */
 http_body[0]=0;
 int read_result=-1;
 if(result[2]>NET_DIAG_UPLOAD_BODY_MAX ||
    transact("AT+QHTTPREAD=2","+QHTTPREAD:",2800U,AT_HTTP_BODY) ||
    !Net_Result(matched_line,"+QHTTPREAD:",&read_result,1U) || read_result!=0)return false;
 if(!http_body[0] || (result[2]>=0 && strlen(http_body)!=(size_t)result[2]) ||
    !NetDiag_TrySettings(&diag_settings,http_body,HAL_GetTick())) {
  AppLog_Printf("[NET_DIAG] configuration offer ignored\n");
 } else {
  AppLog_Printf("[NET_DIAG] configuration trial version=%lu\n",(unsigned long)diag_settings.active.version);
 }
 return true;
}

static bool service_diag_upload(bool internet_ready) {
 const uint32_t now=HAL_GetTick();
 taskENTER_CRITICAL();
 if(upload_state==NET_UPLOAD_WAIT && (!diag_endpoint.host[0] || now-upload_requested_at>=UPLOAD_QUEUE_MS))
  upload_state=NET_UPLOAD_FAIL;
 const bool requested=upload_state==NET_UPLOAD_WAIT;
 taskEXIT_CRITICAL();
 if(!requested || !internet_ready || !modem_at_ready || !diag_publish_idle ||
    tts_playing || diag_tts_busy || diag_reply_pending || parser.used || parser.dropping)return true;

 const bool accepted=send_diag_report();
 memset(http_request,0,sizeof http_request);
 taskENTER_CRITICAL();
 upload_state=accepted?NET_UPLOAD_OK:NET_UPLOAD_FAIL;
 taskEXIT_CRITICAL();
 AppLog_Printf("[NET_DIAG] upload=%s\n",accepted?"OK":"FAIL");
 if(accepted)return true;

 /* After an HTTP timeout, let a two-second data prompt expire before sending an AT fence. */
 network_delay(2300U);
 (void)transaction("AT+QHTTPSTOP",NULL,1000U);
 return transact("AT+CSQ","+CSQ:",1200U,AT_SYNC_AFTER_DIAG)==0;
}

static bool random_id(void) {
 __HAL_RCC_RNG_CLK_ENABLE();RNG->CR=RNG_CR_RNGEN;
 for(unsigned i=0;i<4;i++) {
  uint32_t start=HAL_GetTick();while(!(RNG->SR&RNG_SR_DRDY)) {
   if(HAL_GetTick()-start>=100U || (RNG->SR&(RNG_SR_CECS|RNG_SR_SECS)))return false;
   network_delay(1U);
  }
  uint32_t v=RNG->DR;(void)snprintf(boot+i*8,9,"%08lx",(unsigned long)v);
 }
 return true;
}
static bool sync_clock(void) {
 uint32_t epoch=0;
 bool trusted=transaction("AT+QLTS=2","+QLTS:",5000U)==0 && Net_ClockUTC(matched_line,&epoch);
 if(!trusted) {
  if(transaction("AT+QNTP=1,\"pool.ntp.org\"","+QNTP:",65000U)||strncmp(matched_line,"+QNTP: 0,",9))return false;
  if(transaction("AT+CCLK?","+CCLK:",5000U)||!Net_ClockUTC(matched_line,&epoch))return false;
 }
 taskENTER_CRITICAL();
 utc_base=epoch;utc_tick=HAL_GetTick();clock_valid=true;event_clock_valid=true;
 taskEXIT_CRITICAL();
 AppLog_Printf("[NET] trusted_utc=%lu source=%s\r\n",(unsigned long)epoch,trusted?"NETWORK_NITZ":"NTP");return true;
}
static uint32_t utc_now(void){return utc_base+(uint32_t)(HAL_GetTick()-utc_tick)/1000U;}
typedef struct { uint32_t prompt_ms, ack_ms; } PublishWait;

static int begin_publish(void *context,const char *name,uint16_t id,bool retain,size_t length) {
 const PublishWait *wait=context;
 int n=snprintf(command_buffer,sizeof command_buffer,"AT+QMTPUBEX=0,%u,1,%u,\"%s\",%u",id,retain?1U:0U,name,(unsigned)length);
 if(n<0 || (size_t)n>=sizeof command_buffer)return -4;
 return transaction(command_buffer,">",wait?wait->prompt_ms:10000U);
}
static bool write_publish_payload(void *context,const char *data,size_t length) {
 (void)context;return transmit(data,length);
}
static bool finish_publish(void *context,uint16_t id) {
 const PublishWait *wait=context;
 int v[3]={-1,-1,-1};bool ack=wait_result(NULL,"+QMTPUBEX:",3,wait?wait->ack_ms:20000U,v);
 if(!ack||v[0]!=0||v[1]!=id||v[2]!=0){AppLog_Printf("[NET] PUBACK failed matched=%u result=%d,%d,%d expected_id=%u\r\n",ack?1U:0U,v[0],v[1],v[2],id);return false;}
 return true;
}
static bool publish_with_wait(const char *name,const char *data,bool retain,PublishWait *wait) {
 if(++message_id==0)message_id=1;
 const NetPublishIo io={wait,begin_publish,write_publish_payload,finish_publish};
 bool missing_prompt=false;
 diag_publish_idle=false; /* Keep optional RF queries out of a failed or incomplete publish. */
 bool result=Net_PublishFixed(&io,name,data,message_id,retain,&missing_prompt);
 diag_publish_idle=result;
 if(missing_prompt)AppLog_Printf("[NET] missing prompt; completed declared payload once; matching PUBACK=%u id=%u\r\n",result?1U:0U,message_id);
 return result;
}
static bool publish(const char *name,const char *data,bool retain) {
 return publish_with_wait(name,data,retain,NULL);
}

/* Send one record inside a fresh telemetry slot. A failed ACK leaves the head untouched. */
static bool publish_offline_event(uint32_t until) {
 const uint32_t now=HAL_GetTick();
 if(!first_puback || tts_playing || diag_tts_busy || !diag_publish_idle ||
    !modem_at_ready || diag_reply_pending || parser.used || parser.dropping ||
    (int32_t)(until-now)<EVENT_IDLE_MS || (event_retry_pending && now-event_retry_tick<EVENT_RETRY_MS))return true;

 taskENTER_CRITICAL();
 const bool ready=NetEventLog_Peek(&offline_events,&event_to_publish);
 const uint32_t dropped=offline_events.dropped;
 taskEXIT_CRITICAL();
 if(!ready)return true;
 if(NetEvent_Format(payload,sizeof payload,config.device,boot,&event_to_publish,dropped)<0)return true;

 (void)snprintf(topic,sizeof topic,"ecovision/%s/events",config.device);
 PublishWait wait={750U,900U}; /* Reserve the longer waits for live telemetry and commands. */
 if(!publish_with_wait(topic,payload,false,&wait)) {
  event_retry_pending=true;event_retry_tick=HAL_GetTick();
  AppLog_Printf("[NET_EVENT] retry seq=%lu\r\n",(unsigned long)event_to_publish.seq);
  return false; /* Existing recovery resynchronizes a possibly incomplete MQTT transaction. */
 }
 taskENTER_CRITICAL();
 (void)NetEventLog_Confirm(&offline_events,event_to_publish.seq);
 taskEXIT_CRITICAL();
 event_retry_pending=false;
 AppLog_Printf("[NET_EVENT] PUBACK seq=%lu dropped=%lu\r\n",
               (unsigned long)event_to_publish.seq,(unsigned long)dropped);
 return true;
}
static bool publish_ack(const ReceivedCommand *item, const ControlOutput *output,
                        const char *reason) {
 if(item->command.ac_version) {
  const char *status=!strcmp(reason,"OK")?"AC_ACCEPTED":!strcmp(reason,"AC_UNCONFIRMED")?"AC_UNKNOWN":"REJECTED";
  char received_at[16]="null";
  if(item->utc)(void)snprintf(received_at,sizeof received_at,"%lu",(unsigned long)item->utc);
  char ac_temp_field[24]="";
  if(!item->command.ac_mode_version || item->command.ac_temp_c>=0) {
   (void)snprintf(ac_temp_field,sizeof ac_temp_field,",\"ac_temp_c\":%u",
                  item->command.ac_temp_c<0?0U:(unsigned)item->command.ac_temp_c);
  }
  char ac_mode_field[24]="";
  if(item->command.ac_mode_version && (item->command.ac_mode==1U || item->command.ac_mode==2U)) {
   (void)snprintf(ac_mode_field,sizeof ac_mode_field,",\"ac_mode\":\"%s\"",
                  item->command.ac_mode==2U?"HEAT":"COOL");
  }
  int size=snprintf(payload,sizeof payload,
    "{\"v\":\"%s\",\"device_id\":\"%s\",\"boot_id\":\"%s\",\"cmd_id\":\"%s\","
    "\"status\":\"%s\",\"reason\":\"%s\",\"received_at\":%s,\"uptime_ms\":%lu,"
    "\"control_epoch\":%lu%s%s}",
    item->command.ac_mode_version?NET_WIRE_AC_MODE:NET_WIRE_AC_DEMO,config.device,boot,item->command.id,status,reason,received_at,
    (unsigned long)item->tick,(unsigned long)output->control_epoch,
    ac_temp_field,ac_mode_field);
  return size>0 && (size_t)size<sizeof payload && publish(ack_topic,payload,false);
 }
 /* Correlate with the request schema, even on an upgraded board serving a legacy client. */
 bool fan_levels_version=item->command.fan_levels_version;
 char level[20]="";
 if(fan_levels_version)(void)snprintf(level,sizeof level,",\"fan_level\":%u",(unsigned)output->fan_level);
 char received_at[16]="null";
 if(item->utc)(void)snprintf(received_at,sizeof received_at,"%lu",(unsigned long)item->utc);
 int size=snprintf(payload,sizeof payload,
  "{\"v\":\"%s\",\"device_id\":\"%s\",\"boot_id\":\"%s\",\"cmd_id\":\"%s\","
  "\"status\":\"%s\",\"reason\":\"%s\",\"received_at\":%s,\"uptime_ms\":%lu,"
  "\"control_epoch\":%lu,\"mode\":\"%s\",\"fan_out\":%u%s,\"led_out\":%u,\"hold_remaining_s\":%u}",
  fan_levels_version?NET_WIRE_FAN_LEVELS:NET_WIRE_BASE,config.device,boot,item->command.id,strcmp(reason,"OK")==0?"APPLIED":"REJECTED",
  reason,received_at,(unsigned long)item->tick,(unsigned long)output->control_epoch,
  Control_ModeName(output->mode),output->fan_level?1U:0U,level,output->led?1U:0U,(unsigned)output->hold_remaining_s);
 if(size<0 || (size_t)size>=sizeof payload)return false;
 bool sent=publish(ack_topic,payload,false);
 AppLog_Printf("[NET] command ACK reason=%s puback=%u\r\n",reason,sent?1U:0U);
 return sent;
}

static bool service_tts(void) {
 if(!modem_at_ready)return true;
 uint32_t now=HAL_GetTick();
 if(tts_playing && (uint32_t)(now-tts_started_at)>=10000U)tts_playing=false;
 if(tts_trace_active && now-tts_clip_start>=10000U)finish_tts_trace("NO_URC");
 if(!AppTts_PollDispatch(tts_playing,&tts_pending))return true;
 if(tts_pending.interrupt && tts_playing) {
  int stop_res=transaction("AT+QTTS=0",NULL,800U);
  if(stop_res==-5)return false;
  if(stop_res==0){diag_tts_busy=false;finish_tts_trace("STOPPED");}
  tts_playing=false;
  network_delay(40U);
 }
 bool prev_tts_busy=diag_tts_busy;
 /* A missing final result still leaves speech possibly in flight. */
 int res=transact(tts_pending.command,NULL,1800U,AT_TTS_START);
 if(res==-1) {
  finish_tts_trace("REJECTED");
  int stop_res=transaction("AT+QTTS=0",NULL,800U);
  if(stop_res==-5)return false;
  prev_tts_busy=stop_res==0?false:prev_tts_busy && diag_tts_busy;
  tts_playing=false;
  network_delay(50U);
  res=transact(tts_pending.command,NULL,1800U,AT_TTS_START);
 }
 if(res==0) {
  tts_playing=diag_tts_busy; /* A completion URC can arrive before the final OK. */
  tts_started_at=HAL_GetTick();
  AppLog_Printf("[TTS] speak=%s\r\n",tts_pending.tag);
 } else if(res==-5) {
  return false;
 } else {
  finish_tts_trace(res==-1?"REJECTED":"START_FAILED");
  if(res==-1)diag_tts_busy=prev_tts_busy; /* Explicit rejection did not start new speech. */
  if(res<=-2)modem_at_ready=false;
  AppLog_Printf("[TTS] skipped=%s res=%d\r\n",tts_pending.tag,res);
 }
 return true;
}

static bool finish_command(bool *refresh) {
 ControlReply reply;
 if(!AppControl_TakeReply(&reply))return true;
 awaiting_output=false;
 const char *reason="LOCAL_LOCKED";
 if(reply.result==CONTROL_APPLIED || reply.result==CONTROL_AC_ACCEPTED)reason="OK";
 else if(reply.result==CONTROL_AC_REJECTED)reason="AC_MODULE_REJECTED";
 else if(reply.result==CONTROL_AC_UNKNOWN)reason="AC_UNCONFIRMED";
 else if(reply.result==CONTROL_EXPIRED)reason="EXPIRED";
 else if(reply.result==CONTROL_EPOCH_MISMATCH)reason="EPOCH_MISMATCH";
 if(reply.result==CONTROL_APPLIED || reply.result==CONTROL_AC_ACCEPTED ||
    reply.result==CONTROL_AC_REJECTED || reply.result==CONTROL_AC_UNKNOWN) {
  applied_cache[reserved_cache]=(AppliedCommand){working,reply.output,reason};
  *refresh=true;
 }
 if(reply.result==CONTROL_APPLIED) {
  TtsActionRequest tts={0};
  if(working.command.hold_s==0U) {
   tts.type=TTS_ACT_REMOTE_AUTO;
  } else {
   tts.type=TTS_ACT_REMOTE_FAN_LED;
   tts.value=reply.output.fan_level;
   tts.aux=reply.output.led?1U:0U;
   tts.prev_val=working_prev_fan;
   tts.prev_aux=working_prev_led?1U:0U;
  }
  AppTts_SpeakAction(&tts,true);
 } else if(reply.result==CONTROL_AC_ACCEPTED) {
  /* Like the panel, announce transmitter acceptance without claiming an F103 response. */
  TtsActionRequest tts={.type=TTS_ACT_AC_SENT};
  AppTts_SpeakAction(&tts,true);
 } else if(reply.result==CONTROL_AC_REJECTED || reply.result==CONTROL_AC_UNKNOWN) {
  TtsActionRequest tts={.type=reply.result==CONTROL_AC_UNKNOWN ? TTS_ACT_AC_UNCONFIRMED : TTS_ACT_AC_UNAVAILABLE};
  AppTts_SpeakAction(&tts,true);
 } else if(reply.result==CONTROL_LOCAL_LOCKED) {
  TtsActionRequest tts={
   .type=(reply.output.mode==CONTROL_LOCAL_OFF)?TTS_ACT_IR_LOCKED:TTS_ACT_VACANT_LOCKED
  };
  AppTts_SpeakAction(&tts,true);
 }
 const uint32_t ack_start=HAL_GetTick(),tts_at_ack=tts_trace_active?tts_clip:0U;
 const bool sent=publish_ack(&working,&reply.output,reason);
 if(sent && reply.result==CONTROL_APPLIED && working_in_session && !diag_settings.active.quiet) {
  const uint32_t at=HAL_GetTick();
  AppLog_Printf("[NET_LAT] kind=APPLIED tick_ms=%lu total_ms=%lu pub_ms=%lu tts_rx=%lu tts_tx=%lu\r\n",
                (unsigned long)at,(unsigned long)(at-working.tick),(unsigned long)(at-ack_start),
                (unsigned long)working.tts_at_receive,(unsigned long)tts_at_ack);
 }
 /* Count a newly applied command only after the business ACK has its own PUBACK. */
 if(sent && reply.result==CONTROL_APPLIED && working_in_session && !first_cmd_applied) {
  first_cmd_applied=true;
  timeline("FIRST_CMD_APPLIED",HAL_GetTick());
 }
 return sent;
}

static const char *command_rejection(const ReceivedCommand *item,const ControlOutput *output,
                                     uint32_t now,uint32_t expire) {
 const NetCommand *cmd=&item->command;
 if(item->parsed==NET_COMMAND_INVALID)return "INVALID_MESSAGE";
 if(item->parsed==NET_COMMAND_UNSUPPORTED || (cmd->fan_levels_version && !config.fan_levels_version))
  return "UNSUPPORTED_VERSION";
 if(cmd->ac_version && (!config.fan_levels_version || !AppAcDemo_Ready()))return "AC_UNAVAILABLE";
 if(strcmp(cmd->boot,boot)!=0)return "BOOT_MISMATCH";
 if(!clock_valid || !item->utc)return "TIME_UNTRUSTED";
 if(cmd->issued_at>item->utc)return "FUTURE_COMMAND";
 if(cmd->issued_at<subscription_utc || (int32_t)(now-expire)>=0)return "EXPIRED";
 if(cmd->epoch!=output->control_epoch)return "EPOCH_MISMATCH";
 if(output->mode==CONTROL_LOCAL_OFF)return "LOCAL_LOCKED";
 return NULL;
}

static bool service_commands(bool *refresh) {
 if(!command_subscribed)return true;
 if(awaiting_output)return finish_command(refresh);
 if(!inbox_size)return true;

 working=inbox[inbox_start];
 inbox_start=(inbox_start+1U)%COMMAND_QUEUE;inbox_size--;
 const NetCommand *cmd=&working.command;
 ControlOutput current;AppControl_GetSnapshot(&current);
 uint32_t now=HAL_GetTick(),utc=utc_base+(now-utc_tick)/1000U;
 unsigned free_slot=COMMAND_CACHE;
 if(working.parsed==NET_COMMAND_OK && strcmp(cmd->boot,boot)==0) {
  for(unsigned i=0;i<COMMAND_CACHE;i++) {
   AppliedCommand *entry=&applied_cache[i];
   const NetCommand *old=&entry->received.command;
   if(old->id[0] && strcmp(old->id,cmd->id)==0) {
    if(Net_SameCommand(old,cmd))return publish_ack(&entry->received,&entry->output,entry->reason);
    return publish_ack(&working,&current,"CMD_ID_CONFLICT");
   }
   if(!old->id[0] || (uint64_t)utc>=old->issued_at+old->ttl_s)free_slot=i;
  }
 }

 /* The output task uses this same monotonic deadline if scheduling delays the write. */
 uint64_t expires_utc=cmd->issued_at+cmd->ttl_s;
 uint32_t expires_tick=now;
 if(expires_utc>utc && expires_utc-utc<=30U)
  expires_tick=now+(uint32_t)(expires_utc-utc)*1000U-(now-utc_tick)%1000U;
 const char *rejection=command_rejection(&working,&current,now,expires_tick);
 if(rejection)return publish_ack(&working,&current,rejection);
 if(free_slot==COMMAND_CACHE)return publish_ack(&working,&current,"BUSY");

 ControlCommand request={.epoch=cmd->epoch,.expires_at=expires_tick,.hold_s=cmd->hold_s,
                         .fan_level=cmd->hold_s?(uint8_t)cmd->fan_level:CONTROL_FAN_OFF,.led=cmd->led==1,
                         .ac_demo=cmd->ac_version,
                         .ac_temp_c=cmd->ac_temp_c<0?0xFFU:(uint8_t)cmd->ac_temp_c,
                         .ac_mode=cmd->ac_mode};
 memcpy(request.id,cmd->id,sizeof request.id);
 if(!AppControl_Queue(&request))return publish_ack(&working,&current,"BUSY");
 working_prev_fan=current.fan_level;
 working_prev_led=current.led;
 reserved_cache=free_slot;
 awaiting_output=true;
 working_in_session=true; /* A reply that crosses a reconnect cannot mark the new session. */
 return true;
}

static bool configure_tls(void) {
 /* The modem remains powered across MCU reset: close the previous socket
  * before replacing its CA file or changing the active TLS context. */
 (void)transaction("AT+QMTCLOSE=0","+QMTCLOSE:",10000U);
 network_delay(100U);
 (void)transaction("AT+QFDEL=\"UFS:ev-ca.pem\"",NULL,5000U);
 (void)snprintf(command_buffer,sizeof command_buffer,"AT+QFUPL=\"UFS:ev-ca.pem\",%u,10",config.ca_length);
 if(transaction(command_buffer,"CONNECT",5000U)||!transmit(config.ca,config.ca_length)||transaction(NULL,NULL,15000U))return false;
 /* Explicitly retain all certificate checks, including the expected CN. */
 const char *commands[]={"AT+QSSLCFG=\"sslversion\",0,3","AT+QSSLCFG=\"seclevel\",0,1",
  "AT+QSSLCFG=\"cacert\",0,\"UFS:ev-ca.pem\"","AT+QSSLCFG=\"sni\",0,1",
  "AT+QSSLCFG=\"ignorelocaltime\",0,0","AT+QSSLCFG=\"ignoreinvalidcertsign\",0,0",
  "AT+QSSLCFG=\"ignorecertitem\",0,0","AT+QMTCFG=\"version\",0,4",
  "AT+QMTCFG=\"pdpcid\",0,1","AT+QMTCFG=\"session\",0,1","AT+QMTCFG=\"keepalive\",0,30",
  "AT+QMTCFG=\"ssl\",0,1,0"};
 for(unsigned i=0;i<sizeof commands/sizeof commands[0];i++)if(!simple(commands[i]))return false;
 /* Length-bearing direct notifications avoid treating AT replies as a payload. */
 receive_commands=config.remote_enabled && simple("AT+QMTCFG=\"recv/mode\",0,0,1");
 if(config.remote_enabled && !receive_commands)AppLog_Printf("[NET] MQTT downlink framing unavailable\r\n");
 return true;
}
static bool connect_cloud(void) {
 (void)transaction("AT+QMTCLOSE=0",NULL,5000U);
 if(status_sequence>0xfffffffdU)return false;
 uint32_t online_seq=status_sequence;status_sequence+=2U;
 (void)snprintf(payload,sizeof payload,"{\"v\":\"1.0.0\",\"device_id\":\"%s\",\"boot_id\":\"%s\",\"seq\":%lu,\"state\":\"offline\",\"reason\":\"lwt\",\"ts\":null}",config.device,boot,(unsigned long)(online_seq+1U));
 (void)snprintf(topic,sizeof topic,"ecovision/%s/status",config.device);
 (void)snprintf(command_buffer,sizeof command_buffer,"AT+QMTCFG=\"willex\",0,1,1,1,\"%s\",%u",topic,(unsigned)strlen(payload));
 if(transaction(command_buffer,">",5000U)||!transmit(payload,strlen(payload))||transaction(NULL,NULL,5000U)){AppLog_Printf("[NET] will configuration failed\r\n");return false;}
 (void)snprintf(command_buffer,sizeof command_buffer,"AT+QMTOPEN=0,\"%s\",%u",config.host,config.port);
 int v[3]={-1,-1,-1};if(!wait_result(command_buffer,"+QMTOPEN:",2,90000U,v)||v[0]!=0||v[1]!=0){AppLog_Printf("[NET] MQTT OPEN failed result=%d,%d\r\n",v[0],v[1]);return false;}
 /* Credentials live only in RAM/private device configuration; never print this command. */
 (void)snprintf(command_buffer,sizeof command_buffer,"AT+QMTCONN=0,\"%s\",\"%s\",\"%s\"",config.device,config.user,config.password);
 bool connected=wait_result(command_buffer,"+QMTCONN:",3,45000U,v)&&v[0]==0&&v[1]==0&&v[2]==0;
 memset(command_buffer,0,sizeof command_buffer);if(!connected){AppLog_Printf("[NET] MQTT CONN failed result=%d,%d,%d\r\n",v[0],v[1],v[2]);return false;}
 (void)snprintf(payload,sizeof payload,"{\"v\":\"1.0.0\",\"device_id\":\"%s\",\"boot_id\":\"%s\",\"seq\":%lu,\"state\":\"online\",\"reason\":\"connected\",\"ts\":%lu}",config.device,boot,(unsigned long)online_seq,(unsigned long)utc_now());
 if(receive_commands) {
  uint16_t id=++message_id;if(id==0)id=++message_id;
  int sub[4]={-1,-1,-1,-1};
  (void)snprintf(command_buffer,sizeof command_buffer,"AT+QMTSUB=0,%u,\"%s\",1",id,command_topic);
  subscription_utc=utc_now();
  command_subscribed=wait_result(command_buffer,"+QMTSUB:",4,20000U,sub) &&
                     sub[0]==0 && sub[1]==id && sub[2]==0 && sub[3]==1;
  AppLog_Printf("[NET] MQTT command subscription=%s\r\n",command_subscribed?"ready":"unavailable");
 }
 return publish(topic,payload,true);
}
void AppNet_Run(void *argument) {
 (void)argument;
 reconnect_t0=HAL_GetTick(); /* Include the boot wait in the first attempt. */
 network_delay(1600U);arm();
 bool configured=Net_ConfigDecode((const uint8_t *)0x08160000U,8192U,&config);
 if(configured)(void)NetDiag_ReadEndpoint((const uint8_t *)(0x08160000U+NET_DIAG_ENDPOINT_OFFSET),
                                         NET_DIAG_ENDPOINT_BYTES,&diag_endpoint);
 AppLog_Printf("[NET] private_config=%s (values not logged)\r\n",configured?"valid":"invalid");
 (void)snprintf(command_topic,sizeof command_topic,"ecovision/%s/cmd",config.device);
 (void)snprintf(ack_topic,sizeof ack_topic,"ecovision/%s/ack",config.device);
 if(!random_id()){stage("RNG_ERROR");for(;;)network_delay(1000U);}
 uint32_t retry=0;uint32_t previous_temp_at=0,previous_vision_at=0;bool have_temp=false,have_vision=false;
 static const uint32_t delays[]={2000,5000,10000,30000,60000};
 for(;;) {
  bool internet_ready=false;
  (void)service_diag_upload(false); /* Expire unavailable requests without touching UART. */
  clock_valid=false;command_subscribed=false;inbox_start=0;inbox_size=0;
  /* Retire the UTC anchor during an extended outage before the HAL tick can wrap again. */
  taskENTER_CRITICAL();
  if(event_clock_valid && HAL_GetTick()-utc_tick>=EVENT_CLOCK_MAX_AGE_MS)event_clock_valid=false;
  taskEXIT_CRITICAL();
  modem_at_ready=false;tts_playing=false;
  stage("AT_WAIT");
  if(!find_at()){AppLog_Printf("[NET] AT no response UART6 PG14/PG9\r\n");goto backoff;}
  diag_publish_idle=true; /* AT probing confirmed that the modem is out of any old payload prompt. */
  if(!simple("ATE0")||!simple("AT+CMEE=2")||!simple("AT+QURCCFG=\"urcport\",\"uart1\""))goto backoff;
  /* Lock consistent classroom speaker volume (0..5) once AT link is ready. */
  (void)transaction("AT+CLVL=4",NULL,1500U);
  modem_at_ready=true;
  (void)service_tts();
  stage("SIM_CHECK");
  if(transaction("AT+CPIN?","+CPIN: READY",5000U))goto backoff;
  stage("REGISTER");
  int n,registered;
  const bool lte_ok=transaction("AT+CEREG?","+CEREG:",5000U)==0 &&
                    sscanf(matched_line,"+CEREG: %d,%d",&n,&registered)==2 &&
                    (registered==1 || registered==5);
  taskENTER_CRITICAL();
  diag.lte_registered=lte_ok;
  if(!lte_ok){diag.signal_valid=false;diag.csq_rssi=NET_DIAG_CSQ_UNKNOWN;}
  taskEXIT_CRITICAL();
  if(!lte_ok)goto backoff;
  timeline("LTE_REG",HAL_GetTick());
  if(!configured){stage("CONFIG_REQUIRED");network_delay(60000U);continue;}
  stage("PDP");
  if(transaction("AT+QICSGP=1","+QICSGP:",5000U))goto backoff;
  int pdp_type=0;if(sscanf(matched_line,"+QICSGP: %d",&pdp_type)!=1)goto backoff;
  if(pdp_type!=1) {
   if(Net_IPv4Profile(pdp_profile,sizeof pdp_profile,matched_line)<0)goto backoff;
   (void)transaction("AT+QIDEACT=1",NULL,45000U);
   bool configured_ipv4=simple(pdp_profile);memset(pdp_profile,0,sizeof pdp_profile);
   if(!configured_ipv4)goto backoff;
   AppLog_Printf("[NET] IPv4 PDP configured; existing APN/auth preserved\r\n");
  }
  (void)transaction("AT+QIACT=1",NULL,150000U);
  if(transaction("AT+QIACT?","+QIACT: 1,1,",10000U))goto backoff;
  stage("TIME_SYNC");if(!sync_clock())goto backoff;
  internet_ready=true;
  /* A pending manual HTTPS report can succeed even if MQTT never connects. */
  if(!service_tts() || !service_diag_upload(internet_ready))goto backoff;
  stage("TLS_CONFIG");if(!configure_tls())goto backoff;
  stage("MQTT_CONNECT");if(!connect_cloud())goto backoff;
  taskENTER_CRITICAL();
  diag.mqtt_connected=true;diag.mqtt_reconnecting=false;
  taskEXIT_CRITICAL();
  timeline("MQTT_CONN",HAL_GetTick()); /* First retained online status has also been acknowledged. */
  stage("ONLINE");retry=0;
  for(;;) {
   /* Late RF OK/ERROR must never be fed to a subsequent publish or TTS transaction. */
   if(diag_reply_pending && (!drain_online_uart() || diag_reply_pending))goto backoff;
   EnvironmentSnapshot env;AppEnvironment_GetSnapshot(&env);
   EvVision vis;AppVision_GetSnapshot(&vis);
   uint32_t now=HAL_GetTick();
   if(env.th_valid){have_temp=true;previous_temp_at=env.sampled_at;}
   if(vis.active&&vis.valid){have_vision=true;previous_vision_at=vis.fresh_at;}
   NetSample sample={0};sample.uptime=now;sample.seq=sequence++;sample.utc=utc_now();sample.time_valid=clock_valid;
   sample.vision_valid=vis.active&&vis.valid;sample.count=vis.count;sample.have_vision=have_vision;sample.vision_age=now-previous_vision_at;
   sample.temp_valid=env.th_valid;sample.temp_x100=env.temp_x100;sample.rh_x100=env.humi_x100;sample.have_temp=have_temp;sample.temp_age=now-previous_temp_at;
   ControlOutput control;AppControl_GetRemoteSnapshot(&control,sample.last_command);
   sample.remote=control.mode==CONTROL_REMOTE;
   sample.hold_remaining_s=control.hold_remaining_s;
   /* One applied snapshot avoids mixing pre/post LOCAL_OFF driver values. */
   sample.ac_demo_ready=config.remote_enabled && AppAcDemo_Ready();
   AppControl_GetAcState(&sample.ac_on,&sample.ac_temp_c,&sample.ac_mode);
   sample.fan_level=control.fan_level;sample.led=control.led;
   sample.occupancy=(uint8_t)control.occupancy;
   sample.local_off=control.mode==CONTROL_LOCAL_OFF;sample.control_epoch=control.control_epoch;
   sample.light_valid=env.light_valid;sample.light_raw16=env.light_raw16;
   sample.lux_valid=env.lux_valid;sample.lux_x100=env.lux_x100;
   sample.air_valid=env.air_valid;sample.eco2_ppm=env.eco2_ppm;sample.tvoc_ppb=env.tvoc_ppb;sample.air_status=env.air_status;
   sample.imu_valid=env.imu_valid;sample.device_moved=env.device_moved; /* Same state on both MQTT topics. */
   sample.tts_muted=AppTts_IsMuted(); /* The LCD and IR remote both change this applied mute state. */
   if(Net_Telemetry(payload,sizeof payload,config.device,boot,&sample,config.fan_levels_version)<0)break;
   (void)snprintf(topic,sizeof topic,"ecovision/%s/telemetry",config.device);
   const uint32_t publish_at=HAL_GetTick(),tts_at_publish=tts_trace_active?tts_clip:0U;
   if(!publish(topic,payload,false))break;
   const uint32_t puback_at=HAL_GetTick();
   if(!diag_settings.active.quiet)AppLog_Printf("[NET_LAT] kind=TELEMETRY tick_ms=%lu total_ms=%lu tts_tx=%lu\r\n",
                 (unsigned long)puback_at,(unsigned long)(puback_at-publish_at),(unsigned long)tts_at_publish);
   taskENTER_CRITICAL();
   diag.has_puback=true;diag.last_puback_tick=puback_at;
   recording_outage=false; /* Only a formal telemetry PUBACK closes the recording interval. */
   taskEXIT_CRITICAL();
   if(!first_puback) { /* Legacy telemetry and status messages do not mark this milestone. */
    first_puback=true;
    AppTts_SetNetwork(true);
    timeline("FIRST_PUBACK",puback_at);
   }
   AppLog_Printf("[NET] PUBACK seq=%lu bytes=%u temp_valid=%u vision_valid=%u\r\n",(unsigned long)sample.seq,(unsigned)strlen(payload),sample.temp_valid?1U:0U,sample.vision_valid?1U:0U);
   /* Explicit private opt-in to the existing dashboard's legacy input.
    * Existing public dashboard telemetry remains on its original format. Invalid sensor data is
    * never fabricated to satisfy the old consumer's non-null fields. */
   if(config.legacy_topic[0] && Net_LegacyTelemetry(payload,sizeof payload,config.device,config.room,&sample)>0) {
    if(publish(config.legacy_topic,payload,true))AppLog_Printf("[NET] LEGACY PUBACK seq=%lu source=C_HAL_REAL_4G\r\n",(unsigned long)(sample.utc-946684800U));
    else AppLog_Printf("[NET] legacy consumer publish failed; official path remains primary\r\n");
   }
   uint32_t until=now+5000U;
   bool offer_event=true; /* Each successful live telemetry publish grants one backfill slot. */
   while((int32_t)(HAL_GetTick()-until)<0) {
    bool refresh=false;
    if((command_subscribed || diag_tts_busy || diag_reply_pending) && !drain_online_uart())goto backoff;
    if(diag_reply_pending){network_delay(20U);continue;} /* Let a late RF result drain without issuing AT. */
    if(!service_commands(&refresh))goto backoff;
    if(!service_tts())goto backoff;
    ControlOutput latest;AppControl_GetSnapshot(&latest);
    bool ac_on_now=false;uint8_t ac_temp_now=26U,ac_mode_now=1U;
    AppControl_GetAcState(&ac_on_now,&ac_temp_now,&ac_mode_now);
    if(refresh || latest.mode!=control.mode || latest.control_epoch!=control.control_epoch ||
       latest.fan_level!=control.fan_level || latest.led!=control.led ||
       ac_on_now!=sample.ac_on || ac_temp_now!=sample.ac_temp_c || ac_mode_now!=sample.ac_mode ||
       AppTts_IsMuted()!=sample.tts_muted)break; /* Tell the web when mute changes without an actuator write. */
    if(!awaiting_output && !inbox_size && !sample_diag(until))goto backoff;
    if(offer_event && !awaiting_output && !inbox_size) {
     offer_event=false;
     if(!publish_offline_event(until))goto backoff;
    }
    if(!awaiting_output && !inbox_size && !service_diag_upload(internet_ready))goto backoff;
    network_delay(20U);
   }
  }
backoff:
  AppTts_SetNetwork(false); /* The speech queue never creates its own AT transaction. */
  reconnect_t0=HAL_GetTick();
  timeline_reason="RECONNECT"; /* Start the next attempt when entering its backoff. */
  first_puback=false;first_cmd_applied=false;working_in_session=false;
  taskENTER_CRITICAL();
  recording_outage=diag.has_puback;
  diag.mqtt_connected=false;diag.mqtt_reconnecting=true;
  if(!modem_at_ready){diag.lte_registered=false;diag.signal_valid=false;diag.csq_rssi=NET_DIAG_CSQ_UNKNOWN;}
  taskEXIT_CRITICAL();
  AppLog_Printf("[NET] stage=%s failed; retry=%lu (local tasks continue)\r\n",state,(unsigned long)retry);
  stage("OFFLINE");uint32_t delay=delays[retry<5U?retry:4U];if(retry<5U)retry++;
  uint32_t jitter=(Net_Crc32((const uint8_t *)boot,32)^HAL_GetTick())%201U;
  uint32_t wait_until=HAL_GetTick()+delay+(delay*jitter)/1000U;
  while((int32_t)(HAL_GetTick()-wait_until)<0) {
   if(modem_at_ready) {
    (void)drain_online_uart();
    if(!diag_reply_pending) {
     (void)service_tts();
     if(!service_diag_upload(internet_ready))break;
     (void)sample_diag(wait_until); /* A query never consumes the next retry's backoff window. */
    }
   }
   network_delay(100U);
  }
 }
}
