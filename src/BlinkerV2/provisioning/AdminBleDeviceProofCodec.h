#ifndef BLINKER_ADMIN_BLE_DEVICE_PROOF_CODEC_H
#define BLINKER_ADMIN_BLE_DEVICE_PROOF_CODEC_H
#include "../protocol/cbor/Cbor.h"
#include "TaskManagementContract.h"
namespace blinker {
inline Result encodeAdminBleDeviceProofTranscript(ByteView challenge, ByteView hash, ByteView locator, ByteView binding, MutableByteSpan out, ByteView& encoded) {
 encoded=ByteView();
 if(!challenge.data || !hash.data || !locator.data || !binding.data || !out.data || challenge.size!=138U || hash.size!=32U || locator.size!=16U || binding.size!=16U) return Result::failure(ErrorCode::InvalidArgument);
 const ByteView required[]={locator,binding};
 for(size_t i=0;i<2U;++i){uint8_t bits=0;for(size_t j=0;j<16U;++j)bits|=required[i].data[j];if(!bits)return Result::failure(ErrorCode::InvalidArgument);}
 TaskManagementChallenge decoded;
 Result valid=decodeTaskManagementChallenge(challenge,decoded);if(!valid)return valid;
 cbor::Writer w(out); Result r=w.beginArray(6U);
 if(r) r=w.writeText(StringView("blinker.task.admin-result-device-proof.v1"));
 if(r) r=w.writeUnsigned(1U);
 if(r) r=w.writeBytes(challenge);
 if(r) r=w.writeBytes(hash);
 if(r) r=w.writeBytes(locator);
 if(r) r=w.writeBytes(binding);
 if(r) encoded=w.view();
 return r;
}
inline Result encodeAdminBleDeviceProofBody(ByteView request, ByteView nonce, ByteView hash, ByteView locator, ByteView binding, ByteView mac, MutableByteSpan out, ByteView& encoded) {
 encoded=ByteView();
 if(!request.data || !nonce.data || !hash.data || !locator.data || !binding.data || !mac.data || !out.data || request.size!=16U || nonce.size!=16U || hash.size!=32U || locator.size!=16U || binding.size!=16U || mac.size!=32U) return Result::failure(ErrorCode::InvalidArgument);
 const ByteView required[]={request,nonce,locator,binding};
 for(size_t i=0;i<4U;++i){uint8_t bits=0; if(!required[i].data)return Result::failure(ErrorCode::InvalidArgument); for(size_t j=0;j<16U;++j)bits|=required[i].data[j]; if(!bits)return Result::failure(ErrorCode::InvalidArgument);}
 cbor::Writer w(out); Result r=w.beginArray(7U);
 if(r) r=w.writeUnsigned(1U);
 if(r) r=w.writeBytes(request);
 if(r) r=w.writeBytes(nonce);
 if(r) r=w.writeBytes(hash);
 if(r) r=w.writeBytes(locator);
 if(r) r=w.writeBytes(binding);
 if(r) r=w.writeBytes(mac);
 if(r) encoded=w.view();
 return r;
}
}
#endif
