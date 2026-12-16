'use strict';
const cp = require('node:child_process');
const crypto = require('node:crypto');
const fs = require('node:fs');
const path = require('node:path');
const api = require('../../../tools/signed-ota.cjs');

const args = process.argv.slice(2);
if (args.filter(a => a === '--output' || a.startsWith('--output=')).length !== 1 ||
    !args.includes('--output')) throw Error('Pass --output followed by a new directory');
const out = path.resolve(args[args.indexOf('--output') + 1]);
const pair = crypto.generateKeyPairSync('ec', { namedCurve: 'prime256v1' });
const pub = pair.publicKey.export({ type: 'spki', format: 'der' });
const options = { marker: 'LAB3S327', chip: 'esp32s3', mac: '020102030405', sequence: '12', requirePolicy: true };
const run = cp.spawnSync('python', ['-I', '-B', path.join(__dirname, 'build.py'), ...args],
  { windowsHide: true, stdio: ['pipe', 'inherit', 'inherit'], input: api.policy(options, pub) });
if (run.error) throw run.error;
if (run.status !== 0) process.exit(1);
const image = fs.readFileSync(path.join(out, 'target', 'S3DualTasksOta.ino.bin'));
// Verify the actual compiled S3 Policy (9-byte marker buffer, padding, u32, SPKI)
// before signing. A previous binary must not be labelled with a newer sequence.
const packed = Buffer.alloc(16 + pub.length);
packed.write(options.marker, 0, 'ascii');
packed.writeUInt32LE(Number(options.sequence), 12);
pub.copy(packed, 16);
const offset = image.indexOf(packed);
if (offset < 0 || offset !== image.lastIndexOf(packed)) throw Error('Missing or ambiguous S3 policy');
const signed = api.sign(options, image, pub, pair.privateKey);
const receipt = { ...api.verify(options, signed, pub), installable: false, signatureVerified: true,
  pubSha: crypto.createHash('sha256').update(pub).digest('hex') };
fs.writeFileSync(path.join(out, 'signature.json'), JSON.stringify(receipt, null, 2) + '\n', { flag: 'wx' });
const check = cp.spawnSync('python', ['-I', '-B', path.join(__dirname, 'check.py'), out,
  args[args.indexOf('--config') + 1]], { windowsHide: true, stdio: 'inherit' });
if (check.error) throw check.error;
if (check.status !== 0) process.exit(1);
console.log('Synthetic S3 firmware signature verified on host');
