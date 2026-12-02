/* role.c — see role.h */
#include <stdio.h>
#include <string.h>

#include "driver/uart_vfs.h"
#include "esp_log.h"
#include "esp_system.h"
#include "soc/soc_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

#include "role.h"
#include "zb_radio.h"   /* zb_console_cmd */
#include "net_dash.h"   /* net_console_cmd */

static const char *TAG = "role";

const char *g_thoth_device_name = "thoth-esp32";

const char *role_name(csi_role_t role)
{
    switch (role) {
    case CSI_ROLE_SEND: return "send";
    case CSI_ROLE_ZB:   return "zb";
    default:            return "recv";
    }
}

csi_role_t role_get(void)
{
    csi_role_t role =
#if CONFIG_THOTH_CSI_ROLE_SEND
        CSI_ROLE_SEND;
#elif CONFIG_THOTH_CSI_ROLE_ZB
        CSI_ROLE_ZB;
#else
        CSI_ROLE_RECV;
#endif
    nvs_handle_t h;
    if (nvs_open("thoth", NVS_READONLY, &h) == ESP_OK) {
        char buf[8] = {0};
        size_t len = sizeof(buf);
        if (nvs_get_str(h, "role", buf, &len) == ESP_OK) {
            if (!strcmp(buf, "send")) {
                role = CSI_ROLE_SEND;
            } else if (!strcmp(buf, "recv")) {
                role = CSI_ROLE_RECV;
            } else if (!strcmp(buf, "zb")) {
                role = CSI_ROLE_ZB;
            }
        }
        nvs_close(h);
    }
    return role;
}

void role_set(csi_role_t role)
{
    nvs_handle_t h;
    if (nvs_open("thoth", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, "role", role_name(role));
        nvs_commit(h);
        nvs_close(h);
    }
}

/* -- console ---------------------------------------------------------- */

#if SOC_USB_SERIAL_JTAG_SUPPORTED && CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG_ENABLED
#include "driver/usb_serial_jtag.h"
#define HAS_USJ 1
#else
#define HAS_USJ 0
#endif

static void role_console_line(char *line)
{
    if (!strncmp(line, "role?", 5)) {
        printf("role=%s\n", role_name(role_get()));
    } else if (!strncmp(line, "role=", 5)) {
        const char *v = line + 5;
        csi_role_t r =
            !strcmp(v, "send") ? CSI_ROLE_SEND :
            !strcmp(v, "recv") ? CSI_ROLE_RECV :
            !strcmp(v, "zb")   ? CSI_ROLE_ZB   : (csi_role_t)-1;
        if ((int)r >= 0) {
            role_set(r);
            printf("role=%s persisted — restarting\n", role_name(r));
            fflush(stdout);
            vTaskDelay(pdMS_TO_TICKS(100));
            esp_restart();
        } else {
            printf("unknown role '%s' (send|recv|zb)\n", v);
        }
    } else if (net_console_cmd(line)) {
        /* name= / wifi= / sweep= / chans= / ping= / self? */
    } else if (zb_console_cmd(line)) {
        /* handled by the zb radio console */
    }
}

static void role_console_char(char *line, size_t *n, int c)
{
    if (c == '\r' || c == '\n') {
        line[*n] = '\0';
        role_console_line(line);
        *n = 0;
        return;
    }
    if (*n < 223) {
        line[(*n)++] = (char)c;
    } else {
        *n = 0;                     /* overflow — drop the line */
    }
}

static void role_console_task(void *arg)
{
    /* stdin is the console UART — switch it to non-blocking so
     * getchar() returns EOF when idle instead of parking the task
     * (USJ boards below would otherwise never get drained). */
    uart_vfs_dev_use_nonblocking(CONFIG_ESP_CONSOLE_UART_NUM);
#if HAS_USJ
    /* The secondary-console config only mirrors ROM output — the USJ
     * driver itself is not installed unless we do it. Without this
     * the host CDC write side backs up (and read_bytes below would
     * dereference a NULL driver object). */
    if (!usb_serial_jtag_is_driver_installed()) {
        usb_serial_jtag_driver_config_t cfg = {
            .rx_buffer_size = 4096,
            .tx_buffer_size = 1024,
        };
        if (usb_serial_jtag_driver_install(&cfg) != ESP_OK) {
            vTaskDelete(NULL);
        }
    }
#endif
    char line[224];
    size_t n = 0;
    for (;;) {
        int c = getchar();
        if (c != EOF) {
            role_console_char(line, &n, c);
            continue;
        }
#if HAS_USJ
        uint8_t buf[64];
        int got = usb_serial_jtag_read_bytes(buf, sizeof(buf),
                                             pdMS_TO_TICKS(0));
        if (got > 0) {
            for (int i = 0; i < got; i++) {
                role_console_char(line, &n, buf[i]);
            }
            continue;
        }
#endif
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

void role_console_start(void)
{
    /* Console commands reach into NVS (wifi=/sink= commit paths nest
     * deep) — 2048 overflowed on sink=; give it real headroom. */
    xTaskCreate(role_console_task, "role_console", 4096, NULL, 5, NULL);
}
