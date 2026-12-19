// Actual archived Product/Method2/HAL fixture, read-only. No old selected main runs.
#ifndef BLINKER_TEST_PILOT_MIGRATION
#define main borrowed_legacy_list_entry_never_selected
#include "../esp32_normal_ble_tasks/runner.cpp"
#undef main
#endif
#include <vector>

static_assert(BLINKER_ENABLE_TASK_LIST==1 && BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS==1,
    "List-only typed source profile required");
static_assert(BLINKER_BLE_MAX_TX_FRAMES==1 && BLINKER_DEVICE_FRAME_SIZE==256 && BLINKER_TASK_CAPACITY==4,
    "Keep the original SMALL/TX1/four-slot graph");

struct SeededSnapshot {
 TaskSnapshotHeader header;
 std::vector<TaskSnapshotRecord> records;
};

// Explicit synthetic storage seed before the one real Product exists. Use the
// actual access/instance stores, root digest and snapshot codec, not a List model.
static SeededSnapshot seedSnapshot(bool full, bool compact = false) {
 seed();
 Esp32NvsAtomicBlobStore instanceBlob{{"instance"}},accessBlob{{"bl_v2_access"}};
 DeviceInstanceIdStore instanceStore(instanceBlob);PlatformHardwareRandom random;DeviceInstanceId instance;
 CHECK(instanceStore.loadOrCreate(random,instance));
 DeviceAccessStore access(accessBlob);auto admin=credential();TaskRootSources roots;
 roots.deviceKey=&access;roots.controllers=&access;roots.adminControllerId=admin.id();roots.accessEpoch=1;
 SeededSnapshot seeded;
 memcpy(seeded.header.authority.deviceInstanceId,instance.bytes,16);
 memset(seeded.header.authority.taskScope,0x51,16);
 CHECK(taskAuthorityRootDigest(instance,roots,MutableByteSpan(seeded.header.authority.rootDigest,32)));
 if(full){
  seeded.header.tableRevision=UINT32_MAX;seeded.header.nextTaskId=UINT32_MAX;
  if (compact) { seeded.header.tableRevision = 4U; seeded.header.nextTaskId = 5U; }
  seeded.header.requestId[0]=0x41;seeded.header.requestDigest[0]=0x42;
  for(uint32_t i=0;i<4;++i){
   TaskSnapshotRecord r;r.taskId=UINT32_MAX-4U+i;r.definitionRevision=UINT32_MAX;
   r.startSequence=UINT32_MAX;r.progress=TaskProgress::Completed;
   r.enabled=false;r.timing.durationMillis=0x7fffffffU;
   r.keyLength=5;memcpy(r.key,"power",5);r.valueType=ValueType::Boolean;
   r.valueLength=1;r.value[0]=i%2?0xf5:0xf4;
   if (compact) {
    r.taskId = i + 1U; r.definitionRevision = 1U; r.startSequence = 0U;
    r.progress = TaskProgress::None; r.enabled = true; r.timing.durationMillis = 1000U;
   }
   CHECK(TaskSnapshotCodec::validateRecord(r,seeded.header,i?seeded.records.back().taskId:0U));
   seeded.records.push_back(r);
  }
 }
 std::vector<uint8_t> bytes(TaskSnapshotCodec::encodedSize(seeded.records.size()));size_t written=0;
 CHECK(TaskSnapshotCodec::encode(seeded.header,seeded.records.empty()?nullptr:seeded.records.data(),
  seeded.records.size(),MutableByteSpan(bytes.data(),bytes.size()),written));CHECK(written==bytes.size());
 TaskSnapshotHeader decoded;TaskSnapshotRecord records[4];size_t count=0;
 CHECK(TaskSnapshotCodec::decode(ByteView(bytes.data(),bytes.size()),decoded,records,4,count));
 CHECK(count==seeded.records.size()&&decoded.tableRevision==seeded.header.tableRevision);
 // This is an owned synthetic input seed, not a production Store write during reads.
 hw::blobs["bl_v2_tasks"]=bytes;
 return seeded;
}

static bool exactRecord(const TaskSnapshotRecord& a,const TaskSnapshotRecord& b){
 return a.taskId==b.taskId&&a.definitionRevision==b.definitionRevision&&a.consumedUtcMillis==b.consumedUtcMillis
  &&a.startSequence==b.startSequence&&a.progress==b.progress&&a.enabled==b.enabled
  &&a.timing.kind==b.timing.kind&&a.timing.utcMillis==b.timing.utcMillis
  &&a.timing.durationMillis==b.timing.durationMillis&&a.timing.minuteOfDay==b.timing.minuteOfDay
  &&a.timing.utcOffsetMinutes==b.timing.utcOffsetMinutes&&a.timing.weekdays==b.timing.weekdays
  &&a.keyLength==b.keyLength&&a.valueLength==b.valueLength&&a.valueType==b.valueType
  &&constantTimeEqual(ByteView(a.key,a.keyLength),ByteView(b.key,b.keyLength))
  &&constantTimeEqual(ByteView(a.value,a.valueLength),ByteView(b.value,b.valueLength));
}

