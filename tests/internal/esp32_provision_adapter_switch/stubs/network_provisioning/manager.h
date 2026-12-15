#pragma once
#include <stdint.h>
#include <stddef.h>
#include <esp_err.h>
typedef ptrdiff_t ssize_t;
enum network_prov_cb_event_t { NETWORK_PROV_INIT, NETWORK_PROV_START,
    NETWORK_PROV_WIFI_CRED_RECV, NETWORK_PROV_WIFI_CRED_SUCCESS,
    NETWORK_PROV_END, NETWORK_PROV_DEINIT };
struct network_prov_scheme_t { int role; };
struct network_prov_event_handler_t {
    void (*event_cb)(void*,network_prov_cb_event_t,void*);
    void* user_data;
};
struct network_prov_mgr_config_t {
    network_prov_scheme_t scheme;
    network_prov_event_handler_t scheme_event_handler;
    network_prov_event_handler_t app_event_handler;
};
enum { NETWORK_PROV_SECURITY_1=1 };
typedef esp_err_t (*Endpoint)(uint32_t,const uint8_t*,ssize_t,uint8_t**,ssize_t*,void*);
esp_err_t network_prov_mgr_init(network_prov_mgr_config_t);
esp_err_t network_prov_mgr_endpoint_create(const char*);
esp_err_t network_prov_mgr_endpoint_register(const char*,Endpoint,void*);
esp_err_t network_prov_mgr_start_provisioning(int,const void*,const char*,const char*);
void network_prov_mgr_stop_provisioning();
void network_prov_mgr_deinit();
