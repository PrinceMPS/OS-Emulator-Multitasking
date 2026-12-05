# Multitasking OS Emulator

A multitasking OS emulator with a command-line interface, written in C++17 for CSOPESY (MO2). It schedules processes across CPU cores (FCFS or round robin) and manages their memory with a demand-paging allocator backed by `csopesy-backing-store.txt`. The code is split into Model / View / Controller. The entry point (`main` function) is in `src/main.cpp`.

## Group members
- Nono, Alec Marx  
- Ponce, Jean Rondel  
- Obregon, Sian Ysabelle  
- Sy, Prince Matthew  

## Commands

Start with `initialize` to load `config.txt`. Before initialization, only
`initialize` and `exit` are accepted. Configuration errors leave the application
uninitialized so you can fix the file and retry. Repeated initialization does not
reset existing processes.

| Command           | Description                                       |
| ----------------- | ------------------------------------------------- |
| `initialize`      | Initializes the processor configuration           |
| `screen -s <name> <mem>` | Creates a process with `<mem>` bytes and opens its screen |
| `screen -c <name> [<mem>] "<instructions>"` | Creates a process running 1-50 user-defined instructions (stays in the main menu) |
| `screen -r <name>` | Reattaches to an unfinished or finished process    |
| `screen -ls`      | Lists CPU usage and running/finished processes     |
| `scheduler-start` | Starts generating dummy processes (alias: `scheduler-test`) |
| `scheduler-stop`  | Stops generating dummy processes                  |
| `report-util`     | Generates the CPU utilization report              |
| `process-smi`     | Summarizes CPU/memory utilization and the memory each process occupies |
| `vmstat`          | Shows memory, CPU tick, and paging statistics     |
| `process-demo`    | Shows process instructions executing tick by tick |
| `help`            | Lists the available commands                      |
| `exit`            | Quits the program                                 |

Inside a process screen, `process-smi` shows its ID, instruction progress, status,
and PRINT logs. `exit` returns to the main menu while execution continues.
Finished processes remain listed and can be reattached to review their logs.
Process names must be unique, including names of finished processes.

### Try the main menu and process screens

Build and run from the repository root using `make run` (or the PowerShell build
command below), then enter these commands one at a time:

```text
initialize
screen -s demo 256
process-smi
exit
screen -ls
screen -r demo
process-smi
exit
report-util
exit
```

The prompt changes from `main>` to `demo>` when attached. Use `process-smi`
again after a few seconds to see updated progress. `screen -r demo` can reopen
the process screen after completion to review its logs. `report-util` writes the same
summary as `screen -ls` to `csopesy-log.txt` in the working directory.

`<mem>` must be a power of two between 64 and 65536 bytes; otherwise the console
prints `invalid memory allocation`.

### Memory (MO2)

`screen -c` takes 1-50 semicolon-separated instructions in double quotes; an
empty, malformed, or oversized list prints `invalid command`. Quotes inside the
instructions may be escaped (`\"`). The memory size is optional: when omitted,
the process gets the smallest power of two (64..65536 bytes) that covers every
READ/WRITE address in its instructions, so the spec's sample without a size runs
as written. Numeric literals above 65535 clamp to 65535. Supported instructions:

| Instruction | Effect |
| ----------- | ------ |
| `DECLARE var value` | Sets `var` to a uint16 value |
| `ADD var a b` / `SUBTRACT var a b` | `a` and `b` are variables or uint16 literals; results clamp to 0..65535 |
| `SLEEP ticks` | Yields the CPU for 0..255 ticks |
| `PRINT("text")` / `PRINT("text" + var)` | Appends a log line |
| `READ var 0xADDR` | Loads the uint16 at `ADDR` into `var` (0 if never written) |
| `WRITE 0xADDR value` | Stores a uint16 variable or literal at `ADDR` |
| `FOR([instructions], repeats)` | Repeats a block; nests up to three levels |

Example (the spec scenario):