struct ListFixture:Fixture {
 using Fixture::Fixture;
 uint8_t nextRequest=0x60;
 size_t verifiedMacPairs=0;
 std::vector<std::vector<uint8_t>> consumedNonces;
 void negotiate(){
  CHECK(!(hello(bbp2::FeatureAuthentication)&((1UL<<25)|(1UL<<27)|(1UL<<28))));authenticate();
  const auto features=hello(bbp2::FeatureAuthentication|(1UL<<25)|(1UL<<27)|(1UL<<28),true);
  CHECK((features&((1UL<<25)|(1UL<<27)|(1UL<<28)))==((1UL<<25)|(1UL<<27)|(1UL<<28)));
  CHECK(expectProof&&!(features&(1UL<<26)));
 }
 TaskManagementChallenge readPrepare(TaskReadPrepare& request){
  CHECK(nextRequest!=0xff);request.requestId[0]=nextRequest++;
  uint8_t bytes[kTaskReadPrepareMaxSize];ByteView body;
  CHECK(encodeTaskReadPrepare(request,MutableByteSpan(bytes,sizeof(bytes)),body));
  auto challenge=prepare(TaskWireOperation::Read,body);
  CHECK(constantTimeEqual(ByteView(challenge.requestId,16),ByteView(request.requestId,16)));
  uint8_t digest[32];CHECK(taskReadPrepareDigest(request,ByteView(challenge.authority.rootDigest,32),MutableByteSpan(digest,32)));
  CHECK(constantTimeEqual(ByteView(digest,32),ByteView(challenge.operationDigest,32)));
  for(const auto& n:consumedNonces)CHECK(!constantTimeEqual(ByteView(n.data(),n.size()),ByteView(challenge.nonce,16)));
  consumedNonces.emplace_back(challenge.nonce,challenge.nonce+16);
  return challenge;
 }
 std::vector<uint8_t> typedGrant(const TaskManagementChallenge& c,TaskGrantOperationTag tag,uint32_t floor=0){
  TypedTaskManagementGrant g;g.binding={ByteView(c.authority.deviceInstanceId,16),ByteView(c.authority.taskScope,16),
   ByteView(c.nonce,16),ByteView(c.requestId,16),ByteView(c.operationDigest,32)};
  g.operationTag=tag;g.replayFloor=floor;g.serverKeyId=1;g.signatureAlgorithm=ServerSignatureAlgorithm::EcdsaP256Sha256Raw;
  uint8_t signature[64]={};signature[31]=signature[63]=1;g.signature=ByteView(signature,64);
  CHECK(typedTaskManagementGrantDigest(g,MutableByteSpan(hw::expectedGrantDigest,32)));
  uint8_t bytes[kTypedTaskManagementGrantMaxSize];ByteView encoded;
  CHECK(encodeTypedTaskManagementGrant(g,MutableByteSpan(bytes,sizeof(bytes)),encoded));
  TypedTaskManagementGrant decoded;CHECK(decodeTypedTaskManagementGrant(encoded,decoded));
  CHECK(decoded.operationTag==tag&&decoded.replayFloor==floor);
  return {encoded.data,encoded.data+encoded.size};
 }
 TaskManagementResult commitTyped(const TaskManagementChallenge& c,TaskGrantOperationTag tag,uint32_t floor=0){
  auto grant=typedGrant(c,tag,floor);taskRequest(TaskWireOperation::Commit,ByteView(grant.data(),grant.size()));
  // Actual inherited result() verifies Admin HMAC and separate 0x3D DeviceKey HMAC.
  auto out=result(c);CHECK(decodedFrames.size()==2);++verifiedMacPairs;return out;
 }
 TaskManagementResult read(TaskReadPrepare request,TaskGrantOperationTag tag){
  hw::now+=6000;auto c=readPrepare(request);return commitTyped(c,tag);
 }
 void directoryClosure(const SeededSnapshot& seeded){
  TaskReadPrepare meta;meta.catalog=true;
  const auto catalog=read(meta,TaskGrantOperationTag::Catalog);
  CHECK(catalog.kind==TaskManagementResultKind::Catalog&&catalog.catalog.capacity==4&&catalog.catalog.total==1);
  CHECK(catalog.tableRevision==seeded.header.tableRevision&&catalog.count==seeded.records.size());
  TaskReadPrepare page;page.catalog=true;page.index=0;memcpy(page.catalogFingerprint,catalog.catalog.fingerprint,32);
  const auto target=read(page,TaskGrantOperationTag::Target);
  CHECK(target.kind==TaskManagementResultKind::Target&&target.index==0&&target.catalog.total==1&&target.catalog.capacity==4);
  CHECK(target.catalog.keyLength==5&&memcmp(target.catalog.key,"power",5)==0&&target.catalog.valueType==ValueType::Boolean);
  CHECK(constantTimeEqual(ByteView(target.catalog.fingerprint,32),ByteView(catalog.catalog.fingerprint,32)));
  CHECK(target.tableRevision==catalog.tableRevision&&target.count==catalog.count);
  // Independent reconstruction of the complete fixed one-target directory.
  uint8_t transcript[96],hash[32];cbor::Writer w(MutableByteSpan(transcript,sizeof(transcript)));
  CHECK(w.beginArray(3));CHECK(w.writeText(StringView("blinker.task-targets.v1")));CHECK(w.writeUnsigned(4));
  CHECK(w.beginArray(1));CHECK(w.beginArray(2));CHECK(w.writeText(StringView("power")));
  CHECK(w.writeUnsigned(static_cast<uint8_t>(ValueType::Boolean)));Sha256 sha;CHECK(sha.update(w.view()));CHECK(sha.finish(MutableByteSpan(hash,32)));
  CHECK(constantTimeEqual(ByteView(hash,32),ByteView(catalog.catalog.fingerprint,32)));
  for(const auto& r:seeded.records)CHECK(r.keyLength==target.catalog.keyLength&&r.valueType==target.catalog.valueType
   &&constantTimeEqual(ByteView(r.key,r.keyLength),ByteView(target.catalog.key,target.catalog.keyLength)));
 }
};

