#pragma once

#include "model/SystemSnapshot.hpp"
#include "model/MemoryManager.hpp"
#include "model/Process.hpp"
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_set>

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

// Owns processes and the background clock. All access is synchronized.
class Model : public ISnapshotProvider {
public:
    ~Model();
    bool initialize(const std::string& path, std::string& message);
    bool initialized() const;
    bool createProcess(const std::string& name, std::string& message); // random memory size
    bool createProcess(const std::string& name, std::uint64_t memorySize, std::string& message);
    bool createProcessWithInstructions(const std::string& name, std::uint64_t memorySize,
                                       std::vector<Instruction> program, std::string& message);
    ViolationInfo getViolation(const std::string& name) const;
    std::string processSmiReport() const;
    std::string vmstatReport() const;
    bool canAttach(const std::string& name) const;
    std::string processInfo(const std::string& name) const;
    std::string utilization() const;
    std::string setGenerating(bool enabled);
  
    SystemSnapshot getSnapshot() const override;

private:
    friend struct ModelTestAccess;
    struct Entry {
        std::unique_ptr<Process> process;
        std::uint64_t total;
        std::uint64_t memorySize = 0;
        int core = -1;
        bool queued = false;
        std::uint64_t delay = 0;
        std::string timestamp;
        std::vector<std::string> formattedLogs;
    };
    struct Core { Entry* entry = nullptr; std::uint64_t slice = 0; };
    void run();
    void advance();
    void create(const std::string& name, std::uint64_t memorySize);
    bool tryCreate(const std::string& name, std::uint64_t memorySize, std::string& message);
    std::uint64_t rollMemorySize() const;
    bool pagesReady(const Process& process);
    void enqueue(Entry* entry);
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::thread worker_;
    Configuration config_;
    MemoryManager memoryManager_; // declared before processes_ so it outlives them
    bool initialized_ = false, stopping_ = false, generating_ = false;
    std::uint64_t tick_ = 0, nextId_ = 1, nextBatch_ = 0;
    std::uint64_t idleTicks_ = 0, activeTicks_ = 0;
    std::vector<std::unique_ptr<Entry>> processes_;
    std::deque<Entry*> ready_;
    std::unordered_set<std::string> names_;  // every process name, for O(1) duplicate checks
    std::vector<Entry*> sleeping_;          // processes released by SLEEP, awaiting wake-up
    std::vector<Core> cores_;
};