```text
screen -c process2 "DECLARE varA 10; DECLARE varB 5; ADD varA varA varB; WRITE 0x500 varA; READ varC 0x500; PRINT(\"Result: \" + varC)"
screen -ls
screen -r process2
exit
screen -c badproc 256 "WRITE 0x500 42"
screen -r badproc
```

`screen -c` creates the process and stays in the main menu; `screen -r process2`
then opens its screen, which shows `Result: 15` once the process finishes. Addresses are little-endian uint16 slots within the
process's own memory; an access outside it shuts the process down, and
`screen -r` then prints `Process <name> shut down due to memory access violation
error that occurred at HH:MM:SS. 0x500 invalid.` Each process may hold at most 32
variables (a 64-byte symbol table); further declarations are ignored.

Memory is demand-paged: no frames are allocated at creation. Before an
instruction runs on a core, the pages it touches (page 0 for the symbol table,
plus the target page(s) of READ/WRITE) are faulted in. When no frame is free, the
oldest resident page (FIFO) is evicted to `csopesy-backing-store.txt`, which can
be inspected at any time. While the scheduler runs, the file is rewritten at most
every 100 ms (longer for very large stores, keeping file I/O near 10% of the
time) and once more on exit, so it may trail the in-memory store by a fraction of
a second. `vmstat` reports total/used/free memory, idle/active/total CPU ticks,
and pages paged in/out. Main-menu `process-smi` lists each process that has
pages in memory, with its resident bytes (these add up to the Memory Usage line)
and its allocated size. `screen -ls` lists processes that were shut down as
`Violated`.
The scheduler dispatches at most one process per physical frame. Configurations
with fewer frames than CPUs therefore leave the remaining cores idle.

For generated workloads, enter `scheduler-start` in the main menu, wait a few
seconds, then enter `scheduler-stop` and `screen -ls`. Existing processes keep
executing after generation stops. PRINT logs appear only inside their process
screens; they do not interrupt the main menu.

### Configuration

`config.txt` holds eleven space-separated settings. Edit it before launching
and initializing; no recompilation is needed. Supported schedulers are `"fcfs"`
and `"rr"`; CPU count is 1..128. Quantum accepts 0..2^32, generation frequency
and instruction bounds accept 1..2^32, and `delay-per-exec` accepts 0..2^32.
The legacy spelling `delays-per-exec` is also accepted. The minimum instruction
bound must not exceed the maximum. A generated process builds its program only
when it first gets a CPU and frees it when it finishes, so queued processes cost
little memory. Processes that have started keep their program until they finish:
with large instruction bounds and few runnable cores (for example one 32 KB frame
for every process), memory grows while `scheduler-start` runs, so stop it with
`scheduler-stop` once you have what you need.

The memory settings `max-overall-mem`, `mem-per-frame`, `min-mem-per-proc`, and
`max-mem-per-proc` must each be a power of two in 64..65536 bytes. The frame size
must not exceed total memory, and the per-process minimum must not exceed the
maximum. Frames = `max-overall-mem / mem-per-frame`; `scheduler-start` gives each
generated process a random power-of-two size between the per-process bounds. To
watch paging under pressure, try `max-overall-mem 256` with `mem-per-frame 64`.

The background runtime advances one simulated CPU tick every 1 ms. Each core
executes at most one leaf instruction per tick, with configured delays retaining
the core. Sleeping processes release their core. Round robin preempts after the
configured quantum; FCFS retains a core until the process sleeps or finishes.
Instruction bounds count executed leaf instructions, including all loop
iterations. FOR control itself does not consume an execution tick. Each generated
process's reported total stays within min-ins..max-ins, and completion reaches
that total exactly. Workloads are seeded by process ID for reproducibility.

## Requirements

- A C++17 compiler (`g++` / GCC 7 or newer)
- `make` (optional, you can also compile with `g++` directly)

## Linux

Install the tools if needed:

```bash
# Debian/Ubuntu
sudo apt install build-essential
# Arch
sudo pacman -S base-devel
# Fedora
sudo dnf install gcc-c++ make
```

