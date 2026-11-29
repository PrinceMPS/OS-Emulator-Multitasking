# MO2 Group Implementation Guide (CSOPESY Multitasking OS)

This guide is a step-by-step playbook for the 4 group members to implement **MO2 (Multitasking OS with Demand-Paging Memory Management)** on top of our existing **MO1** C++17 codebase.

It combines:
- The **14-task dependency graph (`#1`–`#14`)** and critical path so nobody gets blocked
- The **4-member work split (Members A, B, C, D)** mapped directly to files and methods in this repository
- Concrete **Day-1 C++ header contracts**, edge-case rules from the MO2 spec, and a **Git workflow** to avoid merge conflicts

---

## 1. Team Assignment & Mapping to Tasks `#1`–`#14`

Fill in your groupmate names in the table below before starting:

| Member | Assigned Track | Tasks Owned (`#`) | Primary Files Owned |
|---|---|---|---|
| **All 4** | Milestones & Sync | `#1` Contract, `#14` Integration | Shared header agreement, end-to-end QA, quiz demo, PPT |
| **Member A** (`Name`) | Memory + Process (Memory Core) | `#3` Memory core, `#4` Paging, `#7` Model hooks | New `src/model/MemoryManager.*`, paging & tick hooks in `src/model/Model.*` |
| **Member B** (`Name`) | Memory + Process (Instructions) | `#5` Process base, `#6` READ / WRITE | `src/model/Process.hpp`, `src/model/Process.cpp` |
| **Member C** (`Name`) | CLI Commands & Parser | `#8` `screen -s`, `#9` Parser, `#10` `screen -c`, `#12` CLI output | New `src/model/InstructionParser.*`, `src/controller/Controller.cpp`, `src/view/View.cpp`, CLI wrappers in `src/model/Model.*` |
| **Member D** (`Name`) | Config, Views & Tests | `#2` Config, `#11` Snapshot, `#13` Tests | `config.txt`, `readConfig()` & `getSnapshot()` in `src/model/Model.*`, `src/model/SystemSnapshot.hpp`, `src/view/ProcessReportView.cpp`, new `src/view/MemoryView.*`, `Makefile`, `tests/` |

