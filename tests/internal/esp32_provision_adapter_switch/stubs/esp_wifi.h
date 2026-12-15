#pragma once
#include <stdint.h>
enum { WIFI_AUTH_WPA2_PSK=3, WIFI_AUTH_WPA3_PSK=6, WIFI_AUTH_WPA2_WPA3_PSK=7 };
struct wifi_sta_config_t {
    uint8_t ssid[32] = {};
    uint8_t password[64] = {};
    struct { int authmode = WIFI_AUTH_WPA2_PSK; } threshold;
};
