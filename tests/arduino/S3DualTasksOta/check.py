"""Verify the emitted application, partition table, compile graph and startup hook."""
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from build import FLAGS, HEADERS, FQBN, PILOT_USB_FLAG, board_for, digest
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'ClassicEsp32DualOta'))
from xtensa_elf import check_functions, signed_functions, task_functions

TRIAL = '_ZL10checkTrialv'
ACCEPT = '_ZN7blinker3ota18confirmHealthyBootERKNS0_10BootReviewE'
REVERT = '_ZN7blinker3ota14selectRollbackERKNS0_10BootReviewE'
INSPECT = '_ZN7blinker3ota11inspectBootEv'
OWNER = '_ZNK7blinker24AdminBleCurrentAuthority7currentEm'
MANAGEMENT = ('_ZNK7blinker11integration15official_detail17WifiTaskExtensionINS1_18DeviceKeyWifiStack'
              'INS1_20Esp32WifiBlePlatformENS1_12ArduinoClockELt361EEENS1_17Esp32WifiTaskPortILj4EE'
              'ENS_24BorrowedTaskProductOwnerEE19taskManagementReadyEv')
DUAL_FUNCTIONS = {
    **task_functions('Esp32TaskModule', 'BorrowedTaskProductOwner', 'm'),
    'Esp32NvsAtomicBlobStore::load': '_ZN7blinker23Esp32NvsAtomicBlobStore4loadENS_15MutableByteSpanERj',
    'Esp32NvsAtomicBlobStore::replace': '_ZN7blinker23Esp32NvsAtomicBlobStore7replaceENS_8ByteViewE',
    'trial': TRIAL, 'inspectBoot': INSPECT, 'confirmHealthyBoot': ACCEPT, 'selectRollback': REVERT,
    'currentAdmin': OWNER, 'taskManagementReady': MANAGEMENT, 'setup': '_Z5setupv', 'loop': '_Z4loopv',
    **{name: name for name in (
        'verifyRollbackLater', 'initArduino', 'esp_ota_mark_app_valid_cancel_rollback',
        'esp_ota_mark_app_invalid_rollback', 'nvs_get_blob', 'nvs_set_blob', 'nvs_commit',
        '__wrap_esp_partition_erase_range', 'mbedtls_pk_verify', 'mbedtls_ecdsa_verify',
    )},
}
FUNCTIONS = {**DUAL_FUNCTIONS, **signed_functions('NetworkClient', 'm')}
CALLS = {
    'initArduino': ('verifyRollbackLater',),
    '_Z5setupv': (INSPECT,),
    '_Z4loopv': (TRIAL,),
    TRIAL: (OWNER, MANAGEMENT, ACCEPT, REVERT),
}


def linked_application(elf, image, functions=FUNCTIONS):
    # This SDK writes the ELF SHA-256 in the fixed application descriptor.
    # Do not give a new ELF credit for a different, previously signed binary.
    require(image[176:208].hex() == digest(elf), 'application/ELF digest mismatch')
    require(len(image) >= 256 and image[23] == 1 and image[-32:].hex() == digest(image[:-32]),
            'application image digest mismatch')
    return check_functions(elf, functions)


def startup_disassembly(inspect, tools, symbols):
    listing = inspect('objdump', '-d', '--disassemble=initArduino')
    if re.search(r'\bentry\s+a1,', listing):
        return listing
    # In some 2601 ELFs objdump prints entire functions as data. Only
    # re-decode the entry block at the exact strong symbol address. Never
    # scan arbitrary bytes for a call that happens to reach the hook.
    entries = re.findall(r'^([a-f0-9]+) T initArduino$', symbols, re.M)
    require(len(entries) == 1, 'expected one initArduino entry')
    start = int(entries[0], 16)
    raw = inspect('objdump', '-s', '-j', '.flash.text', f'--start-address={start}',
                  f'--stop-address={start + 8}')
    words = re.findall(r'^\s*([a-f0-9]+)\s+([a-f0-9]{8})\s+([a-f0-9]{8})\b', raw, re.M)
    require(len(words) == 1 and int(words[0][0], 16) == start, 'missing initArduino bytes')
    data = bytes.fromhex(words[0][1] + words[0][2])
    with tempfile.TemporaryDirectory() as tmp:
        entry = Path(tmp) / 'entry.bin'
        entry.write_bytes(data)
        code = subprocess.check_output([tools / 'xtensa-esp32s3-elf-objdump.exe', '-D', '-b',
            'binary', '-m', 'xtensa', f'--adjust-vma=0x{start:x}', entry], encoding='utf-8', errors='replace')
    require(re.search(rf'^{start:x}:\s+{data[:3].hex()}\s+entry\s+a1,', code, re.M) and
            re.search(rf'^{start + 3:x}:\s+{data[3:6].hex()}\s+call8\s+0x[a-f0-9]+\b', code, re.M),
            'unexpected initArduino prologue')
    return code


