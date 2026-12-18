#ifndef BLINKER_V2_ARDUINO_ESP8266_WIFI_PLATFORM_H
#define BLINKER_V2_ARDUINO_ESP8266_WIFI_PLATFORM_H

#if !defined(ARDUINO_ARCH_ESP8266)
#error "Esp8266WiFiPlatform requires an ESP8266 Arduino target"
#endif

#include "../../ports/esp8266/Esp8266Storage.h"
#include "../../ports/esp8266/Esp8266WiFi.h"

#include <BlinkerV2/arduino/config/OfficialConfig.h>
#include <BlinkerV2/provisioning/WifiCredentialStore.h>

#include <ESP8266WiFi.h>
#include "../../config/TaskConfig.h"
#if BLINKER_ENABLE_TASKS
#include "../../ports/esp8266/Esp8266TaskFlash.h"
#endif
#if BLINKER_OFFICIAL_CLOUD_SESSION_TLS || BLINKER_OFFICIAL_MQTT_TLS
#include <WiFiClientSecureBearSSL.h>
#include <time.h>
extern "C" {
#include <user_interface.h>
}
#endif

#if BLINKER_RESOURCE_PROFILE != BLINKER_RESOURCE_PROFILE_SMALL
#error "This official platform is sized for the Small resource profile"
#endif

namespace blinker {
namespace integration {
namespace official_detail {

#if BLINKER_OFFICIAL_CLOUD_SESSION_TLS || BLINKER_OFFICIAL_MQTT_TLS
// The current official ECDSA certificate chain can exceed BearSSL's 15 second
// handshake budget at 80 MHz. Keep 160 MHz only while at least one secure
// socket is alive, then return to the frequency selected by the sketch.
class Esp8266TlsClient : public BearSSL::WiFiClientSecure {
public:
    Esp8266TlsClient() : boostHeld_(false) {}

    ~Esp8266TlsClient() override { stop(); }

    int connect(IPAddress address, uint16_t port) override {
        return connectWithBoost(address, port);
    }

    int connect(const String& host, uint16_t port) override {
        prepareConnect();
        const int result = BearSSL::WiFiClientSecure::connect(host, port);
        if (result == 0) releaseBoost();
        return result;
    }

    int connect(const char* host, uint16_t port) override {
        prepareConnect();
        const int result = BearSSL::WiFiClientSecure::connect(host, port);
        if (result == 0) releaseBoost();
        return result;
    }

    void stop() override {
        BearSSL::WiFiClientSecure::stop();
        releaseBoost();
    }

private:
    static uint8_t& boostUsers() {
        static uint8_t users = 0U;
        return users;
    }

    static uint8_t& baseFrequencyMHz() {
        static uint8_t frequency = 80U;
        return frequency;
    }

    void acquireBoost() {
        if (boostHeld_) return;
        uint8_t& users = boostUsers();
        if (users == 0U) {
            baseFrequencyMHz() = ESP.getCpuFreqMHz();
            if (baseFrequencyMHz() < 160U) {
                (void)system_update_cpu_freq(160U);
            }
        }
        if (users != UINT8_MAX) ++users;
        boostHeld_ = true;
    }

    void releaseBoost() {
        if (!boostHeld_) return;
        uint8_t& users = boostUsers();
        if (users != 0U) --users;
        boostHeld_ = false;
        if (users == 0U && baseFrequencyMHz() < 160U) {
            (void)system_update_cpu_freq(baseFrequencyMHz());
        }
    }

    void prepareConnect() {
        releaseBoost();
        acquireBoost();
        refreshCertificateTime();
    }

    int connectWithBoost(IPAddress address, uint16_t port) {
        prepareConnect();
        const int result =
            BearSSL::WiFiClientSecure::connect(address, port);
        if (result == 0) releaseBoost();
        return result;
    }

    void refreshCertificateTime() {
        setX509Time(time(nullptr));
    }

    bool boostHeld_;

    Esp8266TlsClient(const Esp8266TlsClient&);
    Esp8266TlsClient& operator=(const Esp8266TlsClient&);
};
#endif

class Esp8266WifiNetworkPlatform {
public:
#if BLINKER_OFFICIAL_CLOUD_SESSION_TLS
    typedef Esp8266TlsClient CloudSessionClient;
#else
    typedef WiFiClient CloudSessionClient;
#endif
#if BLINKER_OFFICIAL_MQTT_TLS
    typedef Esp8266TlsClient MqttClient;
#else
    typedef WiFiClient MqttClient;
#endif

    Esp8266WifiNetworkPlatform()
        : storage_(),
          wifiStorage_(
              storage_.wifiSelectorBlob(),
              storage_.wifiSlot0Blob(),
              storage_.wifiSlot1Blob(),
              storageConfig()),
          station_(),
          controlNetwork_(),
          mqttNetwork_() {}

    Result begin() {
        Result result = storage_.begin();
        if (result) result = wifiStorage_.begin();
        if (!result) end();
        return result;
    }

    void end() {
        wifiStorage_.end();
        storage_.end();
    }

    void configureSecurity() {
#if BLINKER_OFFICIAL_CLOUD_SESSION_TLS
        static BearSSL::X509List controlTrust(
            official::cloudSessionCaPem);
        controlNetwork_.setTrustAnchors(&controlTrust);
#endif
#if BLINKER_OFFICIAL_MQTT_TLS
        static BearSSL::X509List mqttTrust(official::mqttCaPem);
        mqttNetwork_.setTrustAnchors(&mqttTrust);
#endif
    }

    IAtomicBlobStore& deviceInstanceBlob() {
        return storage_.deviceInstanceBlob();
    }
    WifiCredentialStore& wifiCredentials() { return wifiStorage_; }
    IWifiStation& wifiStation() { return station_; }
    CloudSessionClient& controlNetwork() { return controlNetwork_; }
    MqttClient& mqttNetwork() { return mqttNetwork_; }
#if BLINKER_ENABLE_TASKS
    Esp8266TaskSnapshotBlobStore& taskStorage(){return taskStorage_;}
#endif

private:
    static WifiCredentialStoreConfig storageConfig() {
        WifiCredentialStoreConfig config;
        config.allowPlainFlash = official::allowPlainStorage;
        return config;
    }

    Esp8266EepromBlobBank storage_;
#if defined(BLINKER_ESP8266_ATOMIC_STORAGE_LAYOUT_HEADER)
    Esp8266ManualWifiCredentialStore wifiStorage_;
#else
    WifiCredentialStore wifiStorage_;
#endif
    Esp8266WifiStation station_;
    CloudSessionClient controlNetwork_;
    MqttClient mqttNetwork_;
#if BLINKER_ENABLE_TASKS
    Esp8266TaskFlash taskFlash_;
    Esp8266TaskSnapshotBlobStore taskStorage_{taskFlash_,Esp8266TaskReferenceLayout(BLINKER_ESP8266_TASK_SLOT0,BLINKER_ESP8266_TASK_SLOT1,BLINKER_ESP8266_REFERENCE_FLASH_BYTES,true)};
#endif

    Esp8266WifiNetworkPlatform(const Esp8266WifiNetworkPlatform&);
    Esp8266WifiNetworkPlatform& operator=(
        const Esp8266WifiNetworkPlatform&);
};

} // namespace official_detail
} // namespace integration
} // namespace blinker

#endif
