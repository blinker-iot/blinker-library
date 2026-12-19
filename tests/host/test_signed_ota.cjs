'use strict';

const {test} = require('node:test');
const assert = require('node:assert/strict');
const crypto = require('node:crypto');
const {policy, sign, verify} = require('../../tools/signed-ota.cjs');

const {privateKey,publicKey} = crypto.generateKeyPairSync('ec', {namedCurve:'prime256v1'});
const spki = publicKey.export({type:'spki', format:'der'});
const options = {chip:'esp32s3', mac:'020102030405', sequence:'12', marker:'BLKS3O01'};

// Two synthetic segments, a checksum aligned to the end of a 16-byte
// block, and the standard optional image digest. No executable code.
function app32(chip = 9, withHash = true, policies = []) {
  const raw = Buffer.alloc(4064);
  raw.set([0xe9, 2, 2, chip === 9 ? 0x4f : 0x2f]);
  raw.writeUInt16LE(chip, 12);
  raw[23] = Number(withHash);
  raw.writeUInt32LE(0x3c000020, 24);
  raw.writeUInt32LE(256, 28);
  raw.writeUInt32LE(0xabcd5432, 32);
  raw.writeUInt32LE(0x40370000, 288);
  raw.writeUInt32LE(3756, 292);
  raw.fill(0x55, 296, 4052);
  policies.forEach(({marker, sequence, publicKey}, i) => {
    const pos = 358 + 124 * i;
    raw.write(marker, pos, 'ascii');
    raw[pos + 8] = 0;
    raw.writeUInt32LE(Number(sequence), pos + 12);
    publicKey.copy(raw, pos + 16);
  });
  const xor = (v, octet) => v ^ octet;
  raw[4063] = raw.subarray(296, 4052).reduce(xor, raw.subarray(32, 288).reduce(xor, 0xef));
  return withHash ? Buffer.concat([raw, crypto.createHash('sha256').update(raw).digest()]) : raw;
}
const image = app32();

test('S3 dual Tasks4 requires its own receiver and 16 MiB dual-slot layout even without a CLI flag', () => {
  const s3 = {...options, marker:'S3DT4P01'};
  const bound = app32(9, true, [{...s3, publicKey:spki}]);
  const valid = sign(s3, bound, spki, privateKey);
  assert.equal(verify(s3, valid, spki).marker, s3.marker);
  assert.throws(() => sign(s3, image, spki, privateKey), /missing embedded policy/);
  assert.throws(() => verify(s3, {...valid, image}, spki), /missing embedded policy/);
  assert.throws(() => sign({...s3, chip:'esp32c3'}, app32(5), spki, privateKey), /trial layout/);
  assert.throws(() => sign(s3, Buffer.concat([bound, Buffer.alloc(0x300000)]), spki, privateKey), /trial layout/);
  const smallFlash = Buffer.from(bound);
  smallFlash[3] = 0x2f;
  assert.throws(() => sign(s3, smallFlash, spki, privateKey), /trial layout/);
  assert.throws(() => sign({...s3, sequence:'4294967295'}, bound, spki, privateKey), /layout or sequence/);
});

test('the signed release cannot relabel an embedded Blinker policy', () => {
  const current = {...options, publicKey: spki};
  const strict = {...options, requirePolicy: true};
  const bound = app32(9, true, [current]);
  const valid = sign(strict, bound, spki, privateKey);
  assert.equal(verify(strict, valid, spki).sequence, 12);
  const other = crypto.generateKeyPairSync('ec', {namedCurve:'prime256v1'});
  const foreign = other.publicKey.export({type:'spki', format:'der'});
  for (const policies of [
    [{...current, sequence:'11'}], [{...current, marker:'LAB3S327'}],
    [{...current, publicKey:foreign}], [current, current]
  ]) {
    const wrong = app32(9, true, policies);
    assert.throws(() => sign(options, wrong, spki, privateKey), /embedded policy/);
    assert.throws(() => verify(strict, {...valid, image:wrong}, spki), /embedded policy/);
  }
  assert.throws(() => sign(strict, image, spki, privateKey), /embedded policy/);
  assert.throws(() => sign({...options, sequence:'13'}, bound, spki, privateKey), /embedded policy/);
  assert.throws(() => sign({...options, marker:'LAB3S327'}, bound, spki, privateKey), /embedded policy/);
  assert.throws(() => sign(options, bound, foreign, other.privateKey), /embedded policy/);
});

