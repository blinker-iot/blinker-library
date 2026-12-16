// Local-only test. The TypeScript sender runs with a lab gate and fake HTTP
// adapter. Its only peer is the C++ test process connected by stdio.
const { spawn } = require('node:child_process');
const { once } = require('node:events');
const { createInterface } = require('node:readline');
const { readFileSync } = require('node:fs');
const path = require('node:path');
const assert = require('node:assert/strict');
const app = path.resolve(process.argv[2]);
const host = path.resolve(process.argv[3]);
const ts = require(path.join(app, 'node_modules/typescript'));

function load(file, dependencies) {
  const source = readFileSync(path.join(app, 'src/app', file), 'utf8');
  const { outputText } = ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.CommonJS, target: ts.ScriptTarget.ES2020 },
  });
  const exports = {};
  new Function('exports', 'require', outputText)(exports, name => {
    assert(Object.hasOwn(dependencies, name), 'test module import missing');
    return dependencies[name];
  });
  return exports;
}

async function main() {
  const peer = spawn(host, process.argv.slice(4), { stdio: ['pipe', 'pipe', 'inherit'], windowsHide: true });
  const finished = once(peer, 'exit');
  const lines = createInterface({ input: peer.stdout, crlfDelay: Infinity })[Symbol.asyncIterator]();
  const timer = setTimeout(() => peer.kill(), 15000);
  let posts = 0;
  try {
    const sender = load('tools/esp8266-provision/esp8266-setup.ts', {
      '../../core/device-v2/base64url': load('core/device-v2/base64url.ts', {}),
      '../esp8266-lab': { esp8266LabEnabled: () => true },
      '@capacitor/core': { CapacitorHttp: { async request({ url, method, data, disableRedirects }) {
        assert.equal(url, 'http://192.168.4.1/blinker/esp8266/v1');
        assert.equal(method, 'POST');
        assert.equal(disableRedirects, true);
        assert(++posts <= 2);
        peer.stdin.write(data + '\n');
        return { url, status: 200, data: (await lines.next()).value };
      } } },
    });
    const fixture = Buffer.from(Array.from({ length: 32 }, (_, i) => i + 1));
    const short = ['short', 'longer-ssid', 'longer-credential'].includes(process.argv[4]);
    const result = await sender.sendEsp8266Setup(fixture.toString('base64url'),
      short ? 'A' : ' 0123456789abcdef0123456789abcd ',
      short ? 'abcdefgh' : ' 0123456789abcdef0123456789abcdef0123456789abcdef0123456789abc ', () => true);
    peer.stdin.end();
    assert.equal(result, 'received');
    assert.equal(posts, 2);
    assert.equal((await finished)[0], 0);
    console.log(process.argv[4] ? 'Setup window ' + process.argv[4] + ' passed' :
      'APP WebCrypto <-> ESP8266 BearSSL and negative checks passed');
  } finally {
    clearTimeout(timer);
    if (peer.exitCode === null) peer.kill();
  }
}
main().catch(error => { console.error(error); process.exitCode = 1; });
