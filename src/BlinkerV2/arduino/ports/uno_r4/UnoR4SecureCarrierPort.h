#ifndef BLINKER_UNO_R4_SECURE_CARRIER_PORT_H
#define BLINKER_UNO_R4_SECURE_CARRIER_PORT_H
#include <Modem.h>
#include <BlinkerV2/provisioning/UnoSecureCarrierParticipant.h>
#if !defined(BLINKER_UNO_SECURE_CARRIER_API_VERSION) || BLINKER_UNO_SECURE_CARRIER_API_VERSION != 1
#error "UNO secure carrier requires matching typed Core API v1"
#endif
namespace blinker {
class UnoR4SecureCarrierPort:public IUnoSecureCarrierTransport {
public:
 Result exchange(uno_carrier::Op op,ByteView request,MutableByteSpan cell,ByteView& reply,uint32_t timeout)override{
  reply=ByteView();
  if(modem.secureCarrierFaulted())return Result::failure(ErrorCode::StateConflict);
  if(modem.secureCarrierBusy())return Result::failure(ErrorCode::WouldBlock); // zero I/O
  uint32_t n=0;
  if(!modem.secureCarrierTransaction(uint8_t(op),request.data,request.size,cell.data,cell.size,n,timeout))
    return Result::failure(ErrorCode::ProtocolError);
  reply=ByteView(cell.data,n);return Result::success();
 }
};
}
#endif