Build and run with make:

```bash
make          # builds build/mo3
make run      # builds and runs
make clean    # removes build/
```

Or with g++ only:

```bash
mkdir -p build
g++ -std=c++17 -Wall -Wextra -pthread -Isrc src/main.cpp src/model/*.cpp src/view/*.cpp src/controller/*.cpp src/controller/commands/*.cpp -o build/mo3
./build/mo3
```

## Windows

Install GCC through [MSYS2](https://www.msys2.org/) (or any MinGW-w64 distribution), then in the **MSYS2 UCRT64** shell:

```bash
pacman -S mingw-w64-ucrt-x86_64-gcc make
```

Build and run with make from the project root (in the MSYS2 shell or with `mingw32-make`):

```bash
make
./build/mo3.exe
```

Or with g++ only, which also works from PowerShell or Command Prompt once GCC is on your `PATH`:

```bat
mkdir build
g++ -std=c++17 -Wall -Wextra -Isrc src/main.cpp src/model/*.cpp src/view/*.cpp src/controller/*.cpp src/controller/commands/*.cpp -o build/mo3.exe
build\mo3.exe
```

If wildcards are not expanded by your shell, list the files explicitly:

```bat
g++ -std=c++17 -Isrc src/main.cpp src/controller/Controller.cpp src/controller/commands/ScreenLsCommand.cpp src/controller/commands/ReportUtilCommand.cpp src/model/Model.cpp src/model/Process.cpp src/model/MemoryManager.cpp src/model/InstructionParser.cpp src/view/View.cpp src/view/AsciiArt.cpp src/view/ProcessReportView.cpp src/view/MemoryView.cpp -o build/mo3.exe
```

## Process instruction engine

### See it running

From PowerShell in the repository root, build and launch the application:

```powershell
New-Item -ItemType Directory -Force build | Out-Null
g++ -std=c++17 -Wall -Wextra -pthread -Isrc src/main.cpp src/controller/Controller.cpp src/controller/commands/ScreenLsCommand.cpp src/controller/commands/ReportUtilCommand.cpp src/model/Model.cpp src/model/Process.cpp src/model/MemoryManager.cpp src/model/InstructionParser.cpp src/view/View.cpp src/view/AsciiArt.cpp src/view/ProcessReportView.cpp src/view/MemoryView.cpp -o build/mo3.exe
if ($LASTEXITCODE -eq 0) { ./build/mo3.exe }
```

At the application's prompt, enter:

```text
initialize
process-demo
```

You will see DECLARE/ADD produce 15, SUBTRACT clamp to 0, nested loops print
1 through 4, and SLEEP yield at tick 13 until tick 16. The demo then prints
`Hello world from demo!` and `Finished!`. It uses simulated ticks without real-time
pauses. This runs the actual instruction engine with a fixed program. Use the
screen commands above for background execution. Enter `exit` to quit.

`src/model/Process.hpp` provides predetermined programs with `Instruction::print`,
`declare`, `add`, `subtract`, `sleep`, and `loop`. Arithmetic operands are either
`std::int64_t` literals or `std::string` variable names. Values are clamped to
0..65535; missing variables start at zero. PRINT accepts a message and optionally
one variable name to append. Output is retained in `Process::logs()` and never
written directly to the console. The future attached-screen UI should display it.

Call `Process::step(cpuTick)` once per assigned execution opportunity using
monotonically increasing CPU ticks. It executes at most one leaf instruction.
FOR control does not consume a tick and supports three nesting levels; loops are
executed using stack frames, without expanding repeated instructions in memory.
SLEEP accepts 0..255 ticks: at tick T, SLEEP(X) yields immediately and becomes
eligible at T+X. Even SLEEP(0) ends the current step. A scheduler must release the
core when the state is Sleeping and check wake eligibility using `wakeTick()`.
Variables remain private to the process until completion, then are cleared;
logs remain available for finished-process reports.

`generateProgram(name, count, seed, memorySize)` creates reproducible randomized
workloads covering all eight instruction types (READ/WRITE use in-bounds
addresses, including ones that straddle a page boundary), with the default PRINT message
`Hello world from <process_name>!`. Count is the exact number of executed leaf
instructions, including loop repetitions. Programs can also be constructed explicitly
for quiz scenarios. The background runtime uses this engine for screen-created
and scheduler-generated processes.

### Testing the process instructions

Run these commands in a terminal from the repository root. These are shell
commands, not commands entered at the application's `>` prompt. The instruction
engine is also tested through a separate executable.

**Windows PowerShell** (requires `g++` on your PATH):

```powershell
New-Item -ItemType Directory -Force build | Out-Null
g++ -std=c++17 -Wall -Wextra -Isrc tests/ProcessTests.cpp src/model/Process.cpp src/model/MemoryManager.cpp -o build/process-tests.exe
if ($LASTEXITCODE -eq 0) { ./build/process-tests.exe }
```

**Linux or MSYS2 UCRT64 shell:**

```bash
make test
```

Expected output:

```text
All process instruction tests passed.
```

`make test` additionally runs menu/screen integration tests and prints
`All menu and screen tests passed.` These check initialization errors and gating,
screen navigation, duplicate and missing names, background execution under FCFS
and round robin, finished-process access, workload generation, and report export.
Test fixtures are stored under the ignored `build/` directory.

`make test` also runs the MO2 suites. Parser tests cover semicolon splitting,
the 1-50 instruction limit, hex addresses, escaped quotes, PRINT with variables,
nested FOR, and the spec's `Result: 15` and access-violation programs. Memory
tests cover demand paging, FIFO eviction, backing-store persistence, throttled
backing-store writes (including the final write on exit), per-process resident
memory, and the vmstat counters. The menu tests also drive `screen -c`, `vmstat`, main-menu
`process-smi`, `invalid memory allocation`, and memory configuration errors.

`make test` also runs snapshot/report and deterministic scheduler tests. The
scheduler checks exact FCFS order, RR quantum turns and fairness, distinct core
assignment, at most one execution per process per tick, sleep/wake timing,
execution delays (including delays longer than a quantum), generation intervals,
and instruction bounds across different random seeds. These tests advance the
real scheduler manually rather than relying on wall-clock timing.

Report fixtures live only in tests. The real model returns an empty snapshot
before initialization. Listings show `Ready` or `Sleeping` for unassigned
processes, and `Core: N` only for assigned processes. Report success messages
show the actual absolute destination and are printed only after successful close.

`process-smi` follows the PDF's `Process name:`, `ID:`, `Logs:`,
`Current instruction line:`, and `Lines of code:` labels. Each PRINT log includes
its execution timestamp in local time and its actual core number. Completed
processes show `Finished!` instead of the instruction progress lines.

The tests check PRINT output and variable interpolation, DECLARE, ADD/SUBTRACT
clamping and implicit variables, sleep/wake timing (including 0 and 255 ticks),
three nested FOR levels, zero-repeat loops, invalid sleep/nesting rejection,
variable cleanup on completion, and generated workloads. A failed check reports
an assertion failure and exits with a nonzero status. Do not compile tests with
`-DNDEBUG`, because that disables assertions.

## Project layout

```
Makefile
src/
  main.cpp                read-eval loop
  controller/
    Controller.*          tokenizes and dispatches commands
    commands/
      ScreenLsCommand.*   lists processes and CPU utilization
      ReportUtilCommand.* generates utilization report
  model/
    Model.*               configuration, process registry, background runtime
    Process.*             process state, instruction execution, randomized programs
    MemoryManager.*       demand paging, FIFO replacement, backing store
    InstructionParser.*   parses screen -c instruction strings
    SystemSnapshot.hpp    read-only state for reports
  view/
    View.*                all console output
    ProcessReportView.*   screen -ls / report-util listing
    MemoryView.*          process-smi and vmstat output
    AsciiArt.*            renders text as figlet-style ASCII art
```