static size_t collect(ListFixture& f,const SeededSnapshot& seeded,bool stale){
 uint8_t snapshot[16]={};size_t offset=0,pages=0;std::vector<TaskSnapshotRecord> assembled;
 do{
  TaskReadPrepare request;request.list=true;request.index=static_cast<uint32_t>(offset);
  if(offset){request.expectedRevision=seeded.header.tableRevision;memcpy(request.snapshotId,snapshot,16);}
  hw::now+=300;auto challenge=f.readPrepare(request);
  const auto result=f.commitTyped(challenge,TaskGrantOperationTag::List);++pages;
  CHECK(result.kind==TaskManagementResultKind::List&&result.tableRevision==seeded.header.tableRevision
   &&result.count==seeded.records.size()&&result.list.offset==offset&&result.list.recordsLength>0&&result.list.recordsLength<=121);
  if(!offset)memcpy(snapshot,challenge.nonce,16);
  CHECK(constantTimeEqual(ByteView(result.list.snapshotId,16),ByteView(snapshot,16)));
  cbor::Reader reader(ByteView(result.list.records,result.list.recordsLength));size_t rows=0;CHECK(reader.readArraySize(rows));
  CHECK(rows<=seeded.records.size()-offset&&(!seeded.records.size()||rows>0));
  for(size_t i=0;i<rows;++i){TaskSnapshotRecord record;CHECK(taskListRecordAt(result.list,i,record));
   CHECK(exactRecord(record,seeded.records[offset+i]));
   CHECK(assembled.empty()||record.taskId>assembled.back().taskId);assembled.push_back(record);}
  offset+=rows;CHECK(pages<=4);
  if(stale){
   CHECK(pages==1&&offset>0&&offset<seeded.records.size());
   TaskReadPrepare wrong;wrong.list=true;wrong.index=static_cast<uint32_t>(offset);
   wrong.expectedRevision=seeded.header.tableRevision-1;memcpy(wrong.snapshotId,snapshot,16);
   hw::now+=300;const auto c=f.readPrepare(wrong);auto grant=f.typedGrant(c,TaskGrantOperationTag::List);
   const auto calls=hw::signatureCalls;f.taskRequest(TaskWireOperation::Commit,ByteView(grant.data(),grant.size()));
   // Real proof-enabled transport suppresses BOTH outputs on failed Commit;
   // it does not manufacture a signed success or a generic Failure frame.
   CHECK(hw::signatureCalls==calls+1);CHECK(!f.hasTaskReply());
   return pages;
  }
 }while(offset<seeded.records.size());
 CHECK(assembled.size()==seeded.records.size());
 if(seeded.records.size())CHECK(pages>=2);else CHECK(pages==1&&offset==0);
 return pages;
}

