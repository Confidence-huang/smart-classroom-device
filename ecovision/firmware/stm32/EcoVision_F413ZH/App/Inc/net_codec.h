#ifndef NET_CODEC_H
#define NET_CODEC_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef enum {NET_AT_NONE,NET_AT_LINE,NET_AT_PROMPT,NET_AT_DROPPED} NetAtEvent;
typedef struct {char line[2180] /* Full 2048-byte MQTT payload plus the modem envelope. */;size_t used;bool dropping;} NetAtParser;
typedef struct {
 char host[128],user[128],password[128],device[33];
 bool remote_enabled; /* Provisioned only after broker ACL and retained-state checks. */
 bool fan_levels_version; /* Advertise v1.1 after all strict consumers are ready. */
 uint16_t port,ca_length;char ca[4097],legacy_topic[128],room[33];
} NetConfig;
typedef struct {
 uint32_t uptime,seq,vision_age,temp_age,utc;
 bool vision_valid,temp_valid,have_vision,have_temp,time_valid;
 uint8_t count,fan_level,led;int32_t temp_x100,rh_x100;
 bool ac_demo_ready; /* Firmware and module are ready for AC demo commands. */
 bool ac_on; uint8_t ac_temp_c, ac_mode; /* AC state: mode 1=COOL, 2=HEAT. */
 bool light_valid,lux_valid,air_valid;uint16_t light_raw16,eco2_ppm,tvoc_ppb;uint32_t lux_x100;int32_t air_status;
 bool imu_valid,device_moved; /* Independent from the environment faults array. */
 bool tts_muted;             /* Actual mute state shared by NAV and the IR remote. */
 uint8_t occupancy;bool local_off,remote;uint32_t control_epoch;
 uint16_t hold_remaining_s;char last_command[65];
} NetSample;
uint32_t Net_Crc32(const uint8_t *data,size_t size);
NetAtEvent NetAt_Feed(NetAtParser *p,uint8_t byte);
bool Net_Result(const char *line,const char *prefix,int *values,size_t count);
bool Net_ConfigDecode(const uint8_t *bytes,size_t size,NetConfig *out);
bool Net_ClockUTC(const char *line,uint32_t *utc);
int Net_IPv4Profile(char *out,size_t size,const char *line);
int Net_Telemetry(char *out,size_t size,const char *device,const char *boot,const NetSample *s,bool fan_levels_version);
int Net_LegacyTelemetry(char *out,size_t size,const char *device,const char *room,const NetSample *s);
#endif
