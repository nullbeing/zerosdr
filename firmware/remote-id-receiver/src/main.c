// Drone Remote ID receiver. Listens for Open Drone ID broadcasts on Wi-Fi
// (beacons, NAN) and Bluetooth LE and prints them on the UART. Receive only.
//
//   RIDRX,<version>,<uptime s>,<Wi-Fi frames>,<BLE adverts>,<channel>*<xor>
//   RID,<W|N|B>,<MAC>,<RSSI dBm>,<channel>,<hex payload>*<xor>
//
// <xor> is the XOR of all characters before the '*', as in NMEA.
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nvs_flash.h"
#include "rid_extract.h"

#define PROTOCOL_VERSION 1
#define NAN_CHANNEL 6

typedef struct {
    char source;
    int8_t rssi;
    uint8_t channel;
    uint8_t mac[6];
    uint8_t size;
    uint8_t payload[RID_MAX_PAYLOAD];
} report_t;

static QueueHandle_t reports;
static atomic_uint wifi_frames, ble_adverts, current_channel;

static void queue_report(char source, const uint8_t *mac, int rssi, unsigned channel, const uint8_t *payload,
                         size_t size) {
    report_t r = {.source = source, .rssi = (int8_t)rssi, .channel = (uint8_t)channel, .size = (uint8_t)size};
    memcpy(r.mac, mac, 6);
    memcpy(r.payload, payload, size);
    xQueueSend(reports, &r, 0); // drop when full; broadcasts repeat
}

static void on_wifi(void *buffer, wifi_promiscuous_pkt_type_t type) {
    if (type != WIFI_PKT_MGMT) return;
    const wifi_promiscuous_pkt_t *packet = buffer;
    if (packet->rx_ctrl.sig_len < 28) return;
    atomic_fetch_add(&wifi_frames, 1);
    const uint8_t *payload;
    size_t size;
    // sig_len includes the four FCS bytes.
    char source = rid_from_wifi(packet->payload, packet->rx_ctrl.sig_len - 4, &payload, &size);
    if (source)
        queue_report(source, packet->payload + 10, packet->rx_ctrl.rssi, packet->rx_ctrl.channel, payload, size);
}

static int on_ble(struct ble_gap_event *event, void *arg);

static void start_scan(void) {
    // Passive, and listening half the time so Wi-Fi keeps the other half.
    struct ble_gap_disc_params params = {
        .passive = 1, .filter_duplicates = 0, .itvl = BLE_GAP_SCAN_ITVL_MS(100), .window = BLE_GAP_SCAN_WIN_MS(50)};
    ble_gap_disc(BLE_OWN_ADDR_PUBLIC, BLE_HS_FOREVER, &params, on_ble, NULL);
}

static int on_ble(struct ble_gap_event *event, void *arg) {
    (void)arg;
    if (event->type == BLE_GAP_EVENT_DISC_COMPLETE) {
        start_scan();
    } else if (event->type == BLE_GAP_EVENT_DISC) {
        atomic_fetch_add(&ble_adverts, 1);
        const uint8_t *payload;
        size_t size;
        char source = rid_from_ble(event->disc.data, event->disc.length_data, &payload, &size);
        if (source) {
            uint8_t mac[6];
            for (int i = 0; i < 6; i++) mac[i] = event->disc.addr.val[5 - i];
            queue_report(source, mac, event->disc.rssi, 0, payload, size);
        }
    }
    return 0;
}

static void ble_task(void *arg) {
    (void)arg;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

static void hop_task(void *arg) {
    (void)arg;
    // NAN always uses channel 6; beacons may be anywhere.
    unsigned other = 0;
    for (;;) {
        esp_wifi_set_channel(NAN_CHANNEL, WIFI_SECOND_CHAN_NONE);
        atomic_store(&current_channel, NAN_CHANNEL);
        vTaskDelay(pdMS_TO_TICKS(500));
        other = other % 13 + 1;
        if (other == NAN_CHANNEL) other++;
        if (esp_wifi_set_channel(other, WIFI_SECOND_CHAN_NONE) == ESP_OK) {
            atomic_store(&current_channel, other);
            vTaskDelay(pdMS_TO_TICKS(250));
        }
    }
}

static void print_line(const char *line) {
    uint8_t sum = 0;
    for (const char *p = line; *p; p++) sum ^= (uint8_t)*p;
    printf("%s*%02X\n", line, sum);
}

static void start_wifi(void) {
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&config));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_NULL));
    const wifi_country_t country = {.cc = "EU", .schan = 1, .nchan = 13, .policy = WIFI_COUNTRY_POLICY_MANUAL};
    ESP_ERROR_CHECK(esp_wifi_set_country(&country));
    ESP_ERROR_CHECK(esp_wifi_start());
    const wifi_promiscuous_filter_t filter = {.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT};
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous_filter(&filter));
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous_rx_cb(on_wifi));
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous(true));
}

void app_main(void) {
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    reports = xQueueCreate(24, sizeof(report_t));

    start_wifi();
    ESP_ERROR_CHECK(nimble_port_init());
    ble_hs_cfg.sync_cb = start_scan;
    nimble_port_freertos_init(ble_task);
    xTaskCreate(hop_task, "hop", 3072, NULL, 5, NULL);

    static char line[64 + 2 * RID_MAX_PAYLOAD];
    static report_t r;
    int64_t next_status = 0;
    for (;;) {
        if (xQueueReceive(reports, &r, pdMS_TO_TICKS(100))) {
            int n = snprintf(line, sizeof(line), "RID,%c,%02X%02X%02X%02X%02X%02X,%d,%u,", r.source, r.mac[0],
                             r.mac[1], r.mac[2], r.mac[3], r.mac[4], r.mac[5], r.rssi, r.channel);
            for (unsigned i = 0; i < r.size; i++) n += snprintf(line + n, sizeof(line) - n, "%02X", r.payload[i]);
            print_line(line);
        }
        int64_t now = esp_timer_get_time();
        if (now >= next_status) {
            next_status = now + 1000000;
            snprintf(line, sizeof(line), "RIDRX,%d,%u,%u,%u,%u", PROTOCOL_VERSION, (unsigned)(now / 1000000),
                     atomic_load(&wifi_frames), atomic_load(&ble_adverts), atomic_load(&current_channel));
            print_line(line);
        }
    }
}
