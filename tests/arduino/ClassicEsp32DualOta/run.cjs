'use strict';
// Offline-only sizing. The generated private key and signed test packet stay in memory.
const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');
const cp = require('node:child_process');
const api = require('../../../tools/signed-ota.cjs');

const args = process.argv.slice(2);
if (args.filter(a => a === '--output' || a.startsWith('--output=')).length !== 1 || !args.includes('--output'))
  throw Error('Pass --output followed by a new directory');
const out = path.resolve(args[args.indexOf('--output') + 1]);
const pair = crypto.generateKeyPairSync('ec', { namedCurve: 'prime256v1' });
const pub = pair.publicKey.export({ type: 'spki', format: 'der' });
const options = { marker: 'LAB32B27', chip: 'esp32', mac: '020102030405', sequence: '12' };
const factory = args.indexOf('--factory-probe');
if (factory >= 0) args.splice(factory, 1);
const builder = factory >= 0 ? 'factory_probe.py' : 'build.py';
const run = cp.spawnSync('python', ['-I', '-B', path.join(__dirname, builder), ...args], {
  windowsHide: true, stdio: ['pipe', 'inherit', 'inherit'], input: api.policy(options, pub)
});
if (run.error) throw run.error;
if (run.status !== 0) process.exit(1);
// A factory-only board has no OTA destination. Never package its test binary.
if (factory >= 0) process.exit(0);
const idfFactory = args.some(a => a === '--factory-csv' || a.startsWith('--factory-csv='));
const image = fs.readFileSync(path.join(out, idfFactory ? 'factory.bin' : 'ota.bin'));
if (!image.includes(pub)) throw Error('Expected ephemeral test key missing');
if (idfFactory) process.exit(0);
const signed = api.sign(options, image, pub, pair.privateKey);
const verified = api.verify(options, signed, pub);
const receipt = { ...verified, installable: false, policySpkiFound: true, syntheticSignatureVerified: true,
  ephemeralKeyOnly: true, pubSha: crypto.createHash('sha256').update(pub).digest('hex') };
fs.writeFileSync(path.join(out, 'verification.json'), JSON.stringify(receipt, null, 2) + '\n', { flag: 'wx' });
console.log('Ephemeral ESP32 signature verified');
