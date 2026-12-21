#ifndef BLINKER_API_PRODUCT_H
#define BLINKER_API_PRODUCT_H

#include "Device.h"
#include "../interface/IProductLifecycle.h"

namespace blinker {

struct ProductStatus {
    ProductLifecycleState state;
    ErrorCode lastError;
    bool started;
    bool networkReady;
    bool localReady;
    bool cloudReady;

    ProductStatus()
        : state(ProductLifecycleState::Stopped),
          lastError(ErrorCode::Ok),
          started(false),
          networkReady(false),
          localReady(false),
          cloudReady(false) {}
};

// The single public lifecycle facade shared by every platform and connectivity
// profile. Platform integrations implement IProductLifecycle; this class owns
// no native client, transport, buffer or platform service.
class Product {
public:
    Product(Device& device, IProductLifecycle& lifecycle)
        : device_(device),
          lifecycle_(lifecycle),
          attached_(false),
          started_(false),
          lastError_(ErrorCode::Ok) {}

    ~Product() { end(); }

    Result begin(ITimeSync* time = nullptr) {
        if (started_) {
            return Result::failure(ErrorCode::AlreadyExists);
        }

        Result result = Result::success();
        if (!attached_) {
            result = lifecycle_.attach(device_.client());
            if (result) attached_ = true;
        }
        if (result && time != nullptr) result = lifecycle_.attachTime(device_.client(), *time);
        if (result) result = device_.prepare();
        const bool startAttempted = result.ok();
        if (startAttempted) result = lifecycle_.start();
        if (!result) {
            if (startAttempted) lifecycle_.stop();
            lastError_ = result.code();
            return result;
        }

        started_ = true;
        lastError_ = ErrorCode::Ok;
        return Result::success();
    }

    void run(uint32_t totalBudgetMicros = 1000U) {
        if (started_ || lifecycle_.hasPendingStop()) lifecycle_.poll(totalBudgetMicros);
    }

    void end() {
        if (!started_) return;
        lifecycle_.stop();
        started_ = false;
        lastError_ = ErrorCode::Ok;
    }

    Result resetAccess() {
        return reset(
            ProductCapabilityAccessReset,
            &IProductLifecycle::resetAccess);
    }

    Result resetNetwork() {
        return reset(
            ProductCapabilityNetworkReset,
            &IProductLifecycle::resetNetwork);
    }

    // Same keyed EVENT as Event<StringView>::emit, directed only to the cloud.
    bool pushReady() const;
    Result push(StringView message);

    Result switchProvisioning(ProvisioningTransport transport) {
        if (!validProvisioningTransport(transport)) {
            lastError_ = ErrorCode::InvalidArgument;
            return Result::failure(lastError_);
        }
        if (!attached_ || !started_) {
            lastError_ = ErrorCode::NotConfigured;
            return Result::failure(lastError_);
        }
        if (!capabilities().supports(ProductCapabilityProvisioningSwitch)) {
            lastError_ = ErrorCode::UnsupportedFeature;
            return Result::failure(lastError_);
        }
        const Result result = lifecycle_.switchProvisioning(transport);
        lastError_ = result.code();
        return result;
    }

    ProductStatus status() const {
        const ProductLifecycleStatus lifecycleStatus = lifecycle_.status();
        const ClientStatus clientStatus = device_.status();
        ProductStatus result;
        result.state = lifecycleStatus.state;
        result.lastError = lastError_ != ErrorCode::Ok
                               ? lastError_
                               : lifecycleStatus.lastError;
        result.started = started_;
        result.networkReady = lifecycleStatus.networkReady;
        result.localReady = clientStatus.localReady;
        result.cloudReady = clientStatus.cloudReady;
        return result;
    }

    ProductCapabilities capabilities() const {
        return lifecycle_.capabilities();
    }

    const OutboundSchedulerCounters& outboundCounters() const {
        return device_.outboundCounters();
    }

    const TelemetryCounters& telemetryCounters() const {
        return device_.telemetryCounters();
    }

private:
    Result resolvePushTarget(SendTarget& target, const StringView* message) const;

    typedef Result (IProductLifecycle::*ResetOperation)();

    Result reset(
        ProductCapability capability,
        ResetOperation operation) {
        if (!attached_) {
            lastError_ = ErrorCode::NotConfigured;
            return Result::failure(lastError_);
        }
        if (!capabilities().supports(capability)) {
            lastError_ = ErrorCode::UnsupportedFeature;
            return Result::failure(lastError_);
        }

        const bool restart = started_;
        if (restart) {
            lifecycle_.stop();
            started_ = false;
        }

        Result result = (lifecycle_.*operation)();
        if (result && restart) {
            result = lifecycle_.start();
            if (result) {
                started_ = true;
            } else {
                lifecycle_.stop();
            }
        }
        lastError_ = result.code();
        return result;
    }

    Device& device_;
    IProductLifecycle& lifecycle_;
    bool attached_;
    bool started_;
    ErrorCode lastError_;

    Product(const Product&);
    Product& operator=(const Product&);
};

#if UINTPTR_MAX <= UINT32_MAX
static_assert(
    sizeof(Product) <= 16U,
    "Public Product facade exceeds its 32-bit ABI gate");
#endif

} // namespace blinker

#endif
