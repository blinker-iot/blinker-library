#ifndef BLINKER_UNO_SECURE_CARRIER_PARTICIPANT_H
#define BLINKER_UNO_SECURE_CARRIER_PARTICIPANT_H
#include "../protocol/uno/SecureCarrierMailbox.h"
#include "../interface/ILocalProvisioningApplication.h"
#include "../interface/IClock.h"
namespace blinker {
class IUnoSecureCarrierTransport {
public:
    virtual ~IUnoSecureCarrierTransport(){}
    // Synchronous typed transaction: TX must be consumed before reply aliases
    // cell. WouldBlock guarantees ZERO I/O/side effects; every other failure
    // is treated as uncertain. No async buffer, generic endpoint or retry.
    virtual Result exchange(uno_carrier::Op op,ByteView request,MutableByteSpan cell,
        ByteView& reply,uint32_t timeoutMillis)=0;
};
class IUnoSecureCarrierAdmission {
public:
    virtual ~IUnoSecureCarrierAdmission(){}
    virtual Result validate(uno_carrier::Mode mode,uint32_t originalPhysicalOpenedAt)=0;
};
class UnoSecureCarrierParticipant {
public:
    UnoSecureCarrierParticipant(ILocalProvisioningApplication& app,IUnoSecureCarrierTransport& transport,
        IClock& clock,IUnoSecureCarrierAdmission& admission);
    ~UnoSecureCarrierParticipant();
    Result start(uno_carrier::Mode mode,ByteView instance,ByteView owner,uint32_t generation,
        ByteView locator,uint32_t originalPhysicalOpenedAt);
    void poll();
    void stop();
    bool running()const{return running_;}
    bool responsePending()const{return outboundPending_;}
    bool shutdownComplete()const{return closed_;}
    bool requiresRecovery()const{return uncertain_;}
    // WiFi mailbox execution occurs only after its response was queued, never
    // while response chunks or an active UART transaction are outstanding.
    bool canPollApplication()const{return running_ && !uncertain_ &&
        (phase_==Phase::Idle || phase_==Phase::WaitingSend);}
    uint32_t lastSentMessage()const{return lastSent_;}
    ErrorCode lastError()const{return error_;}
private:
    enum class Phase:uint8_t{Idle,Reading,BeginWrite,Writing,CommitWrite,AcceptTranscript,WaitingSend};
    Result live()const;
    Result rpc(uno_carrier::Op op,ByteView body,uno_carrier::Frame& reply,bool cleanup=false);
    Result metadata(const uno_carrier::Frame& frame,uno_carrier::Metadata& meta);
    void fail(ErrorCode error,bool uncertain);
    void handleRequest();
    bool containsResponse(ByteView response)const;
    ILocalProvisioningApplication& app_;IUnoSecureCarrierTransport& transport_;
    IClock& clock_;IUnoSecureCarrierAdmission& admission_;
    uint8_t request_[uno_carrier::enrollmentRequestMax],response_[uno_carrier::enrollmentResponseMax];
    uint8_t workspace_[256],cell_[uno_carrier::cellSize];
    uint8_t owner_[16],inputDigest_[32],outputDigest_[32],transcript_[32];
    uint32_t generation_,opened_,session_,message_,handled_,lastSent_;
    uint16_t inputSize_,readAt_,outputSize_,writeAt_;
    uno_carrier::Mode mode_;uno_carrier::Kind kind_;Phase phase_;ErrorCode error_;
    bool used_,running_,openAttempted_,closeAttempted_,closed_,uncertain_,secure_,outboundPending_;
    UnoSecureCarrierParticipant(const UnoSecureCarrierParticipant&)=delete;
    UnoSecureCarrierParticipant& operator=(const UnoSecureCarrierParticipant&)=delete;
};
}
#endif
