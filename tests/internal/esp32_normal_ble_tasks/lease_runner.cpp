#include "lease_ports.h"
#include <BlinkerV2/transport/BleRecordTransport.h>
#include <BlinkerV2/transport/BleRecordSendLease.h>
#include <BlinkerV2/protocol/bbp2/Frame.h>
#include <iostream>
#include <stdexcept>
#include <string>
#define CHECK(x) do{if(!(x))throw std::runtime_error("LEASE CHECK line="+std::to_string(__LINE__)+" " #x);}while(false)
using namespace blinker;
using namespace lease_fixture;

struct Lease final : IBleRecordSendLease {
 const Clock& clock;bool allowed=true;uint32_t ticket,session;uint16_t sequence;
 uint32_t started;unsigned settlements=0;BleRecordSendTerminal terminal=BleRecordSendTerminal::Failed;
 bool duplicate=false;
 Lease(const Clock& c,uint32_t t,uint32_t s):clock(c),ticket(t),session(s),sequence(static_cast<uint16_t>(t)),started(c.now){}
 bool permits(uint32_t t,uint32_t s,uint8_t k,uint16_t seq)const noexcept override{return allowed&&t==ticket&&s==session&&k==0x37&&seq==sequence&&static_cast<uint32_t>(clock.now-started)<1000;}
 void settled(uint32_t t,BleRecordSendTerminal end)noexcept override{duplicate|=t!=ticket||settlements!=0;++settlements;terminal=end;}
 BleRecordSendLease descriptor(){BleRecordSendLease d;d.owner=this;d.ticket=ticket;d.kind=0x37;d.sequence=sequence;return d;}
};
static BleRecordFormat format(){BleRecordFormat f;f.minimumHeaderSize=bbp2::kBaseHeaderSize;f.decodeSize=+[](ByteView b,size_t& n){bbp2::FrameHeader h;Result r=bbp2::decodeHeader(b,h);if(r)n=bbp2::kBaseHeaderSize+h.bodyLength;return r;};f.validate=+[](ByteView b){bbp2::FrameView f;return bbp2::parseFrame(b,f);};return f;}
static BleRecordTransportConfig config(){BleRecordTransportConfig c;c.maxRecordSize=128;c.initialPacketSize=20;c.maxPacketsPerPoll=1;c.sessionCapacity=2;c.txRecordCapacity=4;return c;}
struct Fixture {
 Clock clock;Link link;Lease a{clock,1,11},b{clock,2,22},fresh{clock,3,11};
 uint8_t rx[256]={},tx[512]={},packet[244]={};
 BleRecordTransport records{link,clock,format(),MutableByteSpan(rx,sizeof(rx)),MutableByteSpan(tx,sizeof(tx)),MutableByteSpan(packet,sizeof(packet)),config()};
 Fixture(){CHECK(records.start());link.connect(0,11);link.connect(1,22);}
 ~Fixture(){link.onPoll=nullptr;link.onSend=nullptr;link.holdDisconnect=false;records.stop();}
 void poll(unsigned count=1){for(unsigned i=0;i<count;++i)records.poll(1000);}
 Result queue(Lease& lease){uint8_t bytes[80]={};bbp2::FrameHeader h;h.kind=0x37;h.sequence=lease.sequence;h.flags=bbp2::FlagIsResponse;h.bodyLength=70;Result r=bbp2::encodeHeader(h,MutableByteSpan(bytes,sizeof(bytes)));if(!r)return r;
  ByteView value(bytes,sizeof(bytes));SendTarget target;target.kind=SendTargetKind::Session;target.sessionId=lease.session;
  return records.sendPreparedGuarded(value.size,target,+[](void*ctx,MutableByteSpan out,ByteView& record){const auto&v=*static_cast<ByteView*>(ctx);if(out.size<v.size)return Result::failure(ErrorCode::BufferTooSmall);memcpy(out.data,v.data,v.size);record=ByteView(out.data,v.size);return Result::success();},&value,lease.descriptor());}
 size_t accepted(uint32_t id)const{size_t n=0;for(const auto&p:link.accepted)n+=p.session==id;return n;}
 void settledOnce(const Lease& lease,BleRecordSendTerminal terminal){CHECK(lease.settlements==1&&!lease.duplicate&&lease.terminal==terminal);}
};
int main(int argc,char**argv){try{CHECK(argc==2);const std::string name=argv[1];Fixture f;
 if(name=="sent-once"){CHECK(f.queue(f.a));f.poll(20);f.settledOnce(f.a,BleRecordSendTerminal::Sent);CHECK(f.accepted(11)>0);f.records.stop();f.settledOnce(f.a,BleRecordSendTerminal::Sent);}
 else if(name=="enqueue-refused"){f.a.allowed=false;CHECK(!f.queue(f.a));CHECK(f.a.settlements==0);f.records.stop();CHECK(f.a.settlements==0);}
 else if(name=="native-failed"){f.link.failSend=true;CHECK(f.queue(f.a));f.poll(8);CHECK(f.accepted(11)==0);f.settledOnce(f.a,BleRecordSendTerminal::Failed);f.records.stop();CHECK(f.a.settlements==1);}
 else if(name=="poll-deadline"||name=="poll-root"){CHECK(f.queue(f.a));f.link.onPoll=[&](){if(name=="poll-deadline")f.clock.now=1100;else f.a.allowed=false;};f.poll(8);CHECK(f.accepted(11)==0);f.settledOnce(f.a,BleRecordSendTerminal::Cancelled);}
 else if(name=="two-peer-compaction"){CHECK(f.queue(f.a));CHECK(f.queue(f.b));f.a.allowed=false;f.poll(30);CHECK(f.accepted(11)==0&&f.accepted(22)>0);f.settledOnce(f.a,BleRecordSendTerminal::Cancelled);f.settledOnce(f.b,BleRecordSendTerminal::Sent);f.records.stop();CHECK(f.a.settlements==1&&f.b.settlements==1);}
 else if(name=="partial-cancel"){CHECK(f.queue(f.a));CHECK(f.queue(f.b));bool first=true;f.link.holdDisconnect=true;f.link.onSend=[&](){if(first){first=false;f.a.allowed=false;}};f.poll(30);CHECK(f.accepted(11)==1&&f.accepted(22)>0);f.settledOnce(f.a,BleRecordSendTerminal::Cancelled);f.settledOnce(f.b,BleRecordSendTerminal::Sent);CHECK(f.link.peers[0].connected);CHECK(!f.queue(f.fresh));}
 else if(name=="mtu-retry"||name=="mtu-cancel"){CHECK(f.records.negotiatePacketSize(11,244)>20);f.link.rejectAbove=20;if(name=="mtu-cancel")f.link.onSend=[&](){f.a.allowed=false;};CHECK(f.queue(f.a));f.poll(30);if(name=="mtu-retry"){CHECK(f.accepted(11)>1);f.settledOnce(f.a,BleRecordSendTerminal::Sent);}else{CHECK(f.accepted(11)==0);f.settledOnce(f.a,BleRecordSendTerminal::Cancelled);}}
 else if(name=="quarantine-reconnect"){f.link.holdDisconnect=true;CHECK(f.queue(f.a));f.a.allowed=false;f.poll(3);f.settledOnce(f.a,BleRecordSendTerminal::Cancelled);CHECK(f.link.peers[0].connected);f.records.resetSession(11);f.poll(3);CHECK(!f.queue(f.fresh));f.records.stop();CHECK(f.link.peers[0].connected);CHECK(f.records.start());f.poll(3);CHECK(!f.queue(f.fresh));f.link.holdDisconnect=false;CHECK(f.link.disconnectSession(11));f.link.connect(0,11);CHECK(f.queue(f.fresh));f.poll(20);f.settledOnce(f.fresh,BleRecordSendTerminal::Sent);f.settledOnce(f.a,BleRecordSendTerminal::Cancelled);}
 else if(name=="stop-absence-new-epoch"){CHECK(f.queue(f.a));f.records.stop();f.settledOnce(f.a,BleRecordSendTerminal::Cancelled);CHECK(!f.link.peers[0].connected);CHECK(f.records.start());f.link.connect(0,11);CHECK(f.queue(f.fresh));f.poll(20);f.settledOnce(f.fresh,BleRecordSendTerminal::Sent);}
 else if(name=="stop-lifetime"){CHECK(f.queue(f.a));CHECK(f.queue(f.b));f.records.stop();f.settledOnce(f.a,BleRecordSendTerminal::Cancelled);f.settledOnce(f.b,BleRecordSendTerminal::Cancelled);f.records.stop();CHECK(f.a.settlements==1&&f.b.settlements==1);}
 else CHECK(false);
 std::cout<<"actual Record lease "<<name<<" passed; Sent is native acceptance only\n";return 0;
 }catch(const std::exception&e){std::cerr<<e.what()<<"\n";return 1;}}
