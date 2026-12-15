#ifndef BLINKER_UNO_SECURE_CARRIER_MAILBOX_H
#define BLINKER_UNO_SECURE_CARRIER_MAILBOX_H
#include "../../core/Result.h"
#include "../../core/Span.h"
namespace blinker { namespace uno_carrier {
enum : size_t { cellSize=128U,chunkSize=64U,ownerSize=16U,
    requestHeaderSize=22U,responseHeaderSize=23U,crcSize=4U,metadataSize=82U,
    enrollmentRequestMax=384U,enrollmentResponseMax=160U,wifiRequestMax=106U,wifiResponseMax=90U };
enum class Op:uint8_t{Open=1,Poll=2,Read=3,WriteBegin=4,WriteChunk=5,WriteCommit=6,AcceptTranscript=7,Close=8};
enum class Mode:uint8_t{FirstEnrollment=1,AdminWifi=2};
enum class Status:uint8_t{Ok=0,Rejected=1,WrongContext=2,Busy=3,Expired=4,Fault=5,Unsupported=6};
enum class State:uint8_t{Closed=0,Advertising=1,RequestReady=2,WritingResponse=3,
    ResponseQueued=4,AwaitTranscriptAck=5,TransportIdle=6,Retiring=7,Fault=8};
enum class Kind:uint8_t{None=0,InitiatorHandshake=1,Transport=2};
struct Frame {Op op;Status status;ByteView owner,payload;uint32_t generation;bool response;
    Frame():op(Op::Open),status(Status::Ok),generation(0),response(false){} };
struct Metadata {State state;Mode mode;uint32_t session,message,lastSentMessage;
    Kind kind;uint16_t inputSize;ByteView inputDigest,transcript;uint8_t fault;
    Metadata():state(State::Closed),mode(Mode::FirstEnrollment),session(0),message(0),lastSentMessage(0),
        kind(Kind::None),inputSize(0),fault(0){} };
uint32_t read32(const uint8_t* p);uint16_t read16(const uint8_t* p);
void write32(uint8_t* p,uint32_t value);void write16(uint8_t* p,uint16_t value);
bool nonzero(ByteView bytes,size_t size);
size_t requestLimit(Mode mode);size_t responseLimit(Mode mode);
Result encodeRequest(Op op,ByteView owner,uint32_t generation,ByteView payload,MutableByteSpan output,ByteView& encoded);
Result encodeResponse(Op op,Status status,ByteView owner,uint32_t generation,ByteView payload,MutableByteSpan output,ByteView& encoded);
Result decode(ByteView cell,bool response,Frame& result);
Result decodeMetadata(ByteView payload,Metadata& result);
} }
#endif
