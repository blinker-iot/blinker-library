#ifndef BLINKER_ARDUINO_OTA_MAINTENANCE_WINDOW_H
#define BLINKER_ARDUINO_OTA_MAINTENANCE_WINDOW_H

#include "SignedReceiver.h"

namespace blinker { namespace ota { namespace detail {

// A single client per explicit arm. When closed, poll() never touches the
// radio, server or client. Network ownership stays with the WiFi product.
template<class Transport, class Engine>
class MaintenanceWindow {
public:
    explicit MaintenanceWindow(uint16_t port = 3233) : transport_(port) {}
    ~MaintenanceWindow() { cancel(); }
    MaintenanceWindow(const MaintenanceWindow&) = delete;
    MaintenanceWindow& operator=(const MaintenanceWindow&) = delete;

    bool active() const { return active_; }
    State state() const { return receiver_.state(); }
    uint32_t received() const { return receiver_.received(); }
    uint32_t releaseSequence() const { return receiver_.releaseSequence(); }

    bool arm(const Policy& policy, uint32_t now) {
        if (active_ || state() == State::Staged || state() == State::CommitFailed ||
            !configured(policy) || !transport_.online() || !transport_.listen()) return false;
        policy_ = policy;
        openedAt_ = now;
        active_ = true;
        return true;
    }

    State cancel() {
        if (!active_) return state();
        if (receiver_.busy()) {
            receiver_.cancel();
            transport_.closeClient();
        }
        close();
        return state();
    }

    State poll(uint32_t now) {
        if (!active_) return state();
        if (!transport_.online()) return cancel();
        if (!receiver_.busy()) {
            if (uint32_t(now - openedAt_) >= 60000U) return cancel();
            if (!transport_.accept()) return state();
            if (!receiver_.start(policy_, now)) {
                transport_.closeClient();
                close();
                return state();
            }
        }
        const State result = receiver_.poll(transport_.client(), now);
        if (!receiver_.busy()) {
            if (result != State::Disconnected && result != State::Timeout)
                transport_.reply(result == State::Staged ? "STAGED\n" :
                    result == State::CommitFailed ? "OUTCOME_UNKNOWN\n" : "NOT_STAGED\n");
            transport_.closeClient();
            close();
        }
        return result;
    }

private:
    void close() {
        transport_.stop();
        active_ = false;
    }

    Transport transport_;
    Engine receiver_;
    Policy policy_{};
    uint32_t openedAt_ = 0;
    bool active_ = false;
};

} } } // namespace blinker::ota::detail

#endif
