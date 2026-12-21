// Host-only test of the unmodified sketch entry point prepare(). The radio,
// GPIO, SDK, linker symbols and NOR device are simulated. No host networking.
#if !defined(_MSC_VER) || defined(ARDUINO) || defined(NDEBUG)
#error "Use the offline check_interop.py host driver only"
#endif
#define ARDUINO_ARCH_ESP8266 1
#define BLINKER_ESP8266_SETUP_LAB 1
#define BLINKER_INTERNAL_ESP8266_TASKS 1
#define BLINKER_ESP8266_SETUP_ATOMIC 1
#define BLINKER_ESP8266_ATOMIC_STORAGE_LAYOUT_HEADER <HostLayout.h>
#define BLINKER_ESP8266_REFERENCE_FLASH_BYTES 0x400000U
#define BLINKER_ESP8266_TASK_SLOT0 0x3f8000U
#define BLINKER_ESP8266_TASK_SLOT1 0x3f9000U
#define strncasecmp _strnicmp
#define strcasecmp _stricmp
#include "EEPROM.h"
#include <BlinkerV2/identity/DeviceKey.h>
#include <BlinkerV2/arduino/ports/esp8266/Esp8266AtomicBlobBank.h>
#include <BlinkerV2/arduino/ports/arduino/HardwareRandom.h>
#include <BlinkerV2/arduino/ota/SignedReceiver.h>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>
#include <cassert>

TestEEPROM EEPROM;
namespace hw {
std::string mode;
unsigned starts, trials, stops, posts, writes, arms, configReads;
uint32_t trialStart;
uint32_t now = 0xfffff800U; // includes millis rollover during physical hold
bool serving, legacy, product, dropDuringRead;
std::vector<uint8_t> flash(0x400000, 0xff);
}

enum { LED_BUILTIN, INPUT_PULLUP, OUTPUT, HIGH, LOW, WIFI_OFF, WIFI_AP, WIFI_STA, WIFI_AP_STA };
enum wl_status_t { WL_NO_SHIELD, WL_IDLE_STATUS, WL_CONNECTED, WL_NO_SSID_AVAIL, WL_CONNECT_FAILED };
uint32_t millis() { return hw::now; }
void delay(uint32_t n) { hw::now += n; }
void pinMode(int, int) {
#ifdef BLINKER_ESP8266_BOOTSTRAP_WINDOW
    std::abort();
#endif
}
void digitalWrite(int, int) {}
int digitalRead(int) { return hw::mode == "button" ? HIGH : LOW; }
void yield() {}
#define F(s) s
struct IPAddress {
    uint8_t bytes[4];
    IPAddress(uint8_t a, uint8_t b, uint8_t c, uint8_t d):bytes{a,b,c,d} {}
    bool operator==(const IPAddress& o) const { return !memcmp(bytes, o.bytes, 4); }
    bool operator!=(const IPAddress& o) const { return !(*this == o); }
    uint8_t operator[](size_t i) const { return bytes[i]; }
};

