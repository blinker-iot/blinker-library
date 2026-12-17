// Reuse the exact real access/journal/WiFi application fixture, not a second executor.
#define main originalWifiApplicationRegressionMain
#include "test_uno_wifi_admin_main.cpp"
#undef main
#include <BlinkerV2/provisioning/UnoSecureCarrierParticipant.h>
#include <BlinkerV2/core/Sha256.h>
#include <stdexcept>
namespace {
using namespace uno_carrier;
class CarrierAdmission:public IUnoSecureCarrierAdmission{public:Clock& c;bool allowed=true;
 explicit CarrierAdmission(Clock& clock):c(clock){}
 Result validate(Mode,uint32_t opened)override{return allowed && c.now-opened<60000U?Result::success():Result::failure(ErrorCode::StateConflict);}};
// Controlled UART/bridge boundary. Real production codec, participant and application execute.
class Bridge:public IUnoSecureCarrierTransport{public:
 State state=State::Closed;Mode mode=Mode::AdminWifi;Kind kind=Kind::None;uint32_t session=0,msg=0,sent=0;
 std::vector<uint8_t> input,output;uint8_t hash[32]={},outHash[32]={},transcript[32]={};
 uint16_t cursor=0,total=0;unsigned calls=0,commits=0;uint8_t fault=0;
 bool corruptHash=false,corruptCursor=false,dropSend=false,busy=false,faultAfterSecondCommit=false;
 void require(bool b){if(!b)throw std::runtime_error("fake mailbox contract");}
 void feed(const std::vector<uint8_t>& v,Kind k){require(state==State::TransportIdle||state==State::Advertising);
  session=7;++msg;input=v;kind=k;cursor=0;state=State::RequestReady;
  require(sha256(ByteView(v.data(),v.size()),MutableByteSpan(hash,32)).ok());if(corruptHash)hash[0]^=1;}
 std::vector<uint8_t> meta(){std::vector<uint8_t> b(82);b[0]=uint8_t(state);b[1]=uint8_t(mode);
  write32(b.data()+2,session);write32(b.data()+6,msg);b[10]=uint8_t(kind);
  write16(b.data()+11,uint16_t(input.size()));memcpy(b.data()+13,hash,32);memcpy(b.data()+45,transcript,32);
  write32(b.data()+77,sent);b[81]=fault;return b;}
 Result exchange(Op op,ByteView req,MutableByteSpan cell,ByteView& reply,uint32_t)override{
  ++calls;if(busy && op==Op::Poll)return Result::failure(ErrorCode::WouldBlock);
  Frame f;Result r=decode(req,false,f);if(!r)return r;require(f.op==op);
  // Freeze borrowed context before reusing the caller's cell for its response.
  uint8_t owner[16];memcpy(owner,f.owner.data,16);const uint32_t gen=f.generation;auto b=f.payload;
  std::vector<uint8_t> answer;
  if(op==Op::Open){require(b.size==27);mode=Mode(b.data[0]);state=State::Advertising;answer=meta();}
  else if(op==Op::Poll){if(faultAfterSecondCommit && commits==2){state=State::Fault;fault=6;}answer=meta();}
  else if(op==Op::Read){require(b.size==11 && read32(b.data)==session && read32(b.data+4)==msg && read16(b.data+8)==cursor);
   const unsigned n=b.data[10];require(n && n<=64 && cursor+n<=input.size());answer.assign(b.data,b.data+11);
   answer.insert(answer.end(),input.begin()+cursor,input.begin()+cursor+n);cursor=uint16_t(cursor+n);}
  else if(op==Op::WriteBegin){require(b.size==43 && read32(b.data)==session && read32(b.data+4)==msg);
   total=read16(b.data+9);memcpy(outHash,b.data+11,32);output.clear();cursor=0;state=State::WritingResponse;
   answer.assign(b.data,b.data+8);answer.resize(10);}
  else if(op==Op::WriteChunk){require(b.size>=12 && read32(b.data)==session && read32(b.data+4)==msg && read16(b.data+8)==output.size());
   require(b.size==11U+b.data[10]);output.insert(output.end(),b.data+11,b.data+b.size);
   answer.assign(b.data,b.data+8);answer.resize(10);write16(answer.data()+8,uint16_t(output.size()+(corruptCursor?1:0)));}
  else if(op==Op::WriteCommit){require(b.size==8 && read32(b.data)==session && read32(b.data+4)==msg && output.size()==total);
   uint8_t d[32];require(sha256(ByteView(output.data(),output.size()),MutableByteSpan(d,32)).ok());require(memcmp(d,outHash,32)==0);++commits;
   if(kind==Kind::InitiatorHandshake){fill(transcript,32,64);state=State::AwaitTranscriptAck;}
   else{state=State::TransportIdle;if(!dropSend)sent=msg;}answer=meta();}
  else if(op==Op::AcceptTranscript){require(b.size==40 && memcmp(b.data+8,transcript,32)==0);
   state=State::TransportIdle;if(!dropSend)sent=msg;answer=meta();}
  else if(op==Op::Close){state=State::Closed;memset(transcript,0,32);answer=meta();}
  else require(false);
  return encodeResponse(op,Status::Ok,ByteView(owner,16),gen,ByteView(answer.data(),answer.size()),cell,reply);
 }
};
struct CarrierFixture:Fixture{CarrierAdmission permission;Bridge bridge;UnoSecureCarrierParticipant participant;
 uint8_t owner[16];CarrierFixture():permission(clock),participant(app,bridge,clock,permission){fill(owner,16,144);}
 Result start(){Result r=bootstrap();return r?participant.start(Mode::AdminWifi,ByteView(id.bytes,16),ByteView(owner,16),1,ByteView(locator,8),clock.now):r;}
 bool drive(){for(int i=0;i<32 && participant.running();++i){participant.poll();if(participant.canPollApplication())app.poll();}
  return participant.running()&&!participant.responsePending();}
 bool request(const std::vector<uint8_t>& v,Kind k=Kind::Transport){bridge.feed(v,k);return drive();}
};
// Fault-policy-only application boundary: it records the synchronous install
// fact without emulating signature validation. Actual signed enrollment/latch
// and real WiFi application regressions remain separate production tests.
class InstallBoundary:public ILocalProvisioningApplication{public:bool installed=false;unsigned handled=0;
 Result beginSession(ByteView)override{return Result::success();}
 Result secureSessionReady(ByteView)override{return Result::success();}void endSession()override{}
 Result handle(ByteView request,MutableByteSpan,MutableByteSpan out,ByteView& reply)override{
  ++handled;if(request.size!=1||out.size<1)return Result::failure(ErrorCode::InvalidArgument);
  if(handled==2)installed=true;out.data[0]=1;reply=ByteView(out.data,1);return Result::success();}
};
}
#ifndef BLINKER_UNO_TEST_CARRIER_FIXTURE_ONLY
int main(){
 try{
  { // Independent Python zlib IEEE-CRC golden bytes, not generated by this codec.
   const auto request=hex("01020102030405060708090a0b0c0d0e0f1000000001f8ac72b5");
   const auto busy=hex("01820102030405060708090a0b0c0d0e0f100000000103bf151489");
   uint8_t cell[128],owner[16];fill(owner,16,1);ByteView encoded;Frame frame;
   CHECK(encodeRequest(Op::Poll,ByteView(owner,16),1,ByteView(),MutableByteSpan(cell,128),encoded));
   CHECK(encoded.size==request.size()&&memcmp(encoded.data,request.data(),request.size())==0);
   CHECK(decode(ByteView(busy.data(),busy.size()),true,frame));CHECK(frame.status==Status::Busy);
   auto corrupt=request;corrupt[18]^=1;CHECK(!decode(ByteView(corrupt.data(),corrupt.size()),false,frame));
  }
  {CarrierFixture f;CHECK(f.start());auto original=f.blob.bytes;
   CHECK(f.request(Fixture::message(1,1),Kind::InitiatorHandshake));CHECK(f.bridge.output.size()==90);
   memcpy(f.hello,f.bridge.output.data(),90);CHECK(f.participant.lastSentMessage()==1);
   auto challenge=Fixture::message(2,2,23);challenge[6]=2;fill(challenge.data()+7,16,112);
   CHECK(f.request(challenge));CHECK(f.request(f.auth()));CHECK(f.request(f.stage()));CHECK(f.sink.writes==0);
   CHECK(f.request(Fixture::message(5,5)));CHECK(f.sink.writes==1);CHECK(f.app.committed());
   CHECK(f.request(Fixture::message(6,6)));CHECK(f.bridge.output[6]==4);CHECK(f.blob.bytes==original);
   CHECK(f.participant.lastSentMessage()==6);f.participant.stop();CHECK(f.participant.shutdownComplete());CHECK(!f.participant.requiresRecovery());}
  {CarrierFixture f;CHECK(f.start());f.bridge.corruptHash=true;CHECK(!f.request(Fixture::message(1,1),Kind::InitiatorHandshake));
   CHECK(f.bridge.commits==0 && f.sink.writes==0);CHECK(f.participant.requiresRecovery());}
  {CarrierFixture f;CHECK(f.start());f.bridge.corruptCursor=true;CHECK(!f.request(Fixture::message(1,1),Kind::InitiatorHandshake));
   CHECK(f.bridge.commits==0);CHECK(f.participant.requiresRecovery());}
  {CarrierFixture f;CHECK(f.start());f.bridge.dropSend=true;CHECK(!f.request(Fixture::message(1,1),Kind::InitiatorHandshake));
   CHECK(f.participant.lastSentMessage()==0 && f.participant.responsePending());f.participant.stop();CHECK(f.participant.lastSentMessage()==0);}
  {CarrierFixture f;CHECK(f.start());f.bridge.busy=true;f.participant.poll();CHECK(f.participant.running());CHECK(!f.participant.requiresRecovery());
   f.bridge.busy=false;f.clock.now+=60000;f.participant.poll();CHECK(!f.participant.running());CHECK(f.sink.writes==0);CHECK(f.participant.shutdownComplete());}
  {CarrierFixture f;CHECK(f.start());CHECK(!f.request(Fixture::message(2,1,23),Kind::Transport));CHECK(f.bridge.commits==0);}
  { // Exact P2 transport path: Enroll response sent, next POLL Fault/Overrun,
    // then a legitimate Closed tombstone. Sent/install facts must survive,
    // but neither that tombstone nor further stop/poll may erase recovery.
   Clock clock;CarrierAdmission admission(clock);Bridge bridge;InstallBoundary app;
   UnoSecureCarrierParticipant participant(app,bridge,clock,admission);uint8_t id[16],owner[16],locator[8];
   fill(id,16,1);fill(owner,16,17);fill(locator,8,33);
   CHECK(participant.start(Mode::FirstEnrollment,ByteView(id,16),ByteView(owner,16),1,ByteView(locator,8),clock.now));
   bridge.feed(std::vector<uint8_t>(1,1),Kind::InitiatorHandshake);
   for(int i=0;i<16;++i)participant.poll();CHECK(participant.lastSentMessage()==1);
   bridge.faultAfterSecondCommit=true;bridge.feed(std::vector<uint8_t>(1,2),Kind::Transport);
   for(int i=0;i<16&&participant.running();++i)participant.poll();
   CHECK(app.installed && app.handled==2);CHECK(participant.lastSentMessage()==2);
   CHECK(!participant.responsePending());CHECK(participant.shutdownComplete());
   CHECK(participant.requiresRecovery());CHECK(!participant.running());
   const unsigned calls=bridge.calls;participant.stop();participant.poll();
   CHECK(participant.requiresRecovery());CHECK(bridge.calls==calls);
   CHECK(!participant.start(Mode::AdminWifi,ByteView(id,16),ByteView(owner,16),2,ByteView(locator,8),clock.now));
  }
 }catch(const std::exception& e){fprintf(stderr,"%s\n",e.what());return 1;}
 puts("real UNO application secure-carrier integration passed");return 0;
}
#endif
