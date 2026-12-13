// ESP-01 link status monitor
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

// ESP-01 link monitor -------------------------------------------------------
// The MSX File Hunter screen shows a Network Online/Offline indicator. All of
// the decision making happens on this side so the MSX only reads one byte
// (CTRL_NET_STATUS) instead of interpreting ESP-01 answers by itself.
#define ESP_STATION_CONNECTING   1u        // wifi_station_get_connect_status() values
#define ESP_STATION_GOT_IP       5u        // reported by the ESP-01 UNAPI firmware
#define ESP_PROBE_TIMEOUT_US     250000u   // per attempt; the ESP answers 'g' within a few ms
#define ESP_PROBE_ATTEMPTS       3u        // retries recover from a desynchronized ESP parser
#define ESP_PARSER_RESET_US      300000u   // ESP-01 RX parser drops partial frames after 250 ms
#define ESP_PROBE_QUIET_US       3000u     // UART must be idle before the probe is sent
#define ESP_PROBE_QUIET_MAX_US   50000u    // bound on the pre-probe drain
#define ESP_CONNECTING_WAIT_US   3000000u  // keep polling while the ESP is still joining an AP
#define ESP_CACHE_PRESENT_US     3000000u  // re-probe interval while the module answers
#define ESP_CACHE_ABSENT_US      30000000u // back-off when no module answered at all
#define ESP_TRAFFIC_STICKY_US    10000000u // recent transfer keeps the link reported as online

static volatile uint8_t esp_net_status = NET_STATUS_OFFLINE;
static bool esp_link_probed = false;
static bool esp_link_module_present = false;
static uint32_t esp_link_checked_us = 0;
static bool esp_link_traffic_valid = false;
static uint32_t esp_link_traffic_us = 0;
static char esp_link_ssid[33];

// Stores the outcome of a link check. "answered" means the module replied at
// all (used to pick the re-probe interval), "online" that it is joined to an
// access point. A transfer that completed moments ago outranks a status query
// the module was too busy to answer, which keeps the indicator from flapping.
static void esp_link_store(bool answered, bool online)
{
    if (!online && esp_link_traffic_valid &&
        (uint32_t)(time_us_32() - esp_link_traffic_us) < ESP_TRAFFIC_STICKY_US)
    {
        online = true;
    }
    esp_link_module_present = answered || online;
    esp_net_status = online ? NET_STATUS_ONLINE : NET_STATUS_OFFLINE;
    esp_link_probed = true;
    esp_link_checked_us = time_us_32();
}

// A completed HTTP transfer proves the link far better than any status query.
static void esp_link_note_traffic(void)
{
    esp_link_traffic_valid = true;
    esp_link_traffic_us = time_us_32();
    esp_link_store(true, true);
}
