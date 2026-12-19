'use strict';

// Offline preparation and one-shot LAN delivery. No key generation, discovery,
// automatic retry, erase, reboot, or operation on any serial port.
const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');
const net = require('node:net');
const {parseArgs} = require('node:util');

// esp_app_format.h chip IDs. Being able to inspect a file does not imply
// this workstation has a corresponding board package or network hardware.
const ids = new Map(Object.entries({esp32: 0, esp32s2: 2, esp32c3: 5, esp32s3: 9,
  esp32c2: 12, esp32c6: 13, esp32h2: 16, esp32p4: 18, esp32c61: 20,
  esp32c5: 23, esp32h21: 25, esp32h4: 28}));
const pilotLayouts = new Map([
  ['BLKS3O01', {chip:'esp32s3', flash:4, maxBytes:0x300000}],
  ['S3DT4P01', {chip:'esp32s3', flash:4, maxBytes:0x300000, requirePolicy:true}],
  ['BLKC3O02', {chip:'esp32c3', flash:2, maxBytes:0x198000}]
]);
const sha = bytes => crypto.createHash('sha256').update(bytes).digest();
const requireTrue = (condition, message) => { if (!condition) throw new Error(message); };

function read(file, max) {
  const fd = fs.openSync(file, 'r');
  try {
    const stat = fs.fstatSync(fd);
    requireTrue(stat.isFile() && stat.size > 0 && stat.size <= max, 'bad file size');
    const bytes = Buffer.alloc(stat.size);
    let offset = 0;
    while (offset < stat.size) {
      const count = fs.readSync(fd, bytes, offset, stat.size - offset, offset);
      requireTrue(count > 0, 'truncated file');
      offset += count;
    }
    requireTrue(stat.size === fs.fstatSync(fd).size, 'file changed during read');
    return bytes;
  } finally { fs.closeSync(fd); }
}

function signer(spki) {
  const pub = crypto.createPublicKey({key: spki, type: 'spki', format: 'der'});
  requireTrue(spki.length === 91 && pub.asymmetricKeyType === 'ec' &&
    pub.asymmetricKeyDetails.namedCurve === 'prime256v1' &&
    pub.export({format:'der', type:'spki'}).equals(spki), 'P-256 public SPKI DER required');
  return pub;
}

function policy({marker, sequence}, spki) {
  requireTrue(/^[A-Z0-9]{8}$/.test(marker) && /^[1-9][0-9]{0,9}$/.test(sequence) &&
    Number(sequence) <= (marker === 'S3DT4P01' ? 0xfffffffe : 0xffffffff), 'invalid layout or sequence');
  signer(spki);
  return '#pragma once\nconst blinker::ota::Policy otaPolicy = {"' + marker + '", ' +
    sequence + 'U, {' + [...spki].join(',') + '}};\n';
}

