#pragma once
// HAL-only ports for the actual production Record/Frame lease composition.
// No queue, guard, packet-retry or session-quarantine policy lives in this file.
#include <BlinkerV2/interface/IBleLink.h>
#include <BlinkerV2/interface/IClock.h>
#include <array>
#include <functional>
#include <vector>
#include <cstring>

namespace lease_fixture {
using namespace blinker;
struct Clock final : IClock {
 uint32_t now=100;
 uint32_t monotonicMillis() const override{return now;}
 bool unixTime(uint64_t&) const override{return false;}
};
struct Link final : IBleLink {
 struct Packet {uint32_t session;std::vector<uint8_t> bytes;};
 BleLinkState current=BleLinkState::Stopped;
 std::array<BleSessionInfo,2> peers{};
 std::vector<Packet> accepted;
 unsigned attempts=0,disconnects=0;
 bool block=false,holdDisconnect=false,failSend=false;
 size_t rejectAbove=0;
 BlePacketReceiver receiver=nullptr;void* receiverContext=nullptr;
 BleSessionHandler connected=nullptr,disconnected=nullptr;void* sessionContext=nullptr;
 std::function<void()> onPoll,onSend;
 Result start()override{current=BleLinkState::Ready;return Result::success();}
 void stop()override{if(!holdDisconnect)for(auto&p:peers)if(p.connected){p.connected=false;if(disconnected)disconnected(sessionContext,p);}current=BleLinkState::Stopped;}
 void poll(uint32_t)override{if(onPoll)onPoll();}
 BleLinkState state()const override{return current;}
 ErrorCode lastError()const override{return ErrorCode::Ok;}
 size_t sessionCount()const override{size_t n=0;for(const auto&p:peers)n+=p.connected;return n;}
 Result sessionAt(size_t index,BleSessionInfo& out)const override{for(const auto&p:peers)if(p.connected){if(index==0){out=p;return Result::success();}--index;}return Result::failure(ErrorCode::NotFound);}
 Result sendPacket(uint32_t id,ByteView b)override{
  ++attempts;bool found=false;for(const auto&p:peers)found|=p.connected&&p.sessionId==id;
  if(!found)return Result::failure(ErrorCode::NotConnected);
  if(onSend)onSend();
  if(failSend)return Result::failure(ErrorCode::InternalError);
  if(block)return Result::failure(ErrorCode::WouldBlock);
  if(rejectAbove&&b.size>rejectAbove)return Result::failure(ErrorCode::CapacityExceeded);
  accepted.push_back({id,std::vector<uint8_t>(b.data,b.data+b.size)});return Result::success();
 }
 Result disconnectSession(uint32_t id)override{++disconnects;for(auto&p:peers)if(p.connected&&p.sessionId==id){if(holdDisconnect)return Result::failure(ErrorCode::WouldBlock);p.connected=false;if(disconnected)disconnected(sessionContext,p);return Result::success();}return Result::failure(ErrorCode::NotFound);}
 void setPacketReceiver(BlePacketReceiver r,void*c)override{receiver=r;receiverContext=c;}
 void setSessionHandlers(BleSessionHandler c,BleSessionHandler d,void*x)override{connected=c;disconnected=d;sessionContext=x;}
 void connect(size_t index,uint32_t id){auto&p=peers.at(index);p=BleSessionInfo();p.sessionId=id;p.maxPacketSize=244;p.connected=p.notifyEnabled=true;if(connected)connected(sessionContext,p);}
};
} // namespace lease_fixture