test('ESP32 family cannot sign or recheck truncated, extended or internally corrupt application files', () => {
  for (const [chip,id] of [['esp32',0], ['esp32c3',5], ['esp32s3',9]]) {
    const target = {...options, chip, marker:'TESTONLY'};
    for (const hashed of [false,true]) {
      const good = app32(id, hashed);
      const release = sign(target, good, spki, privateKey);
      assert.equal(verify(target, release, spki).bytes, good.length);
      const changed = (...offsets) => {
        const bad = Buffer.from(good);
        for (const at of offsets) bad[at] ^= 1;
        return bad;
      };
      const corrupt = [good.subarray(0,256), good.subarray(0,291), good.subarray(0,-1),
        good.subarray(0,-32), Buffer.concat([good,Buffer.alloc(16)]),
        changed(1), changed(23), changed(28), changed(295), changed(296), changed(4054), changed(4063)];
      // Equal bit flips evade XOR. An appended digest must detect both.
      if (hashed) corrupt.push(changed(308,309), changed(4095));
      for (const bad of corrupt) {
        assert.throws(() => sign(target,bad,spki,privateKey), /ESP32/);
        assert.throws(() => verify(target,{...release,image:bad},spki), /ESP32/);
      }
    }
  }
});

test('firmware trial v1 prefix and signature interoperate with a P-256 verifier', () => {
  const {manifest} = sign(options, image, spki, privateKey);
  assert.equal(manifest.subarray(0,22).toString('hex'), '424c4b53334f30310000000c00001000020102030405');
  assert.ok(manifest.subarray(22,54).equals(crypto.createHash('sha256').update(image).digest()));
  assert.ok(crypto.verify('sha256', manifest.subarray(0,54), publicKey, manifest.subarray(54)));
  assert.ok(policy(options, spki).includes('BLKS3O01'));
});

test('every signed field, key and byte is bound to the selected target', () => {
  const release = sign(options, image, spki, privateKey);
  for (const field of [{mac:'020102030406'}, {marker:'BLKS3O02'}, {chip:'esp32c3'}, {sequence:'13'}])
    assert.throws(() => verify({...options,...field}, release, spki));
  const copy = buffer => {const next = Buffer.from(buffer); next[next.length-1] ^= 1; return next;};
  for (const item of ['spki','image','manifest'])
    assert.throws(() => verify(options, {...release,[item]:copy(release[item])}, spki));
  assert.throws(() => verify(options, release, copy(spki)));
  const other = crypto.generateKeyPairSync('ec', {namedCurve:'prime256v1'});
  assert.throws(() => sign(options, image, spki, other.privateKey));
});

test('reject invalid policies, multicast, bootloader and mismatched families', () => {
  for (const field of [{sequence:'0'},{sequence:'4294967296'},{sequence:'12x'},
    {marker:'not-a-layout'},{mac:'000000000000'},{mac:'010102030405'},{chip:'esp8266'}])
    assert.throws(() => sign({...options,...field},image,spki,privateKey));
  const bootloader = Buffer.from(image);
  bootloader.writeUInt32LE(0, 32);
  assert.throws(() => sign(options,bootloader,spki,privateKey));
  const wrongFlash = Buffer.from(image);
  wrongFlash[3] = 0x2f;
  assert.throws(() => sign(options,wrongFlash,spki,privateKey), /trial layout/);
  assert.throws(() => sign({...options,marker:'BLKC3O02'},image,spki,privateKey), /trial layout/);
  wrongFlash.writeUInt16LE(5,12);
  assert.throws(() => sign({...options,marker:'BLKC3O02',chip:'esp32c3'},
    Buffer.concat([wrongFlash, Buffer.alloc(0x198000)]),spki,privateKey), /trial layout/);
});

const target8266 = {...options, chip:'esp8266', marker:'E8266A01'};