// Cloud v1 and typed BLE share the product's only adapter, session and store.
// The host HAL supplies a synthetic signature verifier. Check the actual device
// HMAC and the encoded page without exposing any grant or key in test output.
static void cloudList(bool compact) {
    const auto seeded = seedSnapshot(true, compact);
    const auto before = hw::blobs;
    const auto writes = hw::writes;
    const auto clears = hw::clears;
    Fixture f;
    auto& adapter = f.native.extension().adminBleTaskAdapter();
    TaskCommandSource source;
    source.transport = 201;
    source.session = 77;
    source.generation = 1;
    source.role = TaskResultKey::DeviceKey;
    uint8_t key[32];
    for (size_t i = 0; i < sizeof(key); ++i) key[i] = static_cast<uint8_t>(i + 1U);
    uint8_t requestId = 0x60;
    size_t largest = 0;
    auto read = [&](TaskReadPrepare request, uint8_t* firstNonce) {
        hw::now += 300U;
        request.requestId[0] = requestId++;
        uint8_t raw[kTaskReadPrepareMaxSize], output[kTaskManagementResultMaxSize];
        ByteView body, response;
        CHECK(encodeTaskReadPrepare(request, MutableByteSpan(raw, sizeof(raw)), body));
        CHECK(adapter.receive(source, TaskCommand::Read, body, MutableByteSpan(output, sizeof(output)), response));
        TaskManagementChallenge challenge;
        CHECK(decodeTaskManagementChallenge(response, challenge));
        CHECK(challenge.authority == seeded.header.authority);
        CHECK(constantTimeEqual(ByteView(challenge.requestId, 16), ByteView(request.requestId, 16)));
        uint8_t digest[32];
        CHECK(taskReadPrepareDigest(request, ByteView(challenge.authority.rootDigest, 32), MutableByteSpan(digest, 32)));
        CHECK(constantTimeEqual(ByteView(challenge.operationDigest, 32), ByteView(digest, 32)));
        if (firstNonce) memcpy(firstNonce, challenge.nonce, 16);
        const auto grant = f.grant(challenge);
        CHECK(adapter.receive(source, TaskCommand::Commit, ByteView(grant.data(), grant.size()),
                              MutableByteSpan(output, sizeof(output)), response));
        CHECK(response.size <= 197U);
        if (response.size > largest) largest = response.size;
        TaskManagementResult result;
        CHECK(verifyTaskManagementResult(response, challenge, TaskResultKey::DeviceKey, ByteView(key, 32), result));
        CHECK(result.tableRevision == seeded.header.tableRevision && result.count == seeded.records.size());
        return result;
    };
    TaskReadPrepare header;
    header.catalog = true;
    const auto catalog = read(header, nullptr);
    CHECK(catalog.kind == TaskManagementResultKind::Catalog && catalog.catalog.capacity == 4 && catalog.catalog.total == 1);
    header.index = 0;
    memcpy(header.catalogFingerprint, catalog.catalog.fingerprint, 32);
    const auto target = read(header, nullptr);
    CHECK(target.kind == TaskManagementResultKind::Target && target.index == 0);
    CHECK(constantTimeEqual(ByteView(target.catalog.fingerprint, 32), ByteView(catalog.catalog.fingerprint, 32)));
    CHECK(target.catalog.keyLength == 5 && memcmp(target.catalog.key, "power", 5) == 0);
    CHECK(target.catalog.valueType == ValueType::Boolean);
    size_t offset = 0, pages = 0;
    uint8_t nonce[16] = {};
    while (offset < seeded.records.size()) {
        TaskReadPrepare page;
        page.list = true;
        page.index = static_cast<uint32_t>(offset);
        if (offset) {
            page.expectedRevision = catalog.tableRevision;
            memcpy(page.snapshotId, nonce, 16);
        }
        const auto result = read(page, offset ? nullptr : nonce);
        CHECK(result.kind == TaskManagementResultKind::List && result.list.offset == offset);
        CHECK(constantTimeEqual(ByteView(result.list.snapshotId, 16), ByteView(nonce, 16)));
        cbor::Reader reader(ByteView(result.list.records, result.list.recordsLength));
        size_t rows = 0;
        CHECK(reader.readArraySize(rows) && rows && rows <= seeded.records.size() - offset);
        for (size_t i = 0; i < rows; ++i) {
            TaskSnapshotRecord item;
            CHECK(taskListRecordAt(result.list, i, item));
            CHECK(exactRecord(item, seeded.records[offset + i]));
        }
        offset += rows;
        ++pages;
    }
    CHECK(compact ? pages == 1 : pages > 1);
    CHECK(hw::blobs == before && hw::writes == writes && hw::clears == clears);
    std::cout << "Cloud DeviceKey v1 records=" << offset << " pages=" << pages
              << " largestResultBytes=" << largest << " storeUnchanged=true\n";
}

