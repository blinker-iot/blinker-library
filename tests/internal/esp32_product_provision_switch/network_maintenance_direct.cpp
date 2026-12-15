#define MAINTENANCE_FIXTURE_NO_MAIN
#include "network_maintenance.cpp"
#include <BlinkerV2/runtime/NetworkMaintenanceTransport.h>
struct Wire final:IFrameTransport{
 FrameReceiver receiver=nullptr;void*context=nullptr;FrameSessionHandler connected=nullptr,disconnected=nullptr;void*sctx=nullptr;
 Bytes last;uint32_t permissions=kAuthorizationPermissionAll;TransportState status=TransportState::Stopped;
 Result start()override{status=TransportState::Online;return Result::success();}void stop()override{status=TransportState::Stopped;}
 void poll(uint32_t)override{}TransportState state()const override{return status;}
 TransportCapabilities capabilities()const override{TransportCapabilities c;c.maxFrameSize=212;c.features=TransportFeatureBinary|TransportFeatureLocal|TransportFeatureAuthenticated|TransportFeaturePeerInitiatesHello;return c;}
 uint32_t sessionPermissions(uint32_t)const override{return permissions;}
 Result send(ByteView b,const SendTarget&)override{last=Bytes(b.data,b.data+b.size);return Result::success();}
 void setReceiver(FrameReceiver r,void*c)override{receiver=r;context=c;}
 void setSessionHandlers(FrameSessionHandler c,FrameSessionHandler d,void*x)override{connected=c;disconnected=d;sctx=x;}
 void inject(bbp2::MessageKind kind,ByteView body,uint8_t flags){Bytes f(10+body.size);bbp2::FrameHeader h;h.kind=uint8_t(kind);h.flags=flags;h.sequence=++sequence;h.bodyLength=uint16_t(body.size);CHECK(bbp2::encodeHeader(h,MutableByteSpan(f.data(),f.size())));memcpy(f.data()+10,body.data,body.size);RxContext rx;rx.transportId=0;rx.sessionId=0;rx.encrypted=true;rx.authenticated=true;last.clear();CHECK(receiver);receiver(context,ByteView(f.data(),f.size()),rx);}
 uint16_t sequence=0;
};
struct Auth final:IAuthorizationProvider{
 size_t methodCount()const override{return 1;}uint16_t methodAt(size_t)const override{return 2;}
 Result authorize(uint16_t,ByteView,const AuthorizationSessionContext&,AuthorizationDecision&)override{return Result::failure(ErrorCode::AuthenticationRequired);}
 void sessionClosed(const AuthorizationSessionContext&)override{}void resetSessions()override{}
};
struct Clock final:IClock{uint32_t monotonicMillis()const override{return hw::now;}bool unixTime(uint64_t&)const override{return false;}};
struct Random final:IRandom{Result fill(MutableByteSpan b)override{for(size_t i=0;i<b.size;++i)b.data[i]=++hw::rng;return Result::success();}};
struct Owner{Fixture&f;int attempts=0;static Result submit(void*p,ProvisioningTransport t){auto&o=*static_cast<Owner*>(p);++o.attempts;return o.f.native.switchProvisioningIntent(t);}};
static Bytes body(Wire&w){bbp2::FrameView f;CHECK(bbp2::parseFrame(ByteView(w.last.data(),w.last.size()),f));return Bytes(f.body.data,f.body.data+f.body.size);}
static Bytes send(Wire&w,const Bytes&b){w.inject(bbp2::MessageKind::NetworkMaintenance,ByteView(b.data(),b.size()),bbp2::FlagAckRequired);return body(w);}
static Bytes get(Wire&w,const Bytes&q){Bytes b(18);b[0]=1;b[1]=3;memcpy(b.data()+2,q.data()+44,16);return send(w,b);}
static void hello(Wire&w,uint32_t features,uint16_t maximum=212){uint8_t bytes[128]={};ByteView encoded;bbp2::HelloBody h;h.role=bbp2::PeerRole::App;h.versions[0]=2;h.versionCount=1;h.features=features|bbp2::FeatureAuthentication;h.authorizationMethodCount=1;h.authorizationMethods[0]=2;h.maxFrameSize=maximum;h.maxReassemblySize=maximum;CHECK(bbp2::encodeHelloBody(h,MutableByteSpan(bytes,sizeof bytes),encoded));w.inject(bbp2::MessageKind::Hello,encoded,0);}
static Bytes authenticate(Wire&w,ProvisioningModeMaintenance&m,const Bytes&q){CHECK(send(w,q)==Bytes({1,0x80}));m.poll();auto ch=get(w,q);CHECK(ch.size()==82);Bytes proof(50);proof[0]=1;proof[1]=2;memcpy(proof.data()+2,ch.data()+2,16);
 DeviceInstanceId instance;Esp32NvsAtomicBlobStore b{{"instance"}};DeviceInstanceIdStore store(b);CHECK(store.load(instance));uint8_t secret[32];memset(secret,0x43,32);HmacSha256 mac;CHECK(mac.begin(ByteView(secret,32)));
 const char*domain=q[2]==1?"blinker.provision-mode.mutate.v1":"blinker.provision-mode.query.v1";CHECK(mac.update(ByteView((const uint8_t*)domain,strlen(domain))));CHECK(mac.update(ByteView(instance.bytes,16)));CHECK(mac.update(ByteView(q.data(),q.size())));CHECK(mac.update(ByteView(ch.data()+2,16)));CHECK(mac.update(ByteView(ch.data()+18,32)));CHECK(mac.finish(MutableByteSpan(proof.data()+18,32)));
 CHECK(send(w,proof)==Bytes({1,0x80}));m.poll();return get(w,q);
}
int main(int argc,char**argv){try{
 std::string mode=argc==2?argv[1]:"feature-withdrawn";seedTask();seedRoots();Fixture f;
 Esp32NvsAtomicBlobStore blob{{"bl_v2_access"}},ib{{"instance"}};DeviceAccessStore access(blob);DeviceInstanceId instance;DeviceInstanceIdStore is(ib);CHECK(is.load(instance));Clock clock;Random random;Owner owner{f};
 ProvisioningModeMaintenance maintenance(access,instance,clock,random,&owner,&Owner::submit);CHECK(maintenance.open(static_cast<ProvisioningTransport>(2)));
 Wire wire;NetworkMaintenanceTransport carrier(wire,maintenance);Auth auth;TransportHub hub;const EndpointDescriptor* endpointStorage[1]={};EndpointRegistry registry(endpointStorage,1);uint8_t tx[212]={};DeviceRuntimeConfig cfg;cfg.protocolFeatures=bbp2::FeatureAuthentication;cfg.maxFrameSize=212;cfg.maxReassemblySize=212;
 DeviceRuntime runtime(hub,registry,MutableByteSpan(tx,sizeof tx),cfg);CHECK(hub.addTransport(carrier,TransportLifecyclePolicy::Managed,TransportAccess(&auth)));CHECK(runtime.start());hello(wire,bbp2::FeatureNetworkMaintenance);
 auto q=request(1,1,9);CHECK(authenticate(wire,maintenance,q)[2]==1);CHECK(owner.attempts==0);
 if(mode=="feature-withdrawn")hello(wire,0);
 else if(mode=="frame-downgrade")hello(wire,bbp2::FeatureNetworkMaintenance,126);
 else if(mode=="permission-withdrawn"){wire.permissions=kAuthorizationPermissionObserve;hello(wire,bbp2::FeatureNetworkMaintenance);}
 else if(mode=="stop")carrier.stop();else CHECK(false);
 maintenance.poll();CHECK(owner.attempts==0);
 if(mode!="stop"){wire.permissions=kAuthorizationPermissionAll;hello(wire,bbp2::FeatureNetworkMaintenance);q[2]=2;auto rejected=authenticate(wire,maintenance,q);CHECK(rejected[2]==5&&rejected[4]==uint8_t(ErrorCode::AuthenticationRequired));}
 runtime.stop();std::cout<<mode<<" actual DeviceRuntime Hello/NetworkMaintenanceTransport queued retirement PASS\n";return 0;
 }catch(const std::exception&e){std::cerr<<e.what()<<"\n";return 42;}}
