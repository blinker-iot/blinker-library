#ifndef BLINKER_TEST_ESP_WIFI_H
#define BLINKER_TEST_ESP_WIFI_H

#include <WiFi.h>

struct wifi_ap_record_t { uint8_t ssid[33]; };
struct wifi_sta_config_t {
    uint8_t ssid[32], password[64];
    struct { int authmode; } threshold;
};

inline int esp_wifi_sta_get_ap_info(wifi_ap_record_t* info) {
    ++WiFi.apInfoCalls;
    if (!WiFi.apInfoAvailable) return -1;
    const char* name = WiFi.associatedSsid ? WiFi.associatedSsid : WiFi.lastSsid;
    const size_t length = strlen(name);
    memset(info->ssid, 0, sizeof(info->ssid));
    memcpy(info->ssid, name, length < sizeof(info->ssid) ? length : sizeof(info->ssid));
    return 0;
}

inline int esp_wifi_disconnect() {
    ++WiFi.disconnectCalls;
    return 0;
}

#endif
