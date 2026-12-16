#pragma once
// Separate maintenance operation. Do not include in the product sketch.
// Never invoke on boot, after an unresolved attempt, or from a network request.
#include "Continuation.h"

namespace continuation {
class FirstTaskAdmission {
public:
    FirstTaskAdmission() = default;
    FirstTaskAdmission(const FirstTaskAdmission&) = delete;
    FirstTaskAdmission& operator=(const FirstTaskAdmission&) = delete;

    // External operator approval is specific to the physical board, ownership
    // of the reserved layout and this one attempt. It is not task authority.
    template<class Bank>
    bool admitOnce(bool boardAndReservationConfirmed, Bank& bank,
                   const uint8_t (&instance)[16], IEsp8266TaskFlash& flash,
                   const Esp8266TaskReferenceLayout& layout) {
        if (consumed_ || !boardAndReservationConfirmed || !exactLayout(layout)) return false;
        consumed_ = true;
        WifiCredentialProfile profile;
        const bool owned = existingNetwork(bank, instance, profile);
        clearWifiCredentialProfile(profile);
        if (!owned || !esp8266_storage_detail::requireErasedPair(flash, layout.slot0, layout.slot1))
            return false;
        std::unique_ptr<Media> tasks(new (std::nothrow) Media(flash, layout));
        return tasks && tasks->initializeErasedReferenceMedia() && tasks->requireFreshAdmission();
    }
private:
    bool consumed_ = false;
};
} // namespace continuation
