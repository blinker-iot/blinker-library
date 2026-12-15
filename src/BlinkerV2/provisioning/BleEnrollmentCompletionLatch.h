#ifndef BLINKER_BLE_ENROLLMENT_COMPLETION_LATCH_H
#define BLINKER_BLE_ENROLLMENT_COMPLETION_LATCH_H
#include "BleEnrollmentApplication.h"

namespace blinker {
// Product-local wrapper around the original signed application. Completion is
// captured synchronously, before a same-poll disconnect clears its Idle state.
class BleEnrollmentCompletionLatch final : public ILocalProvisioningApplication {
public:
    typedef uint32_t (*SentCounter)(void*);
    BleEnrollmentCompletionLatch(BleEnrollmentApplication& app,IDeviceAccessStore& access,
        SentCounter counter,void* context)
        :app_(app),access_(access),counter_(counter),context_(context),admin_(),digest_(),
        epoch_(0),floor_(0),installed_(false),settled_(false),recovery_(false){}
    Result beginSession(ByteView locator)override{return app_.beginSession(locator);}
    Result secureSessionReady(ByteView transcript)override{return app_.secureSessionReady(transcript);}
    void endSession()override{app_.endSession();} // Never clears installation/recovery facts.
    Result handle(ByteView request,MutableByteSpan workspace,MutableByteSpan output,ByteView& response)override;
    void observe(bool pendingResponse,bool retired);
    Result verifyInstalledRoot();
    bool installed()const{return installed_;}
    bool settled()const{return settled_;}
    bool requiresRecovery()const{return recovery_;}
private:
    BleEnrollmentApplication& app_;IDeviceAccessStore& access_;SentCounter counter_;void* context_;
    uint8_t admin_[16],digest_[32];uint32_t epoch_,floor_;bool installed_,settled_,recovery_;
};
}
#endif