// Arduino ESP8266 Core 3.1.2 tools/elf2bin.py emits two images. Its eboot
// copies the staged bytes over the running sketch, without a fallback slot.
// Validate the input file itself before signing, not just the signed transfer.
function validateEsp8266(image) {
  const app = 4096;
  const sizeAt = app + 16;
  const crcAt = sizeAt + 4;
  const flashKiB = [512, 256, 1024, 2048, 4096, 0, 0, 0, 8192, 16384];
  requireTrue(image.length >= 4128 && image.length % 16 === 0 &&
    image.readUInt32LE(sizeAt) === image.length, 'invalid ESP8266 sketch length');
  requireTrue(image[2] <= 3 && [0, 1, 2, 15].includes(image[3] & 15) &&
    image.length <= flashKiB[image[3] >>> 4] * 1024, 'invalid ESP8266 flash configuration');

  // The two CRC words are inserted *after* both section checksums and the
  // whole-image CRC were computed. Mask in place logically, never mutate image.
  const byte = at => at >= sizeAt && at < crcAt + 4 ? 0 : image[at];
  function section(start, limit, layout) {
    requireTrue(image[start] === 0xe9 && image[start + 1] === layout.length &&
      image[start + 2] === image[2] && image[start + 3] === image[3], 'invalid ESP8266 section header');
    const entry = image.readUInt32LE(start + 4);
    let pos = start + 8, sum = 0xef, entryInCode = false;
    const ranges = [];
    for (const [min, max, executable] of layout) {
      requireTrue(pos + 8 <= limit, 'truncated ESP8266 segment header');
      const address = image.readUInt32LE(pos);
      const size = image.readUInt32LE(pos + 4);
      pos += 8;
      requireTrue(size && size <= limit - pos && address >= min && address + size <= max &&
        !ranges.some(([lo,hi]) => address < hi && address + size > lo), 'invalid ESP8266 segment');
      if (pos === sizeAt) requireTrue(address === 0x40201010 && size >= 8, 'invalid ESP8266 irom layout');
      ranges.push([address, address + size]);
      if (executable && entry >= address && entry < address + size) entryInCode = true;
      const end = pos + size;
      while (pos < end) sum ^= byte(pos++);
    }
    requireTrue(entryInCode, 'invalid ESP8266 entry point');
    const end = (pos + 16) & ~15;
    requireTrue(start === app ? end === limit : end + 8 <= limit, 'invalid ESP8266 section size');
    while (pos < end - 1) requireTrue(image[pos++] === 0, 'invalid ESP8266 checksum padding');
    requireTrue(image[pos++] === sum, 'invalid ESP8266 section checksum');
    while (pos < limit) requireTrue(image[pos++] === 0xaa, 'invalid ESP8266 eboot padding');
  }

  const data = [0x3ffe8000, 0x40000000, false];
  const code = [0x40100000, 0x4010c000, true];
  section(0, app, [[0x4010f000, 0x40110000, true], data]);
  section(app, image.length, [[0x40201010, 0x40300000, false], code, code, data, data]);
  // Non-reflected CRC-32/MPEG-2, no final XOR.
  let crc = 0xffffffff;
  for (let pos = 0; pos < image.length; ++pos) {
    crc ^= byte(pos) << 24;
    for (let bit = 0; bit < 8; ++bit)
      crc = (crc << 1) ^ (crc < 0 ? 0x04c11db7 : 0);
  }
  requireTrue((crc >>> 0) === image.readUInt32LE(crcAt), 'invalid ESP8266 sketch CRC');
}

// A release signature authenticates the supplied bytes, even if the local
// build was truncated before signing. Check the plain ESP application format
// independently. The image checksum covers segment data only, while the
// appended SHA-256 covers everything up to and including that checksum.
function validateEsp32(image) {
  const hashed = image[23];
  requireTrue(hashed === 0 || hashed === 1, 'invalid ESP32 image hash flag');
  const end = image.length - 32 * hashed;
  let pos = 24, sum = 0xef;
  for (let i = 0; i < image[1]; ++i) {
    requireTrue(pos + 8 <= end, 'truncated ESP32 segment header');
    const address = image.readUInt32LE(pos);
    const size = image.readUInt32LE(pos + 4);
    pos += 8;
    // Some builds insert a zero-address alignment segment before a mapped
    // segment. It cannot terminate the image or replace the app descriptor.
    const alignment = address === 0 && i > 0 && i + 1 < image[1];
    requireTrue((size > 0 || alignment) && (i > 0 || size >= 256) &&
      size % 4 === 0 && size <= end - pos,
      'invalid ESP32 segment length');
    const limit = pos + size;
    while (pos < limit) sum ^= image[pos++];
  }
  requireTrue((pos | 15) + 1 === end, 'invalid ESP32 application length');
  while (pos < end - 1) requireTrue(image[pos++] === 0, 'invalid ESP32 checksum padding');
  requireTrue(image[pos] === sum, 'invalid ESP32 application checksum');
  if (hashed) requireTrue(sha(image.subarray(0,end)).equals(image.subarray(end)),
    'invalid ESP32 application digest');
}