#ifndef BLINKER_TEST_PILOT_MIGRATION
// The HAL normally fails every HTTP connect immediately. Make its second
// attempt cost one slow synchronous connect while the proof pair is in flight.
static void cloudDuringCommit(bool write) {
    seedSnapshot(!write);
    const auto before = hw::blobs;
    ListFixture f;
    f.negotiate();
    if (write) {
        hw::now += 60000; // Pass the engine's cold start write guard.
        f.poll(2);
    }
    TaskReadPrepare read;
    read.catalog = true;
    auto c = write ? f.createPrepare() : f.readPrepare(read);
    const auto writes = hw::writes;
    const auto signatures = hw::signatureCalls;
    unsigned calls = 0, framesAtDial = 0;
    hw::onCloudConnect = [&] {
        ++calls;
        for (const auto& p : hw::packets) {
            ble::FragmentView fragment;
            CHECK(ble::parseFragment(ByteView(p.data(), p.size()), fragment));
            if (fragment.header.flags & ble::FragmentFlagEnd) ++framesAtDial;
        }
        std::cerr << "native connect while completed frames=" << framesAtDial << "\n";
        hw::now += 3100;
    };
    hw::now += write ? 2100 : 1100; // A real control-plane retry is now due.
    f.poll(); // Schedule PhaseConnect. The next poll receives Commit.
    CHECK(!calls);
    auto response = f.commitTyped(c, write ? TaskGrantOperationTag::Create : TaskGrantOperationTag::Catalog);
 if (!write) {
  // A Catalog alone is indistinguishable from the start of a snapshot.
  // Never hold a lone Catalog beyond the existing Commit reply budget.
  CHECK(!calls);
  hw::now += 999;
  f.poll(2);
  CHECK(!calls);
  ++hw::now;
 }
    f.poll(2);
    hw::onCloudConnect = nullptr;
    CHECK(calls == 1 && framesAtDial == 2 && f.verifiedMacPairs == 1);
    CHECK(hw::signatureCalls == signatures + 1);
    if (write) {
        CHECK(response.kind == TaskManagementResultKind::Mutation && response.tableRevision == 1);
        CHECK(!response.mutation.replayed && hw::writes == writes + 1);
    } else {
        CHECK(response.kind == TaskManagementResultKind::Catalog && hw::blobs == before);
    }
}

