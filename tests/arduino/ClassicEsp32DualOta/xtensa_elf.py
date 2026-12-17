"""Read linked Xtensa functions without executing tools or trusting a link map."""
import hashlib
import struct


def functions(elf):
    """Only named, nonempty STT_FUNC definitions in allocated executable bytes."""
    if len(elf) < 52 or elf[:7] != b"\x7fELF\x01\x01\x01" or struct.unpack_from(
            "<HHI", elf, 16) != (2, 94, 1):  # ELF32 LE, ET_EXEC, EM_XTENSA
        raise ValueError("Expected a linked Xtensa ELF32")
    offset, = struct.unpack_from("<I", elf, 32)
    size, count = struct.unpack_from("<HH", elf, 46)
    if size != 40 or offset < 52 or offset + count * size > len(elf):
        raise ValueError("Invalid ELF section table")
    sections = [struct.unpack_from("<10I", elf, offset + i * size) for i in range(count)]
    tables = [s for s in sections if s[1] == 2]  # SHT_SYMTAB
    if len(tables) != 1:
        raise ValueError("Expected one static symbol table")
    _, _, _, _, start, table_size, link, _, _, stride = tables[0]
    if (stride != 16 or table_size % stride or start + table_size > len(elf) or
            not 0 < link < count or sections[link][1] != 3):
        raise ValueError("Invalid ELF symbol table")
    base, total = sections[link][4:6]
    if not total or base + total > len(elf) or elf[base + total - 1] != 0:
        raise ValueError("Invalid ELF string table")
    names = set()
    for pos in range(start, start + table_size, stride):
        name, address, length, info, _, index = struct.unpack_from("<IIIBBH", elf, pos)
        if info & 15 != 2 or not length or not 0 < index < count:
            continue
        kind, flags, addr, at, span = sections[index][1:6]
        # Exclude data, NOBITS, undefined/absolute references and debug records.
        if (kind != 1 or flags & 6 != 6 or at + span > len(elf) or
                not addr <= address < address + length <= addr + span):
            continue
        if name >= total:
            raise ValueError("Invalid ELF function name")
        end = elf.index(b"\0", base + name, base + total)
        names.add(elf[base + name:end].decode("ascii", errors="replace"))
    return names


def check_functions(elf, required, forbidden=()):
    """Pin exact Itanium ABI names, never partial matches against debug strings."""
    linked = functions(elf)
    if not linked.isdisjoint(forbidden):
        raise ValueError("Unexpected executable functions for selected profile")
    missing = []
    for label, choices in required.items():
        if isinstance(choices, str):
            choices = (choices,)
        if linked.isdisjoint(choices):
            missing.append(label)
    if missing:
        raise ValueError("Missing executable functions: " + ", ".join(missing))
    return {"elfSha256": hashlib.sha256(elf).hexdigest(), "executableFunctions": sorted(required)}


def task_functions(module, owner, tick):
    # The two cores typedef uint32_t differently. Require the selected Tasks4
    # lifecycle as well as the engine so a different capacity cannot substitute.
    return {
        module + "<4>::lifecycle.poll": (
            "_ZN7blinker20TaskProductLifecycleINS_11integration15official_detail"
            f"{len(module)}{module}ILj4EEENS_{len(owner)}{owner}EE4pollE{tick}"),
        "TaskEngine::begin": "_ZN7blinker10TaskEngine5beginEv",
        "TaskEngine::poll": "_ZN7blinker10TaskEngine4pollERNS_14TaskPollReportE",
        "TaskEngine::runOne": ("_ZN7blinker10TaskEngine6runOneEjNS_15TaskRuntimeSlotERKNS_15TaskObservationE"
                               f"y{tick}NS_12TaskProgressERNS_14TaskPollReportE"),
        "TaskEngine::persist": "_ZN7blinker10TaskEngine7persistERKNS_18TaskSnapshotHeaderEjRNS_15TaskObservationE",
        "TaskSnapshotStore::load": "_ZN7blinker17TaskSnapshotStore4loadERNS_18TaskSnapshotHeaderEPNS_18TaskSnapshotRecordEjRj",
        "TaskSnapshotStore::replace": "_ZN7blinker17TaskSnapshotStore7replaceERKNS_18TaskSnapshotHeaderEPKNS_18TaskSnapshotRecordEj",
    }


def signed_functions(client, tick):
    # The retained images predate the explicit BuildSequence template argument.
    prefix = "_ZN7blinker3ota6detail14SignedReceiverINS1_9EspUpdateE"
    suffixes = {"authorize": "9authorizeEv", "writeChunk": "10writeChunkEj",
                "poll": f"4pollI{len(client)}{client}EENS0_5StateERT_{tick}"}
    return {"SignedReceiver::" + name: (prefix + "E" + suffix, prefix + "NS1_13BuildSequenceEE" + suffix)
            for name, suffix in suffixes.items()}