def trial_calls(inspect, startup=None):
    symbols = {}
    for addr, size, name in re.findall(r'^([a-f0-9]+)\s+([a-f0-9]+)\s+[TtWw]\s+(\S+)$',
                                       inspect('nm', '-S', '--defined-only'), re.M):
        if name in CALLS or any(name in targets for targets in CALLS.values()):
            require(name not in symbols, 'ambiguous trial symbol ' + name)
            symbols[name] = (int(addr, 16), int(size, 16))
    observed = []
    for caller, callees in CALLS.items():
        require(caller in symbols, 'missing caller ' + caller)
        start, size = symbols[caller]
        end = start + size
        listing = startup if caller == 'initArduino' and startup is not None else inspect(
            'objdump', '-d', '--disassemble=' + caller)

        def has_call(entry, code):
            for pc, target in re.findall(r'^\s*([a-f0-9]+):\s+[a-f0-9]+\s+call8\s+(?:0x)?([a-f0-9]+)\b', code, re.M):
                if start <= int(pc, 16) <= end - 3 and int(target, 16) == entry:
                    return True
            return False

        for callee in callees:
            require(callee in symbols, 'missing callee ' + callee)
            target, _ = symbols[callee]
            found = has_call(target, listing)
            if not found:
                # Xtensa alignment bytes after a return can desynchronise a
                # linear disassembly. Restart only on actual local branch targets.
                labels = re.findall(r'\s([a-f0-9]+) <' + re.escape(caller) + r'\+0x[a-f0-9]+>', listing)
                for pc in sorted({int(label, 16) for label in labels}, reverse=True):
                    if start < pc < end and has_call(target, inspect(
                            'objdump', '-d', f'--start-address={pc}', f'--stop-address={end}')):
                        found = True
                        break
            require(found, f'missing call {caller} -> {callee}')
            observed.append([caller, callee])
    return observed

NAME = 'S3DualTasksOta.ino'
PARTITIONS = 'e0f50a169cdba2c14cc13bc562466f5e657241451f3477aaa19d45c5b8300b37'
DUAL_REQUIRED = (
    'network_prov_scheme_ble', 'network_prov_scheme_softap', 'network_prov_mgr_start_provisioning',
    'ProvisioningModeMaintenance::', 'NetworkMaintenanceTransport::', 'AdminBleTaskTransport::',
    'ControllerGrantVerifier::verify', 'DeviceProof', 'TaskEngine::', 'TaskSnapshotStore::load',
    'mbedtls_ssl_handshake', '__wrap_protocomm_security1', '__wrap_protocomm_req_handle',
    '__wrap_esp_partition_erase_range', 'blinker::ota::inspectBoot()',
)
REQUIRED = DUAL_REQUIRED + ('SignedReceiver<', 'MaintenanceWindow<', 'UpdateClass::begin',
                            'esp_ota_set_boot_partition')


def require(ok, label):
    if not ok:
        raise ValueError(label)


def capacity(table, image):
    require(digest(table) == PARTITIONS, 'unexpected binary partition table')
    slots = []
    for offset in range(0, len(table), 32):
        magic, kind, sub, start, size = struct.unpack_from('<HBBII', table, offset)
        if magic == 0x50aa and kind == 0 and sub in (0x10, 0x11):
            slots.append((start, size))
    require(slots == [(0x10000, 0x300000), (0x400000, 0x300000)], 'unexpected OTA slots')
    require(len(image) >= 256 and image[0] == 0xe9 and image[3] >> 4 == 4 and
            image[12:14] == b'\x09\x00', 'expected a 16 MiB S3 image')
    rounded = (len(image) + 4095) & ~4095
    free = min(size for start, size in slots) - rounded
    require(free >= 0, 'image exceeds a slot')
    return dict(slots=slots, imageBytes=len(image), sectorBytes=rounded, freeAfterRounding=free)


def check_policy(image, sig):
    require(sig['chip'] == 'esp32s3' and sig['marker'] == 'LAB3S327' and sig['sequence'] == 12 and
            sig['installable'] is False and sig['signatureVerified'] is True and
            sig['bytes'] == len(image) and sig['sha256'] == digest(image), 'signature receipt mismatch')
    marker = b'LAB3S327' + bytes(4) + struct.pack('<I', 12)
    require(image.count(marker) == 1, 'incorrect embedded policy marker or sequence')
    pos = image.index(marker) + len(marker)
    require(digest(image[pos:pos + 91]) == sig['pubSha'], 'unexpected embedded public key')


