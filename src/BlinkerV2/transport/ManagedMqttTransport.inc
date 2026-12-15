#include "ManagedMqttTransport.h"

namespace blinker {

ManagedMqttTransport::ManagedMqttTransport(
    ISessionProvider& sessionProvider,
    MqttFrameTransport& mqttTransport)
    : sessionProvider_(sessionProvider),
      mqttTransport_(mqttTransport),
      appliedGeneration_(0),
      started_(false),
      networkAvailable_(true),
      refreshRequested_(false),
      bindingError_(ErrorCode::Ok) {}

Result ManagedMqttTransport::start() {
    if (started_) return Result::success();
    started_ = true;
    appliedGeneration_ = 0;
    refreshRequested_ = false;
    bindingError_ = ErrorCode::Ok;
    sessionProvider_.setNetworkAvailable(networkAvailable_);
    mqttTransport_.setNetworkAvailable(networkAvailable_);
    const Result result = sessionProvider_.start();
    if (!result) {
        started_ = false;
        return result;
    }
    return Result::success();
}

void ManagedMqttTransport::setNetworkAvailable(bool available) {
    if (networkAvailable_ == available) return;
    networkAvailable_ = available;
    sessionProvider_.setNetworkAvailable(available);
    mqttTransport_.setNetworkAvailable(available);
}

void ManagedMqttTransport::stop() {
    mqttTransport_.stop();
    sessionProvider_.stop();
    appliedGeneration_ = 0;
    refreshRequested_ = false;
    bindingError_ = ErrorCode::Ok;
    started_ = false;
}

void ManagedMqttTransport::poll(uint32_t budgetMicros) {
    poll(budgetMicros, nullptr, nullptr);
}

bool ManagedMqttTransport::canHoldCurrentSession() const {
    return appliedGeneration_ != 0U &&
        appliedGeneration_ == sessionProvider_.credentialGeneration() &&
        mqttTransport_.state() == TransportState::Online && sessionProvider_.canDeferRefresh();
}

bool ManagedMqttTransport::beforeCredentialCommit(void* context) {
    CommitContext& commit = *static_cast<CommitContext*>(context);
    ManagedMqttTransport& self = commit.owner;
    if (self.canHoldCurrentSession()) {
        const uint32_t receiveBudget = commit.remainingBudget / 2U;
        self.mqttTransport_.poll(receiveBudget);
        commit.remainingBudget -= receiveBudget;
    }
    if (!self.started_ || !self.networkAvailable_) return true;
    return commit.gate != nullptr && commit.gate(commit.gateContext);
}

void ManagedMqttTransport::poll(uint32_t budgetMicros, SessionRefreshGate gate, void* context) {
    if (!started_ || !networkAvailable_) return;
    const uint32_t controlBudget = budgetMicros / 2U;
    uint32_t transportBudget = budgetMicros - controlBudget;
    if (canHoldCurrentSession()) {
        // Deliver already queued RX before deciding to rotate credentials.
        // Ordinary callers need this too, even without a management gate.
        const uint32_t receiveBudget = transportBudget / 2U;
        mqttTransport_.poll(receiveBudget);
        transportBudget -= receiveBudget;
        if (!started_ || !networkAvailable_) return;
    }
    // Deferring only applyCredentials would be too late: a successful provider
    // poll also overwrites the credential arena borrowed by the old MQTT path.
    const bool requested = gate != nullptr && gate(context);
    if (!started_ || !networkAvailable_) return;
    const bool defer = requested && canHoldCurrentSession();
    CommitContext commit = {*this, transportBudget, gate, context};
    if (!defer) sessionProvider_.pollWithCommitGate(controlBudget, &beforeCredentialCommit, &commit);
    if (!started_ || !networkAvailable_) return;

    if (sessionProvider_.state() == SessionProviderState::Failed) {
        mqttTransport_.stop();
        bindingError_ = sessionProvider_.lastError();
        return;
    }

    if (sessionProvider_.state() == SessionProviderState::Ready &&
        sessionProvider_.credentialGeneration() != appliedGeneration_) {
        const Result result = applyCredentials();
        if (!result) {
            if (result.code() == ErrorCode::AuthenticationRequired &&
                !refreshRequested_ && sessionProvider_.requestRefresh()) {
                refreshRequested_ = true;
            } else if (result.code() != ErrorCode::AuthenticationRequired) {
                bindingError_ = result.code();
            }
            return;
        }
    }

    mqttTransport_.poll(transportBudget);
    if (mqttTransport_.state() == TransportState::Error &&
        mqttTransport_.lastError() == ErrorCode::AuthenticationRequired &&
        !refreshRequested_) {
        if (sessionProvider_.requestRefresh()) {
            refreshRequested_ = true;
        }
    }
}

Result ManagedMqttTransport::applyCredentials() {
    SessionCredentials credentials;
    Result result = sessionProvider_.credentials(credentials);
    if (!result) return result;
    mqttTransport_.stop();
    result = mqttTransport_.configure(credentials);
    if (!result) return result;
    result = mqttTransport_.start();
    if (!result) return result;
    appliedGeneration_ = sessionProvider_.credentialGeneration();
    refreshRequested_ = false;
    return Result::success();
}

TransportState ManagedMqttTransport::state() const {
    if (!started_) return TransportState::Stopped;
    if (bindingError_ != ErrorCode::Ok) return TransportState::Error;
    if (!networkAvailable_) return TransportState::Starting;
    if (appliedGeneration_ != 0U &&
        mqttTransport_.state() == TransportState::Online) {
        return TransportState::Online;
    }
    if (sessionProvider_.state() == SessionProviderState::Failed) {
        return TransportState::Error;
    }
    if (sessionProvider_.state() == SessionProviderState::Backoff) {
        return TransportState::Backoff;
    }
    if (appliedGeneration_ == 0U ||
        sessionProvider_.state() == SessionProviderState::Requesting ||
        sessionProvider_.state() == SessionProviderState::Idle) {
        return TransportState::Starting;
    }
    return mqttTransport_.state();
}

ErrorCode ManagedMqttTransport::lastError() const {
    if (bindingError_ != ErrorCode::Ok) return bindingError_;
    if (sessionProvider_.state() == SessionProviderState::Failed ||
        sessionProvider_.state() == SessionProviderState::Backoff) {
        return sessionProvider_.lastError();
    }
    if (mqttTransport_.state() == TransportState::Error ||
        mqttTransport_.state() == TransportState::Backoff) {
        return mqttTransport_.lastError();
    }
    return ErrorCode::Ok;
}

TransportCapabilities ManagedMqttTransport::capabilities() const {
    return mqttTransport_.capabilities();
}

Result ManagedMqttTransport::send(
    ByteView frame,
    const SendTarget& target) {
    if (state() != TransportState::Online) {
        return Result::failure(ErrorCode::NotConnected);
    }
    return mqttTransport_.send(frame, target);
}

void ManagedMqttTransport::setReceiver(
    FrameReceiver receiver,
    void* context) {
    mqttTransport_.setReceiver(receiver, context);
}

void ManagedMqttTransport::setSessionHandlers(
    FrameSessionHandler connected,
    FrameSessionHandler disconnected,
    void* context) {
    mqttTransport_.setSessionHandlers(connected, disconnected, context);
}

} // namespace blinker