struct station_config { uint8_t ssid[32], password[64]; };
station_config current{};
extern "C" bool wifi_station_get_config(station_config* out) {
    ++hw::configReads;
    if (hw::mode == "config-unreadable") return false;
    if (hw::mode == "sta-final-read") ++hw::now;
    *out = current;
    if (hw::mode == "drop-at-read") hw::dropDuringRead = true;
    return true;
}
struct Radio {
    int state = WIFI_OFF;
    void persistent(bool p) { assert(!p); }
    bool mode(int m) {
        if (m == WIFI_OFF && hw::mode == "ap-stop" && hw::starts) return false;
        if (m == WIFI_STA && hw::mode == "sta-mode-error") return false;
        state = m;
        return true;
    }
    int getMode() const { return state; }
    void macAddress(uint8_t* out) { out[0] = 2; out[5] = 3; }
    bool softAP(const char* ssid,const char*,int,bool hidden,int limit) {
#ifdef BLINKER_ESP8266_BOOTSTRAP_WINDOW
        assert(!strcmp(ssid, "BL8266-000003"));
#endif
        assert(state == WIFI_OFF && !hidden && limit == 1 && ++hw::starts == 1);
        state = WIFI_AP;
        return true;
    }
    IPAddress softAPIP() { return IPAddress(192,168,4,1); }
    void softAPdisconnect(bool off) { assert(off && !hw::serving); }
    wl_status_t begin(const char* ssid, const char* pass = nullptr) {
        assert(!hw::serving && hw::posts == 2);
        if (hw::product) {
            // The SDK can report a connection even when setting the current
            // config failed. Leave room for a full-width PSK with no NUL.
            ++hw::trials;
            current = {};
            memcpy(current.ssid, ssid, strlen(ssid));
            if (pass) memcpy(current.password, pass, strlen(pass));
            if (hw::mode == "old-ssid") current.ssid[0] ^= 1;
            if (hw::mode == "old-credential") current.password[0] ^= 1;
            if (hw::mode == "ap-active") state = WIFI_AP_STA;
            return WL_IDLE_STATUS;
        }
        assert(state == WIFI_STA && ++hw::trials == 1);
        hw::trialStart = hw::now;
        // Cover a delayed SDK call, including millis rollover on the starter.
        if (hw::mode == "sta-before" || hw::mode == "sta-final-read") hw::now += 24999U;
        if (hw::mode == "sta-after") hw::now += 25001U;
        assert(pass);
        const bool shortInput = hw::mode == "short" || hw::mode == "longer-ssid" || hw::mode == "longer-credential";
        if (shortInput) {
            assert(!strcmp(ssid, "A") && !strcmp(pass, "abcdefgh"));
        } else {
            assert(strlen(ssid) == 32 && strlen(pass) == 63);
            assert(ssid[0] == ' ' && ssid[31] == ' ' && pass[0] == ' ' && pass[62] == ' ');
        }
        memcpy(current.ssid, ssid, strlen(ssid));
        memcpy(current.password, pass, strlen(pass));
        if (hw::mode == "longer-ssid") current.ssid[1] = 'x';
        if (hw::mode == "longer-credential") current.password[8] = 'y';
        if (hw::mode == "old-ssid") current.ssid[31] = 'x';
        if (hw::mode == "old-credential") current.password[62] = 'y';
        if (hw::mode == "ap-active") state = WIFI_AP_STA;
        return WL_IDLE_STATUS;
    }
    wl_status_t status() {
        if (hw::dropDuringRead) return WL_IDLE_STATUS;
        if (hw::mode == "sta-exact" && uint32_t(hw::now - hw::trialStart) < 25000U)
            return WL_IDLE_STATUS;
        return hw::mode == "wrong-password" ? WL_CONNECT_FAILED : WL_CONNECTED;
    }
    IPAddress localIP() {
        if (hw::mode == "no-ip") return IPAddress(0,0,0,0);
        if (hw::mode == "bad-ip") return IPAddress(255,255,255,255);
        // Keep the last address visible as the station loses its link.
        if (hw::mode == "drop-at-ip") hw::dropDuringRead = true;
        return IPAddress(192,0,2,6);
    }
    void disconnect(bool powerOff) {
        if (hw::product) { assert(!powerOff); return; }
        assert(!powerOff && ++hw::stops == 1);
        if (hw::mode == "legacy") hw::legacy = true;
        if (hw::mode == "changed-bank") hw::flash[0x3f7fff] = 0;
    }
} WiFi;
#ifdef BLINKER_ESP8266_BOOTSTRAP_WINDOW
enum { STATION_IF };
extern "C" bool wifi_get_macaddr(int, uint8_t* out) {
    WiFi.macAddress(out);
    if (hw::mode == "wrong-board") out[5] ^= 1;
    return true;
}
#endif

struct WiFiClient {
    std::string input;
    std::ostringstream output;
    size_t pos = 0;
    explicit operator bool() const { return !input.empty(); }
    void setTimeout(unsigned) {}
    bool connected() { return pos < input.size(); }
    int read() { return input.at(pos++); }
    template<class T> void print(T v) { output << v; }
    void stop(unsigned) {
        const auto response = output.str();
        const auto boundary = response.find("\r\n\r\n");
        assert(response.find("HTTP/1.1 200 OK\r\n") == 0 && boundary != std::string::npos);
        assert(output.str().find("Cache-Control: no-store") != std::string::npos);
        std::cout << response.substr(boundary + 4) << std::endl;
    }
};
struct WiFiServer {
    WiFiServer(IPAddress ip, uint16_t port) { assert(port == 80 && ip == WiFi.softAPIP()); }
    void begin() { assert(WiFi.state == WIFI_AP); hw::serving = true; }
    WiFiClient accept() {
        WiFiClient client;
        if (hw::mode == "timeout") return client;
        std::string body;
        assert(++hw::posts <= 2 && std::getline(std::cin, body));
        client.input = "POST /blinker/esp8266/v1 HTTP/1.1\r\nContent-Type: application/jose\r\n"
                       "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
        return client;
    }
    void stop() { hw::serving = false; }
};