def inspect_graph(out, tools, *, name, flags, headers, functions, required, forbidden=()):
    target = out / 'target'
    data = json.loads((out / 'inputs.json').read_text())
    require(data['flags'] == flags and data['profile'] == headers and data['fqbn'] == board_for(flags),
            'unexpected profile')
    require('src/BlinkerV2/arduino/ota/Esp32BootGuard.h' in data['sources'], 'missing boot guard')
    for item, expected in data['sources'].items():
        require(digest((out / 'lib' / item).read_bytes()) == expected, 'staged source changed')
    for item, expected in data['fixture'].items():
        require(digest((out / Path(name).stem / item).read_bytes()) == expected, 'sketch changed')
    config = out / 'lib/src/BlinkerV2/arduino/config'
    for header, expected in headers.items():
        require(digest((config / header).read_bytes()) == expected, 'public profile changed')
    objs = target / 'libraries/lib/BlinkerV2/implementation'
    sources = set((config.parent.parent / 'implementation').glob('*.cpp'))
    require(len(sources) == 17, 'unexpected number of library sources')
    for src in sources:
        require((objs / (src.name + '.o')).stat().st_size > 0, 'missing library object')
    commands = json.loads((target / 'compile_commands.json').read_text())
    files = {Path(row['file']): row['arguments'] for row in commands}
    sketch = {target / 'sketch' / item for item in (name + '.cpp', 'BootPolicy.cpp', 'NvsPreservation.cpp')}
    for src in sources | sketch:
        args = files[src]
        if PILOT_USB_FLAG in flags:
            for flag in ('ARDUINO_USB_MODE', 'ARDUINO_USB_CDC_ON_BOOT'):
                require([a for a in args if a.startswith('-D' + flag + '=')] == ['-D' + flag + '=1']
                        and '-U' + flag not in args, 'native CDC disabled: ' + src.name)
        defs = [a[10:] for a in args if a.startswith('-DBLINKER_')]
        require(sorted(defs) == sorted(flags) and
                Path(args[args.index('-include') + 1]) == config / 'OfficialConfig.h',
                'inconsistent target flags: ' + str(src.name))
    for src in sketch:
        require((target / 'sketch' / (src.name + '.o')).stat().st_size > 0, 'missing sketch object')
    cfg = (target / 'sdkconfig').read_text().splitlines()
    for key in ('CONFIG_APP_ROLLBACK_ENABLE=y', 'CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y'):
        require(key in cfg, 'missing ' + key)
    elf = target / (name + '.elf')
    def inspect(tool, *args):
        return subprocess.check_output([tools / ('xtensa-esp32s3-elf-' + tool + '.exe'), *args, elf],
                                       encoding='utf-8', errors='replace')
    symbols = inspect('nm', '-C', '--defined-only')
    for symbol in required:
        require(symbol in symbols, 'code dropped from final link: ' + symbol)
    for symbol in forbidden:
        require(symbol not in symbols, 'unexpected code in final link: ' + symbol)
    hook = re.findall(r'^(\w+) T verifyRollbackLater$', symbols, re.M)
    require(len(hook) == 1, 'expected one strong rollback hook')
    entry = startup_disassembly(inspect, tools, symbols)
    require(re.search(r'\bcall8\s+(?:0x)?' + hook[0] + r'\b', entry), 'startup hook unused')
    table = (target / (name + '.partitions.bin')).read_bytes()
    image = (target / (name + '.bin')).read_bytes()
    linked = linked_application(elf.read_bytes(), image, functions)
    calls = trial_calls(inspect, entry)
    boot = (target / (name + '.bootloader.bin')).stat().st_size
    require(0 < boot <= 0x8000, 'unexpected bootloader size')
    return dict(**capacity(table, image), hardwareAccess=False,
                imageSha256=digest(image), elfSha256=digest(elf.read_bytes()), tableSha256=digest(table),
                inputsSha256=digest((out / 'inputs.json').read_bytes()), bootloaderBytes=boot,
                linkedSymbols=required, startupHook=hook[0], libraryUnits=len(sources),
                executableFunctions=linked['executableFunctions'], trialCalls=calls,
                sketchUnits=len(sketch))


def check_build(out, tools):
    report = inspect_graph(out, tools, name=NAME, flags=FLAGS, headers=HEADERS,
                           functions=FUNCTIONS, required=REQUIRED)
    image = (out / 'target' / (NAME + '.bin')).read_bytes()
    require(digest(image) == report['imageSha256'], 'image changed after link verification')
    check_policy(image, json.loads((out / 'signature.json').read_text()))
    return dict(report, installable=False, embeddedPolicyMatches=True)


if __name__ == '__main__':
    output = Path(sys.argv[1]).resolve()
    sdk = Path(sys.argv[2]).resolve().parent / '.arduino-data/packages/esp32/tools/esp-x32/2601/bin'
    report = check_build(output, sdk)
    with (output / 'verification.json').open('x', encoding='utf-8') as dest:
        json.dump(report, dest, indent=2)
    print('S3 linked:', report['imageBytes'], 'bytes, free after rounding:', report['freeAfterRounding'])
