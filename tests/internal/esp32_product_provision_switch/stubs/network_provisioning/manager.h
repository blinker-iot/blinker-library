#pragma once
#include <cstdint>
#include <cstddef>
#include <functional>
#include <vector>
#include <stdexcept>
#include <map>
#include <string>
#include <esp_err.h>
#if defined(_MSC_VER)
using ssize_t=ptrdiff_t;
#endif
enum network_prov_cb_event_t {NETWORK_PROV_INIT,NETWORK_PROV_START,NETWORK_PROV_WIFI_CRED_RECV,NETWORK_PROV_WIFI_CRED_FAIL,NETWORK_PROV_WIFI_CRED_SUCCESS,NETWORK_PROV_END,NETWORK_PROV_DEINIT};
struct network_prov_scheme_t{int kind;};
using event_cb_t=void(*)(void*,network_prov_cb_event_t,void*);
struct network_prov_mgr_config_t{network_prov_scheme_t scheme;struct {event_cb_t event_cb=nullptr;void*user_data=nullptr;} app_event_handler;};
using endpoint_cb_t=esp_err_t(*)(uint32_t,const uint8_t*,ssize_t,uint8_t**,ssize_t*,void*);
namespace native_fixture {
inline network_prov_mgr_config_t cfg{};inline bool manager=false,direct=false,autoDeinit=true;
inline int inits=0,stops=0,deinits=0,starts=0,overlaps=0,managerInitAttempts=0;
inline std::vector<int> schemes;inline endpoint_cb_t endpoint=nullptr;inline void*context=nullptr;
inline std::function<void()> onStart,onStop;
inline std::function<void(int,const char*,const char*,const char*)> onProvisioningStart;
inline std::map<std::string,std::pair<endpoint_cb_t,void*>> endpoints;
inline void emit(network_prov_cb_event_t ev,void*data=nullptr){if(ev==NETWORK_PROV_DEINIT){manager=false;++deinits;}if(cfg.app_event_handler.event_cb)cfg.app_event_handler.event_cb(cfg.app_event_handler.user_data,ev,data);}
}
constexpr int NETWORK_PROV_SECURITY_1=1;
inline int network_prov_mgr_init(network_prov_mgr_config_t config){using namespace native_fixture;++managerInitAttempts;if(manager||direct){++overlaps;return ESP_ERR_INVALID_STATE;}manager=true;cfg=config;++inits;return ESP_OK;}
inline int network_prov_mgr_endpoint_create(const char*){return ESP_OK;}
inline int network_prov_mgr_start_provisioning(int security,const char* pop,const char* name,const char* key){
 using namespace native_fixture;
 if(onProvisioningStart)onProvisioningStart(security,pop,name,key);
 ++starts;schemes.push_back(cfg.scheme.kind);if(onStart)onStart();emit(NETWORK_PROV_START);return ESP_OK;
}
inline int network_prov_mgr_endpoint_register(const char*name,endpoint_cb_t cb,void*ctx){native_fixture::endpoints[name]={cb,ctx};if(std::string(name)=="blinker-config"){native_fixture::endpoint=cb;native_fixture::context=ctx;}return ESP_OK;}
inline void network_prov_mgr_stop_provisioning(){using namespace native_fixture;++stops;if(onStop)onStop();emit(NETWORK_PROV_END);if(autoDeinit)emit(NETWORK_PROV_DEINIT);}
inline void network_prov_mgr_deinit(){native_fixture::emit(NETWORK_PROV_DEINIT);}
