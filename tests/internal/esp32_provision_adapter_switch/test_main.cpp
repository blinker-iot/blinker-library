#include <BlinkerV2/arduino/ports/esp32/Esp32WiFiProv.h>
#include <esp_wifi.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <thread>
#include <mutex>
#include <condition_variable>

using namespace blinker;
extern void* adapterRegistryOtherTranslationUnit();
#define CHECK(x) do { if(!(x)) throw std::runtime_error(#x); } while(0)
FakeWiFi WiFi;
unsigned persistenceCalls=0;
static uint32_t tick=0;
static std::function<void()> delayHook;
uint32_t millis(){return tick;}
void delay(uint32_t value){tick+=value;if(delayHook){auto once=delayHook;delayHook=nullptr;once();}}
static network_prov_mgr_config_t config={};
static Endpoint endpoint=nullptr;
static void* endpointContext=nullptr;
static int inits=0,stops=0,deinits=0,createError=ESP_OK,initError=ESP_OK;
static bool autoClose=true,emitDeinit=true,up=false;
static std::function<void()> deinitHook;
static void event(network_prov_cb_event_t e,void* data=nullptr){
    if(config.app_event_handler.event_cb)config.app_event_handler.event_cb(config.app_event_handler.user_data,e,data);
}
esp_err_t network_prov_mgr_init(network_prov_mgr_config_t value){
    ++inits;if(initError!=ESP_OK)return initError;CHECK(!up);up=true;config=value;
    CHECK(config.scheme_event_handler.event_cb==nullptr);event(NETWORK_PROV_INIT);return ESP_OK;
}
esp_err_t network_prov_mgr_endpoint_create(const char* name){CHECK(std::strcmp(name,"blinker-config")==0);return createError;}
esp_err_t network_prov_mgr_start_provisioning(int security,const void* pop,const char* name,const char* key){
    CHECK(security==1);CHECK(pop==nullptr);CHECK(name!=nullptr);
    if(config.scheme.role==1)CHECK(key==nullptr);event(NETWORK_PROV_START);return ESP_OK;
}
esp_err_t network_prov_mgr_endpoint_register(const char*,Endpoint f,void* context){endpoint=f;endpointContext=context;return ESP_OK;}
void network_prov_mgr_deinit(){++deinits;up=false;if(emitDeinit)event(NETWORK_PROV_DEINIT);if(deinitHook)deinitHook();}
void network_prov_mgr_stop_provisioning(){
    ++stops;if(autoClose){event(NETWORK_PROV_END);network_prov_mgr_deinit();}
}
struct Keys:IDeviceKeyStore{
    DeviceKey key;int replaces=0,clears=0,loads=0;std::function<void()> hook;
    Keys(){key.bytes[0]=42;}
    Result load(DeviceKey& value)override{++loads;if(hook){auto once=hook;hook=nullptr;once();}value=key;return Result::success();}
    StorageProtection protection()const override{return StorageProtection::PlainFlash;}
    Result replace(const DeviceKey& value)override{key=value;++replaces;return Result::success();}
    Result clear()override{++clears;return Result::success();}
};
struct Sink:IWifiCredentialSink{
    int commits=0;std::function<void()> hook;
    ErrorCode outcome=ErrorCode::Ok;
    Result commit(const WifiNetworkConfig& value)override{++commits;CHECK(value.ssid.size==4);if(hook){auto once=hook;hook=nullptr;once();}return outcome==ErrorCode::Ok?Result::success():Result::failure(outcome);}
};
static DeviceInstanceId instance(){DeviceInstanceId id;id.bytes[0]=7;return id;}
static Esp32WifiProvConfig firstConfig(){
#if defined(BLINKER_ESP32_PROVISIONING_SOFTAP)
    return esp32SoftApWifiProvConfig("owned-ap",nullptr,"12345678");
#else
    return esp32BleWifiProvConfig("owned-ble",nullptr);
#endif
}
static esp_err_t info(Endpoint callback,void* context){
    const uint8_t request[]={2,1};uint8_t* output=nullptr;ssize_t size=0;
    const esp_err_t result=callback(1,request,2,&output,&size,context);
    if(result==ESP_OK){CHECK(size==24);CHECK(output[2]==0);CHECK(output[4]==7);}else CHECK(output==nullptr&&size==0);
    free(output);return result;
}
static void basic(){
    Keys keys;Sink sink;const auto id=instance();DeviceKeyProvisioningEndpoint real(id,keys);Esp32WifiProvAdapter adapter(real,sink);
    CHECK(adapter.begin(firstConfig()));CHECK(!adapter.shutdownComplete());CHECK(info(endpoint,endpointContext)==ESP_OK);
    wifi_sta_config_t wifi;memcpy(wifi.ssid,"test",4);event(NETWORK_PROV_WIFI_CRED_RECV,&wifi);event(NETWORK_PROV_WIFI_CRED_SUCCESS);
    // Match Core3.3.11's global END -> manager deinit, without adapter stop.
    event(NETWORK_PROV_END);network_prov_mgr_deinit();adapter.poll();CHECK(adapter.state()==Esp32WifiProvState::Complete);
    adapter.end();CHECK(adapter.shutdownComplete());CHECK(keys.clears==0&&keys.replaces==0&&sink.commits==1);
}
#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
static void repeatAndStale(){
    Keys keys;Sink sink;const auto id=instance();DeviceKeyProvisioningEndpoint real(id,keys);Esp32WifiProvAdapter adapter(real,sink);
    for(int i=0;i<8;++i){
        CHECK(adapter.begin(i%2?esp32SoftApWifiProvConfig("ap",nullptr,"12345678"):esp32BleWifiProvConfig("ble",nullptr)));
        const auto oldConfig=config;const auto oldEndpoint=endpoint;void* oldContext=endpointContext;
        CHECK(config.scheme.role==(i%2?2:1));CHECK(info(endpoint,endpointContext)==ESP_OK);adapter.end();CHECK(adapter.shutdownComplete());
        CHECK(adapter.begin(i%2?esp32BleWifiProvConfig("ble",nullptr):esp32SoftApWifiProvConfig("ap",nullptr,"12345678")));
        oldConfig.app_event_handler.event_cb(oldConfig.app_event_handler.user_data,NETWORK_PROV_DEINIT,nullptr);
        CHECK(!adapter.shutdownComplete());CHECK(info(oldEndpoint,oldContext)==ESP_ERR_INVALID_STATE);CHECK(!adapter.deviceKeyInstalled());
        adapter.end();CHECK(adapter.shutdownComplete());
    }
    CHECK(keys.clears==0&&keys.replaces==0);
}
static void deferredRequest(){
    Keys keys;Sink sink;const auto id=instance();DeviceKeyProvisioningEndpoint real(id,keys);Esp32WifiProvAdapter adapter(real,sink);
    CHECK(adapter.begin(firstConfig()));int before=stops;
    keys.hook=[&]{adapter.end();CHECK(stops==before);CHECK(!adapter.shutdownComplete());CHECK(!adapter.begin(firstConfig()));};
    CHECK(info(endpoint,endpointContext)==ESP_OK);CHECK(stops==before);
    adapter.poll();CHECK(stops==before+1);CHECK(adapter.shutdownComplete());adapter.end();CHECK(adapter.state()==Esp32WifiProvState::Stopped);
    CHECK(adapter.begin(esp32SoftApWifiProvConfig("ap",nullptr,"12345678")));adapter.end();CHECK(adapter.shutdownComplete());
    CHECK(keys.clears==0&&keys.replaces==0);
}
static void deferredCredentials(){
    Keys keys;Sink sink;const auto id=instance();DeviceKeyProvisioningEndpoint real(id,keys);Esp32WifiProvAdapter adapter(real,sink);
    CHECK(adapter.begin(firstConfig()));const int before=stops;
    sink.hook=[&]{adapter.end();CHECK(stops==before);CHECK(!adapter.shutdownComplete());};
    wifi_sta_config_t wifi;memcpy(wifi.ssid,"test",4);event(NETWORK_PROV_WIFI_CRED_RECV,&wifi);
    CHECK(stops==before);adapter.poll();CHECK(stops==before+1);CHECK(adapter.shutdownComplete());adapter.end();
}
static void delayedClose(){
    Keys keys;Sink sink;const auto id=instance();DeviceKeyProvisioningEndpoint real(id,keys);Esp32WifiProvAdapter a(real,sink),other(real,sink);
    autoClose=false;CHECK(a.begin(firstConfig()));const int before=stops;const uint32_t started=tick;
    a.end();CHECK(tick-started==3000);CHECK(!a.shutdownComplete());CHECK(stops==before+1);
    const uint32_t noRenew=tick;a.end();CHECK(tick==noRenew);
    for(int i=0;i<10;++i)a.poll();CHECK(stops==before+1);CHECK(!other.begin(firstConfig()));
    event(NETWORK_PROV_END);CHECK(!a.shutdownComplete());network_prov_mgr_deinit();a.poll();CHECK(a.shutdownComplete());a.end();
    autoClose=true;CHECK(other.begin(esp32SoftApWifiProvConfig("ap",nullptr,"12345678")));other.end();CHECK(other.shutdownComplete());
}
static void deinitWhileRequestActive(){
    Keys keys;Sink sink;const auto id=instance();DeviceKeyProvisioningEndpoint real(id,keys);Esp32WifiProvAdapter adapter(real,sink);
    CHECK(adapter.begin(firstConfig()));keys.hook=[&]{network_prov_mgr_deinit();CHECK(!adapter.shutdownComplete());CHECK(!adapter.begin(firstConfig()));};
    CHECK(info(endpoint,endpointContext)==ESP_OK);CHECK(adapter.shutdownComplete());adapter.end();
}
static void failedBeforeStart(){
    Keys keys;Sink sink;const auto id=instance();DeviceKeyProvisioningEndpoint real(id,keys);Esp32WifiProvAdapter adapter(real,sink);
    createError=ESP_FAIL;emitDeinit=false;const int before=deinits;
    CHECK(!adapter.begin(firstConfig()));CHECK(!adapter.shutdownComplete());adapter.end();CHECK(!adapter.shutdownComplete());
    adapter.poll();CHECK(deinits==before+1);event(NETWORK_PROV_DEINIT);CHECK(adapter.shutdownComplete());adapter.end();
    createError=ESP_OK;emitDeinit=true;CHECK(adapter.begin(firstConfig()));adapter.end();
}
static void threadedInFlight(){
    Keys keys;Sink sink;const auto id=instance();DeviceKeyProvisioningEndpoint real(id,keys);Esp32WifiProvAdapter adapter(real,sink);
    CHECK(adapter.begin(firstConfig()));std::mutex mutex;std::condition_variable cv;bool entered=false,release=false;
    keys.hook=[&]{std::unique_lock<std::mutex> lock(mutex);entered=true;cv.notify_one();cv.wait(lock,[&]{return release;});};
    const auto callback=endpoint;void* token=endpointContext;esp_err_t result=ESP_FAIL;
    std::thread worker([&]{result=info(callback,token);});
    {std::unique_lock<std::mutex> lock(mutex);cv.wait(lock,[&]{return entered;});}
    const int before=stops;adapter.end();const bool held=!adapter.shutdownComplete();
    adapter.poll();const bool noStop=stops==before;
    const bool noNewWindow=!adapter.begin(esp32SoftApWifiProvConfig("ap",nullptr,"12345678"));
    const bool rejectsClosing=info(callback,token)==ESP_ERR_INVALID_STATE;
    {std::lock_guard<std::mutex> lock(mutex);release=true;}cv.notify_one();worker.join();
    CHECK(held&&noStop&&noNewWindow&&rejectsClosing&&result==ESP_OK);
    adapter.poll();CHECK(stops==before+1);CHECK(adapter.shutdownComplete());adapter.end();CHECK(keys.clears==0&&keys.replaces==0);
}
static void failedInitOwnsNothing(){
    Keys keys;Sink sink;const auto id=instance();DeviceKeyProvisioningEndpoint real(id,keys);Esp32WifiProvAdapter adapter(real,sink);
    initError=ESP_ERR_INVALID_STATE;const int old=deinits;CHECK(!adapter.begin(firstConfig()));CHECK(adapter.shutdownComplete());CHECK(deinits==old);
    adapter.end();initError=ESP_OK;CHECK(adapter.begin(firstConfig()));adapter.end();CHECK(adapter.shutdownComplete());
}
static void stickyWindowFailure(){
    Keys keys;Sink sink;const auto id=instance();DeviceKeyProvisioningEndpoint real(id,keys);Esp32WifiProvAdapter adapter(real,sink);
    wifi_sta_config_t wifi;memcpy(wifi.ssid,"test",4);
    // A real credentials callback fails while end() is already waiting. Its
    // return retires the callback; end then sees DEINIT and clears transient state.
    CHECK(adapter.begin(firstConfig()));sink.outcome=ErrorCode::AuthenticationRequired;
    std::mutex mutex;std::condition_variable cv;bool entered=false,release=false;
    sink.hook=[&]{std::unique_lock<std::mutex> lock(mutex);entered=true;cv.notify_one();cv.wait(lock,[&]{return release;});};
    std::thread worker([&]{event(NETWORK_PROV_WIFI_CRED_RECV,&wifi);});
    {std::unique_lock<std::mutex> lock(mutex);cv.wait(lock,[&]{return entered;});}
    delayHook=[&]{{std::lock_guard<std::mutex> lock(mutex);release=true;}cv.notify_one();worker.join();};
    adapter.end();CHECK(adapter.shutdownComplete());CHECK(adapter.state()==Esp32WifiProvState::Stopped);
    CHECK(adapter.lastError()==ErrorCode::Ok);CHECK(adapter.windowError()==ErrorCode::AuthenticationRequired);
    auto invalid=firstConfig();invalid.serviceName=nullptr;CHECK(!adapter.begin(invalid));
    CHECK(adapter.windowError()==ErrorCode::AuthenticationRequired);
    {Esp32WifiProvAdapter other(real,sink);CHECK(other.begin(firstConfig()));
     CHECK(!adapter.begin(firstConfig()));CHECK(adapter.windowError()==ErrorCode::AuthenticationRequired);
     other.end();CHECK(other.shutdownComplete());}
    CHECK(adapter.begin(firstConfig()));CHECK(adapter.windowError()==ErrorCode::Ok);
    sink.outcome=ErrorCode::WouldBlock;event(NETWORK_PROV_WIFI_CRED_RECV,&wifi);
    CHECK(adapter.windowError()==ErrorCode::WouldBlock);
    sink.outcome=ErrorCode::InternalError;event(NETWORK_PROV_WIFI_CRED_RECV,&wifi);
    CHECK(adapter.windowError()==ErrorCode::WouldBlock);CHECK(!adapter.begin(firstConfig()));
    CHECK(adapter.windowError()==ErrorCode::WouldBlock);adapter.end();CHECK(adapter.windowError()==ErrorCode::WouldBlock);
    CHECK(adapter.begin(firstConfig()));CHECK(adapter.windowError()==ErrorCode::Ok);
    autoClose=false;adapter.end();CHECK(!adapter.shutdownComplete());CHECK(adapter.lastError()==ErrorCode::WouldBlock);
    CHECK(adapter.windowError()==ErrorCode::Ok);CHECK(!adapter.begin(firstConfig()));CHECK(adapter.windowError()==ErrorCode::Ok);
    network_prov_mgr_deinit();adapter.poll();adapter.end();autoClose=true;
    CHECK(adapter.shutdownComplete());CHECK(adapter.windowError()==ErrorCode::Ok);
    CHECK(keys.clears==0&&keys.replaces==0);
}
#endif
int main(){try{
    basic();
#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
    CHECK(adapterRegistryOtherTranslationUnit()==&esp32_prov_dual_detail::dualRegistry());
    repeatAndStale();deferredRequest();deferredCredentials();delayedClose();deinitWhileRequestActive();failedBeforeStart();threadedInFlight();failedInitOwnsNothing();stickyWindowFailure();
#endif
    std::printf("PASS adapter bytes=%zu init=%d stop=%d deinit=%d\n",sizeof(Esp32WifiProvAdapter),inits,stops,deinits);return 0;
}catch(const std::exception& e){std::fprintf(stderr,"FAIL %s\n",e.what());return 1;}}