// The stock ESP32/8266 Policy struct has a 9-byte marker buffer, three
// alignment bytes, a little-endian uint32_t floor and the P-256 SPKI.
// A generic binary can omit it. Never override an identifiable policy with
// CLI values. For a product built with LocalOtaPolicy.h require its presence.
function checkProductPolicy(options, image, spki) {
  const tag = spki.subarray(0, 27);
  let found = false;
  for (let pos = image.indexOf(tag, options.chip === 'esp8266' ? 4096 : 0);
       pos >= 0; pos = image.indexOf(tag, pos + tag.length)) {
    if (pos < 16 || image[pos - 8] !== 0) continue;
    const marker = image.toString('latin1', pos - 16, pos - 8);
    if (!/^[A-Z0-9]{8}$/.test(marker)) continue;
    requireTrue(!found, 'ambiguous embedded policy');
    requireTrue(marker === options.marker && image.readUInt32LE(pos - 4) === Number(options.sequence) &&
      image.subarray(pos, pos + spki.length).equals(spki), 'embedded policy does not match release');
    found = true;
  }
  requireTrue(!(options.requirePolicy || pilotLayouts.get(options.marker)?.requirePolicy) || found,
    'missing embedded policy');
}

function prefix(options, image, spki) {
  const {marker, sequence, mac, chip} = options;
  policy(options, spki);
  requireTrue(/^[a-f0-9]{12}$/.test(mac) && mac !== '000000000000' && !(parseInt(mac.slice(0, 2), 16) & 1),
    'MAC must be 12 lowercase hex digits, nonzero unicast');
  requireTrue(image.length >= 256 && image.length <= 0x1000000 && image[0] === 0xe9 &&
    image[1] >= 1 && image[1] <= 16, 'invalid application image');
  const layout = pilotLayouts.get(marker);
  if (layout) requireTrue(chip === layout.chip && (image[3] >>> 4) === layout.flash &&
    image.length <= layout.maxBytes, 'incompatible firmware trial layout');
  if (chip === 'esp8266') {
    validateEsp8266(image);
  } else {
    requireTrue(ids.has(chip) && image.readUInt16LE(12) === ids.get(chip) &&
      image.readUInt32LE(32) === 0xabcd5432, 'wrong ESP32 chip or not an application');
    validateEsp32(image);
  }
  checkProductPolicy(options, image, spki);
  const header = Buffer.alloc(54);
  header.write(marker, 0, 8, 'ascii');
  header.writeUInt32BE(Number(sequence), 8);
  header.writeUInt32BE(image.length, 12);
  Buffer.from(mac, 'hex').copy(header, 16);
  sha(image).copy(header, 22);
  return header;
}

function verify(options, release, pinnedKey) {
  const {spki, manifest, image} = release;
  requireTrue(spki.equals(pinnedKey), 'unexpected signer');
  const expected = prefix(options, image, spki);
  requireTrue(manifest.length >= 62 && manifest.length <= 126 &&
    expected.equals(manifest.subarray(0, 54)) &&
    crypto.verify('sha256', expected, signer(spki), manifest.subarray(54)), 'release mismatch or signature invalid');
  return {chip: options.chip, marker: options.marker, sequence: Number(options.sequence),
    bytes: image.length, sha256: sha(image).toString('hex')};
}

function sign(options, image, pinnedKey, privateKey) {
  const data = prefix(options, image, pinnedKey);
  const signature = crypto.sign('sha256', data, privateKey);
  const release = {spki: pinnedKey, image, manifest: Buffer.concat([data, signature])};
  verify(options, release, pinnedKey);
  return release;
}

