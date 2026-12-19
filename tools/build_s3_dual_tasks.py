"""Compile and verify the S3 dual Tasks4 pilot. No upload, signing or device I/O."""
import argparse
from dataclasses import replace
import json
from pathlib import Path
import re
import subprocess
import sys

from cryptography import x509
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import ec

ROOT = Path(__file__).resolve().parents[1]
ARDUINO = ROOT / "tests/arduino"
sys.path[:0] = [str(ROOT / "tools"), str(ARDUINO / "S3DualTasksOta")]
import arduino_release_profile as release
import build as recipe
import check as audit

PROFILE = "esp32s3-dual-tasks4-v1"
SPKI = "02879e20a6ad6e021ed7e6c857f0a351db14b1568c467db519aac09920b6d061"
NAME = "S3DualTasksPilot"
FLAGS = [*recipe.DUAL_FLAGS, "INTERNAL_S3_DUAL_TASKS_PILOT=1"]
DISPLAY_FLAG = "INTERNAL_S3_PILOT_DISPLAY_MODE=1"
OTA_FLAG = recipe.PILOT_USB_FLAG
WATCHDOG_FLAG = "INTERNAL_S3_PILOT_TRIAL_WATCHDOG=1"
WATCHDOG_TASK = "s3PilotTrialDeadline"
OTA_MARKER = "S3DT4P01"
BOOT_APP0_SHA = "f94c5d786a7a8fab06ac5d10e33bf37711a6697636dc037559ea19cc410a17f0"
PREFIX = "src/BlinkerV2/arduino/config/"
REQUIRED = audit.DUAL_REQUIRED + (
    "TaskCloudTransport<", "buildTaskListPage(", "verifyTypedTaskManagementGrant(",
    "TaskManagementSession::bindTypedGrant(",
)
FORBIDDEN = ("SignedReceiver<", "MaintenanceWindow<", "UpdateClass::begin", "WiFiWindow::")
digest = recipe.digest
require = audit.require


def unique_object(pairs):
    value = dict(pairs)
    require(len(value) == len(pairs), "duplicate JSON fields")
    return value


def external(path, limit):
    path = path.resolve(strict=True)
    require(path.is_file() and not path.is_relative_to(ROOT) and path.stat().st_size <= limit,
            "expected a small external configuration file")
    raw = path.read_bytes()
    return json.loads(raw.decode("utf-8-sig"), object_pairs_hook=unique_object), digest(raw)


def profile_for_pilot(payload):
    require(isinstance(payload, dict) and type(payload.get("schema")) is int, "expected schema 1")
    p = release.parse_profile(payload)
    require(p.cloud_task_pilot and p.allow_plain_storage,
            "expected D4 public profile with explicit support for plain NVS")
    raw = p.p256_keys[0].public_key
    point = ec.EllipticCurvePublicKey.from_encoded_point(ec.SECP256R1(), raw)
    spki = point.public_bytes(serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo)
    require(digest(spki) == SPKI, "wrong company signer")
    for pem in (p.cloud_session_ca_pem, p.mqtt_ca_pem):
        require(re.fullmatch(r"(?:\s*-----BEGIN CERTIFICATE-----[A-Za-z0-9+/=\s]+"
                             r"-----END CERTIFICATE-----\s*)+", pem) and
                x509.load_pem_x509_certificates(pem.encode()), "expected public CA certificates only")
    # The manual-WiFi D4 graph is not this product. Keep the exact transport,
    # firmware version, public key and storage decision; select the dual graph.
    return replace(p, task_profile=None)


def provisioning(value):
    require(isinstance(value, dict) and set(value) == {"pop"} and isinstance(value["pop"], str)
            and re.fullmatch(r"[!-~]{16,64}", value["pop"])
            and value["pop"] != "LABTEST000000001", "invalid Security1 provisioning configuration")
    return value["pop"]


def render_headers(p):
    portable = release.render_key_header(p, p256=False)
    manual = release.cloud_task_guard()
    require(portable.startswith(manual), "portable key header changed")
    guard = ('#if !defined(BLINKER_INTERNAL_S3_DUAL_TASKS_PILOT) || '
             '!BLINKER_ESP32_PROVISIONING_DUAL || !BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS\n'
             '#error "S3 dual Tasks4 pilot only"\n#endif\n')
    return {name: (guard + content).encode() for name, content in {
        "OfficialConfig.h": release.render_config(p),
        "Esp32ServerKeys.h": release.render_key_header(p, p256=True),
        "PortableServerKeys.h": portable[len(manual):],
    }.items()}


def ota_policy(path, sequence):
    """Accept only a public update key, independent of the task signer."""
    if path is None and sequence is None:
        return None
    require(path is not None and sequence is not None and re.fullmatch(r"[1-9][0-9]{0,9}", sequence)
            and int(sequence) < 0xffffffff, "supply a public key and a sequence with room for a newer release")
    path = path.resolve(strict=True)
    require(path.is_file() and not path.is_relative_to(ROOT) and path.stat().st_size == 91,
            "expected an external P-256 public SPKI DER")
    data = path.read_bytes()
    key = serialization.load_der_public_key(data)
    require(isinstance(key, ec.EllipticCurvePublicKey) and isinstance(key.curve, ec.SECP256R1)
            and key.public_bytes(serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo) == data
            and digest(data) != SPKI, "expected a dedicated P-256 OTA public key")
    return data, int(sequence)


