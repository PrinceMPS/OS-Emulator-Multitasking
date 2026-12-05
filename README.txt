CSOPESY MO2 - Multitasking OS Emulator
======================================

Group members
-------------
- Nono, Alec Marx
- Obregon, Sian Ysabelle
- Ponce, Jean Rondel
- Sy, Prince Matthew

Entry point
-----------
The main function is in src/main.cpp.

Requirements
------------
A C++17 compiler (g++ / GCC 7 or newer). make is optional.
On Windows, install GCC through MSYS2 (UCRT64) or another MinGW-w64 distribution.

Build and run (Linux / MSYS2, from the repository root)
--------------------------------------------------------
    make          (builds build/mo3)
    make run      (builds and runs)
    make test     (builds and runs the test suites)

Build and run with g++ only (PowerShell / Command Prompt, from the repository root)
------------------------------------------------------------------------------------
    mkdir build
    g++ -std=c++17 -O2 -pthread -Isrc src/main.cpp src/controller/Controller.cpp src/controller/commands/ScreenLsCommand.cpp src/controller/commands/ReportUtilCommand.cpp src/model/Model.cpp src/model/Process.cpp src/model/MemoryManager.cpp src/model/InstructionParser.cpp src/view/View.cpp src/view/AsciiArt.cpp src/view/ProcessReportView.cpp src/view/MemoryView.cpp -o build/mo3.exe
    build\mo3.exe

Run the program from the repository root so it finds config.txt. It writes
csopesy-backing-store.txt (backing store) and csopesy-log.txt (report-util)
to the same folder.

Usage
-----
Edit config.txt (eleven space-separated settings), start the program, and type
"initialize" first. Main commands:

    screen -s <name> <mem>                     create a process and open its screen
    screen -c <name> [<mem>] "<instructions>"  create a process with 1-50 instructions
    screen -r <name>                           open a process screen (finished included)
    screen -ls                                 list CPU usage and processes
    scheduler-start | scheduler-test           start generating processes
    scheduler-stop                             stop generating processes
    process-smi                                memory summary and processes in memory
    vmstat                                     memory, CPU tick, and paging statistics
    report-util                                write the screen -ls report to csopesy-log.txt
    help, exit

See README.md for full details.
