"""Link a real S3 application using a fixed public Tasks4 profile and current source."""
from pathlib import Path
import argparse
import hashlib
import json
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import arduino_release_profile as release

HEADERS = {
    'Esp32ServerKeys.h': 'd888784e8f0660c6ae5a595069ade4916c387324f86f27546bfe0908a7892905',
    'OfficialConfig.h': 'b7d19aa2bb76c7a34ba14a7d71ee0ad93de56fe6cfaf6fc8bee8997535e3696b',
    'PortableServerKeys.h': 'ce927bcec02f8e58ae1ec3e969c9a4b9774c32dcd5f77d376fe81fc369bc8c34',
}
DUAL_FLAGS = """
ENABLE_ADMIN_BLE_TASK_MANAGEMENT=1 ENABLE_ADMIN_BLE_TASKS=1
ENABLE_ADMIN_BLE_TASK_DEVICE_PROOF=1 ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS=1
ENABLE_TASKS=1 ENABLE_TASK_LIST=1 PRODUCT_WIFI_BLE=1
OFFICIAL_CLOUD_SESSION_TLS=1 OFFICIAL_MQTT_TLS=1
INTERNAL_ESP32_PROVISIONED_TASKS=1 INTERNAL_ESP32_DUAL_PROVISIONED_TASKS=1
ESP32_PROVISIONING_DUAL=1 INTERNAL_PROVISION_MODE_MAINTENANCE=1
TASK_CAPACITY=4 TASK_WINDOW_MS=60000 TASK_WRITES=10 TASK_MIN_START_MS=30000
TASK_MAX_COMMIT_MS=100 RESOURCE_PROFILE=1 DEVICE_FRAME_SIZE=256 DEVICE_MAX_FIELDS=24
DEVICE_PATCH_SIZE=192 DEVICE_STATE_ARENA_SIZE=192 MAX_TRANSPORTS=2 MAX_PEER_SESSIONS=2
RELIABLE_RECEIVE_WINDOW=1 BLE_MAX_SESSIONS=1 BLE_MAX_TX_FRAMES=1 TELEMETRY_LEASE_SLOTS=2
""".split()
FLAGS = [*DUAL_FLAGS, 'S3_OTA_LINK_TEST=1']
FQBN = ('esp32:esp32:esp32s3:USBMode=hwcdc,CDCOnBoot=default,CPUFreq=240,FlashMode=qio,'
        'FlashSize=16M,PartitionScheme=custom,PSRAM=disabled,UploadMode=default,'
        'UploadSpeed=921600,EraseFlash=none')


def digest(data):
    return hashlib.sha256(data).hexdigest()


def tracked_library():
    # Never copy sketches, user provisioning or the rest of a retained build.
    sources = subprocess.check_output(
        ['git', 'ls-files', '-z', '--', 'library.properties', 'src'], cwd=ROOT
    ).decode().strip('\0').split('\0')
    generated = {'src/BlinkerV2/arduino/config/' + name for name in HEADERS}
    generated.add(release.LIBRARY_IDENTITY_HEADER)
    files = {}
    for name in sources:
        if name not in generated:
            path = ROOT / name
            if path.is_symlink() or not path.resolve().is_relative_to(ROOT):
                raise ValueError('Linked library source')
            files[name] = path.read_bytes()
    if 'src/BlinkerV2/arduino/ota/Esp32BootGuard.h' not in files:
        raise ValueError('Missing shared ESP32 boot decision guard')
    return files


def stage(profile, dest):
    files = tracked_library()
    for name, expected in HEADERS.items():
        rel = 'src/BlinkerV2/arduino/config/' + name
        data = (profile / name).read_bytes()
        if digest(data) != expected:
            raise ValueError('Unexpected public profile header ' + name)
        files[rel] = data
    return write_library(files, dest)


def write_library(files, dest):
    files[release.LIBRARY_IDENTITY_HEADER] = release.render_library_identity(files).encode()
    for name, data in files.items():
        file = dest / name
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_bytes(data)
    return {name: digest(data) for name, data in files.items()}


def build():
    parser = argparse.ArgumentParser()
    for key in ('cli', 'config', 'profile', 'output'):
        parser.add_argument('--' + key, required=True, type=Path)
    opts = parser.parse_args()
    out = opts.output.resolve()
    if ' ' in str(out):
        raise ValueError('Use a short new path without spaces')
    out.mkdir(parents=True, exist_ok=False)
    src = out / 'lib'
    sketch = out / HERE.name
    sketch.mkdir()
    for name in (HERE.name + '.ino', 'BootPolicy.cpp', 'NvsPreservation.cpp', 'partitions.csv'):
        (sketch / name).write_bytes((HERE / name).read_bytes())
    health = HERE.parent / 'C3DualTasksOtaBoot' / 'PowerTrialHealth.h'
    (sketch / health.name).write_bytes(health.read_bytes())
    (sketch / 'LocalOtaPolicy.h').write_bytes(sys.stdin.buffer.read())
    digests = stage(opts.profile, src)
    cmd = compile_command(opts.cli, opts.config, out, FLAGS)
    (out / 'inputs.json').write_text(json.dumps({
        'libraryIdentitySha': digests[release.LIBRARY_IDENTITY_HEADER],
        'sources': digests, 'profile': HEADERS, 'flags': FLAGS, 'fqbn': FQBN,
        'installable': False, 'source': subprocess.check_output(
            ['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip(),
        'fixture': {f.name: digest(f.read_bytes()) for f in sketch.iterdir()},
    }, indent=2))
    with (out / 'compile.log').open('xb') as log:
        result = subprocess.run(cmd + [sketch], stdout=log, stderr=subprocess.STDOUT)
    if result.returncode:
        raise SystemExit('Compilation failed. See ' + str(out / 'compile.log'))


PILOT_USB_FLAG = 'INTERNAL_S3_PILOT_SIGNED_OTA=1'


def board_for(flags):
    # USBMode selects the peripheral. CDCOnBoot separately selects whether
    # Arduino Serial uses that peripheral or the board's unrelated UART0.
    if PILOT_USB_FLAG in flags:
        return FQBN.replace('CDCOnBoot=default,', 'CDCOnBoot=cdc,')
    return FQBN


def compile_command(cli, arduino_config, out, flags):
    src = out / 'lib'
    defs = ' '.join('-DBLINKER_' + flag for flag in flags)
    config = src / 'src/BlinkerV2/arduino/config/OfficialConfig.h'
    cmd = [cli, 'compile', '--config-file', arduino_config, '--fqbn', board_for(flags),
           '--jobs', '2', '--build-path', out / 'target', '--library', src]
    for prop in ['compiler.' + kind + '.extra_flags=' + defs for kind in ('S', 'c')] + [
            'compiler.cpp.extra_flags=' + defs + ' -include ' + config.as_posix(),
            'upload.maximum_size=3145728',
            'compiler.c.elf.extra_flags=-Wl,--wrap=esp_partition_erase_range '
            '-Wl,--wrap=protocomm_security1 -Wl,--wrap=protocomm_req_handle']:
        cmd += ['--build-property', prop]
    return cmd


if __name__ == '__main__':
    build()