struct Emulator {
    unsigned getFlashChipRealSize() { return 0x400000U; }
    unsigned getSketchSize() { return 540000; }
    unsigned getChipId() { return 0x123456; }
    bool flashRead(uint32_t address, uint32_t* block, size_t n) {
#ifdef BLINKER_ESP8266_BOOTSTRAP_WINDOW
        assert(address >= 0x3f6000 && address + n <= 0x3f8000);
        memcpy(block, hw::flash.data() + address, n);
        return true;
#else
        assert(address >= 0x3fb000 && address + n <= 0x3fc000);
        memset(block, hw::legacy ? 0 : 255, n);
        return true;
#endif
    }
} ESP;

namespace blinker {
Result PlatformHardwareRandom::fill(MutableByteSpan dest) {
    static uint8_t x = 31;
    for (size_t i = 0; i < dest.size; ++i) dest.data[i] = ++x;
    return Result::success();
}
struct Symbol { const void* operator&() const { return reinterpret_cast<void*>(0x405fb000U); } } _EEPROM_start;
class Esp8266TaskFlash final: public IEsp8266TaskFlash {
    void bounds(uint32_t at, size_t n) {
        assert(at >= 0x3f6000 && at + n <= 0x3fa000 && !(at%4) && !(n%4));
    }
public:
    Result read(uint32_t at, MutableByteSpan b) override {
        bounds(at,b.size);
        memcpy(b.data,hw::flash.data()+at,b.size);
        return Result::success();
    }
    Result eraseSector(uint32_t at) override {
        bounds(at,4096);
        assert(!(at%4096));
        memset(hw::flash.data()+at,255,4096);
        return Result::success();
    }
    Result write(uint32_t at, ByteView b) override {
        bounds(at,b.size);
        if (hw::starts) assert(hw::posts == 2 && hw::stops == 1 && !hw::serving);
        ++hw::writes;
        const bool confirm = hw::product && at < 0x3f8000;
        const bool torn = confirm && hw::mode == "torn";
        const size_t count = torn ? b.size / 2 : b.size;
        for (size_t i=0; i<count; ++i) hw::flash[at+i] &= b.data[i];
        if (torn || (confirm && hw::mode == "lost-ack"))
            return Result::failure(ErrorCode::InternalError);
        return Result::success();
    }
} medium;
const Esp8266AtomicBankLayout layout = {0x3f6000,0x3f7000,0x400000,true,
    {{0,0x200000},{0,0x200000},{0x3f8000,0x3fa000},{0x200000,0x3f6000},
     {0x3fb000,0x3fc000},{0x3fc000,0x400000}}};
struct Selection: Esp8266AtomicBlobBank {
    explicit Selection(Esp8266AtomicBank& raw):Esp8266AtomicBlobBank(raw),raw_(raw){}
    Result requireFreshAdmission() { return raw_.requireFreshAdmission(); }
    Result admitErasedBankExplicitly() { return raw_.initializeErasedReferenceMedia(); }
    void end() {}
    Esp8266AtomicBank& raw_;
};
std::unique_ptr<Esp8266AtomicBank> raw;
std::unique_ptr<Selection> selected;
void coldBoot() {
    selected.reset();
    raw.reset(new Esp8266AtomicBank(medium,layout));
    selected.reset(new Selection(*raw));
}
bool setupAtomicLayoutMatches() { return true; }
Selection& esp8266SelectedAtomicStorage() { return *selected; }
namespace official {
constexpr bool allowPlainStorage = true;
const char cloudSessionCaPem[] = "host only", mqttCaPem[] = "host only";
}
}
#include <BlinkerV2/arduino/ports/esp8266/Esp8266Storage.inc>

