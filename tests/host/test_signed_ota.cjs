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
});

test('Arduino 8266 raw sketch and all supported IDF chip IDs', () => {
  const esp8266 = Buffer.alloc(8192);
  esp8266[0] = esp8266[4096] = 0xe9;
  esp8266[1] = 2;
  esp8266.writeUInt16LE(0x4010, 6);
  esp8266.writeUInt16LE(0x4010, 10);
  const target = {...options, chip:'esp8266', marker:'E8266A01'};
  assert.equal(verify(target, sign(target,esp8266,spki,privateKey), spki).bytes, 8192);
  for (const [chip,id] of Object.entries({esp32:0,esp32s2:2,esp32s3:9,esp32c3:5,esp32c5:23,esp32c6:13,esp32h2:16,esp32p4:18})) {
    const sample = Buffer.from(image);
    sample.writeUInt16LE(id,12);
    const opts = {...options, chip};
    assert.equal(verify(opts, sign(opts,sample,spki,privateKey), spki).chip,chip);
  }
});
