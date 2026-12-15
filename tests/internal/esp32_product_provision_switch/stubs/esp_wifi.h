#pragma once
#include <cstdint>
enum {WIFI_AUTH_OPEN,WIFI_AUTH_WPA2_PSK,WIFI_AUTH_WPA3_PSK,WIFI_AUTH_WPA2_WPA3_PSK};
struct wifi_sta_config_t {uint8_t ssid[32]={},password[64]={};struct {int authmode=0;} threshold;};