// Synthetic two-section test file, never bootable code. Keep this reference
// CRC bit-oriented to check the signed tool's byte-oriented implementation.
function refreshCrc(bytes) {
  bytes.fill(0, 4112, 4120);
  let value = 0xffffffff;
  for (const octet of bytes) {
    for (let bit = 7; bit >= 0; --bit) {
      const top = (value >>> 31) ^ ((octet >>> bit) & 1);
      value = ((value * 2) >>> 0) ^ (top ? 0x04c11db7 : 0);
    }
  }
  bytes.writeUInt32LE(bytes.length, 4112);
  bytes.writeUInt32LE(value >>> 0, 4116);
  return bytes;
}

function sketch8266(withPolicy = false) {
  const bytes = Buffer.alloc(4096 + (withPolicy ? 256 : 128));
  const embedded = Buffer.alloc(107);
  embedded.write(target8266.marker);
  embedded.writeUInt32LE(Number(target8266.sequence), 12);
  spki.copy(embedded, 16);
  bytes.fill(0xaa, 64, 4096);
  function section(start, entry, segments) {
    bytes.set([0xe9, segments.length, 2, 0x40], start);
    bytes.writeUInt32LE(entry, start + 4);
    let pos = start + 8, sum = 0xef;
    for (const [addr, size] of segments) {
      bytes.writeUInt32LE(addr, pos);
      bytes.writeUInt32LE(size, pos + 4);
      pos += 8;
      for (let n = 0; n < size; ++n) {
        bytes[pos] = n + 1;
        if (withPolicy && pos >= 4128 && pos < 4128 + embedded.length) bytes[pos] = embedded[pos - 4128];
        if (pos >= 4112 && pos < 4120) bytes[pos] = 0;
        sum ^= bytes[pos++];
      }
    }
    bytes[pos | 15] = sum;
  }
  section(0, 0x4010f000, [[0x4010f000, 16], [0x3fff2000, 8]]);
  section(4096, 0x40100000, [[0x40201010, withPolicy ? 144 : 16], [0x40100000, 16],
    [0x40100010, 16], [0x3ffe8000, 8], [0x3ffe8008, 8]]);
  return refreshCrc(bytes);
}

test('ESP8266 strict policy check uses the application after eboot', () => {
  const expected = {...target8266, requirePolicy:true};
  const app = sketch8266(true);
  const release = sign(expected, app, spki, privateKey);
  assert.equal(verify(expected, release, spki).sequence, 12);
  assert.throws(() => sign({...target8266, sequence:'13'}, app, spki, privateKey), /embedded policy/);
  assert.throws(() => sign(expected, sketch8266(), spki, privateKey), /missing embedded policy/);
});

test('ESP8266 Core 3.1.2 raw eboot + application, no mutation or re-signing malformed inputs', () => {
  const sketch = sketch8266();
  const before = Buffer.from(sketch);
  const release = sign(target8266, sketch, spki, privateKey);
  assert.equal(verify(target8266, release, spki).bytes, sketch.length);
  assert.deepEqual(sketch, before);
  for (const bad of [
    sketch.subarray(0, 4097), sketch.subarray(0, 4119), sketch.subarray(0, -1),
    sketch.subarray(0, -16), Buffer.concat([sketch, Buffer.alloc(16)]),
  ]) {
    assert.throws(() => sign(target8266, bad, spki, privateKey), /sketch length/);
    assert.throws(() => verify(target8266, {...release, image:bad}, spki), /sketch length/);
  }
  // The section XOR checksum cannot detect equal bit flips in two bytes.
  const corrupt = Buffer.from(sketch);
  corrupt[4120] ^= 1;
  corrupt[4121] ^= 1;
  assert.throws(() => sign(target8266, corrupt, spki, privateKey), /sketch CRC/);
  for (const offset of [4112, 4116]) {
    const changed = Buffer.from(sketch);
    changed[offset] ^= 1;
    assert.throws(() => sign(target8266, changed, spki, privateKey), /sketch (length|CRC)/);
  }
});