// A phone snapshot needs Catalog, optional Target reads, and at least one
// List page. A dial between any two verified replies can lose the entire
// operation even when no individual frame is interrupted.
static void cloudDuringSnapshot(const std::string& name) {
 const bool empty = name == "snapshot-empty";
 const bool compact = name == "snapshot-compact";
 const auto seeded = seedSnapshot(!empty, compact);
 ListFixture f;
 f.negotiate();
 const auto before = hw::blobs;
 const auto writes = hw::writes;
 TaskReadPrepare header;
 header.catalog = true;
 auto first = f.readPrepare(header);
 const uint32_t began = hw::now;
 unsigned calls = 0, framesAtDial = 0;
 uint32_t elapsedAtDial = 0;
 struct ResetHook { ~ResetHook() { hw::onCloudConnect = nullptr; } } resetHook;
 hw::onCloudConnect = [&] {
  ++calls;
  elapsedAtDial = hw::now - began;
  for (const auto& p : hw::packets) {
   ble::FragmentView fragment;
   CHECK(ble::parseFragment(ByteView(p.data(), p.size()), fragment));
   if (fragment.header.flags & ble::FragmentFlagEnd) ++framesAtDial;
  }
  hw::now += 3100;
  std::cerr << "blocking dial: prior pairs=" << f.verifiedMacPairs << " elapsed after dial=" << hw::now - began << "\n";
 };
 hw::now += 1100;
 f.poll(); // HTTP retry due; no automatic clock advancement in the fixture.
 CHECK(!calls);
 const auto catalog = f.commitTyped(first, TaskGrantOperationTag::Catalog);
 CHECK(catalog.kind == TaskManagementResultKind::Catalog && catalog.count == seeded.records.size());
 CHECK(hw::now - began < 3000 && !calls);
 if (name == "snapshot-disconnect") {
  CHECK(Esp32NimBleLink::instance->disconnectSession(91));
  f.poll(2);
  CHECK(calls == 1 && elapsedAtDial == 1100);
  return;
 }
 if (name == "snapshot-limit") {
  // More successful Catalog exchanges may fill gaps but never move the
  // original dial deadline. readPrepare advances this clock by 300 ms.
  for (unsigned i=0; i<9; ++i) {
   const auto repeated = f.commitTyped(f.readPrepare(header), TaskGrantOperationTag::Catalog);
   CHECK(!calls && repeated.kind == TaskManagementResultKind::Catalog);
  }
  hw::now += 299;
  f.poll(2);
  CHECK(!calls);
  ++hw::now;
  f.poll(2);
  CHECK(calls == 1 && elapsedAtDial == 1100 + 3000);
  return;
 }
 if (name == "snapshot-error") {
  TaskReadPrepare target;
  target.catalog = true;
  target.index = 0;
  memcpy(target.catalogFingerprint, catalog.catalog.fingerprint, 32);
  target.catalogFingerprint[0] ^= 1;
  const auto grant = f.typedGrant(f.readPrepare(target), TaskGrantOperationTag::Target);
  CHECK(!calls);
  f.taskRequest(TaskWireOperation::Commit, ByteView(grant.data(), grant.size()));
  CHECK(!f.hasTaskReply() && calls == 1 && elapsedAtDial == 1400 && hw::blobs == before);
  return;
 }
 if (name == "snapshot-metadata") {
  TaskReadPrepare meta;
  const auto result = f.commitTyped(f.readPrepare(meta), TaskGrantOperationTag::Metadata);
  CHECK(result.kind == TaskManagementResultKind::Metadata);
  CHECK(calls == 1 && elapsedAtDial == 1400 && framesAtDial == 2);
  return;
 }
 if (!compact) {
  TaskReadPrepare target;
  target.catalog = true;
  target.index = 0;
  memcpy(target.catalogFingerprint, catalog.catalog.fingerprint, 32);
  const auto item = f.commitTyped(f.readPrepare(target), TaskGrantOperationTag::Target);
  CHECK(item.kind == TaskManagementResultKind::Target && item.index == 0);
  CHECK(hw::now - began < 3000 && !calls);
 }
 uint8_t snapshot[16] = {};
 size_t offset = 0, pages = 0;
 do {
  TaskReadPrepare page;
  page.list = true;
  page.index = static_cast<uint32_t>(offset);
  if (offset) {
   page.expectedRevision = catalog.tableRevision;
   memcpy(page.snapshotId, snapshot, sizeof(snapshot));
  }
  const auto challenge = f.readPrepare(page);
  CHECK(!calls);
  const auto result = f.commitTyped(challenge, TaskGrantOperationTag::List);
  CHECK(result.kind == TaskManagementResultKind::List && result.list.offset == offset);
  if (!offset) memcpy(snapshot, challenge.nonce, sizeof(snapshot));
  CHECK(constantTimeEqual(ByteView(result.list.snapshotId,16), ByteView(snapshot,16)));
  cbor::Reader reader(ByteView(result.list.records, result.list.recordsLength));
  size_t rows = 0;
  CHECK(reader.readArraySize(rows) && (rows || empty) && rows <= seeded.records.size() - offset);
  for (size_t i = 0; i < rows; ++i) {
   TaskSnapshotRecord item;
   CHECK(taskListRecordAt(result.list, i, item) && exactRecord(item, seeded.records[offset + i]));
  }
  offset += rows;
  ++pages;
  if (offset < seeded.records.size()) CHECK(hw::now - began < 3000 && !calls);
 } while (offset < seeded.records.size());
 CHECK((empty || compact) ? pages == 1 : pages > 1);
 // Once the final pair has left TX1, the synchronous dial can start at once.
 f.poll(2);
 CHECK(calls == 1 && framesAtDial == 2 && elapsedAtDial < 3000);
 CHECK(hw::writes == writes && hw::blobs == before && f.verifiedMacPairs == pages + (compact ? 1 : 2));
 std::cout << name << " pages=" << pages << " releasedAt=" << elapsedAtDial << "\n";
}

