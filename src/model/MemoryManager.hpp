#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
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

// Demand-paged physical memory with global FIFO replacement. Not internally
// synchronized: Model calls it only while holding its own mutex.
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
    // Bytes of a process currently resident in physical frames.
    std::uint64_t residentMemory(std::uint64_t processId) const;

    // Backing-store file writes. With a zero interval (the default) every change is
    // written immediately; otherwise at most once per interval (stretched to 9x the
    // last write's duration for large stores), so a busy scheduler does not rewrite
    // the whole file on every page fault. flushBackingStore() writes
    // pending changes once the interval has passed, or at once when forced.
    void setFlushInterval(std::chrono::milliseconds interval);
    void flushBackingStore(bool force = false);

private:
    using PageKey = std::pair<std::uint64_t, std::uint32_t>;

    int findFreeFrame() const;
    int evictPage();
    std::uint8_t* byteAt(std::uint64_t processId, std::uint64_t address, bool forWrite);
    void syncBackingStoreFile() const;
    void backingStoreChanged();

    std::uint64_t totalMemory_ = 0;
    std::uint64_t frameSize_ = 0;
    std::string backingStorePath_;
    std::vector<std::uint8_t> physicalMemory_;
    std::vector<FrameInfo> frameTable_;
    std::unordered_map<std::uint64_t, std::vector<PageTableEntry>> pageTables_;
    std::unordered_map<std::uint64_t, std::uint64_t> processMemorySize_;
    std::deque<int> fifoFrames_;
    std::map<PageKey, std::vector<std::uint8_t>> backingStore_;
    std::uint64_t pagesIn_ = 0;
    std::uint64_t pagesOut_ = 0;
    bool storeDirty_ = false;
    std::chrono::milliseconds flushInterval_{0};
    std::chrono::steady_clock::time_point lastFlush_{};
    std::chrono::steady_clock::duration lastFlushCost_{};
};
