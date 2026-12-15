#include "SecureCarrierMailbox.h"
#include "../../core/Crc32.h"
#include <string.h>
namespace blinker { namespace uno_carrier {
uint32_t read32(const uint8_t* p){return(uint32_t(p[0])<<24U)|(uint32_t(p[1])<<16U)|(uint32_t(p[2])<<8U)|p[3];}
uint16_t read16(const uint8_t* p){return static_cast<uint16_t>((uint16_t(p[0])<<8U)|p[1]);}
void write32(uint8_t* p,uint32_t v){for(size_t i=0;i<4U;++i)p[i]=uint8_t(v>>(24U-8U*i));}
void write16(uint8_t* p,uint16_t v){p[0]=uint8_t(v>>8U);p[1]=uint8_t(v);}
bool nonzero(ByteView b,size_t size){if(!b.data || b.size!=size)return false;uint8_t v=0;for(size_t i=0;i<size;++i)v|=b.data[i];return v!=0;}
size_t requestLimit(Mode m){return m==Mode::FirstEnrollment?enrollmentRequestMax:m==Mode::AdminWifi?wifiRequestMax:0U;}
size_t responseLimit(Mode m){return m==Mode::FirstEnrollment?enrollmentResponseMax:m==Mode::AdminWifi?wifiResponseMax:0U;}
namespace {
Result encode(Op op,Status status,bool reply,ByteView owner,uint32_t gen,ByteView body,MutableByteSpan out,ByteView& encoded){
    encoded=ByteView();const size_t h=reply?responseHeaderSize:requestHeaderSize;
    if(uint8_t(op)<1 || uint8_t(op)>8 || uint8_t(status)>6 || !nonzero(owner,16) || !gen ||
        (!body.data && body.size) || body.size>cellSize-h-crcSize || !out.data || out.size<h+body.size+crcSize ||
        (reply && status!=Status::Ok && body.size))return Result::failure(ErrorCode::InvalidArgument);
    uint8_t ownerCopy[16];memcpy(ownerCopy,owner.data,16);
    if(body.size)memmove(out.data+h,body.data,body.size);
    out.data[0]=1;out.data[1]=uint8_t(uint8_t(op)|(reply?0x80U:0U));memcpy(out.data+2,ownerCopy,16);
    write32(out.data+18,gen);if(reply)out.data[22]=uint8_t(status);
    write32(out.data+h+body.size,computeCrc32(ByteView(out.data,h+body.size)));
    encoded=ByteView(out.data,h+body.size+crcSize);return Result::success();
}
}
Result encodeRequest(Op op,ByteView owner,uint32_t gen,ByteView body,MutableByteSpan out,ByteView& v){return encode(op,Status::Ok,false,owner,gen,body,out,v);}
Result encodeResponse(Op op,Status status,ByteView owner,uint32_t gen,ByteView body,MutableByteSpan out,ByteView& v){return encode(op,status,true,owner,gen,body,out,v);}
Result decode(ByteView cell,bool response,Frame& result){
    result=Frame();const size_t h=response?responseHeaderSize:requestHeaderSize;
    if(!cell.data || cell.size<h+crcSize || cell.size>cellSize || cell.data[0]!=1 ||
        (cell.data[1]&0x80U)!=(response?0x80U:0U))return Result::failure(ErrorCode::InvalidEncoding);
    const uint8_t op=uint8_t(cell.data[1]&0x7fU);
    if(op<1 || op>8 || !nonzero(cell.subspan(2,16),16) || read32(cell.data+18)==0 ||
        read32(cell.data+cell.size-crcSize)!=computeCrc32(cell.subspan(0,cell.size-crcSize)))
        return Result::failure(ErrorCode::InvalidEncoding);
    const uint8_t status=response?cell.data[22]:0U;
    if(status>6 || (status && cell.size!=h+crcSize))return Result::failure(ErrorCode::InvalidEncoding);
    result.op=static_cast<Op>(op);result.status=static_cast<Status>(status);result.response=response;
    result.owner=cell.subspan(2,16);result.generation=read32(cell.data+18);
    result.payload=cell.subspan(h,cell.size-h-crcSize);return Result::success();
}
Result decodeMetadata(ByteView p,Metadata& r){
    r=Metadata();if(!p.data || p.size!=metadataSize || p.data[0]>8 || p.data[1]<1 || p.data[1]>2 || p.data[10]>2 || p.data[81]>8)
        return Result::failure(ErrorCode::InvalidEncoding);
    Metadata v;v.state=static_cast<State>(p.data[0]);v.mode=static_cast<Mode>(p.data[1]);v.session=read32(p.data+2);
    v.message=read32(p.data+6);v.kind=static_cast<Kind>(p.data[10]);v.inputSize=read16(p.data+11);
    v.inputDigest=p.subspan(13,32);v.transcript=p.subspan(45,32);v.lastSentMessage=read32(p.data+77);v.fault=p.data[81];
    if(v.inputSize>requestLimit(v.mode) || v.lastSentMessage>v.message ||
        (v.state==State::RequestReady && (!v.session || !v.message || v.kind==Kind::None || !v.inputSize || !nonzero(v.inputDigest,32))))
        return Result::failure(ErrorCode::InvalidEncoding);
    if((v.state==State::AwaitTranscriptAck || v.state==State::TransportIdle ||
        (v.kind==Kind::Transport && v.state!=State::Closed && v.state!=State::Retiring && v.state!=State::Fault)) && !nonzero(v.transcript,32))
        return Result::failure(ErrorCode::InvalidEncoding);
    if(v.state==State::Advertising && (v.session || v.message || v.inputSize || v.lastSentMessage))
        return Result::failure(ErrorCode::InvalidEncoding);
    r=v;return Result::success();
}
} }