// A GATT write can complete in a later product poll. While only the first
// ATT20 fragment has arrived, there is no decoded Task request yet.
static void cloudDuringFirstFragment(const std::string& name) {
    const bool write = name == "partial-create";
    const bool complete = write || name == "partial-read";
    const bool guest = name == "partial-guest";
    const bool plain = guest || name == "partial-plain";
    const bool limit = name == "partial-limit";
    seedSnapshot(!write);
    ListFixture f;
    if (!guest) f.negotiate();
    if (write) {
        hw::now += 60000;
        f.poll(2);
    }
    const auto writes = hw::writes;
    const auto signatures = hw::signatureCalls;
    unsigned calls = 0;
    bool partial = false;
    struct ResetHook { ~ResetHook() { hw::onCloudConnect = nullptr; } } resetHook;
    hw::onCloudConnect = [&] {
        ++calls;
        std::cerr << "cloud dial while incomplete=" << partial << "\n";
        hw::now += 3100;
    };
    hw::now += write ? 2100 : 1100;
    f.poll(); // Schedule the HTTP dial on the next product poll.
    CHECK(!calls);
    auto& link = *Esp32NimBleLink::instance;
    unsigned interrupted = 0;
    link.continueAfterFirstFragment = [&] {
        ++interrupted;
        partial = true;
        f.poll();
        partial = false;
        CHECK(calls == (plain ? 1U : 0U));
        return complete;
    };
    TaskReadPrepare read;
    read.catalog = true;
    if (complete) {
        auto challenge = write ? f.createPrepare() : f.readPrepare(read);
        link.continueAfterFirstFragment = nullptr;
        CHECK(!calls);
        auto result = f.commitTyped(challenge, write ? TaskGrantOperationTag::Create : TaskGrantOperationTag::Catalog);
        CHECK(result.kind == (write ? TaskManagementResultKind::Mutation : TaskManagementResultKind::Catalog));
        CHECK(f.verifiedMacPairs == 1 && hw::signatureCalls == signatures + 1);
        CHECK(hw::writes == writes + (write ? 1U : 0U));
  if (!write) {
   CHECK(!calls);
   hw::now += 1000; // No following snapshot page.
  }
    } else {
        if (plain) f.sendHello(bbp2::FeatureAuthentication, false);
        else {
            read.requestId[0] = 0x68;
            uint8_t bytes[kTaskReadPrepareMaxSize];
            ByteView body;
            CHECK(encodeTaskReadPrepare(read, MutableByteSpan(bytes, sizeof(bytes)), body));
            f.taskRequest(TaskWireOperation::Read, body);
            if (limit) {
                // A fresh partial record may replace an unfinished one. It
                // must not reset the cloud dial's original three-second cap.
                hw::now += 1500;
                f.taskRequest(TaskWireOperation::Read, body);
                hw::now += 1499;
                f.poll();
                CHECK(!calls);
                ++hw::now;
            }
        }
        link.continueAfterFirstFragment = nullptr;
        if (name == "partial-disconnect") CHECK(link.disconnectSession(91));
        if (name == "partial-timeout") {
            hw::now += 1999;
            f.poll();
            CHECK(!calls);
            ++hw::now;
        }
        CHECK(hw::writes == writes && hw::signatureCalls == signatures);
    }
    f.poll(2);
    CHECK(interrupted == (limit ? 2U : 1U) && calls == 1);
}

static void abandonedPrepare(bool disconnected) {
    seedSnapshot(true);
    ListFixture f;
    f.negotiate();
    TaskReadPrepare read;
    read.catalog = true;
    f.readPrepare(read);
    unsigned calls = 0;
    hw::onCloudConnect = [&] { ++calls; };
    hw::now += 1100;
    f.poll(4);
    CHECK(!calls);
    if (disconnected) {
        CHECK(Esp32NimBleLink::instance->disconnectSession(91));
    } else {
        hw::now += 1899;
        f.poll(2);
        CHECK(!calls);
        hw::now += 1;
    }
    f.poll(2);
    CHECK(calls == 1);
    hw::onCloudConnect = nullptr;
}

