// Build with Core 3.1.2 BearSSL sources. See tests/arduino/Esp8266SetupTasks.
#define BLINKER_ESP8266_SETUP_LAB 1
#ifdef _MSC_VER
#define strncasecmp _strnicmp
#define strcasecmp _stricmp
#endif
#include <BlinkerV2/arduino/platform/esp8266/Esp8266SetupHttp.h>
#include <BlinkerV2/core/SecureMemory.inc>
#include <BlinkerV2/core/Crc32.inc>
#include <BlinkerV2/provisioning/WifiCredential.inc>
#include <BlinkerV2/provisioning/WifiCredentialStore.inc>
#include <cassert>
#include <iostream>
#include <string>
using namespace blinker;
using namespace blinker::esp8266_setup;

class TestRandom : public IRandom {
public:
    uint8_t next = 1;
    Result fill(MutableByteSpan out) override {
        for (size_t i = 0; i < out.size; ++i) out.data[i] = next++;
        return Result::success();
    }
};

size_t readHttp(const std::string& input, char (&body)[Exchange::maxToken]) {
    size_t pos = 0;
    return readSetupPost(body, [&]() { return pos < input.size() ? int(uint8_t(input[pos++])) : -1; });
}

int main() {
    TestRandom random;
    uint8_t key[32];
    for (size_t i = 0; i < 32; ++i) key[i] = uint8_t(i + 1);
    const uint32_t start = 0xffffff00U;
    Exchange session(random);
    assert(session.open(start, key));
    assert(!session.open(start, key));
    std::string hello, set;
    WifiCredentialProfile profile;
    char reply[Exchange::maxToken] = {};
    bool accepted = true;
    auto request = [&](Exchange& target, const std::string& body, uint32_t elapsed) {
        return target.receive(start + elapsed, body.data(), body.size(), reply, profile, accepted);
    };
    assert(std::getline(std::cin, hello));
    const std::string path = "POST /blinker/esp8266/v1 HTTP/1.1\r\n";
    const std::string head = "Host: 192.168.4.1\r\nContent-Type: application/jose\r\n";
    const std::string length = "Content-Length: " + std::to_string(hello.size()) + "\r\n";
    const std::string rest = "\r\n" + hello;
    char body[Exchange::maxToken] = {};
    assert(!readHttp(path + head + length + rest.substr(0, rest.size()-1), body));
    assert(!readHttp(path + head + "Content-Length: 281\r\n" + rest, body));
    assert(!readHttp(path + head + length + length + rest, body));
    assert(!readHttp(path + head + length + "Transfer-Encoding: chunked\r\n" + rest, body));
    assert(!readHttp("POST / HTTP/1.1\r\n" + head + length + rest, body));
    assert(!readHttp(path + "Content-Type: text/plain\r\n" + length + rest, body));
    assert(!readHttp(path + head + std::string(2049, 'a') + "\r\n" + length + rest, body));
    assert(readHttp(path + head + length + rest, body) == hello.size());
    assert(request(session, std::string(body, hello.size()), 500) && !accepted);
    std::cout << reply << std::endl;
    assert(std::getline(std::cin, set));
    const std::string post = path + head + "content-length: " + std::to_string(set.size()) + "\r\n\r\n" + set;
    assert(readHttp(post, body) == set.size());
    assert(request(session, std::string(body, set.size()), 700) && accepted);
    assert(profile.ssidLength == 32 && profile.credentialLength == 63);
    assert(!memcmp(profile.ssid, " 0123456789abcdef0123456789abcd ", 32));
    assert(!memcmp(profile.credential, " 0123456789abcdef0123456789abcdef0123456789abcdef0123456789abc ", 63));
    std::cout << reply << std::endl;
    assert(!request(session, set, 800) && !accepted && !profile.credentialLength);
    Exchange replay(random);
    assert(replay.open(start, key));
    assert(request(replay, hello, 1));
    assert(!request(replay, set, 2) && !accepted && !profile.credentialLength);
    Exchange timeout(random);
    assert(timeout.open(start, key));
    assert(request(timeout, hello, 119999));
    assert(!request(timeout, set, 120000));
    Exchange order(random);
    assert(order.open(start, key));
    assert(!request(order, set, 1));
    assert(!request(order, hello, 2));
    uint8_t empty[32] = {};
    Exchange disabled(random);
    assert(!disabled.open(start, empty));
    for (size_t i = 0; i < hello.size(); ++i) {
        Exchange tamper(random);
        assert(tamper.open(start, key));
        std::string changed = hello;
        changed[i] = changed[i] == 'A' ? 'B' : 'A';
        assert(!request(tamper, changed, 1) && !accepted);
    }
    for (size_t i = 0; i < set.size(); ++i) {
        TestRandom same;
        Exchange tamper(same);
        assert(tamper.open(start, key));
        assert(request(tamper, hello, 1));
        std::string changed = set;
        changed[i] = changed[i] == 'A' ? 'B' : 'A';
        assert(!request(tamper, changed, 2) && !accepted && !profile.credentialLength);
    }
    return 0;
}
