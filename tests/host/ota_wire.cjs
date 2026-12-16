'use strict';

// No sockets or hardware. Only net.createConnection is replaced at the sender.
// The embedded window and receiver run in a second process. Its P-256 callback
// passes the actual pinned key, digest and DER signature back to Node crypto.
const {test} = require('node:test');
const assert = require('node:assert/strict');
const {spawn} = require('node:child_process');
const {EventEmitter, once} = require('node:events');
const crypto = require('node:crypto');
const fs = require('node:fs');
const net = require('node:net');
const os = require('node:os');
const path = require('node:path');
const readline = require('node:readline');
const {main, sign} = require('../../tools/signed-ota.cjs');

const {privateKey, publicKey} = crypto.generateKeyPairSync('ec', {namedCurve:'prime256v1'});
const spki = publicKey.export({format:'der', type:'spki'});
const sha = bytes => crypto.createHash('sha256').update(bytes).digest();
const target = {chip:'esp32c3', marker:'BLKC3O02', mac:'020102030405', sequence:'13', requirePolicy:true};

// Non-executable synthetic C3 application at the firmware trial size limit.
function fixture() {
  const app = Buffer.alloc(0x198000 - 32);
  app.set([0xe9, 1, 2, 0x20]);
  app[12] = 5;
  app[23] = 1;
  app.writeUInt32LE(0x3c000020, 24);
  app.writeUInt32LE(app.length - 48, 28);
  app.writeUInt32LE(0xabcd5432, 32);
  app.write(target.marker, 320, 'ascii');
  app.writeUInt32LE(Number(target.sequence), 332);
  spki.copy(app, 336);
  app.fill(0x55, 448, app.length - 16);
  app[app.length - 1] = app.subarray(32, -16).reduce((a,b) => a ^ b, 0xef);
  return sign(target, Buffer.concat([app, sha(app)]), spki, privateKey);
}

async function receive(bytes, {header = 0, length = 0, fail = false, floor = 12} = {}) {
  const child = spawn(process.argv[2], [String(bytes.length), String(header), String(length),
    fail ? 'fail' : 'ok', String(floor)], {windowsHide:true, timeout:10000});
  const closed = once(child, 'close');
  const response = [];
  child.stdout.on('data', data => response.push(data));
  const diagnostics = [];
  let verifies = 0;
  const lines = readline.createInterface({input:child.stderr});
  lines.on('line', line => {
    if (!line.startsWith('VERIFY ')) return diagnostics.push(line);
    ++verifies;
    const proof = Buffer.from(line.slice(7), 'hex');
    const prefix = bytes.subarray(header ? 0 : 1, header ? 54 : 55);
    const valid = proof.subarray(0,91).equals(spki) &&
      proof.subarray(91,123).equals(sha(prefix)) &&
      crypto.verify('sha256', prefix, publicKey, proof.subarray(123));
    child.stdin.end(Buffer.from([Number(valid)]));
  });
  child.stdin.write(spki);
  child.stdin.write(bytes);
  const [status] = await closed;
  assert.equal(status, 0, diagnostics.join('\n'));
  assert.equal(diagnostics.length, 1, diagnostics.join('\n'));
  const [tag,state,sequence,begins,commits,aborts,written] = diagnostics[0].split(' ');
  assert.equal(tag, 'STATE');
  return {state, verifies, sequence:+sequence, begins:+begins, commits:+commits,
    aborts:+aborts, written:+written, reply:Buffer.concat(response).toString('latin1')};
}

