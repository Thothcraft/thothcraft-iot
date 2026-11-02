#ifndef NET_SINK_H
#define NET_SINK_H

#include <stdbool.h>
#include <stdint.h>

#define THOTH_SINK_PORT 5003   /* inbound line-stream port (5000=http, 5001=httpd ctrl, 5002=legacy outbound) */

/* Start the sink connector — reads the persisted target
 * (`sink=<ip>,<port>`) and dials out. Call once the board has an IP. */
void net_sink_start(void);

/* Mirror one output line to the sink connection. Non-blocking — a
 * stalled sink is dropped and reconnected by the connector task. */
void net_sink_write(const char *line, int len);

/* Configure the sink target live (`sink=` console cmd); persists to
 * NVS and reconnects. ip NULL/"" or port 0 disables the sink. */
void net_sink_set(const char *ip, uint16_t port);

bool net_sink_configured(void);
const char *net_sink_target(void);

/* 1 while a sink connection is live (for /api/v1/status). */
int net_sink_clients(void);
void net_sink_stats(uint32_t *lines, uint32_t *errs);

#endif /* NET_SINK_H */
