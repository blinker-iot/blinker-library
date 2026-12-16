"""Verify the emitted application, partition table, compile graph and startup hook."""
import json
from pathlib import Path
import re
import struct
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from build import FLAGS, HEADERS, FQBN, digest

NAME = 'S3DualTasksOta.ino'
PARTITIONS = 'e0f50a169cdba2c14cc13bc562466f5e657241451f3477aaa19d45c5b8300b37'
REQUIRED = (
    'network_prov_scheme_ble', 'network_prov_scheme_softap', 'network_prov_mgr_start_provisioning',
    'ProvisioningModeMaintenance::', 'NetworkMaintenanceTransport::', 'AdminBleTaskTransport::',
    'ControllerGrantVerifier::verify', 'DeviceProof', 'TaskEngine::', 'TaskSnapshotStore::load',
    'mbedtls_ssl_handshake', '__wrap_protocomm_security1', '__wrap_protocomm_req_handle',
    '__wrap_esp_partition_erase_range', 'SignedReceiver<', 'MaintenanceWindow<',
    'UpdateClass::begin', 'esp_ota_set_boot_partition', 'blinker::ota::inspectBoot()',
)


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


def check_build(out, tools):
    target = out / 'target'
    data = json.loads((out / 'inputs.json').read_text())
    require(data['flags'] == FLAGS and data['profile'] == HEADERS and data['fqbn'] == FQBN,
            'unexpected profile')
    require('src/BlinkerV2/arduino/ota/Esp32BootGuard.h' in data['sources'], 'missing boot guard')
    for item, expected in data['sources'].items():
        require(digest((out / 'lib' / item).read_bytes()) == expected, 'staged source changed')
    for item, expected in data['fixture'].items():
        require(digest((out / 'S3DualTasksOta' / item).read_bytes()) == expected, 'sketch changed')
    config = out / 'lib/src/BlinkerV2/arduino/config'
    for header, expected in HEADERS.items():
        require(digest((config / header).read_bytes()) == expected, 'public profile changed')
    objs = target / 'libraries/lib/BlinkerV2/implementation'
    sources = set((config.parent.parent / 'implementation').glob('*.cpp'))
    require(len(sources) == 17, 'unexpected number of library sources')
    for src in sources:
        require((objs / (src.name + '.o')).stat().st_size > 0, 'missing library object')
    commands = json.loads((target / 'compile_commands.json').read_text())
    files = {Path(row['file']): row['arguments'] for row in commands}
    sketch = {target / 'sketch' / item for item in (NAME + '.cpp', 'BootPolicy.cpp', 'NvsPreservation.cpp')}
    for src in sources | sketch:
        args = files[src]
        defs = [a[10:] for a in args if a.startswith('-DBLINKER_')]
        require(sorted(defs) == sorted(FLAGS) and
                Path(args[args.index('-include') + 1]) == config / 'OfficialConfig.h',
                'inconsistent target flags: ' + str(src.name))
    for src in sketch:
        require((target / 'sketch' / (src.name + '.o')).stat().st_size > 0, 'missing sketch object')
    cfg = (target / 'sdkconfig').read_text().splitlines()
    for key in ('CONFIG_APP_ROLLBACK_ENABLE=y', 'CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y'):
        require(key in cfg, 'missing ' + key)
    elf = target / (NAME + '.elf')
    def inspect(tool, *args):
        return subprocess.check_output([tools / ('xtensa-esp32s3-elf-' + tool + '.exe'), *args, elf],
                                       encoding='utf-8', errors='replace')
    symbols = inspect('nm', '-C', '--defined-only')
    for symbol in REQUIRED:
        require(symbol in symbols, 'code dropped from final link: ' + symbol)
    hook = re.findall(r'^(\w+) T verifyRollbackLater$', symbols, re.M)
    require(len(hook) == 1, 'expected one strong rollback hook')
    entry = inspect('objdump', '-d', '--disassemble=initArduino')
    require(re.search(r'\bcall8\s+' + hook[0] + r' <verifyRollbackLater>', entry), 'startup hook unused')
    table = (target / (NAME + '.partitions.bin')).read_bytes()
    image = (target / (NAME + '.bin')).read_bytes()
    sig = json.loads((out / 'signature.json').read_text())
    check_policy(image, sig)
    boot = (target / (NAME + '.bootloader.bin')).stat().st_size
    require(0 < boot <= 0x8000, 'unexpected bootloader size')
    return dict(**capacity(table, image), installable=False, hardwareAccess=False,
                imageSha256=digest(image), elfSha256=digest(elf.read_bytes()), tableSha256=digest(table),
                inputsSha256=digest((out / 'inputs.json').read_bytes()), bootloaderBytes=boot,
                linkedSymbols=REQUIRED, startupHook=hook[0], libraryUnits=len(sources),
                sketchUnits=len(sketch), embeddedPolicyMatches=True)


if __name__ == '__main__':
    output = Path(sys.argv[1]).resolve()
    sdk = Path(sys.argv[2]).resolve().parent / '.arduino-data/packages/esp32/tools/esp-x32/2601/bin'
    report = check_build(output, sdk)
    with (output / 'verification.json').open('x', encoding='utf-8') as dest:
        json.dump(report, dest, indent=2)
    print('S3 linked:', report['imageBytes'], 'bytes, free after rounding:', report['freeAfterRounding'])