// The tests use prepare(), the WiFi lifecycle and the Tasks4 module directly.
// No cloud, physical pins or OTA product bindings are exercised.
struct Field { template<class T> void onWrite(T){} template<class T> void onSample(T){} template<class T> void report(T){} };
#define BLINKER_PROPERTY(name,...) Field name
struct App {
    template<class... T> bool enableTasks(T...){std::abort();}
    template<class... T> bool begin(T...){std::abort();}
    template<class... T> void report(T...){std::abort();}
    void run(){std::abort();}
} Blinker;
struct OtaButton { bool request(bool,bool,unsigned){std::abort();} };
namespace blinker { namespace ota {
struct WiFiWindow {
    bool active(){std::abort();}
    void arm(const Policy&, uint32_t) {
        assert(hw::mode == "sta-before" || hw::mode == "sta-exact");
        ++hw::arms;
    }
    void poll(uint32_t){std::abort();}
    void cancel(){std::abort();}
};
}}
static blinker::ota::Policy otaPolicy = {"HOSTONLY",1,
    {0x30,0x59,0x30,0x13,0x06,0x07,0x2a,0x86,0x48,0xce,0x3d,0x02,0x01,
     0x06,0x08,0x2a,0x86,0x48,0xce,0x3d,0x03,0x01,0x07,0x03,0x42,0x00,0x04}};
bool exclusiveAtomicLayoutApproved(){return true;}
bool legacyMigrationVerified(const blinker::DeviceInstanceId&){return false;}
#ifdef BLINKER_ESP8266_BOOTSTRAP_WINDOW
#include "starter_window.h"
#else
#include "../../arduino/Esp8266SetupTasks/Esp8266SetupTasks.ino"
#include "setup_tasks.h"

int main(int argc, char** argv) {
    using namespace blinker;
    assert(argc == 2);
    hw::mode = argv[1];
    coldBoot();
    const Esp8266TaskReferenceLayout slots(0x3f8000,0x3f9000,0x400000,true);
    Esp8266TaskSnapshotBlobStore tasks(medium,slots);
    if (hw::mode != "virgin") {
        assert(raw->initializeErasedReferenceMedia() && tasks.initializeErasedReferenceMedia());
    }
    WiFi.macAddress(board.stationMac);
    uint8_t fake[32];
    memset(fake,0x42,32);
    esp8266_setup::encode(fake,32,board.deviceKey);
    for (uint8_t i=0;i<32;++i) board.setupKey[i] = i + 1;
    memcpy(board.apPassword,"test-only-stand-in",18);
    const auto before = hw::flash;
    const unsigned writes = hw::writes;
    WifiCredentialProfile candidate;
    const bool good = prepare(candidate);
    assert(!hw::serving && !EEPROM.commits);
    const bool closed = hw::mode == "button" || hw::mode == "virgin";
    assert(hw::starts == (closed ? 0U : 1U));
    const bool posted = !closed && hw::mode != "timeout";
    assert(hw::posts == (posted ? 2U : 0U));
    const bool tried = posted && hw::mode != "ap-stop";
    assert(hw::trials == (tried ? 1U : 0U) && hw::stops == hw::trials);
    if (hw::mode == "success" || hw::mode == "short" || hw::mode == "sta-before") {
        assert(good && hw::writes == writes + 1 && tasks.requireFreshAdmission());
        const auto committed = hw::flash;
        coldBoot();
        WifiCredentialProfile restored;
        assert(prepare(restored) && hw::starts == 1 && hw::trials == 1 && hw::writes == writes + 1);
        assert(restored.ssidLength == (hw::mode == "short" ? 1 : 32));
        assert(restored.credentialLength == (hw::mode == "short" ? 8 : 63));
        assert(!memcmp(restored.ssid,candidate.ssid,restored.ssidLength));
        assert(!memcmp(restored.credential,candidate.credential,restored.credentialLength));
        assert(committed == hw::flash && tasks.requireFreshAdmission() && !EEPROM.commits);
        if (hw::mode == "success") return setup_tasks::run(slots, restored);
    } else {
        if (good || hw::flash != before || hw::writes != writes) {
            std::cerr << hw::mode << " unexpectedly saved the network" << std::endl;
            return 2;
        }
    }
    if (!posted) std::cout << "Setup window " << hw::mode << " passed" << std::endl;
}
#endif