static void boundedDial() {
    ArduinoClock clock;
    FixtureNetworkClient net;
    bool pending = true;
    auto hold = [](const void* p) { return *static_cast<const bool*>(p); };
    ArduinoClientHttpAdapter<FixtureNetworkClient> http(net, HttpSecurity::Tls, clock);
    http.setConnectGate(hold, &pending);
    unsigned calls = 0;
    hw::onCloudConnect = [&] { ++calls; };
    uint8_t buffer[128];
    HttpRequest request;
    request.host = StringView("synthetic");
    request.port = 443;
    request.target = StringView("/session");
    request.responseBuffer = MutableByteSpan(buffer, sizeof(buffer));
    request.timeoutMillis = 500;
    CHECK(http.start(request));
    http.poll(100);
    CHECK(http.state() == HttpClientState::InProgress && calls == 0);
    hw::now += 500;
    http.poll(100);
    CHECK(http.state() == HttpClientState::Failed && calls == 0);
    pending = false;
    CHECK(http.start(request));
    http.poll(100);
    CHECK(calls == 1);
    hw::onCloudConnect = nullptr;

    PubSubClient socket(net);
    PubSubClientAdapter<> adapter(socket, MqttSecurity::Tls, 512, 1);
    MqttFrameTransportConfig config;
    config.maxFrameSize = 256;
    MqttFrameTransport mqtt(adapter, clock, config);
    mqtt.setConnectGate(hold, &pending);
    SessionCredentials credentials;
    credentials.broker = BrokerKind::Blinker;
    credentials.host = StringView("synthetic");
    credentials.port = 8883;
    credentials.security = MqttSecurity::Tls;
    credentials.clientId = credentials.username = credentials.password = StringView("fixture");
    credentials.publishTopic = StringView("up");
    credentials.subscribeTopic = StringView("down");
    CHECK(mqtt.configure(credentials) && mqtt.start());
    hw::now = UINT32_MAX - 1100;
    pending = true;
    mqtt.poll(100);
    CHECK(!socket.connectCalls && mqtt.state() == TransportState::Starting);
    hw::now += 2999;
    mqtt.poll(100);
    CHECK(!socket.connectCalls);
    ++hw::now;
    mqtt.poll(100);
    CHECK(socket.connectCalls == 1 && mqtt.state() == TransportState::Online);
    const auto polls = socket.loopCalls;
    mqtt.poll(100);
    CHECK(socket.loopCalls == polls + 1 && socket.connectedValue);
    socket.connectedValue = false;
    mqtt.poll(100);
    CHECK(mqtt.state() == TransportState::Backoff);
    hw::now += config.reconnectDelayMillis;
    mqtt.poll(100);
    CHECK(socket.connectCalls == 1);
    pending = false;
    mqtt.poll(100);
    CHECK(socket.connectCalls == 2 && mqtt.state() == TransportState::Online);
    // Suspension cannot hide lost credentials or retry a terminal rejection.
    pending = true;
    mqtt.setNetworkAvailable(false);
    mqtt.poll(100);
    CHECK(!socket.connectedValue && socket.connectCalls == 2);
    mqtt.setNetworkAvailable(true);
    mqtt.poll(100);
    CHECK(socket.connectCalls == 2);
    socket.connectResult = false;
    socket.stateValue = MQTT_CONNECT_UNAUTHORIZED;
    pending = false;
    mqtt.poll(100);
    CHECK(mqtt.state() == TransportState::Error && mqtt.lastError() == ErrorCode::AuthenticationRequired);
    hw::now += config.reconnectDelayMillis;
    mqtt.poll(100);
    CHECK(socket.connectCalls == 3);
    mqtt.stop();
}

int main(int argc,char** argv){try{
 CHECK(argc==2);const std::string selected=argv[1];
 if (selected.rfind("snapshot-",0)==0) { cloudDuringSnapshot(selected); return 0; }
 if (selected.rfind("partial-", 0) == 0) { cloudDuringFirstFragment(selected); return 0; }
 if (selected=="abandoned-prepare" || selected=="disconnected-prepare") {
  abandonedPrepare(selected=="disconnected-prepare");
  return 0;
 }
 if (selected=="bounded-dial") { boundedDial(); return 0; }
 if (selected=="cloud-during-commit" || selected=="cloud-during-write") {
  cloudDuringCommit(selected=="cloud-during-write");
  return 0;
 }
 if (selected=="cloud-compact" || selected=="cloud-multipage") {
  cloudList(selected=="cloud-compact");
  return 0;
 }
 CHECK(selected=="empty"||selected=="multipage"||selected=="stale-revision");
 const auto seeded=seedSnapshot(selected!="empty");const auto before=hw::blobs;const auto writes=hw::writes;const auto clears=hw::clears;
 ListFixture f;f.negotiate();const auto signatures=hw::signatureCalls;
 CHECK(hw::blobs==before&&hw::writes==writes&&hw::clears==clears);
 f.directoryClosure(seeded);const auto pages=collect(f,seeded,selected=="stale-revision");
 CHECK(hw::blobs==before&&hw::writes==writes&&hw::clears==clears);
 CHECK(f.verifiedMacPairs==2+pages);
 CHECK(hw::signatureCalls==signatures+static_cast<int>(2+pages+(selected=="stale-revision"?1:0)));
 std::cout<<"{\"scenario\":\""<<selected<<"\",\"pages\":"<<pages
  <<",\"records\":"<<seeded.records.size()<<",\"typedTag\":12,\"storeUnchanged\":true,\"successfulReadMacPairs\":"<<f.verifiedMacPairs
  <<",\"staleCommitProducedNoTaskFrame\":"<<(selected=="stale-revision"?"true":"false")<<",\"phoneAcceptance\":false}\n";
 return 0;
}catch(const std::exception& error){std::cerr<<"LIST_SELECTED_FAILED "<<error.what()<<"\n";return 1;}}
#endif
