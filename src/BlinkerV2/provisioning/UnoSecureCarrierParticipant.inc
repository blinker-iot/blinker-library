#include "UnoSecureCarrierParticipant.h"
#include "../core/Sha256.h"
#include "../core/SecureMemory.h"
#include <string.h>
namespace blinker {
UnoSecureCarrierParticipant::UnoSecureCarrierParticipant(ILocalProvisioningApplication& app,
    IUnoSecureCarrierTransport& transport,IClock& clock,IUnoSecureCarrierAdmission& admission)
    :app_(app),transport_(transport),clock_(clock),admission_(admission),request_(),response_(),workspace_(),cell_(),
    owner_(),inputDigest_(),outputDigest_(),transcript_(),generation_(0),opened_(0),session_(0),message_(0),handled_(0),lastSent_(0),
    inputSize_(0),readAt_(0),outputSize_(0),writeAt_(0),mode_(uno_carrier::Mode::FirstEnrollment),kind_(uno_carrier::Kind::None),
    phase_(Phase::Idle),error_(ErrorCode::Ok),used_(false),running_(false),openAttempted_(false),closeAttempted_(false),
    closed_(true),uncertain_(false),secure_(false),outboundPending_(false){}
UnoSecureCarrierParticipant::~UnoSecureCarrierParticipant(){stop();}
Result UnoSecureCarrierParticipant::live()const{
    if(!running_ || clock_.monotonicMillis()-opened_>=60000U)return Result::failure(ErrorCode::StateConflict);
    return admission_.validate(mode_,opened_);
}
Result UnoSecureCarrierParticipant::rpc(uno_carrier::Op op,ByteView body,uno_carrier::Frame& frame,bool cleanup){
    using namespace uno_carrier;
    if(!cleanup){const Result allowed=live();if(!allowed)return allowed;}
    const uint32_t elapsed=clock_.monotonicMillis()-opened_;
    const uint32_t remaining=cleanup?1000U:(elapsed<60000U?60000U-elapsed:0U);
    if(!remaining)return Result::failure(ErrorCode::StateConflict);
    ByteView encoded,reply;
    Result r=encodeRequest(op,ByteView(owner_,16),generation_,body,MutableByteSpan(cell_,sizeof(cell_)),encoded);
    if(r)r=transport_.exchange(op,encoded,MutableByteSpan(cell_,sizeof(cell_)),reply,remaining<1000U?remaining:1000U);
    if(!r){if(r.code()!=ErrorCode::WouldBlock)uncertain_=true;return r;}
    r=decode(reply,true,frame);
    if(!r || frame.op!=op || frame.generation!=generation_ || !constantTimeEqual(frame.owner,ByteView(owner_,16))){
        uncertain_=true;return Result::failure(ErrorCode::ProtocolError);
    }
    if(frame.status==Status::Busy)return Result::failure(ErrorCode::WouldBlock);
    if(frame.status!=Status::Ok)return Result::failure(frame.status==Status::Unsupported?
        ErrorCode::UnsupportedFeature:ErrorCode::StateConflict);
    if(!cleanup && !live())return Result::failure(ErrorCode::StateConflict);
    return r;
}
Result UnoSecureCarrierParticipant::metadata(const uno_carrier::Frame& f,uno_carrier::Metadata& m){
    using namespace uno_carrier;
    Result r=decodeMetadata(f.payload,m);
    if(!r || m.mode!=mode_ || m.message<handled_ || m.lastSentMessage<lastSent_ || m.lastSentMessage>handled_ ||
        (session_ && m.session!=session_))return Result::failure(ErrorCode::ProtocolError);
    if(secure_ && m.state!=State::Closed && m.state!=State::Fault && m.state!=State::Retiring &&
        !constantTimeEqual(m.transcript,ByteView(transcript_,32)))return Result::failure(ErrorCode::AuthenticationRequired);
    lastSent_=m.lastSentMessage;
    if(outboundPending_ && lastSent_>=message_)outboundPending_=false;
    // A legitimate sent/install fact and a closed tombstone do not erase a
    // bearer fault. Preserve both facts, but never permit automatic reopen.
    if(m.state==State::Fault || m.fault!=0U)uncertain_=true;
    return r;
}
Result UnoSecureCarrierParticipant::start(uno_carrier::Mode mode,ByteView instance,ByteView owner,
    uint32_t generation,ByteView locator,uint32_t opened){
    using namespace uno_carrier;
    if(used_ || closeAttempted_)return Result::failure(ErrorCode::StateConflict);
    used_=true;mode_=mode;generation_=generation;opened_=opened;
    if(!requestLimit(mode) || !nonzero(instance,16) || !nonzero(owner,16) || !generation || !nonzero(locator,8))
        return Result::failure(ErrorCode::InvalidArgument);
    memcpy(owner_,owner.data,16);running_=true;
    Result r=live();if(r)r=app_.beginSession(locator);
    if(!r){fail(r.code(),false);return r;}
    const uint32_t elapsed=clock_.monotonicMillis()-opened_;
    if(elapsed>=60000U){fail(ErrorCode::StateConflict,false);return Result::failure(ErrorCode::StateConflict);}
    uint8_t body[27];body[0]=uint8_t(mode);write16(body+1,static_cast<uint16_t>(60000U-elapsed));
    memcpy(body+3,locator.data,8);memcpy(body+11,instance.data,16);
    Frame f;openAttempted_=true;closed_=false;r=rpc(Op::Open,ByteView(body,sizeof(body)),f);
    Metadata m;if(r)r=metadata(f,m);
    if(r && (m.state!=State::Advertising || m.session!=0U))r=Result::failure(ErrorCode::ProtocolError);
    secureZero(MutableByteSpan(cell_,sizeof(cell_)));
    if(!r)fail(r.code(),uncertain_);
    return r;
}
bool UnoSecureCarrierParticipant::containsResponse(ByteView v)const{
    if(!v.data || !v.size || v.size>uno_carrier::responseLimit(mode_))return false;
    const uintptr_t begin=reinterpret_cast<uintptr_t>(response_),p=reinterpret_cast<uintptr_t>(v.data);
    return p>=begin && p-begin<=sizeof(response_) && v.size<=sizeof(response_)-(p-begin);
}
void UnoSecureCarrierParticipant::handleRequest(){
    uint8_t digest[32]={};
    Result r=sha256(ByteView(request_,inputSize_),MutableByteSpan(digest,32));
    if(r && !constantTimeEqual(ByteView(digest,32),ByteView(inputDigest_,32)))r=Result::failure(ErrorCode::InvalidEncoding);
    if(r)r=live();
    ByteView response;
    if(r){handled_=message_;r=app_.handle(ByteView(request_,inputSize_),MutableByteSpan(workspace_,sizeof(workspace_)),
        MutableByteSpan(response_,sizeof(response_)),response);}
    secureZero(MutableByteSpan(request_,sizeof(request_)));secureZero(MutableByteSpan(workspace_,sizeof(workspace_)));
    secureZero(MutableByteSpan(digest,32));
    if(r && !containsResponse(response))r=Result::failure(ErrorCode::InvalidArgument);
    if(r && response.data!=response_)memmove(response_,response.data,response.size);
    if(r){outputSize_=static_cast<uint16_t>(response.size);r=sha256(ByteView(response_,outputSize_),MutableByteSpan(outputDigest_,32));}
    if(r)r=live();
    if(!r){fail(r.code(),true);return;}
    writeAt_=0;outboundPending_=true;phase_=Phase::BeginWrite;
}
void UnoSecureCarrierParticipant::poll(){
    using namespace uno_carrier;
    if(!running_)return;
    Result r=live();if(!r){fail(r.code(),false);return;}
    uint8_t body[75]={};Frame f;Metadata m;
    if(phase_==Phase::Idle || phase_==Phase::WaitingSend){
        r=rpc(Op::Poll,ByteView(),f);if(r.code()==ErrorCode::WouldBlock){secureZero(MutableByteSpan(cell_,sizeof(cell_)));return;}
        if(r)r=metadata(f,m);
        if(r && m.state!=State::Advertising && m.state!=State::RequestReady &&
            m.state!=State::ResponseQueued && m.state!=State::TransportIdle &&
            m.state!=State::Closed && m.state!=State::Fault && m.state!=State::Retiring)
            r=Result::failure(ErrorCode::ProtocolError);
        if(r && (m.state==State::Fault || m.fault!=0U)){
            fail(ErrorCode::ProtocolError,true);return;
        }
        if(r && (m.state==State::Closed || m.state==State::Retiring)){
            // A validated disconnect is retirement, not a forged TX completion.
            fail(ErrorCode::NotConnected,false);return;
        }
        if(r && phase_==Phase::WaitingSend && !outboundPending_)phase_=Phase::Idle;
        if(r && phase_==Phase::Idle && m.state==State::RequestReady){
            if(!m.session || m.message!=handled_+1U ||
                (m.kind==Kind::InitiatorHandshake && (secure_ || handled_!=0)) ||
                (m.kind==Kind::Transport && !secure_))r=Result::failure(ErrorCode::ProtocolError);
            else{session_=m.session;message_=m.message;kind_=m.kind;inputSize_=m.inputSize;
                memcpy(inputDigest_,m.inputDigest.data,32);readAt_=0;phase_=Phase::Reading;}
        }
    }else if(phase_==Phase::Reading){
        const size_t n=inputSize_-readAt_<chunkSize?inputSize_-readAt_:chunkSize;
        write32(body,session_);write32(body+4,message_);write16(body+8,readAt_);body[10]=uint8_t(n);
        r=rpc(Op::Read,ByteView(body,11),f);
        if(r && (f.payload.size!=11U+n || read32(f.payload.data)!=session_ || read32(f.payload.data+4)!=message_ ||
            read16(f.payload.data+8)!=readAt_ || f.payload.data[10]!=n))r=Result::failure(ErrorCode::ProtocolError);
        if(r){memcpy(request_+readAt_,f.payload.data+11,n);readAt_=static_cast<uint16_t>(readAt_+n);
            if(readAt_==inputSize_)handleRequest();}
    }else if(phase_==Phase::BeginWrite || phase_==Phase::Writing){
        write32(body,session_);write32(body+4,message_);size_t length=0;
        const bool begin=phase_==Phase::BeginWrite;
        const size_t n=begin?0U:(outputSize_-writeAt_<chunkSize?outputSize_-writeAt_:chunkSize);
        if(begin){body[8]=uint8_t(kind_);write16(body+9,outputSize_);memcpy(body+11,outputDigest_,32);length=43;}
        else{write16(body+8,writeAt_);body[10]=uint8_t(n);memcpy(body+11,response_+writeAt_,n);length=11U+n;}
        r=rpc(begin?Op::WriteBegin:Op::WriteChunk,ByteView(body,length),f);
        const uint16_t expected=begin?0U:static_cast<uint16_t>(writeAt_+n);
        if(r && (f.payload.size!=10 || read32(f.payload.data)!=session_ || read32(f.payload.data+4)!=message_ ||
            read16(f.payload.data+8)!=expected))r=Result::failure(ErrorCode::ProtocolError);
        if(r){writeAt_=expected;phase_=writeAt_==outputSize_?Phase::CommitWrite:Phase::Writing;}
    }else if(phase_==Phase::CommitWrite){
        write32(body,session_);write32(body+4,message_);r=rpc(Op::WriteCommit,ByteView(body,8),f);
        if(r)r=metadata(f,m);
        if(r && (m.session!=session_ || m.message!=message_))r=Result::failure(ErrorCode::ProtocolError);
        if(r && kind_==Kind::InitiatorHandshake){
            if(m.state!=State::AwaitTranscriptAck || !nonzero(m.transcript,32))r=Result::failure(ErrorCode::ProtocolError);
            else{memcpy(transcript_,m.transcript.data,32);r=app_.secureSessionReady(ByteView(transcript_,32));
                if(r){secure_=true;phase_=Phase::AcceptTranscript;}}
        }else if(r){
            if(m.state!=State::ResponseQueued && m.state!=State::TransportIdle)r=Result::failure(ErrorCode::ProtocolError);
            else phase_=Phase::WaitingSend;
        }
        if(r)secureZero(MutableByteSpan(response_,sizeof(response_)));
    }else if(phase_==Phase::AcceptTranscript){
        write32(body,session_);write32(body+4,message_);memcpy(body+8,transcript_,32);
        r=rpc(Op::AcceptTranscript,ByteView(body,40),f);if(r)r=metadata(f,m);
        if(r && (m.session!=session_ || m.message!=message_ ||
            (m.state!=State::ResponseQueued && m.state!=State::TransportIdle)))
            r=Result::failure(ErrorCode::ProtocolError);
        if(r)phase_=Phase::WaitingSend;
    }
    secureZero(MutableByteSpan(cell_,sizeof(cell_)));secureZero(MutableByteSpan(body,sizeof(body)));
    if(!r)fail(r.code(),true);
}
void UnoSecureCarrierParticipant::fail(ErrorCode error,bool uncertain){
    error_=error;uncertain_=uncertain_ || uncertain;stop();
}
void UnoSecureCarrierParticipant::stop(){
    using namespace uno_carrier;
    if(closeAttempted_){app_.endSession();running_=false;return;}
    closeAttempted_=true;
    if(openAttempted_){Frame f;Metadata m;Result r=rpc(Op::Close,ByteView(),f,true);
        if(r)r=metadata(f,m);
        closed_=r.ok() && m.state==State::Closed;
        if(!closed_){uncertain_=true;if(error_==ErrorCode::Ok)error_=!r?r.code():ErrorCode::ProtocolError;}}
    app_.endSession();running_=false;
    secureZero(MutableByteSpan(request_,sizeof(request_)));secureZero(MutableByteSpan(response_,sizeof(response_)));
    secureZero(MutableByteSpan(workspace_,sizeof(workspace_)));secureZero(MutableByteSpan(cell_,sizeof(cell_)));
    secureZero(MutableByteSpan(inputDigest_,sizeof(inputDigest_)));secureZero(MutableByteSpan(outputDigest_,sizeof(outputDigest_)));
    secureZero(MutableByteSpan(transcript_,sizeof(transcript_)));
}
}