test('C3 one-shot CLI and embedded parser over pipes', async t => {
  const release = fixture();
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'blinker-c3-wire-'));
  const files = [['signer.spki.der',spki], ['manifest.bin',release.manifest], ['image.bin',release.image]];
  t.after(() => {
    for (const [name] of files) fs.rmSync(path.join(dir,name), {force:true});
    fs.rmdirSync(dir);
  });
  for (const [file,data] of files) fs.writeFileSync(path.join(dir,file),data,{flag:'wx'});
  const host = '192.168.55.15';
  const args = ['--chip',target.chip,'--marker',target.marker,'--mac',target.mac,
    '--sequence',target.sequence,'--require-policy','--public',path.join(dir,files[0][0]),'--dir',dir];
  let connect;
  t.mock.method(net, 'createConnection', options => {
    assert.deepEqual(options, {host, port:3233, family:4});
    return connect();
  });
  const checked = await main(['check', ...args]);
  const send = () => main(['send', ...args, '--host',host,'--sha256',checked.sha256]);
  const expected = Buffer.concat([Buffer.from([release.manifest.length]),release.manifest,release.image]);

  async function deliver({mutate = wire => wire, ack = text => text, fail, floor, error} = {}) {
    let attempts = 0, result;
    connect = () => {
      assert.equal(++attempts, 1);
      const socket = new EventEmitter();
      const writes = [];
      socket.write = data => { writes.push(Buffer.from(data)); return true; };
      socket.destroy = () => {};
      result = Promise.resolve().then(async () => {
        socket.emit('connect');
        const wire = Buffer.concat(writes);
        assert.ok(wire.equals(expected));
        const observation = await receive(mutate(wire), {fail, floor});
        // Split every actual reply across reads or lose it after commitment.
        for (const byte of ack(observation.reply)) socket.emit('data',Buffer.from(byte));
        return observation;
      }).finally(() => socket.emit('close'));
      return socket;
    };
    const outcome = send();
    const response = error ? assert.rejects(outcome, error) :
      outcome.then(value => assert.deepEqual(value, {...checked, result:'STAGED'}));
    await response;
    assert.equal(attempts,1);
    return result;
  }

  const staged = {state:'Staged', verifies:1, sequence:13, begins:1, commits:1, aborts:0,
    written:release.image.length, reply:'STAGED\n'};
  const unknown = /^Error: OUTCOME_UNKNOWN$/;
  const rejected = /^Error: REJECTED$/;
  await t.test('connection refusal before sending stays NOT_SENT', async () => {
    let attempts = 0;
    connect = () => {
      assert.equal(++attempts,1);
      const socket = new EventEmitter();
      socket.destroy = () => {};
      queueMicrotask(() => socket.emit('error',new Error('refused')));
      return socket;
    };
    await assert.rejects(send(),/^Error: NOT_SENT$/);
    assert.equal(attempts,1);
  });
  await t.test('the complete signed bytes reach one commit', async () => {
    assert.deepEqual(await deliver(),staged);
  });
  await t.test('valid signature cannot upgrade the same or a newer running release', async () => {
    for (const floor of [13,14]) {
      assert.deepEqual(await deliver({floor,error:rejected}),
        {state:'OldSequence',verifies:0,sequence:0,begins:0,commits:0,aborts:0,written:0,reply:'NOT_STAGED\n'});
    }
  });
  await t.test('commit error, lost ACK and partial ACK never trigger a resend', async () => {
    assert.deepEqual(await deliver({fail:true,error:unknown}),
      {...staged,state:'CommitFailed',reply:'OUTCOME_UNKNOWN\n'});
    for (const n of [0,4]) {
      assert.deepEqual(await deliver({ack: text => text.slice(0,n),error:unknown}),staged);
    }
  });
  await t.test('signature, target and length errors reject before flash starts', async () => {
    for (const [index,state] of [[0,'InvalidManifest'], [17,'WrongTarget'], [release.manifest.length,'BadSignature']]) {
      const outcome = await deliver({error:rejected, mutate: bytes => {
        if (index === 0) bytes[index] = 0;
        else bytes[index] ^= 1;
        return bytes;
      }});
      assert.deepEqual(outcome,{state, verifies:Number(state==='BadSignature'), sequence:0, begins:0,
        commits:0, aborts:0, written:0, reply:'NOT_STAGED\n'});
    }
  });
  await t.test('body corruption aborts and a silent disconnect stays uncertain', async () => {
    for (const cut of [true,false]) {
      const result = await deliver({error:cut ? unknown : rejected, mutate: bytes => {
        if (cut) return bytes.subarray(0,-1);
        bytes[bytes.length-1] ^= 1;
        return bytes;
      }});
      assert.ok(result.written > 0 && result.written < release.image.length);
      assert.deepEqual(result,{...staged,state:cut ? 'Disconnected' : 'DigestMismatch',
        reply:cut ? '' : 'NOT_STAGED\n',commits:0,aborts:1,written:result.written});
    }
  });
  await t.test('decoded gateway header, content length and body use the same signed prefix', async () => {
    const manifest = Buffer.from(release.manifest.toString('base64'),'base64');
    const bytes = Buffer.concat([manifest,release.image]);
    const input = {header:manifest.length, length:release.image.length};
    assert.deepEqual(await receive(bytes,input), {...staged,reply:''});
    assert.deepEqual(await receive(bytes,{...input,length:input.length-1}),
      {state:'InvalidManifest',verifies:0,sequence:0,begins:0,commits:0,aborts:0,written:0,reply:''});
  });
});
