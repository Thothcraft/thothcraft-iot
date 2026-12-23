/* net_sink.c — TCP mirror of the serial output stream.
 *
 * The board's output funnel (scan_output_task) calls net_sink_write()
 * for every formatted line. A listener accepts clients on
 * THOTH_SINK_PORT; each client gets its own writer task fed by a
 * bounded queue, so TCP backpressure only drops sink lines and can
 * never stall the serial path (a blocking send in the output task
 * starved IDLE0 → task_wdt panic — the reason the first version
 * crash-looped).
 */

#include "net_sink.h"
#include "net_dash.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "nvs.h"

#include "lwip/sockets.h"
#include "lwip/netdb.h"

static const char *TAG = "net_sink";

#define SINK_MAX_CLIENTS 3
#define SINK_QLEN 24          /* lines buffered per client */
#define SINK_LINE_MAX 4200    /* bigger than any CSI_DATA line */

typedef struct {
    int fd;
    QueueHandle_t q;          /* heap-allocated line copies */
} sink_client_t;

static sink_client_t s_clients[SINK_MAX_CLIENTS];
static SemaphoreHandle_t s_fd_lock;
static bool s_enabled = true;
static uint32_t s_sink_lines, s_sink_errs;

static bool sink_nvs_str(const char *key, char *out, size_t len)
{
    nvs_handle_t h;
    if (nvs_open("thoth", NVS_READONLY, &h) != ESP_OK) return false;
    size_t n = len;
    esp_err_t err = nvs_get_str(h, key, out, &n);
    nvs_close(h);
    return err == ESP_OK;
}

static void sink_nvs_put(const char *key, const char *val)
{
    nvs_handle_t h;
    if (nvs_open("thoth", NVS_READWRITE, &h) != ESP_OK) return;
    if (val && *val) nvs_set_str(h, key, val);
    else nvs_erase_key(h, key);
    nvs_commit(h);
    nvs_close(h);
}

int net_sink_clients(void)
{
    if (!s_fd_lock) return 0;
    xSemaphoreTake(s_fd_lock, portMAX_DELAY);
    int n = 0;
    for (int i = 0; i < SINK_MAX_CLIENTS; i++)
        if (s_clients[i].fd >= 0) n++;
    xSemaphoreGive(s_fd_lock);
    return n;
}

/* Queue a copy of the line for every connected client. Drops rather
 * than blocks — the serial funnel must never wait on TCP. */
void net_sink_write(const char *line, int len)
{
    if (!line || len <= 0 || len > SINK_LINE_MAX) return;
    if (!s_fd_lock) return;
    /* A producer must hold the table lock until xQueueSend completes.
     * Never block the serial funnel on a stalled client or lock owner. */
    if (xSemaphoreTake(s_fd_lock, 0) != pdTRUE) {
        s_sink_errs++;
        return;
    }
    for (int i = 0; i < SINK_MAX_CLIENTS; i++) {
        QueueHandle_t q = s_clients[i].q;
        if (s_clients[i].fd < 0 || !q) continue;
        char *copy = malloc(len + 1);
        if (!copy) { s_sink_errs++; continue; }
        memcpy(copy, line, len);
        copy[len] = '\0';
        if (xQueueSend(q, &copy, 0) != pdTRUE) {
            free(copy);
            s_sink_errs++;
        }
    }
    xSemaphoreGive(s_fd_lock);
}

/* Detach both resources atomically; the writer exclusively owns the old
 * queue and fd after this, even if accept immediately reuses the slot. */
static void sink_client_done(sink_client_t *cl)
{
    xSemaphoreTake(s_fd_lock, portMAX_DELAY);
    int fd = cl->fd;
    QueueHandle_t q = cl->q;
    cl->fd = -1;
    cl->q = NULL;
    xSemaphoreGive(s_fd_lock);
    if (fd >= 0) { shutdown(fd, SHUT_RDWR); close(fd); }
    char *drain;
    while (xQueueReceive(q, &drain, 0) == pdTRUE) free(drain);
    vQueueDelete(q);
}