test('ESP8266 rejects wrong headers, section bounds, padding or checksums even with a fresh CRC', () => {
  for (const [offset, reason] of [
    [1, /section header/], [4 + 2, /entry point/], [12 + 2, /segment/],
    [53, /padding/], [63, /section checksum/], [64, /eboot padding/],
    [4096, /section header/], [4097, /section header/], [4098, /section header/],
    [4099, /section header/], [4102, /entry point/], [4104, /irom layout/],
    [4111, /segment/], [4120, /section checksum/], [4223, /section checksum/],
  ]) {
    const changed = sketch8266();
    changed[offset] ^= 1;
    refreshCrc(changed);
    // A missing private key also ensures validation completed before signing.
    assert.throws(() => sign(target8266, changed, spki, null), reason, 'offset ' + offset);
  }
  const appended = refreshCrc(Buffer.concat([sketch8266(), Buffer.alloc(16)]));
  assert.throws(() => sign(target8266, appended, spki, privateKey), /section size/);
  const overlapped = sketch8266();
  overlapped.writeUInt32LE(0x40100004, 4152);
  assert.throws(() => sign(target8266, refreshCrc(overlapped), spki, privateKey), /segment/);
});

test('all supported IDF chip IDs', () => {
  for (const [chip,id] of Object.entries({esp32:0,esp32s2:2,esp32s3:9,esp32c3:5,esp32c5:23,esp32c6:13,
    esp32h2:16,esp32p4:18,esp32c2:12,esp32c61:20,esp32h21:25,esp32h4:28})) {
    const sample = app32(id);
    const opts = {...options, chip, marker:'TESTONLY'};
    assert.equal(verify(opts, sign(opts,sample,spki,privateKey), spki).chip,chip);
  }
});

test('single LAN delivery, no network on identity failure, no replay on partial acknowledgment', async t => {
  const net = require('node:net');
  const fs = require('node:fs');
  const path = require('node:path');
  const {EventEmitter} = require('node:events');
  const {main} = require('../../tools/signed-ota.cjs');
  const dir = fs.mkdtempSync(path.join(require('node:os').tmpdir(), 'blinker-ota-test-'));
  const release = sign(options, image, spki, privateKey);
  const files = [['signer.spki.der',spki], ['image.bin',image], ['manifest.bin',release.manifest]];
  t.after(() => {
    for (const [name] of files) fs.rmSync(path.join(dir,name), {force:true});
    fs.rmdirSync(dir);
  });
  for (const [name,data] of files) fs.writeFileSync(path.join(dir,name), data, {flag:'wx'});
  const args = ['--marker',options.marker,'--chip',options.chip,'--mac',options.mac,'--sequence',options.sequence,
    '--public',path.join(dir,'signer.spki.der'),'--dir',dir];
  let connections = 0;
  let answer = 'STAGED\n';
  t.mock.method(net, 'createConnection', address => {
    ++connections;
    assert.deepEqual(address, {host:'192.168.55.15',port:3233,family:4});
    const sock = new EventEmitter();
    const chunks = [];
    sock.write = chunk => {
      chunks.push(chunk);
      if (chunks.length === 3) {
        assert.equal(chunks[0][0], release.manifest.length);
        assert.ok(chunks[1].equals(release.manifest));
        assert.ok(chunks[2].equals(image));
        queueMicrotask(() => {
          for (const part of [].concat(answer)) sock.emit('data',Buffer.from(part));
          sock.emit('close');
        });
      }
    };
    sock.destroy = () => {};
    queueMicrotask(() => sock.emit('connect'));
    return sock;
  });
  const checked = await main(['check',...args]);
  await assert.rejects(main(['check',...args,'--require-policy']), /embedded policy/);
  await assert.rejects(main(['check',...args,'--require-policy','--require-policy']), /repeated/);
  await assert.rejects(main(['send',...args,'--require-policy','--host','192.168.55.15',
    '--sha256',checked.sha256]), /embedded policy/);
  assert.equal(connections, 0);
  const send = (host='192.168.55.15',hash=checked.sha256) =>
    main(['send',...args,'--host',host,'--sha256',hash]);
  await assert.rejects(send('192.168.55.15','bad'), /SHA256/);
  await assert.rejects(send('example.invalid'), /private/);
  assert.equal(connections,0);
  assert.equal((await send()).result,'STAGED');
  answer = 'NOT_STAGED\n';
  await assert.rejects(send(),/REJECTED/);
  answer = 'REJECTED\n';
  await assert.rejects(send(),/OUTCOME_UNKNOWN/);
  answer = ['OUTCOME_', 'UNKNOWN\n'];
  await assert.rejects(send(),/OUTCOME_UNKNOWN/);
  answer = 'STAG';
  await assert.rejects(send(),/OUTCOME_UNKNOWN/);
  assert.equal(connections,5);
});