def policy_header(policy):
    key, sequence = policy
    return ('#pragma once\nconst blinker::ota::Policy otaPolicy = {"' + OTA_MARKER + '", ' +
            str(sequence) + 'U, {' + ','.join(map(str, key)) + '}};\n').encode("ascii")


def verify_ota(image, policy):
    marker = OTA_MARKER.encode("ascii") + bytes(4)
    require(image.count(marker) == int(policy is not None), "unexpected OTA policy count")
    for feature in (b"S3OTA/1 open\x00", b"S3OTA/1 refused\x00", b"S3BOOT/1 check="):
        require((feature in image) == bool(policy), "unexpected maintenance console")
    if policy:
        key, sequence = policy
        require(marker + sequence.to_bytes(4, "little") + key in image, "incorrect signed receiver policy")


def sketch_files(display=False, policy=None, watchdog=False):
    require(not watchdog or policy is not None, "the trial watchdog requires the signed OTA profile")
    files = {item: (recipe.HERE / item).read_bytes() for item in
             ("BootPolicy.cpp", "NvsPreservation.cpp", "partitions.csv")}
    files["PowerTrialHealth.h"] = (ARDUINO / "C3DualTasksOtaBoot/PowerTrialHealth.h").read_bytes()
    files["PilotPanel.h"] = (ARDUINO / NAME / "PilotPanel.h").read_bytes()
    if display:
        files["PilotDisplay.h"] = (ARDUINO / NAME / "PilotDisplay.h").read_bytes()
    if policy:
        for name in ("S3LocalConsole.h", "S3BootEvidence.h", "PilotOta.h"):
            files[name] = (ARDUINO / NAME / name).read_bytes()
        files["LocalOtaPolicy.h"] = policy_header(policy)
        if watchdog:
            files["S3TrialWatchdog.h"] = (ARDUINO / NAME / "S3TrialWatchdog.h").read_bytes()
    files[NAME + ".ino"] = (ARDUINO / NAME / (NAME + ".ino")).read_bytes()
    return files


PANEL_KEYS = ("power", "level", "count", "temperature", "preciseValue", "statusText", "refresh", "uptimeSeconds")
DISPLAY_KEYS = ("displayMode", "displayLine")