static void sink_writer_task(void *arg)
{
    sink_client_t *cl = arg;
    char *line = NULL;
    for (;;) {
        if (xQueueReceive(cl->q, &line, pdMS_TO_TICKS(2000)) != pdTRUE) {
            /* idle 2 s — check peer liveness cheaply */
            if (cl->fd < 0) break;
            int e = 0; socklen_t el = sizeof(e);
            if (getsockopt(cl->fd, SOL_SOCKET, SO_ERROR, &e, &el) != 0
                    || e != 0)
                break;
            continue;
        }
        /* Blocking send is safe here — this task exists for exactly
         * this purpose. Send the whole line or give up. */
        int off = 0, len = (int)strlen(line);
        while (off < len) {
            int n = send(cl->fd, line + off, len - off, 0);
            if (n <= 0) break;
            off += n;
        }
        free(line);
        if (off < len) break;           /* peer gone */
        s_sink_lines++;
    }
    sink_client_done(cl);
    vTaskDelete(NULL);
}

static void sink_accept_task(void *arg)
{
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) {
        ESP_LOGE(TAG, "socket: %d", errno);
        vTaskDelete(NULL);
        return;
    }
    int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_port = htons(THOTH_SINK_PORT),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        ESP_LOGE(TAG, "bind :%d failed (%d)", THOTH_SINK_PORT, errno);
        close(srv);
        vTaskDelete(NULL);
        return;
    }
    if (listen(srv, 2) != 0) {
        ESP_LOGE(TAG, "listen failed (%d)", errno);
        close(srv);
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "sink listening :%d", THOTH_SINK_PORT);
    for (;;) {
        int c = accept(srv, NULL, NULL);
        if (c < 0) {
            if (errno != EAGAIN && errno != EINTR)
                ESP_LOGW(TAG, "accept err=%d", errno);
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        QueueHandle_t q = xQueueCreate(SINK_QLEN, sizeof(char *));
        int slot = -1;
        if (q) {
            xSemaphoreTake(s_fd_lock, portMAX_DELAY);
            for (int i = 0; i < SINK_MAX_CLIENTS; i++)
                if (s_clients[i].fd < 0) { slot = i; break; }
            if (slot >= 0) {
                s_clients[slot].fd = c;
                s_clients[slot].q = q;
            }
            xSemaphoreGive(s_fd_lock);
        }
        if (slot < 0) {
            ESP_LOGW(TAG, "sink full — dropping client");
            if (q) vQueueDelete(q);
            close(c);
            continue;
        }
        if (xTaskCreate(sink_writer_task, "sink_wr", 3072,
                        &s_clients[slot], 4,
                        NULL) != pdPASS) {
            ESP_LOGE(TAG, "writer task failed");
            sink_client_done(&s_clients[slot]);
            continue;
        }
        ESP_LOGI(TAG, "sink client fd=%d", c);
    }
}

void net_sink_set(const char *ip, uint16_t port)
{
    /* kept for CLI compatibility: sink=1 enables, sink=0 disables */
    s_enabled = (ip && ip[0] && ip[0] != '0');
    sink_nvs_put("sink_on", s_enabled ? "1" : "0");
}

bool net_sink_configured(void)
{
    return s_enabled;
}

const char *net_sink_target(void)
{
    static char buf[48];
    snprintf(buf, sizeof(buf), "listen:%d%s", THOTH_SINK_PORT,
             s_enabled ? "" : " (off)");
    return buf;
}

void net_sink_stats(uint32_t *lines, uint32_t *errs)
{
    if (lines) *lines = s_sink_lines;
    if (errs) *errs = s_sink_errs;
}

void net_sink_start(void)
{
    static bool started;
    if (started) return;
    for (int i = 0; i < SINK_MAX_CLIENTS; i++) s_clients[i].fd = -1;
    s_fd_lock = xSemaphoreCreateMutex();
    if (!s_fd_lock) {
        ESP_LOGE(TAG, "client table mutex allocation failed");
        return;
    }
    started = true;
    char on[4] = {0};
    if (sink_nvs_str("sink_on", on, sizeof(on)))
        s_enabled = (on[0] != '0');
    xTaskCreate(sink_accept_task, "net_sink", 4096, NULL, 4, NULL);
}
