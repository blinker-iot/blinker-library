'use strict';

const {test} = require('node:test');
const assert = require('node:assert/strict');
const crypto = require('node:crypto');
const {policy, sign, verify} = require('../../tools/signed-ota.cjs');

const {privateKey,publicKey} = crypto.generateKeyPairSync('ec', {namedCurve:'prime256v1'});
const spki = publicKey.export({type:'spki', format:'der'});
const options = {chip:'esp32s3', mac:'020102030405', sequence:'12', marker:'BLKS3O01'};
const image = Buffer.alloc(4096, 0x55);
image[0] = 0xe9;
image[1] = 5;
image[3] = 0x4f;
image.writeUInt16LE(9, 12);
image.writeUInt32LE(0xabcd5432, 32);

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

test('Arduino 8266 raw sketch and all supported IDF chip IDs', () => {
  const esp8266 = Buffer.alloc(8192);
  esp8266[0] = esp8266[4096] = 0xe9;
  esp8266[1] = 2;
  esp8266.writeUInt16LE(0x4010, 6);
  esp8266.writeUInt16LE(0x4010, 10);
  const target = {...options, chip:'esp8266', marker:'E8266A01'};
  assert.equal(verify(target, sign(target,esp8266,spki,privateKey), spki).bytes, 8192);
  for (const [chip,id] of Object.entries({esp32:0,esp32s2:2,esp32s3:9,esp32c3:5,esp32c5:23,esp32c6:13,
    esp32h2:16,esp32p4:18,esp32c2:12,esp32c61:20,esp32h21:25,esp32h4:28})) {
    const sample = Buffer.from(image);
    sample.writeUInt16LE(id,12);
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