> **Important note on parallel work:** Members **C** and **D** do **not** sit idle waiting for **A** and **B** to finish!
> - **Immediately after `#1 Contract`:** `#2` (D), `#3` (A), `#5` (B), and `#9` (C, which only needs `#5`'s factory declarations) all start in parallel.
> - **Judgment calls to move even faster:**
>   - `#6` (`READ`/`WRITE`) only needs `MemoryManager.hpp`'s method signatures (`isValidAddress`, `readMemory`, `writeMemory`), not `#4`'s full paging implementation. Locking `MemoryManager.hpp` in `#1` lets **B** finish `#5` + `#6` without waiting on **A**'s `.cpp` work.
>   - `#8` (`screen -s`), `#10` (`screen -c`), and `#12` (`process-smi` / `vmstat` / `screen -r`) only need `#7` / `#11` for real execution. With stub methods in `Model.hpp` / `Model.cpp` from `#1`, **C** can finish and unit-test `Controller.cpp` early, and **D** can build and test `#11`'s view renderers against dummy `SystemSnapshot` structs early.

---

## 2. Task Dependency & Critical Path Overview

```mermaid
flowchart TD
    T1["#1 Contract - All Members"]
    T2["#2 Config - Member D"]
    T3["#3 Memory Core - Member A"]
    T4["#4 Paging & Backing Store - Member A"]
    T5["#5 Process Base - Member B"]
    T6["#6 READ / WRITE - Member B"]
    T7["#7 Model Hooks - Member A"]
    T8["#8 screen -s - Member C"]
    T9["#9 InstructionParser - Member C"]
    T10["#10 screen -c - Member C"]
    T11["#11 Snapshot & Views - Member D"]
    T12["#12 CLI Output - Member C"]
    T13["#13 Tests & Makefile - Member D"]
    T14["#14 Integration & Quiz Prep - All Members"]

    T1 --> T2
    T1 --> T3
    T1 --> T5
    T3 --> T4
    T3 --> T6
    T5 --> T6
    T5 --> T9
    T2 --> T7
    T4 --> T7
    T6 --> T7
    T7 --> T8
    T7 --> T11
    T8 --> T10
    T9 --> T10
    T11 --> T12
    T10 --> T13
    T12 --> T14
    T13 --> T14
```

**Critical path:** `#1 -> #3 -> #4 -> #7 -> #8 -> #10 -> #13 -> #14`.
Keep `#3`, `#4`, and `#7` moving smoothly — any delay there delays full integration.

---

## 3. Task `#1`: Day-1 Contract (Do This First Together)

Before anyone starts coding on a separate branch, spend **30–60 minutes** agreeing on and committing the shared interface headers so everyone's code compiles against the same types from Day 1.

### 3.1 `src/model/Model.hpp` — Shared Structs & New Public Methods

Add the 4 memory config fields (`Member D`), violation struct (`Member C/B`), and new `Model` methods (`Member C/D`):

```cpp
struct Configuration {
    unsigned cpus = 4;
    std::string scheduler = "rr";
    std::uint64_t quantum = 5, batchFrequency = 1, minInstructions = 1000,
                  maxInstructions = 2000, delay = 0;
    // MO2 additions:
    std::uint64_t maxOverallMem = 16384;
    std::uint64_t memPerFrame = 256;
    std::uint64_t minMemPerProc = 256;
    std::uint64_t maxMemPerProc = 1024;
};

struct ViolationInfo {
    bool violated = false;
    std::string timestamp;   // "HH:MM:SS"
    std::string hexAddress;  // e.g. "0x1000"
};
```

New / updated `Model` public methods:

```cpp
// Updated (keep 2-arg overload only if tests still need it, or update all callers):
bool createProcess(const std::string& name, std::uint64_t memorySize, std::string& message);
bool createProcessWithInstructions(const std::string& name, std::uint64_t memorySize,
                                   std::vector<Instruction> program, std::string& message);

ViolationInfo getViolation(const std::string& name) const;
std::string processSmiReport() const;
std::string vmstatReport() const;
```

Add to `Model::Entry`:

```cpp
std::uint64_t memorySize = 0;
```

Add to `Model` private members:

```cpp
MemoryManager memoryManager_;
std::uint64_t idleTicks_ = 0;
std::uint64_t activeTicks_ = 0;
```

### 3.2 `src/model/MemoryManager.hpp` — Shared Interface (Owned by Member A)

```cpp
#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

struct PageTableEntry {
    int frameIndex = -1;
    bool valid = false;
    bool dirty = false;
};

struct FrameInfo {
    std::uint64_t processId = 0;
    std::uint32_t pageNumber = 0;
    bool occupied = false;
};

class MemoryManager {
public:
    void initialize(std::uint64_t totalMemory, std::uint64_t frameSize,
                    std::string backingStorePath = "csopesy-backing-store.txt");
    bool isInitialized() const;

    void registerProcess(std::uint64_t processId, std::uint64_t memorySize);
    void releaseProcess(std::uint64_t processId);

    // Ensures virtual page is in physical memory (handles page fault + eviction if needed).
    // Returns true if page is now resident in a valid frame.
    bool ensurePageLoaded(std::uint64_t processId, std::uint32_t pageNumber);

    bool isValidAddress(std::uint64_t processId, std::uint64_t address) const;
    std::uint16_t readMemory(std::uint64_t processId, std::uint64_t address);
    void writeMemory(std::uint64_t processId, std::uint64_t address, std::uint16_t value);

    // Stats for vmstat / SystemSnapshot
    std::uint64_t totalMemory() const;
    std::uint64_t usedMemory() const;
    std::uint64_t freeMemory() const;
    std::uint64_t frameSize() const;
    std::uint64_t pagesPagedIn() const;
    std::uint64_t pagesPagedOut() const;
};
```

### 3.3 `src/model/Process.hpp` — Shared Extensions (Owned by Member B)

```cpp
// In Instruction::Type:
enum class Type { Print, Declare, Add, Subtract, Sleep, For, Read, Write };

// New factory methods:
static Instruction read(std::string variable, std::uint64_t address);
static Instruction write(std::uint64_t address, Operand value);

// In Process::State:
enum class State { Ready, Sleeping, Finished, Violated };
```

Also expose on `Process`:
- `std::uint64_t memorySize() const`
- `const std::string& violationTimestamp() const`
- `const std::string& violationAddress() const`
- `std::vector<std::uint32_t> requiredPages(std::uint64_t frameSize) const` (returns virtual page numbers needed before stepping the next instruction — e.g., page `0` for symbol table access and/or `addr / frameSize` for `READ`/`WRITE`).

### 3.4 `src/model/SystemSnapshot.hpp` — Shared Snapshot Fields (Owned by Member D)

```cpp
struct ProcessSnapshot {
    // ... existing fields ...
    std::uint64_t id = 0;          // helpful for process-smi PID column if displayed
    std::uint64_t memoryUsage = 0; // bytes allocated to this process
};

struct SystemSnapshot {
    // ... existing fields ...
    std::uint64_t totalMemory = 0;
    std::uint64_t usedMemory = 0;
    std::uint64_t freeMemory = 0;
    std::uint64_t idleTicks = 0;
    std::uint64_t activeTicks = 0;
    std::uint64_t totalTicks = 0;
    std::uint64_t pagesPagedIn = 0;
    std::uint64_t pagesPagedOut = 0;
};
```

---

## 4. Detailed Step-by-Step Implementation per Member

### Member A — Tasks `#3`, `#4`, `#7` (`MemoryManager` + `Model` Hooks)

#### Task `#3`: Memory Core (`src/model/MemoryManager.hpp`, `src/model/MemoryManager.cpp`)
**Depends on:** `#1`
1. **State inside `MemoryManager`:**
   - `std::vector<std::uint8_t> physicalMemory_;` sized to `totalMemory` (zero-initialized).
   - `std::vector<FrameInfo> frameTable_;` sized to `totalMemory / frameSize`.
   - `std::unordered_map<std::uint64_t, std::vector<PageTableEntry>> pageTables_;`
   - `std::unordered_map<std::uint64_t, std::uint64_t> processMemorySize_;`
   - `std::deque<int> fifoFrames_;` (or `(processId, pageNumber)` pairs) for FIFO replacement.
   - `std::map<std::pair<std::uint64_t, std::uint32_t>, std::vector<std::uint8_t>> backingStore_;` cached in memory and synced to `csopesy-backing-store.txt` so file reads/inspections always see up-to-date state.
2. **`registerProcess(processId, memorySize)`:**
   - Compute page count `numPages = std::max<std::uint64_t>(1, (memorySize + frameSize_ - 1) / frameSize_)`.
   - Insert `numPages` invalid `PageTableEntry` items (`frameIndex = -1`, `valid = false`).
   - Do **not** allocate frames here! MO2 requires **demand paging**: frames are only allocated when the process runs on a CPU core.
3. **`releaseProcess(processId)`:**
   - Loop through that process's `PageTableEntry` list; for any valid entry, clear `frameTable_[frame]`, mark `occupied = false`, and remove any saved pages for `processId` from the backing store (then rewrite `csopesy-backing-store.txt`).
4. **`isValidAddress(processId, address)`:**
   - Look up `processMemorySize_[processId]`. Since `READ`/`WRITE` operate on `uint16` (2 bytes), check:
     `address + sizeof(std::uint16_t) <= memorySize` (prevent 1-byte overflow at `memorySize - 1`).

#### Task `#4`: Demand Paging, Eviction, Backing Store & Memory R/W (`src/model/MemoryManager.cpp`)
**Depends on:** `#3`
1. **`ensurePageLoaded(processId, pageNumber)`:**
   - If `pageTables_[processId][pageNumber].valid` is already `true`, return `true`.
   - Otherwise, **page fault!**
     - Call `findFreeFrame()`.
     - If no free frame exists (`-1`), call `evictPage()`:
       - Pop the oldest occupied frame from `fifoFrames_` (skip stale entries if that process was already released).
       - Write its `frameSize_` bytes to `backingStore_[{victimPid, victimPage}]`, increment `pagesOut_`, flush `csopesy-backing-store.txt`, and set `pageTables_[victimPid][victimPage]` to `{frameIndex = -1, valid = false}`.
     - Now load the target page into `frame`:
       - If `{processId, pageNumber}` exists in `backingStore_`, copy those `frameSize_` bytes into `physicalMemory_[frame * frameSize_]`; otherwise zero-fill `frameSize_` bytes.
       - Increment `pagesIn_` when loading a page into a frame (note: clarify consistently whether initial cold-load increments `pagesIn_` — yes, bringing any missing page into physical memory on a page fault counts as a page-in).
       - Update `frameTable_[frame] = {processId, pageNumber, true}`, set `pageTables_[processId][pageNumber] = {frame, true, false}`, and push `frame` onto `fifoFrames_`.
2. **Backing store format (`csopesy-backing-store.txt`):**
   - Keep it human-readable and inspectable at any time (required by the MO2 spec):
     ```text
     PID=1 PAGE=2
     00 00 2A 00 00 00 ...
     ```
   - Write cleanly via a helper `syncBackingStoreFile()` whenever a page is evicted or a process is released.
3. **`readMemory(processId, address)` and `writeMemory(processId, address, value)`:**
   - Handle 2-byte `uint16` reads/writes (little-endian: `low = value & 0xFF`, `high = (value >> 8) & 0xFF`).
   - Byte 0 lives at `(address / frameSize_, address % frameSize_)`; Byte 1 lives at `((address + 1) / frameSize_, (address + 1) % frameSize_)`.
   - Call `ensurePageLoaded` for the corresponding page(s) before reading/writing `physicalMemory_`. On `writeMemory`, also mark `dirty = true`.
4. **Memory stats:**
   - `usedMemory()` = count of `occupied == true` frames in `frameTable_` * `frameSize_`.
   - `freeMemory()` = `totalMemory() - usedMemory()`.

#### Task `#7`: Model Hooks (`src/model/Model.hpp`, `src/model/Model.cpp`)
**Depends on:** `#2`, `#4`, `#6`
1. **`Model::initialize()`:**
   - After `config_ = readConfig(path);`, call `memoryManager_.initialize(config_.maxOverallMem, config_.memPerFrame);`.
2. **`Model::create()`:**
   - Accept `memorySize` parameter (passed from `createProcess`, `createProcessWithInstructions`, or rolled in `advance()` for `scheduler-start`).
   - Store `entry->memorySize = memorySize;` and pass `memorySize` + `&memoryManager_` to `Process`.
   - Call `memoryManager_.registerProcess(nextId_, memorySize);`.
3. **Random memory roll for `scheduler-start` (inside `Model::advance()`):**
   - MO2 spec requires power-of-2 memory between `min-mem-per-proc` and `max-mem-per-proc`.
   - Roll an integer exponent `k` uniformly between `log2(config_.minMemPerProc)` and `log2(config_.maxMemPerProc)`, and compute `memorySize = 1ULL << k`.
4. **Page-fault check & tick accounting in `Model::advance()`:**
   - For every core in `cores_`:
     - If `!core.entry`: increment `idleTicks_`, `continue;`.
     - Otherwise: increment `activeTicks_`.
   - Before calling `core.entry->process->step(tick_)` (when `core.entry->delay == 0`):
     - Ask `process->requiredPages(memoryManager_.frameSize())` which virtual pages the upcoming instruction needs (for example, page `0` for symbol-table instructions, and target address page(s) for `READ`/`WRITE` *if* the address is valid).
     - Call `memoryManager_.ensurePageLoaded(...)` for each required page. If any page cannot be loaded into a valid frame yet, do **not** execute `step()` on this tick (keep retrying on subsequent CPU worker turns until a valid frame is obtained).
     - Note: if the upcoming `READ`/`WRITE` address is **out of bounds**, skip page loading for that invalid address and let `process->step(tick_)` immediately transition the process to `State::Violated`.
   - After `process->step(tick_)`:
     - If `state == Process::State::Finished || state == Process::State::Violated`:
       - Call `memoryManager_.releaseProcess(core.entry->process->id());`
       - Set `core.entry->core = -1; core.entry = nullptr;` (and do **not** re-enqueue).
5. **Compatibility with `ModelTestAccess` (`tests/SchedulerTests.cpp`):**
   - Remember `ModelTestAccess::configure` skips `Model::initialize()`! Guard `if (memoryManager_.isInitialized())` in `advance()`/`getSnapshot()`, or initialize `memoryManager_` with default sizes inside `ModelTestAccess::configure` so existing scheduler unit tests don't divide by `frameSize_ == 0`.

---

### Member B — Tasks `#5`, `#6` (`Process.hpp` & `Process.cpp`)

#### Task `#5`: Process Base Extensions (`src/model/Process.hpp`, `src/model/Process.cpp`)
**Depends on:** `#1`
1. Add `Read` and `Write` to `Instruction::Type` and `Violated` to `Process::State`.
2. Add `Instruction::read(std::string variable, std::uint64_t address)` and `Instruction::write(std::uint64_t address, Operand value)`.
   - Store `address` as `static_cast<std::int64_t>(address)` in `instruction.left`.
   - For `write`, store `value` (`Operand`: variable name or integer literal) in `instruction.right`.
3. Add `memorySize_`, `MemoryManager* memoryManager_`, `violationTimestamp_`, and `violationAddress_` to `Process`, plus getters (`memorySize()`, `violationTimestamp()`, `violationAddress()`).
   - Keep a constructor default `MemoryManager* memoryManager = nullptr` and `std::uint64_t memorySize = 64` if helpful so old `ProcessTests.cpp` still compiles cleanly!
4. **Enforce the 32-variable symbol table cap (64 bytes = 32 x `uint16`):**
   - Write a small helper `bool canWriteVariable(const std::string& var) const`:
     ```cpp
     bool Process::canWriteVariable(const std::string& var) const {
         return variables_.count(var) > 0 || variables_.size() < 32;
     }
     ```
   - Check `canWriteVariable(instruction.target)` before inserting/updating in `Declare`, `Add`, `Subtract`, and `Read`. If `false`, ignore the variable write (per spec: *"If the limit is reached, succeeding instructions involving variable declarations will be ignored"*).
   - Also check `resolve(operand)`: if a missing variable is referenced when `variables_.size() >= 32`, return `0` without inserting a 33rd entry into `variables_`! (Watch out: in the current `Process.cpp` line 121, `variables_[name]` auto-inserts `0` even on read! Use `auto it = variables_.find(name); return it != variables_.end() ? it->second : 0;` instead!)
5. **Update `validate()` in `Process.cpp`:**
   - For `Type::Read`: `target` must not be empty.

#### Task `#6`: `READ` / `WRITE`, `requiredPages()`, and `generateProgram()` (`src/model/Process.cpp`)
**Depends on:** `#3`, `#5`
1. **Implement `case Type::Read` and `case Type::Write` in `Process::step()`:**
   - First check `if (state_ == State::Finished || state_ == State::Violated) return StepResult::Finished;`
   - Extract `addr = static_cast<std::uint64_t>(std::get<std::int64_t>(instruction.left))`.
   - Validate address against `memorySize_` (or `memoryManager_->isValidAddress(id_, addr)`):
     - If invalid:
       - `state_ = State::Violated;`
       - Format `violationTimestamp_` as `"HH:MM:SS"` (local time, 24-hour `%H:%M:%S` — check `std::strftime(..., "%H:%M:%S", &bt)`).
       - Format `violationAddress_` as `"0x..."` hex string (e.g., `std::ostringstream oss; oss << "0x" << std::hex << std::uppercase << addr;` or lowercase matching input — check consistency).
       - `variables_.clear();` and `return StepResult::Finished;`
   - For `Type::Read`:
     - `std::uint16_t val = memoryManager_ ? memoryManager_->readMemory(id_, addr) : 0;`
     - If `canWriteVariable(instruction.target)`, store `variables_[instruction.target] = val;`
   - For `Type::Write`:
     - `std::uint16_t val = clamp(resolve(instruction.right));`
     - If `memoryManager_`, call `memoryManager_->writeMemory(id_, addr, val);`
2. **Implement `requiredPages(std::uint64_t frameSize)`:**
   - Peek at the next leaf instruction `(*stack_.back().instructions)[stack_.back().index]` (after `normalize()`).
   - If it touches variables (`Declare`, `Add`, `Subtract`, `Read`, `Print` with `printVariable`, or `Write` with variable operand), include page `0` (the symbol table segment).
   - If it is `Read` or `Write` and `addr + 2 <= memorySize_`: include `addr / frameSize` and `(addr + 1) / frameSize` (deduplicated).
3. **Update `generateProgram()` in `Process.cpp`:**
   - Add an optional `std::uint64_t memorySize = 64` parameter.
   - Change `random() % 6` to `random() % 8` and add cases 6 (`READ`) and 7 (`WRITE`), generating aligned/in-bounds hex addresses in `[0, memorySize - 2]` (e.g., `(random() % (memorySize / 2)) * 2`).
   - Also remember `ProcessTests.cpp` line 61 asserts generated logs equal `"Hello world from generated!"` — keep `PRINT` messages as `"Hello world from " + processName + "!"` in `generateProgram()`!

---

### Member C — Tasks `#8`, `#9`, `#10`, `#12` (`InstructionParser` + `Controller` + CLI Commands)

#### Task `#9`: `InstructionParser` (`src/model/InstructionParser.hpp`, `src/model/InstructionParser.cpp`)
**Depends on:** `#5` (only needs `Instruction` factory signatures from `#1`)
1. **Split top-level instructions on `;`:**
   - **Do NOT blindly split with `std::getline(..., ';')`** if `;` could appear inside quotes `"..."` or nested `FOR([...], N)` brackets! Write a small depth/quote-aware splitter that tracks `inQuotes` and `bracketDepth` (`[ ... ]`), splitting only on `;` when `bracketDepth == 0 && !inQuotes`.
   - Trim whitespace and ignore empty trailing token if the string ends with `;`.
   - Enforce `1 <= instructions.size() <= 50` (throw `std::invalid_argument("invalid command")` if 0 or > 50 — wait: also check total leaf count vs top-level semicolon count; throwing `"invalid command"` when top-level or parsed count is outside `[1, 50]` is clean).
2. **Parse each instruction (`parseOne`):**
   - `DECLARE <var> <uint16>` -> `Instruction::declare(var, val)`
   - `ADD <var1> <var2|val> <var3|val>` -> `Instruction::add(...)`
   - `SUBTRACT <var1> <var2|val> <var3|val>` -> `Instruction::subtract(...)`
   - `SLEEP <uint8>` -> `Instruction::sleep(x)`
   - `READ <var> <0xHEX>` -> `Instruction::read(var, stoull(hexStr, nullptr, 16))` (validate `0x`/`0X` prefix and valid hex digits!)
   - `WRITE <0xHEX> <var|val>` -> `Instruction::write(stoull(hexStr, nullptr, 16), operand)`
   - `PRINT(...)` -> parse `PRINT("text")` or `PRINT("text" + var)` — handle both normal quotes `"..."` and escaped quotes `\"...\"` inside the `screen -c` instruction string!
   - `FOR([<inner instructions>], <repeats>)` -> recursively parse inner body and call `Instruction::loop(body, repeats)` (throws if depth > 3 via `Process` validation).

#### Task `#8`: Update `screen -s` (`src/controller/Controller.cpp`)
**Depends on:** `#7` (can be coded early against `#1`'s `Model` signature)
1. Change `screen -s` in `Controller::handleCommand` from 3 tokens to **4 tokens**: `screen -s <process_name> <process_memory_size>`.
2. Parse `<process_memory_size>` strictly (digits only, no overflow) and validate:
   ```cpp
   bool isPowerOf2InRange(std::uint64_t val) {
       return val >= 64 && val <= 65536 && (val & (val - 1)) == 0;
   }
   ```
   If invalid, print exact message: `"invalid memory allocation"`.
3. Call `model_.createProcess(name, memSize, message)` and attach to the process screen just like MO1.

#### Task `#10`: Implement `screen -c` (`src/controller/Controller.cpp`, `src/model/Model.cpp`)
**Depends on:** `#8`, `#9`
1. **Raw-line parsing in `Controller.cpp`:**
   - Because `Controller::tokenize()` splits on spaces and destroys quoted instructions, check `if (tokens.size() >= 2 && tokens[1] == "-c")` and parse the original `line` string directly:
     1. Extract `<process_name>` and `<process_memory_size>` before the first `"`.
     2. Extract `<instructions>` between the opening `"` and the matching closing `"` (trimming trailing whitespace).
   - Validate `<process_memory_size>` -> if invalid, print `"invalid memory allocation"`.
   - Call `InstructionParser::parse(instructionStr)` -> if empty, > 50 instructions, or parse error, print `"invalid command"`.
   - Call `model_.createProcessWithInstructions(name, memSize, std::move(program), message)`.
     *(Note: check whether `screen -c` leaves the user in the main menu or attaches to the screen — MO2 PDF shows `screen -c` creating the process for `process-smi`/`screen -r`, and keeping the same behavior or clarifying `canAttach` works seamlessly; check with `processInfo` / `attached_` if needed.)*
2. **Implement `Model::createProcessWithInstructions(...)` in `Model.cpp`:**
   - Lock `mutex_`, check `initialized_` and duplicate process name, construct `Process` with the parsed program and `memorySize`, register with `memoryManager_.registerProcess(...)`, and `enqueue(...)`.

#### Task `#12`: Main-Menu `process-smi`, `vmstat`, `screen -r` Violation, Help (`src/controller/Controller.cpp`, `src/view/View.cpp`, `src/model/Model.cpp`)
**Depends on:** `#11`
1. **Main-menu `process-smi` (keep in-screen `process-smi` intact!):**
   - Inside `!attached_.empty()`, `process-smi` still calls `model_.processInfo(attached_)` (MO1 behavior).
   - In the main menu (`attached_.empty()`), add:
     ```cpp
     if (command == "process-smi") {
         if (tokens.size() != 1) { view_.showMessage("Usage: process-smi"); return true; }
         view_.showMessage(model_.processSmiReport());
         return true;
     }
     if (command == "vmstat") {
         if (tokens.size() != 1) { view_.showMessage("Usage: vmstat"); return true; }
         view_.showMessage(model_.vmstatReport());
         return true;
     }
     ```
2. **Update `screen -r <name>`:**
   - When `!model_.canAttach(name)`, call `auto vio = model_.getViolation(name);`:
     - If `vio.violated`:
       `"Process " + name + " shut down due to memory access violation error that occurred at " + vio.timestamp + ". " + vio.hexAddress + " invalid."`
     - Else:
       `"Process " + name + " not found."`
3. **Update `View::showHelp()` (`src/view/View.cpp`) and `screen` usage string (`Controller.cpp`):**
   - Document `screen -s <name> <mem>`, `screen -c <name> <mem> "<instructions>"`, `process-smi`, and `vmstat`.

---

### Member D — Tasks `#2`, `#11`, `#13` (`config.txt`, `SystemSnapshot`, Views, `Makefile`, Tests)

#### Task `#2`: Expanded Config (`config.txt`, `src/model/Model.hpp`, `src/model/Model.cpp`)
**Depends on:** `#1`
1. Update `config.txt` with the 4 new space-separated parameters:
   ```text
   num-cpu 4
   scheduler "rr"
   quantum-cycles 5
   batch-process-freq 1
   min-ins 5
   max-ins 10
   delays-per-exec 0
   max-overall-mem 16384
   mem-per-frame 256
   min-mem-per-proc 256
   max-mem-per-proc 1024
   ```
2. Update `readConfig()` in `src/model/Model.cpp`:
   - Add `"max-overall-mem"`, `"mem-per-frame"`, `"min-mem-per-proc"`, `"max-mem-per-proc"` to `keys` (expect **11** settings instead of 7).
   - Add a `powerOf2` helper validating `[64, 65536]` (`2^6` to `2^16`) and `(val & (val - 1)) == 0`.
   - Cross-validate:
     - `min-mem-per-proc <= max-mem-per-proc`
     - `mem-per-frame <= max-overall-mem`

#### Task `#11`: Snapshot & Memory Views (`src/model/SystemSnapshot.hpp`, `src/model/Model.cpp`, `src/view/MemoryView.*`, `src/view/ProcessReportView.cpp`)
**Depends on:** `#7` (can build `MemoryView` against dummy `SystemSnapshot` immediately after `#1`)
1. **Populate `Model::getSnapshot()` (`src/model/Model.cpp`):**
   - Fill `totalMemory`, `usedMemory`, `freeMemory`, `pagesPagedIn`, `pagesPagedOut` from `memoryManager_`.
   - Fill `idleTicks = idleTicks_`, `activeTicks = activeTicks_`, `totalTicks = idleTicks_ + activeTicks_`.
   - Populate `id` and `memoryUsage` (`entry->memorySize`) on each `ProcessSnapshot`.
   - Note: treat `Process::State::Violated` as terminated (do **not** list violated processes under `runningProcesses` in `process-smi` / `screen -ls`!).
2. **Create `src/view/MemoryView.hpp` and `src/view/MemoryView.cpp`:**
   - `renderProcessSmi(const SystemSnapshot&)`:
     - Header: `| PROCESS-SMI V01.00 Driver Version: 01.00 |`
     - `CPU-Util: <cpuUtilization>%`
     - `Memory Usage: <usedMemory> / <totalMemory>` (plus `Memory Util: <pct>%`)
     - Table of running processes and their memory usage (`entry.name`, `entry.memoryUsage`).
   - `renderVmstat(const SystemSnapshot&)`:
     - Output all 8 required lines clearly labeled:
       - Total memory (bytes)
       - Used memory (bytes)
       - Free memory (bytes)
       - Idle CPU ticks
       - Active CPU ticks
       - Total CPU ticks
       - Num paged in
       - Num paged out
3. Wire `Model::processSmiReport()` -> `MemoryView::renderProcessSmi(getSnapshot())` and `Model::vmstatReport()` -> `MemoryView::renderVmstat(getSnapshot())`.

#### Task `#13`: `Makefile` & Test Suite (`Makefile`, `tests/`)
**Depends on:** `#10` (can start updating existing tests earlier)
1. **Update `Makefile`:**
   - `make all` automatically discovers `*.cpp` in `src/model/`, `src/view/`, `src/controller/` via `wildcard`, so `MemoryManager.cpp`, `InstructionParser.cpp`, and `MemoryView.cpp` build automatically.
   - **Important:** `make test` and `make test-report` in `Makefile` (lines 55–65) explicitly list `.cpp` files! Add `src/model/MemoryManager.cpp`, `src/model/InstructionParser.cpp`, and `src/view/MemoryView.cpp` to the test compilation commands, and add `tests/MemoryTests.cpp` and `tests/ParserTests.cpp`.
2. **Update existing MO1 tests (`tests/MenuTests.cpp`, `tests/SchedulerTests.cpp`):**
   - `tests/MenuTests.cpp` writes a temporary `config.txt` with 7 keys and invokes `screen -s demo` (without memory size) — update it for the 11-key `config.txt` and `screen -s demo 256`, plus test invalid memory errors (`"invalid memory allocation"`).
   - `tests/SchedulerTests.cpp` uses `ModelTestAccess::configure` — ensure `memoryManager_` is initialized in `configure()`.
3. **Add new MO2 tests:**
   - `tests/MemoryTests.cpp`: demand paging on first access, FIFO eviction when full, persistence across eviction/reload in `csopesy-backing-store.txt`, 32-variable symbol table cap, `READ`/`WRITE` clamping, out-of-bounds `Violated` state + timestamp/hex message, `vmstat` tick & paging counters.
   - `tests/ParserTests.cpp`: semicolon splitting, 1–50 instruction limit (`"invalid command"` on 0 or 51), `READ`/`WRITE` hex parsing, `PRINT` with escaped quotes and variables, nested `FOR`.

---

## 5. Task `#14`: End-to-End Integration & Quiz Readiness (All Members)

Before submitting or recording quiz demos (remember: **no recompiling during the quiz — only `config.txt` edits!**), verify every item together:

1. **Build & Unit Tests:** Run `make clean && make && make test` cleanly with zero warnings/errors.
2. **Config Flexibility Test:** Change `max-overall-mem` (e.g., `256` with `mem-per-frame 64` = 4 frames) and `min-mem-per-proc` / `max-mem-per-proc` in `config.txt` without recompiling and re-run `initialize`.
3. **High-Pressure Paging Test:** Run `scheduler-start`, wait until memory fills and pages evict, run `vmstat` and `process-smi` multiple times, and inspect `csopesy-backing-store.txt` while running.
4. **Custom Instructions Test (`screen -c`):** Run the MO2 spec scenario:
   - Valid `screen -c proc1 2048 "DECLARE varA 10; DECLARE varB 5; ADD varA varA varB; WRITE 0x500 varA; READ varC 0x500; PRINT(\"Result: \" + varC)"` -> attach with `screen -r proc1` -> `process-smi` shows `"Result: 15"`.
   - Out-of-bounds `screen -c badproc 256 "WRITE 0x500 42"` -> `screen -r badproc` prints `"Process badproc shut down due to memory access violation error that occurred at HH:MM:SS. 0x500 invalid."`
5. **MO1 Regression Check:** Verify `screen -ls` and `report-util` (`csopesy-log.txt`) still work accurately under both `"fcfs"` and `"rr"`.
6. **Submission Deliverables:** Update `README.md` / `README.txt` with entry file (`src/main.cpp`), build/run instructions, and prepare the technical PPT covering command recognition, process & memory addressing representation, scheduler implementation, and demand paging + backing store.

---

## 6. Git Workflow to Prevent Merge Conflicts

`src/model/Model.hpp` and `src/model/Model.cpp` are edited by multiple members. Follow this workflow:
1. **Commit `#1 Contract` directly to `main`** (or a `dev` branch) first so everyone branches off the exact same headers.
2. **Branch per member/task:** `feat/mem-manager` (A), `feat/process-rw` (B), `feat/cli-parser` (C), `feat/config-views` (D).
3. **Keep `Model.cpp` edits isolated by function:**
   - Member D edits `readConfig()` and `getSnapshot()`
   - Member A edits `initialize()`, `create()`, and `advance()`
   - Member C edits `createProcessWithInstructions()`, `processSmiReport()`, `vmstatReport()`, and `getViolation()`
4. **Merge order:** `#2` + `#3/#4` + `#5/#6` -> merge `#7` (`Model` hooks) -> merge `#8/#9/#10/#11/#12` -> merge `#13` tests -> `#14` final QA.
5. **Rule before every merge:** run `make && make test` locally first.
