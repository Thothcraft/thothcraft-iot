/* ping_traffic.h — see ping_traffic.c */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Call on IP_EVENT_STA_GOT_IP — starts the gateway-probe task. */
void ping_traffic_start(void);

/* Call on WIFI_EVENT_STA_DISCONNECTED. */
void ping_traffic_stop(void);

/* Console `ping=<hz>` handler — 0 disables, persists to NVS, live-applied. */
void ping_traffic_set_rate(uint32_t hz);

uint32_t ping_traffic_rate(void);
uint32_t ping_traffic_sent(void);
bool     ping_traffic_active(void);

#ifdef __cplusplus
}
#endif
