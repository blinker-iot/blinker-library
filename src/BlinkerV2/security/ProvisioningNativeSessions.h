#ifndef BLINKER_SECURITY_PROVISIONING_NATIVE_SESSIONS_H
#define BLINKER_SECURITY_PROVISIONING_NATIVE_SESSIONS_H
#include <atomic>
#include <cstdint>
#include <cstddef>
namespace blinker {
// Shared by BLE and HTTP Security1 native callbacks. Fixed slots and try-locks;
// no BLE-thread serialization assumption. Any unrecordable lifecycle event
// permanently fences this observer rather than accepting a recycled session ID.
class ProvisioningNativeSessions {
public:
 static ProvisioningNativeSessions& instance(){static ProvisioningNativeSessions x;return x;}
 bool opened(uintptr_t handle,uint32_t session){Guard g(state_);if(!g){fault_=true;return false;}
  if(fault_||!handle||counter_==0xffffffffU)return false;
  for(auto&s:slots_)if(s.live&&s.handle==handle&&s.session==session){s.live=false;break;}
  for(auto&s:slots_)if(!s.live){s={handle,session,++counter_,true};return true;}
  fault_=true;return false;
 }
 void cleanup(uintptr_t handle){Guard g(state_);if(!g){fault_=true;return;}for(auto&s:slots_)if(s.handle==handle)s.live=false;}
 void installed(){installed_.store(true,std::memory_order_release);}
 bool available()const{return installed_.load(std::memory_order_acquire)&&!fault_.load(std::memory_order_acquire);}
 bool currentWitness(uint32_t session){bool result=false;withCurrent(session,[&](uint32_t){result=true;});return result;}
 void closed(uintptr_t handle,uint32_t session){Guard g(state_);if(!g){fault_=true;return;}
  for(auto&s:slots_)if(s.live&&s.handle==handle&&s.session==session)s.live=false;
 }
 void handshake(uintptr_t handle,uint32_t session){Guard g(state_);if(!g){fault_=true;return;}
  for(auto&s:slots_)if(s.live&&s.handle==handle&&s.session==session){if(counter_==0xffffffffU){fault_=true;return;}s.generation=++counter_;return;}
  fault_=true;
 }
 void decrypted(uintptr_t handle,uint32_t session){witness()={};Guard g(state_);if(!g||fault_)return;
  for(const auto&s:slots_)if(s.live&&s.handle==handle&&s.session==session){witness()=s;return;}
 }
 // Linearization fence for an intent-only owner callback. No I/O, native
 // stop/deinit, callback wait or recursive Product poll is allowed in fn.
 template<class F> bool claim(uint32_t session,uint32_t generation,F fn){Guard g(state_);if(!g||fault_||!generation)return false;
  for(const auto&s:slots_){
   if(s.live&&s.session==session&&s.generation==generation){fn();return true;}
  }
  return false;
 }
 bool matches(uint32_t session,uint32_t generation){Guard g(state_);
  return g&&!fault_&&generation&&liveLocked(session,generation);
 }
 // For retiring outstanding replies only. A contended or fenced observer
 // cannot prove either a live session or a definitive disconnection.
 bool retired(uint32_t session,uint32_t generation){Guard g(state_);
  return g&&!fault_&&generation&&!liveLocked(session,generation);
 }
 template<class F> bool withCurrent(uint32_t session,F fn){Guard g(state_);if(!g||fault_)return false;const auto&w=witness();
  if(!w.live||w.session!=session)return false;
  for(const auto&s:slots_){
   if(s.live&&s.handle==w.handle&&s.session==w.session&&s.generation==w.generation){fn(s.generation);return true;}
  }
  return false;
 }
 template<class F> bool request(F fn){Guard g(request_);if(!g)return false;witness()={};fn();witness()={};return true;}
private:
 struct Slot{uintptr_t handle=0;uint32_t session=0,generation=0;bool live=false;};
 bool liveLocked(uint32_t session,uint32_t generation) const {
  for(const auto&s:slots_)if(s.live&&s.session==session&&s.generation==generation)return true;
  return false;
 }
 static Slot& witness(){static thread_local Slot s;return s;}
 struct Guard{std::atomic_flag&f;bool own;explicit Guard(std::atomic_flag&x):f(x),own(!x.test_and_set(std::memory_order_acquire)){}~Guard(){if(own)f.clear(std::memory_order_release);}explicit operator bool()const{return own;}};
 std::atomic_flag state_=ATOMIC_FLAG_INIT,request_=ATOMIC_FLAG_INIT;std::atomic<bool> fault_{false},installed_{false};Slot slots_[4];uint32_t counter_=0;
};
// Native vtable seam: tests and target use the identical observer calls.
template<class Binding>struct ProvisioningSecurity1Hooks {
 static auto wrap(){auto x=Binding::original();x.cleanup=&cleanup;x.new_transport_session=&open;x.close_transport_session=&close;x.security_req_handler=&handshake;x.decrypt=&decrypt;ProvisioningNativeSessions::instance().installed();return x;}
 template<class H>static int cleanup(H h){ProvisioningNativeSessions::instance().cleanup(uintptr_t(h));auto f=Binding::original().cleanup;return f?f(h):-1;}
 template<class H>static int open(H h,uint32_t s){auto f=Binding::original().new_transport_session;if(!f)return -1;int r=f(h,s);if(r==0)ProvisioningNativeSessions::instance().opened(uintptr_t(h),s);return r;}
 template<class H>static int close(H h,uint32_t s){ProvisioningNativeSessions::instance().closed(uintptr_t(h),s);auto f=Binding::original().close_transport_session;return f?f(h,s):-1;}
 template<class H>static int handshake(H h,const void*p,uint32_t s,const uint8_t*i,ptrdiff_t n,uint8_t**o,ptrdiff_t*w,void*d){ProvisioningNativeSessions::instance().handshake(uintptr_t(h),s);auto f=Binding::original().security_req_handler;return f?f(h,p,s,i,n,o,w,d):-1;}
 template<class H>static int decrypt(H h,uint32_t s,const uint8_t*i,ptrdiff_t n,uint8_t**o,ptrdiff_t*w){auto f=Binding::original().decrypt;if(!f)return -1;int r=f(h,s,i,n,o,w);if(r==0)ProvisioningNativeSessions::instance().decrypted(uintptr_t(h),s);return r;}
};
}
#endif
