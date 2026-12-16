'use strict';
// Run with Node 22, a local APP checkout (already installed dependencies), and
// the typed Product host executable. No HTTP, native Bluetooth or persistent keys.
const path = require('node:path');
const {spawnSync} = require('node:child_process');
const assert = require('node:assert/strict');
const [app, executable] = process.argv.slice(2);
if (!app || !executable) throw Error('Provide APP root and typed_product_typed executable');
const modules = [
  './protocol/device-v2/direct-hello', './protocol/device-v2/codec',
  './device-v2/ble-direct/admin-task-local-intent', './device-v2/ble-direct/admin-task-private-holder',
  './device-v2/ble-direct/admin-task-result', './device-v2/ble-direct/admin-task-local-projection',
  './device-v2/ble-direct/crypto',
];
const root = path.resolve(app);
const esbuild = require(path.join(root, 'node_modules/esbuild'));
const bundle = esbuild.buildSync({
  stdin: {contents:modules.map(name=>'export * from '+JSON.stringify(name)).join('\n'),
    resolveDir:path.join(root,'src/app/core')},
  write:false, bundle:true, format:'cjs', platform:'node', target:'node22'
});
const appModule = {exports:{}};
new Function('module', bundle.outputFiles[0].text)(appModule);
const api = appModule.exports;
const bytes = h => Uint8Array.from(Buffer.from(h,'hex'));
const hex = b => Buffer.from(b).toString('hex');
const b64 = b => Buffer.from(b).toString('base64url');
const carrier = (op, raw) => api.encodeCanonicalArray([
  api.encodeCanonicalUnsigned(1),api.encodeCanonicalUnsigned(op),api.encodeCanonicalByteString(raw)
]);
const requests = [
  {operation:'read', expectedRevision:0, index:null},
  {operation:'create', expectedRevision:0, definition:{enabled:false, key:'power',
    schedule:{kind:'countdown',durationMillis:1800000},valueType:'boolean',value:false}},
  {operation:'read', expectedRevision:0, index:null},
  {operation:'read', expectedRevision:1, index:0},
  {operation:'list'},
  {operation:'catalog',fingerprint:null,index:null},
  {operation:'remove',expectedRevision:1,taskId:1},
].map((item,index)=>{
  const request={contract:'device-tasks/1',requestId:b64(new Uint8Array(16).fill(index+10)),...item};
  const local=item.operation==='list'?api.localListPrepare(request.requestId,0,0,new Uint8Array()):api.localTaskPrepare(request);
  return {request,local,body:carrier(local.operation,local.prepare)};
});

async function check(limit) {
  const input=[
    hex(api.encodeDirectAppHelloBody('controller',512,limit===20)),
    hex(api.encodeDirectAppHelloBody('controller',212,true,limit>20?limit:undefined,true,true)),
    ...requests.map(r=>r.local.operationClass+' '+hex(r.body)),
  ];
  const run=spawnSync(path.resolve(executable),['app-wire'],{input:input.join('\n')+'\n',encoding:'utf8',
    windowsHide:true,timeout:15000});
  if (run.error) throw run.error;
  assert.equal(run.status,0,run.stderr);
  const [plain,secure,session,...rows]=run.stdout.trim().split(/\r?\n/);
  assert.equal(rows.length,requests.length);
  const first=api.decodeDirectDeviceHelloBody(bytes(plain),'controller');
  assert.ok(first.maxFrameSize>=212 && first.maxReassemblySize>=212);
  const hello=api.decodeDirectDeviceHelloBody(bytes(secure),'controller',true);
  assert.equal(hello.blePacketSize??20,limit);
  const binding=bytes(session);
  const r=new api.CborReader(bytes(rows[0].split(' ')[0]));
  assert.equal(r.readArraySize(3),3);assert.equal(r.readUnsigned(),1);assert.equal(r.readUnsigned(),4);
  const {deviceInstanceId}=api.decodeAdminTaskChallenge(r.readBytes(138));r.finish();
  const holder=api.createAdminTaskPrivateHolder({
    secret:new Uint8Array(32).fill(0x43),binding,deviceInstanceId,
    peer:{deviceInstanceId:b64(deviceInstanceId),controllerId:b64(new Uint8Array(16).fill(0x21)),
      transportId:b64(new Uint8Array(16).fill(1)),sessionId:b64(binding),domain:2,accessEpoch:1,
      permissions:15,credentialVersion:1,generation:1},
    crypto:new api.BleDirectCrypto(),checkCurrent(){},readBinding:()=>binding.slice(),
    retire:async()=>{},subscribeCredentialChange:()=>()=>{}
  });
  let respond;
  holder.port.bindSender((body,permit)=>respond(body,permit));
  const signal=new AbortController().signal;
  const packetCounts=[];
  for (const [index,{request,local,body}] of requests.entries()) {
    const [challenge,grant,commitBody,result,proof,p,c,...counts]=rows[index].split(' ');
    const prepare=Number(p),commit=Number(c);
    let sends=0;
    respond=async (raw,permit)=>{
      if (++sends===1) {
        assert.deepEqual(raw,body);
        permit(prepare,true,raw);holder.port.observeResult(bytes(challenge),prepare);
      } else {
        assert.equal(sends,2);
        assert.deepEqual(raw,bytes(commitBody));
        permit(commit,true,raw);holder.port.observeResult(bytes(result),commit);
        holder.port.observeDeviceProof(bytes(proof),commit);
      }
    };
    const lease=holder.capture();
    const prepared=await lease.prepareTask(local,signal,{wall:Date.now()+3000,monotonic:performance.now()+3000});
    assert.equal(prepared.operationClass,local.operationClass);
    const pair=await lease.commit(bytes(grant),signal);
    assert.equal(sends,2);assert.equal(pair.state,'admin-client-verified');
    assert.equal(pair.serviceConfirmed,false);assert.equal(pair.deviceKeyVerified,false);
    const decoded=api.decodeUnverifiedAdminTaskResult(pair.exactResult,prepared.challenge).result;
    // Inspect the projection for contract compatibility only. Never publish
    // this fixture as a completed Gateway operation or a verified user action.
    if (request.operation==='list') {
      const page=api.localListPage(decoded);
      assert.equal(page.count,1);assert.deepEqual(page.records[0].definition,requests[1].request.definition);
    } else {
      const response=api.localTaskResponse(decoded,'local-only',request);
      if (request.index===0)assert.deepEqual(response.result.record.definition,requests[1].request.definition);
    }
    const packets=counts.map(Number);
    assert.equal(packets.length,4);
    assert.ok(packets.every(v=>Number.isSafeInteger(v)&&v>0));
    // The negotiated large-packet path needs no inter-fragment waits for
    // these fixtures. Replies still have separate Result and Proof records.
    if (limit===244) assert.deepEqual(packets,[1,1,1,2]);
    else assert.ok(packets.every(v=>v>1));
    packetCounts.push([local.operationClass,...packets]);
  }
  holder.close();
  console.log(JSON.stringify({packet:limit,tagPrepareChallengeCommitReplies:packetCounts}));
}
(async()=>{for(const limit of [20,244])await check(limit);})().catch(e=>{console.error(e);process.exitCode=1;});