def embedded(image, p, pop, display=False):
    for value in (p.control_host, p.firmware_version, p.cloud_session_ca_pem, p.mqtt_ca_pem, pop):
        require(value.encode() + b"\x00" in image, "expected pilot configuration absent from image")
    for key in PANEL_KEYS:
        require(key.encode("ascii") + b"\x00" in image, "missing pilot panel key: " + key)
    for key in DISPLAY_KEYS:
        require((key.encode("ascii") + b"\x00" in image) == display, "wrong display option: " + key)
    if display:
        for label in ("概览", "亮度", "计数"):
            require(label.encode() + b"\x00" in image, "missing display choice")
    require(p.p256_keys[0].public_key in image, "company public key absent from image")
    require(b"LAB3S327" not in image and b"LABTEST000000001" not in image, "probe data in image")


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    for key in ("cli", "config", "profile", "provisioning", "output"):
        parser.add_argument("--" + key, required=True, type=Path)
    parser.add_argument("--display-mode", action="store_true", help="Append a software display selector and readout")
    parser.add_argument("--ota-public", type=Path, help="External P-256 update public key, SPKI DER")
    parser.add_argument("--ota-sequence", help="Current firmware release sequence for the optional signed receiver")
    parser.add_argument("--trial-watchdog", action="store_true",
                        help="Restart only on a failed protected trial with a verified fallback")
    opts = parser.parse_args()
    policy = ota_policy(opts.ota_public, opts.ota_sequence)
    flags = [*FLAGS, DISPLAY_FLAG] if opts.display_mode else list(FLAGS)
    if policy:
        flags.append(OTA_FLAG)
    if opts.trial_watchdog:
        require(policy is not None, "the trial watchdog requires the signed OTA profile")
        flags.append(WATCHDOG_FLAG)
    out = opts.output.resolve()
    require(not out.exists() and not out.is_relative_to(ROOT) and not re.search(r"\s", str(out)),
            "use a new, private output outside the repository, without spaces")
    cli = opts.cli.resolve(strict=True)
    config = opts.config.resolve(strict=True)
    tools = config.parent / ".arduino-data/packages/esp32/tools/esp-x32/2601/bin"
    require(cli.is_file() and config.is_file() and tools.is_dir(), "expected pinned Arduino SDK")
    try:
        public, profile_hash = external(opts.profile, 65536)
        p = profile_for_pilot(public)
    except (ValueError, TypeError, OSError) as exc:
        raise SystemExit("Invalid external D4 public profile. Check TLS, key pin and storage policy.") from None
    try:
        pop = provisioning(external(opts.provisioning, 1024)[0])
    except (ValueError, TypeError, OSError):
        raise SystemExit("Expected an external JSON object containing only a new Security1 pop.") from None

    headers = render_headers(p)
    files = recipe.tracked_library()
    files.update({PREFIX + k: v for k, v in headers.items()})
    fixtures = sketch_files(opts.display_mode, policy, opts.trial_watchdog)
    sketch = out / NAME
    out.mkdir(mode=0o700, parents=True, exist_ok=False)
    sketch.mkdir()
    sources = recipe.write_library(files, out / "lib")
    for name, data in fixtures.items():
        (sketch / name).write_bytes(data)
    # Never expose the provisioning value in build properties, arguments or receipts.
    (sketch / "PilotProvisioning.h").write_text(
        "#define BLINKER_V2_WIFI_PROV_POP " + release.cpp_string(pop) + "\n", encoding="ascii")
    profile = {k: digest(v) for k, v in headers.items()}
    inputs = dict(source=subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip(),
                  profileId=PROFILE, publicProfileSha256=profile_hash,
                  libraryIdentitySha=sources[release.LIBRARY_IDENTITY_HEADER],
                  sources=sources, flags=flags, fqbn=recipe.board_for(flags), profile=profile,
                  fixture={k: digest(v) for k, v in fixtures.items()}, writeAuthorized=False)
    (out / "inputs.json").write_text(json.dumps(inputs, indent=2), encoding="utf-8")
    command = recipe.compile_command(cli, config, out, flags)
    with (out / "compile.log").open("xb") as log:
        result = subprocess.run(command + [sketch], stdout=log, stderr=subprocess.STDOUT,
                                stdin=subprocess.DEVNULL)
    if result.returncode:
        raise SystemExit("Compilation failed. Check the private compile.log.")
    require(json.loads((out / "inputs.json").read_bytes()) == inputs, "build inputs changed")
    signed_required = audit.REQUIRED + ("esp_ota_get_next_update_partition", "esp_ota_get_partition_description",
                                       "HWCDC::available()", "HWCDC::read()", "HWCDCSerial")
    functions = dict(audit.FUNCTIONS if policy else audit.DUAL_FUNCTIONS)
    if opts.trial_watchdog:
        functions.update({name: name for name in (WATCHDOG_TASK, "esp_restart", "esp_ota_check_rollback_is_possible")})
    forbidden = () if policy else FORBIDDEN
    if not opts.trial_watchdog:
        forbidden += (WATCHDOG_TASK,)
    report = audit.inspect_graph(out, tools, name=NAME + ".ino", flags=flags, headers=profile,
                                 functions=functions,
                                 required=tuple(dict.fromkeys(REQUIRED + signed_required)) if policy else REQUIRED,
                                 forbidden=forbidden)
    target = out / "target"
    image = (target / (NAME + ".ino.bin")).read_bytes()
    require(digest(image) == report["imageSha256"], "image changed after verification")
    embedded(image, p, pop, opts.display_mode)
    verify_ota(image, policy)
    report.update(schema=1, profileId=PROFILE, signatureAlgorithm=2, keyId=1, p256SpkiSha256=SPKI,
                  p256RawSha256=digest(p.p256_keys[0].public_key), publicProfileSha256=profile_hash,
                  taskCapacity=4, taskTargets=["power:bool"], taskList=True, typedBle=True,
                  embeddedPanelKeys=list(PANEL_KEYS + (DISPLAY_KEYS if opts.display_mode else ())),
                  deviceProof=True, cloudTasks=True, cloudTls=True, mqttTls=True, controlHost=p.control_host,
                  controlPort=p.control_port, firmwareVersion=p.firmware_version, allowPlainStorage=True,
                  otaWindow=False, hardwareVerified=False, writeAuthorized=False, runtimeSigningMatched=False,
                  bootloaderSha256=digest((target / (NAME + ".ino.bootloader.bin")).read_bytes()))
    if policy:
        require(digest((target / "boot_app0.bin").read_bytes()) == BOOT_APP0_SHA, "unknown initial OTA data")
        report.update(otaReceiver="local-serial-signed-wifi", otaConsole="usb-hwcdc", otaMarker=OTA_MARKER,
                      otaSequence=policy[1], otaPublicSha256=digest(policy[0]), otaWindow=True,
                      autoArm=False, autoRestart=False, trialWatchdog=opts.trial_watchdog,
                      trialWatchdogMs=120000 if opts.trial_watchdog else 0,
                      restartOnVerifiedRollback=opts.trial_watchdog, installable=False,
                      bootApp0Sha256=BOOT_APP0_SHA)
    with (out / "verification.json").open("x", encoding="utf-8") as dest:
        json.dump(report, dest, indent=2)
    print("S3 pilot verified locally:", len(image), "bytes, SHA256", report["imageSha256"])


if __name__ == "__main__":
    main()
