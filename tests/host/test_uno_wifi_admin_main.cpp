#include <BlinkerV2/provisioning/UnoWifiProvisioningApplication.h>
#include <BlinkerV2/identity/DeviceAccessStore.h>
#include <BlinkerV2/protocol/ble/Mode.h>
#include <BlinkerV2/provisioning/UnoWifiProvisioningReceiver.h>
#include <BlinkerV2/provisioning/UnoWifiProfileStartup.h>
#include <BlinkerV2/runtime/UnoPhysicalSetupButton.h>
#include <stdio.h>
#include <string.h>
#include <fstream>
#include <map>
#include <string>
#include <vector>
using namespace blinker;
#define CHECK(x) do{if(!(x)){fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 1;}}while(false)
namespace {
class Blob:public IAtomicBlobStore {
public:
    std::vector<uint8_t> bytes;unsigned writes=0;bool fail=false;
    Result load(MutableByteSpan out,size_t& n)override{n=0;if(bytes.empty())return Result::failure(ErrorCode::NotFound);
        if(out.size<bytes.size())return Result::failure(ErrorCode::BufferTooSmall);
        memcpy(out.data,bytes.data(),bytes.size());n=bytes.size();return Result::success();}
    Result replace(ByteView v)override{++writes;if(fail)return Result::failure(ErrorCode::InternalError);
        bytes.assign(v.data,v.data+v.size);return Result::success();}
    Result clear()override{bytes.clear();return Result::success();}
    StorageProtection protection()const override{return StorageProtection::PlainFlash;}
};
class Clock:public IClock{public:uint32_t now=1;uint32_t monotonicMillis()const override{return now;}
    bool unixTime(uint64_t&)const override{return false;}};
class Random:public IRandom{public:uint8_t n=1;Result fill(MutableByteSpan out)override{
    for(size_t i=0;i<out.size;++i){out.data[i]=n++;if(n==0)n=1;}return Result::success();}};
class Admission:public IUnoWifiSetupAdmission{public:bool allowed=true;unsigned calls=0;
    uint32_t physicalOpenedAt()const{return 0;}
    Result validate(UnoWifiPurpose)override{++calls;return allowed?Result::success():Result::failure(ErrorCode::StateConflict);}};
class Radio:public IBleModeLink{public:unsigned starts=0,stops=0;BleLinkState current=BleLinkState::Stopped;ble::ModeProfile profile;
    Result start()override{++starts;current=BleLinkState::Ready;return Result::success();}
    void stop()override{++stops;current=BleLinkState::Stopped;}void poll(uint32_t)override{}
    BleLinkState state()const override{return current;}ErrorCode lastError()const override{return ErrorCode::Ok;}
    size_t sessionCount()const override{return 0;}
    Result sessionAt(size_t,BleSessionInfo&)const override{return Result::failure(ErrorCode::NotFound);}
    Result sendPacket(uint32_t,ByteView)override{return Result::failure(ErrorCode::NotConnected);}
    void setPacketReceiver(BlePacketReceiver,void*)override{}
    void setSessionHandlers(BleSessionHandler,BleSessionHandler,void*)override{}
    Result configureBleProfile(const ble::ModeProfile& p)override{profile=p;return ble::validateModeProfile(p);}
    ble::ModeProfile bleProfile()const override{return profile;}
};
// No handshake is exchanged in these start/deadline tests. Any unexpected
// cryptographic primitive call fails closed, rather than providing fake crypto.
class NoHandshakeCrypto:public INoiseCryptoProvider{public:
    Result x25519PublicKey(ByteView,MutableByteSpan)override{return Result::failure(ErrorCode::UnsupportedFeature);}
    Result x25519(ByteView,ByteView,MutableByteSpan)override{return Result::failure(ErrorCode::UnsupportedFeature);}
    Result aes256GcmEncrypt(ByteView,ByteView,ByteView,ByteView,MutableByteSpan,size_t&)override{return Result::failure(ErrorCode::UnsupportedFeature);}
    Result aes256GcmDecrypt(ByteView,ByteView,ByteView,ByteView,MutableByteSpan,size_t&)override{return Result::failure(ErrorCode::UnsupportedFeature);}
};
class Sink:public IWifiCredentialSink{public:unsigned writes=0;bool fail=false;
    Blob selector,slot0,slot1;WifiCredentialStore store;
    static WifiCredentialStoreConfig config(){WifiCredentialStoreConfig c;c.allowPlainFlash=true;return c;}
    Sink():store(selector,slot0,slot1,config()){(void)store.begin();}
    Result commit(const WifiNetworkConfig& c)override{++writes;Result r=validateWifiNetworkConfig(c);
        return !r?r:fail?Result::failure(ErrorCode::InternalError):store.commit(c);}};
void fill(uint8_t* b,size_t n,uint8_t first){for(size_t i=0;i<n;++i)b[i]=uint8_t(first+i);}
uint32_t get32(const uint8_t* p){return(uint32_t(p[0])<<24)|(uint32_t(p[1])<<16)|(uint32_t(p[2])<<8)|p[3];}
void put32(uint8_t* p,uint32_t n){for(size_t i=0;i<4;++i)p[i]=uint8_t(n>>(24U-8U*i));}
std::vector<uint8_t> hex(const std::string& v){std::vector<uint8_t> r;
    for(size_t i=0;i<v.size();i+=2)r.push_back(uint8_t(std::stoul(v.substr(i,2),nullptr,16)));return r;}
struct Fixture {
    Blob blob;Clock clock;Random random;Admission admission;Sink sink;DeviceAccessStore access;
    DeviceInstanceId id;ControllerCredential admin;UnoWifiProvisioningApplication app;
    uint8_t locator[8],transcript[32],output[90],hello[90],workspace[8];
    Fixture():access(blob),app(id,random,clock,access,sink,admission){
        fill(id.bytes,16,16);fill(locator,8,48);fill(transcript,32,64);
        fill(admin.controllerId,16,96);fill(admin.secret,32,1);admin.domain=ControllerCredentialDomain::PlatformAccess;
        admin.permissions=kControllerPermissionAll;admin.ownershipGeneration=7;admin.credentialVersion=1;
    }
    Result bootstrap(){return access.bootstrapAccess(7,admin);}
    Result call(const std::vector<uint8_t>& req){ByteView reply;return app.handle(ByteView(req.data(),req.size()),
        MutableByteSpan(workspace,sizeof(workspace)),MutableByteSpan(output,sizeof(output)),reply);}
    static std::vector<uint8_t> message(uint8_t op,uint32_t seq,size_t n=6){std::vector<uint8_t> v(n);
        v[0]=1;v[1]=op;put32(v.data()+2,seq);return v;}
    Result begin(){Result r=app.beginSession(ByteView(locator,8));if(r)r=call(message(1,1));
        if(r)memcpy(hello,output,90);if(r)r=app.secureSessionReady(ByteView(transcript,32));
        auto challenge=message(2,2,23);challenge[6]=2;fill(challenge.data()+7,16,112);
        if(r)r=call(challenge);return r;}
    WifiNetworkConfig network(){static const uint8_t s[]={'T','E','S','T'};
        static const uint8_t p[]={'f','i','x','t','u','r','e','8'};WifiNetworkConfig n;
        n.authentication=WifiAuthentication::Wpa2Personal;n.ssid=ByteView(s,4);n.credential=ByteView(p,8);return n;}
    std::vector<uint8_t> auth(bool mutate=false, UnoWifiPurpose purpose=UnoWifiPurpose::ReplaceNetwork){auto v=message(3,3,70);
        uint8_t hash[32];(void)unoWifiProfileDigest(network(),MutableByteSpan(hash,32));memcpy(v.data()+6,hash,32);
        uint8_t client[16];fill(client,16,112);UnoWifiProofContext c;c.purpose=purpose;
        c.instance=ByteView(hello+6,16);c.session=ByteView(hello+22,16);c.locator=ByteView(hello+38,8);
        c.controllerId=ByteView(hello+46,16);c.epoch=get32(hello+62);c.credentialVersion=get32(hello+66);
        c.permissions=get32(hello+70);c.deviceNonce=ByteView(hello+74,16);c.transcript=ByteView(transcript,32);
        c.profileDigest=ByteView(v.data()+6,32);c.clientNonce=ByteView(client,16);
        (void)computeUnoWifiAdminProof(admin.authenticationSecret(),c,UnoWifiProofRole::App,MutableByteSpan(v.data()+38,32));
        if(mutate)v[38]^=1;return v;}
    std::vector<uint8_t> stage(){auto v=message(4,4,22);v[6]=1;v[7]=0;v[8]=4;v[9]=8;
        auto n=network();memcpy(v.data()+10,n.ssid.data,4);memcpy(v.data()+14,n.credential.data,8);return v;}
};
}
int main(int argc,char** argv){
    {UnoPhysicalSetupButton button;uint32_t original=0;
        CHECK(!button.sample(true,0,original));CHECK(!button.sample(true,9000,original));
        CHECK(!button.sample(false,9001,original));CHECK(!button.sample(true,9010,original));
        CHECK(!button.sample(true,12009,original));CHECK(button.sample(true,13000,original));
        CHECK(original==12010);CHECK(!button.sample(true,90000,original));
        CHECK(!button.sample(false,90001,original));CHECK(!button.sample(true,90002,original));
        CHECK(button.sample(true,93002,original));CHECK(original==93002);}
    {uint8_t locator[8]={1,2,3,4,5,6,7,8};auto p=ble::makeUnoWifiAdminModeProfile(ByteView(locator,8));
        CHECK(p.capabilities==139U);CHECK(ble::validateModeProfile(p));
        uint8_t encoded[13];ByteView view;CHECK(ble::encodeModeServiceData(p,MutableByteSpan(encoded,13),view));
        ble::ModeProfile decoded;CHECK(ble::decodeModeServiceData(view,decoded));CHECK(ble::modeProfilesEqual(p,decoded));
        p.capabilities|=ble::ModeCapabilityEnrollmentV2;CHECK(!ble::validateModeProfile(p));
        p=ble::makeUnoWifiAdminModeProfile(ByteView(locator,8));p.capabilities^=ble::ModeCapabilityNoiseNn;
        p.capabilities|=ble::ModeCapabilityNoiseNnPsk0;CHECK(!ble::validateModeProfile(p));
        CHECK(ble::validateModeProfile(ble::makeProvisioningModeProfile(ByteView(locator,8),false)));}
    CHECK(argc==2);std::ifstream in(argv[1]);CHECK(in.good());std::map<std::string,std::vector<uint8_t>> data;
    std::string line;while(std::getline(in,line)){if(line.empty()||line[0]=='#')continue;
        auto split=line.find('=');CHECK(split!=std::string::npos);data[line.substr(0,split)]=hex(line.substr(split+1));}
    UnoWifiProofContext c;c.purpose=UnoWifiPurpose::ReplaceNetwork;c.epoch=7;c.credentialVersion=3;c.permissions=15;
    auto view=[&](const char* key){auto& v=data[key];return ByteView(v.data(),v.size());};
    c.instance=view("instance");c.session=view("session");c.locator=view("locator");c.transcript=view("transcript");
    c.controllerId=view("admin");c.clientNonce=view("clientNonce");c.deviceNonce=view("deviceNonce");c.profileDigest=view("profileDigest");
    uint8_t proof[32];CHECK(computeUnoWifiAdminProof(view("secret"),c,UnoWifiProofRole::App,MutableByteSpan(proof,32)));
    CHECK(memcmp(proof,data["appProof"].data(),32)==0);
    CHECK(computeUnoWifiAdminProof(view("secret"),c,UnoWifiProofRole::Device,MutableByteSpan(proof,32)));
    CHECK(memcmp(proof,data["deviceProof"].data(),32)==0);c.permissions=kControllerPermissionProvisionNetwork;
    CHECK(!computeUnoWifiAdminProof(view("secret"),c,UnoWifiProofRole::App,MutableByteSpan(proof,32)));
    {Fixture f;CHECK(f.bootstrap());auto original=f.blob.bytes;unsigned writes=f.blob.writes;
        CHECK(f.begin());CHECK(f.call(f.auth()));CHECK(f.call(f.stage()));CHECK(f.sink.writes==0);
        CHECK(f.call(Fixture::message(5,5)));CHECK(f.sink.writes==0);CHECK(f.output[6]==2);
        f.app.poll();CHECK(f.app.committed());CHECK(f.sink.writes==1);f.app.poll();CHECK(f.sink.writes==1);
        WifiCredentialProfile loaded;CHECK(f.sink.store.load(loaded));CHECK(loaded.ssidLength==4);
        CHECK(memcmp(loaded.ssid,"TEST",4)==0);clearWifiCredentialProfile(loaded);
        CHECK(f.call(Fixture::message(6,6)));CHECK(f.output[6]==4);CHECK(!f.app.requiresRecovery());
        CHECK(f.blob.bytes==original && f.blob.writes==writes);CHECK(!f.call(Fixture::message(5,7)));CHECK(f.sink.writes==1);}
    {Fixture f;CHECK(f.bootstrap());CHECK(f.begin());CHECK(!f.call(f.auth(true)));CHECK(f.sink.writes==0);CHECK(!f.call(f.auth()));}
    {Fixture f;CHECK(f.bootstrap());CHECK(f.begin());f.transcript[0]^=1;
        CHECK(!f.call(f.auth()));CHECK(f.sink.writes==0);}
    {Fixture f;CHECK(f.bootstrap());CHECK(f.begin());auto request=f.auth();request[6]=1;
        CHECK(!f.call(request));CHECK(f.sink.writes==0);}
    {Fixture f;CHECK(f.bootstrap());CHECK(f.begin());CHECK(f.call(f.auth()));auto v=f.stage();v[10]^=1;
        CHECK(!f.call(v));f.app.poll();CHECK(f.sink.writes==0);}
    {Fixture f;CHECK(f.bootstrap());CHECK(f.begin());CHECK(f.call(f.auth()));CHECK(f.call(f.stage()));
        ControllerCredential rotated=f.admin;rotated.credentialVersion=2;rotated.secret[0]^=1;
        CHECK(f.access.rotateVerified(1,rotated));CHECK(!f.call(Fixture::message(5,5)));f.app.poll();CHECK(f.sink.writes==0);}
    {Fixture f;CHECK(f.bootstrap());CHECK(f.begin());CHECK(f.call(f.auth()));
        ControllerCredential rotated=f.admin;rotated.credentialVersion=2;rotated.secret[0]^=1;
        CHECK(f.access.rotateVerified(1,rotated));CHECK(!f.call(f.stage()));CHECK(f.sink.writes==0);}
    {Fixture f;CHECK(f.bootstrap());CHECK(f.begin());CHECK(f.call(f.auth()));CHECK(f.call(f.stage()));
        CHECK(f.call(Fixture::message(5,5)));f.admission.allowed=false;f.app.poll();CHECK(f.sink.writes==0);}
    {Fixture f;CHECK(f.bootstrap());CHECK(f.begin());CHECK(f.call(f.auth()));CHECK(f.call(f.stage()));
        CHECK(f.call(Fixture::message(5,5)));f.clock.now+=60000;f.app.poll();CHECK(f.sink.writes==0);}
    {Fixture f;CHECK(f.bootstrap());CHECK(f.begin());CHECK(f.call(f.auth()));CHECK(f.call(f.stage()));
        CHECK(f.call(Fixture::message(5,5)));f.sink.fail=true;f.app.poll();CHECK(f.app.requiresRecovery());
        f.app.poll();CHECK(f.sink.writes==1);CHECK(f.call(Fixture::message(6,6)));CHECK(f.output[6]==5);}
    {Fixture f;CHECK(!f.begin());CHECK(f.sink.writes==0);CHECK(f.blob.writes==0);}
    {Fixture f;CHECK(prepareUnoWifiStoredProfile(f.sink.store,f.network()));
        auto selector=f.sink.selector.bytes,slot=f.sink.slot0.bytes,slot1=f.sink.slot1.bytes;
        static const uint8_t other[]={'O','L','D'};auto fallback=f.network();fallback.ssid=ByteView(other,3);
        CHECK(prepareUnoWifiStoredProfile(f.sink.store,fallback));
        CHECK(selector==f.sink.selector.bytes && slot==f.sink.slot0.bytes && slot1==f.sink.slot1.bytes);}
    {Fixture f;f.sink.slot0.bytes.push_back(0x42);
        CHECK(!prepareUnoWifiStoredProfile(f.sink.store,f.network()));
        CHECK(f.sink.selector.writes==0 && f.sink.slot0.writes==0 && f.sink.slot1.writes==0);}
    {Fixture f;CHECK(f.bootstrap());CHECK(f.begin());CHECK(!f.call(f.stage()));CHECK(f.sink.writes==0);}
    {Fixture f;CHECK(f.bootstrap());Radio radio;NoHandshakeCrypto crypto;f.clock.now=55000;
        UnoWifiProvisioningReceiver receiver(radio,f.clock,f.random,crypto,f.id,f.access,f.sink,f.admission);
        CHECK(receiver.start(UnoWifiPurpose::ReplaceNetwork,0));CHECK(radio.starts==1);CHECK(receiver.running());
        f.clock.now=59999;receiver.poll(100);CHECK(receiver.running());
        f.clock.now=60000;receiver.poll(100);CHECK(!receiver.running());CHECK(radio.stops==1);
        CHECK(!receiver.start(UnoWifiPurpose::ReplaceNetwork,60000));CHECK(radio.starts==1);CHECK(f.sink.writes==0);}
    {Fixture f;CHECK(f.bootstrap());Radio radio;NoHandshakeCrypto crypto;f.clock.now=60000;
        UnoWifiProvisioningReceiver receiver(radio,f.clock,f.random,crypto,f.id,f.access,f.sink,f.admission);
        CHECK(!receiver.start(UnoWifiPurpose::ReplaceNetwork,0));CHECK(radio.starts==0);CHECK(radio.stops==0);}
    puts("UNO actual local Admin proof/application/root/store boundary cases passed");return 0;
}
