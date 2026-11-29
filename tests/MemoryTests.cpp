#include "model/MemoryManager.hpp"
#include "model/Model.hpp"
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

namespace fs = std::filesystem;

std::string slurp(const fs::path& path) {
    std::ifstream in(path);
    std::stringstream out; out << in.rdbuf();
    return out.str();
}

struct ModelTestAccess {
    static void configure(Model& m, unsigned cpus, std::uint64_t total, std::uint64_t frame,
                          const std::string& store) {
        m.initialized_ = true;
        m.config_.scheduler = "fcfs"; m.config_.cpus = cpus;
        m.config_.minInstructions = m.config_.maxInstructions = 3;
        m.config_.minMemPerProc = 64; m.config_.maxMemPerProc = 4096;
        m.cores_.resize(cpus);
        m.memoryManager_.initialize(total, frame, store);
    }
    static void tick(Model& m) { m.advance(); }
    static MemoryManager& memory(Model& m) { return m.memoryManager_; }
    static std::uint64_t idle(Model& m) { return m.idleTicks_; }
    static std::uint64_t active(Model& m) { return m.activeTicks_; }
    static std::uint64_t memorySize(Model& m, unsigned i) { return m.processes_.at(i)->memorySize; }
    static std::uint64_t rolls(Model& m) { m.nextId_++; return m.rollMemorySize(); }
};
using A = ModelTestAccess;

int main() {
    const auto dir = fs::current_path() / "build" / ("memory-test-" + std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir);
    const auto store = (dir / "csopesy-backing-store.txt").string();

    // Demand paging: registration allocates nothing; first access faults a page in.
    {
        MemoryManager mm; mm.initialize(256, 64, store); // 4 frames
        assert(mm.isInitialized() && mm.totalMemory() == 256 && mm.frameSize() == 64);
        mm.registerProcess(1, 256);
        assert(mm.usedMemory() == 0 && mm.freeMemory() == 256 && mm.pagesPagedIn() == 0);
        assert(mm.ensurePageLoaded(1, 0) && mm.usedMemory() == 64 && mm.pagesPagedIn() == 1);
        assert(mm.ensurePageLoaded(1, 0) && mm.pagesPagedIn() == 1); // already resident
        assert(!mm.ensurePageLoaded(1, 4));                          // beyond page table
        assert(!mm.ensurePageLoaded(99, 0));                         // unknown process
    }
    // Bounds: uint16 access needs both bytes inside the allocation.
    {
        MemoryManager mm; mm.initialize(256, 64, store);
        mm.registerProcess(1, 64);
        assert(mm.isValidAddress(1, 0) && mm.isValidAddress(1, 62));
        assert(!mm.isValidAddress(1, 63) && !mm.isValidAddress(1, 64) && !mm.isValidAddress(1, 0x500));
        assert(!mm.isValidAddress(2, 0));
        mm.writeMemory(1, 0x500, 7); // ignored, no fault
        assert(mm.pagesPagedIn() == 0);
    }
    // Little-endian round trip, including a value straddling a page boundary.
    {
        MemoryManager mm; mm.initialize(256, 64, store);
        mm.registerProcess(1, 256);
        mm.writeMemory(1, 0x10, 0xBEEF);
        assert(mm.readMemory(1, 0x10) == 0xBEEF);
        mm.writeMemory(1, 63, 0x1234); // byte 63 on page 0, byte 64 on page 1
        assert(mm.readMemory(1, 63) == 0x1234 && mm.usedMemory() == 128);
        assert(mm.readMemory(1, 200) == 0); // untouched pages are zero-filled
    }
    // FIFO eviction, backing-store persistence, and reload.
    {
        MemoryManager mm; mm.initialize(128, 64, store); // 2 frames
        mm.registerProcess(1, 128); mm.registerProcess(2, 128);
        mm.writeMemory(1, 0, 42);  // P1 page 0 -> frame 0
        mm.writeMemory(2, 0, 7);   // P2 page 0 -> frame 1
        assert(mm.freeMemory() == 0 && mm.pagesPagedOut() == 0);
        mm.writeMemory(2, 64, 9);  // evicts oldest: P1 page 0
        assert(mm.pagesPagedOut() == 1 && mm.pagesPagedIn() == 3);
        const auto text = slurp(store);
        assert(text.find("PID=1 PAGE=0\n2A 00 00") == 0);
        assert(mm.readMemory(1, 0) == 42); // faults back in, evicting P2 page 0
        assert(mm.pagesPagedOut() == 2 && mm.pagesPagedIn() == 4);
        assert(slurp(store).find("PID=1 PAGE=0") == std::string::npos);
        assert(slurp(store).find("PID=2 PAGE=0") != std::string::npos);
        assert(mm.readMemory(2, 0) == 7 && mm.readMemory(2, 64) == 9);
        // Straddling read with only two frames still works.
        mm.writeMemory(1, 63, 0xA1B2);
        assert(mm.readMemory(1, 63) == 0xA1B2);
    }
    // A single frame: straddling accesses evict each other but stay correct.
    {
        MemoryManager mm; mm.initialize(64, 64, store);
        mm.registerProcess(1, 128);
        mm.writeMemory(1, 63, 0xCAFE);
        assert(mm.readMemory(1, 63) == 0xCAFE && mm.usedMemory() == 64);
    }
    // Release frees frames and drops the process's backing-store pages.
    {
        MemoryManager mm; mm.initialize(64, 64, store);
        mm.registerProcess(1, 128); mm.registerProcess(2, 64);
        mm.writeMemory(1, 0, 1); mm.writeMemory(1, 64, 2); // P1 page 0 swapped out
        assert(slurp(store).find("PID=1 PAGE=0") != std::string::npos);
        mm.releaseProcess(1);
        assert(mm.usedMemory() == 0 && slurp(store).empty());
        assert(mm.ensurePageLoaded(2, 0) && mm.usedMemory() == 64);
        mm.releaseProcess(1); // idempotent
    }
    // Model hooks: idle/active tick accounting, memory roll, release on finish.
    {
        Model m; A::configure(m, 2, 1024, 64, store);
        std::string message;
        assert(m.createProcess("p", 128, message));
        assert(A::memorySize(m, 0) == 128);
        A::tick(m); // one core busy, one idle
        assert(A::active(m) == 1 && A::idle(m) == 1);
        for (int i = 0; i < 5; ++i) A::tick(m);
        assert(m.getSnapshot().finishedProcesses.size() == 1);
        assert(A::memory(m).usedMemory() == 0);
        assert(A::active(m) + A::idle(m) == 12);
        for (int i = 0; i < 200; ++i) {
            const auto size = A::rolls(m);
            assert(size >= 64 && size <= 4096 && (size & (size - 1)) == 0);
        }
    }
    fs::remove_all(dir);
    std::cout << "All memory manager tests passed.\n";
}
