// Host-only material. No real provisioning or account secrets in this fixture.
static const uint8_t boardMac[6] = {2,0,0,0,0,3};
static const char apPassword[33] = "fixture-only-fixture-only-001122";
static uint8_t setupKey[32], storageInstance[16] = {0x35};
#include "../../arduino/Esp8266NetworkStarter/Esp8266NetworkStarter.ino"

int main(int argc, char** argv) {
    using namespace blinker;
    assert(argc == 2);
    hw::mode = argv[1];
    coldBoot();
    for (unsigned i=0; i < 32; ++i) setupKey[i] = i + 1;
    // Existing task, EEPROM and system sectors must not be used or erased.
    for (uint32_t at : {0x3f8000,0x3f9000,0x3fb000,0x3fc000}) hw::flash[at] = 0x42;
    if (hw::mode == "partial") assert(raw->initializeErasedReferenceMedia());
    if (hw::mode == "tail") hw::flash[0x3f7fff] = 0;
    auto before = hw::flash;
    const unsigned writes = hw::writes;
    WifiCredentialProfile profile;
    const bool ok = firstOrExisting(profile);
    const bool closed = hw::mode == "wrong-board" || hw::mode == "tail" || hw::mode == "partial";
    const bool posted = !closed && hw::mode != "timeout";
    assert(hw::starts == (closed ? 0U : 1U) && !hw::serving && !EEPROM.commits);
    assert(hw::posts == (posted ? 2U : 0U));
    if (hw::mode == "reconnect-before" || hw::mode == "reconnect-exact") {
        assert(ok && hw::writes == 2 && hw::stops == 1 && !hw::arms);
        const auto committed = hw::flash;
        const bool inTime = hw::mode == "reconnect-before";
        coldBoot();
        hw::mode = inTime ? "sta-before" : "sta-exact";
        hw::stops = hw::trials = 0;
        setup(); // Restored profile uses the second STA trial before signed OTA.
        assert(hw::flash == committed && hw::writes == 2 && hw::starts == 1 && hw::trials == 1);
        if (hw::arms != (inTime ? 1U : 0U) || hw::stops != (inTime ? 0U : 1U)) {
            std::cerr << "Unexpected OTA invitation after STA trial: " << hw::arms << '\n';
            return 2;
        }
    } else if (hw::mode == "success" || hw::mode == "short" || hw::mode == "sta-before") {
        assert(ok && hw::writes == 2 && hw::stops == 1);
        assert(!memcmp(before.data(),hw::flash.data(),0x3f6000));
        assert(!memcmp(before.data()+0x3f8000,hw::flash.data()+0x3f8000,0x8000));
        const auto committed = hw::flash;
        coldBoot();
        WifiCredentialProfile restored;
        assert(firstOrExisting(restored));
        assert(profile.ssidLength == restored.ssidLength && profile.credentialLength == restored.credentialLength);
        assert(!memcmp(restored.ssid,profile.ssid,profile.ssidLength));
        assert(!memcmp(restored.credential,profile.credential,profile.credentialLength));
        storageInstance[15] ^= 1;
        coldBoot();
        assert(!firstOrExisting(restored));
        assert(hw::flash == committed && hw::starts == 1 && hw::trials == 1 && !EEPROM.commits);
    } else {
        if (hw::mode == "changed-bank") before[0x3f7fff] = 0;
        if (ok || hw::writes != writes || hw::flash != before) {
            std::cerr << hw::mode << " unexpectedly saved the network, writes=" << hw::writes - writes << '\n';
            return 2;
        }
    }
    if (!posted) std::cout << "Starter " << hw::mode << " passed\n";
}
