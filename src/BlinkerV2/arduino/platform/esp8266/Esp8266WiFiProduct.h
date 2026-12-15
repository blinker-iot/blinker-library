#ifndef BLINKER_V2_ARDUINO_ESP8266_WIFI_PRODUCT_H
#define BLINKER_V2_ARDUINO_ESP8266_WIFI_PRODUCT_H

#if !defined(ARDUINO_ARCH_ESP8266)
#error "Esp8266WiFiProduct requires an ESP8266 Arduino target"
#endif

#include "../../internal/WiFiProduct.h"
#include "Esp8266WiFiPlatform.h"
#include <BlinkerV2/api/WifiDeviceKeyProfile.h>
#include <BlinkerV2/api/TaskSupport.h>
#include "../../config/TaskConfig.h"
#if BLINKER_ENABLE_TASKS
#if !defined(BLINKER_INTERNAL_ESP8266_TASKS) || BLINKER_INTERNAL_ESP8266_TASKS != 1 || BLINKER_TASK_CAPACITY != 4
#error "Explicit ESP8266 Tasks4 reference admission required"
#endif
#include "Esp8266WiFiTaskExtension.h"
#endif

namespace blinker {
namespace integration {
namespace official_detail {

#if BLINKER_ENABLE_TASKS
typedef DeviceKeyWifiProduct<Esp8266WifiNetworkPlatform,Esp8266WifiTaskExtension<DeviceKeyWifiStack<Esp8266WifiNetworkPlatform>,4>>
#else
typedef DeviceKeyWifiProduct<Esp8266WifiNetworkPlatform>
#endif
    Esp8266DeviceKeyWifiProduct;

inline Esp8266DeviceKeyWifiProduct& esp8266WifiProduct() {
    static Esp8266DeviceKeyWifiProduct instance;
    return instance;
}

} // namespace official_detail

#if BLINKER_ENABLE_TASKS
template <>
struct TaskSupport<WifiDeviceKeyProfile> {
    template <typename... T>
    static Result configure(Property<T>&... properties) {
        return official_detail::esp8266WifiProduct().extension().configure(properties...);
    }
};
#endif

inline IProductLifecycle& lifecycle(const WifiDeviceKeyProfile& profile) {
    official_detail::Esp8266DeviceKeyWifiProduct& selected =
        official_detail::esp8266WifiProduct();
    (void)selected.configure(
        profile.ssid(),
        profile.password(),
        profile.deviceKey());
    return selected.lifecycle();
}

} // namespace integration
} // namespace blinker

#endif