function send(host, {manifest, image}) {
  requireTrue(net.isIPv4(host) && /^(10\.|192\.168\.|172\.(1[6-9]|2[0-9]|3[01])\.)/.test(host),
    'one explicit private IPv4 address required');
  return new Promise((resolve, reject) => {
    let reply = '', sent = false;
    const socket = net.createConnection({host, port:3233, family:4});
    const finish = result => {
      clearTimeout(limit);
      socket.destroy();
      if (result === 'STAGED') resolve(result);
      else reject(new Error(result));
    };
    const limit = setTimeout(() => finish(sent ? 'OUTCOME_UNKNOWN' : 'NOT_SENT'), 180000);
    socket.once('connect', () => {
      sent = true;
      socket.write(Buffer.from([manifest.length]));
      socket.write(manifest);
      socket.write(image);
    });
    socket.on('data', chunk => {
      if (chunk.length + reply.length > 'OUTCOME_UNKNOWN\n'.length) return finish('OUTCOME_UNKNOWN');
      reply += chunk.toString('latin1');
      if (reply === 'STAGED\n') finish('STAGED');
      else if (reply === 'NOT_STAGED\n') finish('REJECTED');
      // Legacy REJECTED also covered a failed commit after the boot slot
      // might have changed. It cannot prove the old application is selected.
      else if (reply === 'OUTCOME_UNKNOWN\n' || reply === 'REJECTED\n') finish('OUTCOME_UNKNOWN');
    });
    socket.once('error', () => finish(sent ? 'OUTCOME_UNKNOWN' : 'NOT_SENT'));
    socket.once('close', () => finish(sent ? 'OUTCOME_UNKNOWN' : 'NOT_SENT'));
  });
}

async function main([action, ...args]) {
  const required = {
    policy: ['public', 'marker', 'sequence', 'out'],
    sign: ['public', 'marker', 'sequence', 'chip', 'mac', 'image', 'key', 'dir'],
    check: ['public', 'marker', 'sequence', 'chip', 'mac', 'dir'],
    send: ['public', 'marker', 'sequence', 'chip', 'mac', 'dir', 'host', 'sha256']
  };
  requireTrue(Object.hasOwn(required, action), 'choose policy, sign, check or send');
  const names = required[action];
  const spec = Object.fromEntries(names.map(k => [k,{type:'string'}]));
  if (action !== 'policy') spec['require-policy'] = {type:'boolean'};
  const {values, tokens} = parseArgs({args, tokens:true, options:spec});
  values.requirePolicy = values['require-policy'] === true;
  requireTrue(tokens.length === names.length + Number(values.requirePolicy) && names.every(n => values[n]),
    'missing or repeated argument');
  const pub = read(values.public, 91);
  if (action === 'policy') {
    fs.writeFileSync(values.out, policy(values, pub), {flag:'wx'});
    return {result:'POLICY_CREATED'};
  }
  const location = name => path.join(values.dir, name);
  if (action === 'sign') {
    const release = sign(values, read(values.image, 0x1000000), pub, read(values.key, 8192));
    fs.mkdirSync(values.dir);
    fs.writeFileSync(location('signer.spki.der'), pub, {flag:'wx'});
    fs.writeFileSync(location('image.bin'), release.image, {flag:'wx'});
    fs.writeFileSync(location('manifest.bin'), release.manifest, {flag:'wx'});
  }
  const release = {spki: read(location('signer.spki.der'),91), manifest:read(location('manifest.bin'),126),
    image:read(location('image.bin'),0x1000000)};
  const summary = verify(values, release, pub);
  if (action !== 'send') return summary;
  requireTrue(values.sha256 === summary.sha256, 'image SHA256 differs from approved digest');
  return {...summary, result:await send(values.host, release)};
}

if (require.main === module) {
  main(process.argv.slice(2)).then(value => console.log(JSON.stringify(value))).catch(err => {
    console.error(err.message);
    process.exitCode = 1;
  });
}

module.exports = {policy, sign, verify, main};
