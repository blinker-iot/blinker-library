#ifndef BLINKER_V2_ARDUINO_UNO_R4_WIFI_PRODUCT_H
#define BLINKER_V2_ARDUINO_UNO_R4_WIFI_PRODUCT_H

#if !defined(ARDUINO_ARCH_RENESAS_UNO) && \
    !defined(ARDUINO_ARCH_RENESAS)
#error "UnoR4WiFiProduct requires an Arduino Renesas target"
#endif

#include "../../internal/WiFiProduct.h"
#include "UnoR4WiFiPlatform.h"
#include <BlinkerV2/api/WifiDeviceKeyProfile.h>
#include <BlinkerV2/api/TaskSupport.h>
#include "../../config/TaskConfig.h"
#if defined(BLINKER_ENABLE_TASKS) && BLINKER_ENABLE_TASKS
#include "../../ports/uno_r4/UnoR4TaskBuildContract.h"
#include "UnoR4WiFiTaskExtension.h"
#endif
#if defined(BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER) && BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER
#include "UnoR4SecureCarrierExtension.h"
#elif defined(BLINKER_INTERNAL_R4_UNO_WIFI_ADMIN) && BLINKER_INTERNAL_R4_UNO_WIFI_ADMIN
#include "UnoR4WifiAdminExtension.h"
#endif

namespace blinker {
namespace integration {
namespace official_detail {

#if defined(BLINKER_ENABLE_TASKS) && BLINKER_ENABLE_TASKS
typedef RenesasUnoWifiTaskExtension<DeviceKeyWifiStack<RenesasUnoWifiNetworkPlatform>,
    BLINKER_TASK_CAPACITY> RenesasUnoSelectedBaseExtension;
#else
typedef NoWifiProductExtension RenesasUnoSelectedBaseExtension;
#endif
#if defined(BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER) && BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER
typedef RenesasUnoSecureCarrierExtension<DeviceKeyWifiStack<RenesasUnoWifiNetworkPlatform>,
    RenesasUnoSelectedBaseExtension> RenesasUnoSelectedExtension;
#elif defined(BLINKER_INTERNAL_R4_UNO_WIFI_ADMIN) && BLINKER_INTERNAL_R4_UNO_WIFI_ADMIN
typedef RenesasUnoWifiAdminExtension<DeviceKeyWifiStack<RenesasUnoWifiNetworkPlatform>,
    RenesasUnoSelectedBaseExtension> RenesasUnoSelectedExtension;
#else
typedef RenesasUnoSelectedBaseExtension RenesasUnoSelectedExtension;
#endif
typedef DeviceKeyWifiProduct<RenesasUnoWifiNetworkPlatform,RenesasUnoSelectedExtension>
    RenesasUnoDeviceKeyWifiProduct;

inline RenesasUnoDeviceKeyWifiProduct& renesasUnoWifiProduct() {
    static RenesasUnoDeviceKeyWifiProduct instance;
    return instance;
}

} // namespace official_detail

#if defined(BLINKER_ENABLE_TASKS) && BLINKER_ENABLE_TASKS
template <>
struct TaskSupport<WifiDeviceKeyProfile> {
    template <typename... T>
    static Result configure(Property<T>&... properties) {
        const Result ready = official_detail::renesasUnoTaskBuildReady();
        if (!ready) return ready;
        return official_detail::renesasUnoWifiProduct().extension().configure(properties...);
    }
};
#endif

inline IProductLifecycle& lifecycle(const WifiDeviceKeyProfile& profile) {
    official_detail::RenesasUnoDeviceKeyWifiProduct& selected =
        official_detail::renesasUnoWifiProduct();
    (void)selected.configure(
        profile.ssid(),
        profile.password(),
        profile.deviceKey());
    return selected.lifecycle();
}

} // namespace integration
} // namespace blinker

#endif
