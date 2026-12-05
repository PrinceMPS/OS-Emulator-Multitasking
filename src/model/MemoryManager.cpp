#include "model/MemoryManager.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>

void MemoryManager::initialize(std::uint64_t totalMemory, std::uint64_t frameSize,
                               std::string backingStorePath) {
    totalMemory_ = totalMemory;
    frameSize_ = frameSize;
    backingStorePath_ = std::move(backingStorePath);
    const std::uint64_t frames = frameSize_ ? totalMemory_ / frameSize_ : 0;
    physicalMemory_.assign(static_cast<std::size_t>(frames * frameSize_), 0);
    frameTable_.assign(static_cast<std::size_t>(frames), FrameInfo{});
    pageTables_.clear();
    processMemorySize_.clear();
    fifoFrames_.clear();
    backingStore_.clear();
    pagesIn_ = pagesOut_ = 0;
    syncBackingStoreFile(); // Start each session with an empty, inspectable store.
    storeDirty_ = false;
    lastFlush_ = std::chrono::steady_clock::now();
}

bool MemoryManager::isInitialized() const { return frameSize_ != 0; }

void MemoryManager::registerProcess(std::uint64_t processId, std::uint64_t memorySize) {
    if (!isInitialized()) return;
    const auto numPages = std::max<std::uint64_t>(1, (memorySize + frameSize_ - 1) / frameSize_);
    // Demand paging: no frames are allocated until the process touches a page.
    pageTables_[processId].assign(static_cast<std::size_t>(numPages), PageTableEntry{});
    processMemorySize_[processId] = memorySize;
}

void MemoryManager::releaseProcess(std::uint64_t processId) {
    auto table = pageTables_.find(processId);
    if (table == pageTables_.end()) return;
    for (const auto& entry : table->second) {
        if (!entry.valid) continue;
        frameTable_[static_cast<std::size_t>(entry.frameIndex)] = FrameInfo{};
        fifoFrames_.erase(std::remove(fifoFrames_.begin(), fifoFrames_.end(), entry.frameIndex),
                          fifoFrames_.end());
    }
    pageTables_.erase(table);
    processMemorySize_.erase(processId);

    bool storeChanged = false;
    for (auto it = backingStore_.lower_bound({processId, 0});
         it != backingStore_.end() && it->first.first == processId;) {
        it = backingStore_.erase(it);
        storeChanged = true;
    }
    if (storeChanged) backingStoreChanged();
}

int MemoryManager::findFreeFrame() const {
    for (std::size_t i = 0; i < frameTable_.size(); ++i)
        if (!frameTable_[i].occupied) return static_cast<int>(i);
    return -1;
}

int MemoryManager::evictPage() {
    if (fifoFrames_.empty()) return -1;
    const int frame = fifoFrames_.front();
    fifoFrames_.pop_front();
    const auto victim = frameTable_[static_cast<std::size_t>(frame)];
    const auto begin = physicalMemory_.begin() + static_cast<std::ptrdiff_t>(frame * frameSize_);
    backingStore_[{victim.processId, victim.pageNumber}].assign(
        begin, begin + static_cast<std::ptrdiff_t>(frameSize_));
    ++pagesOut_;
    pageTables_[victim.processId][victim.pageNumber] = PageTableEntry{};
    frameTable_[static_cast<std::size_t>(frame)] = FrameInfo{};
    backingStoreChanged();
    return frame;
}

bool MemoryManager::ensurePageLoaded(std::uint64_t processId, std::uint32_t pageNumber) {
    auto table = pageTables_.find(processId);
    if (table == pageTables_.end() || pageNumber >= table->second.size()) return false;
    if (table->second[pageNumber].valid) return true;

    // Page fault.
    int frame = findFreeFrame();
    if (frame < 0) frame = evictPage();
    if (frame < 0) return false;

    const auto offset = static_cast<std::ptrdiff_t>(frame * frameSize_);
    auto stored = backingStore_.find({processId, pageNumber});
    if (stored != backingStore_.end()) {
        std::copy(stored->second.begin(), stored->second.end(), physicalMemory_.begin() + offset);
        backingStore_.erase(stored); // The resident copy is now authoritative.
        backingStoreChanged();
    } else {
        std::fill_n(physicalMemory_.begin() + offset, frameSize_, std::uint8_t{0});
    }
    ++pagesIn_;
    frameTable_[static_cast<std::size_t>(frame)] = {processId, pageNumber, true};
    table->second[pageNumber] = {frame, true, false};
    fifoFrames_.push_back(frame);
    return true;
}

bool MemoryManager::isValidAddress(std::uint64_t processId, std::uint64_t address) const {
    auto it = processMemorySize_.find(processId);
    // uint16 access: both bytes must lie inside the process's allocation.
    return it != processMemorySize_.end() && address < it->second &&
           it->second - address >= sizeof(std::uint16_t);
}

std::uint8_t* MemoryManager::byteAt(std::uint64_t processId, std::uint64_t address, bool forWrite) {
    const auto page = static_cast<std::uint32_t>(address / frameSize_);
    if (!ensurePageLoaded(processId, page)) return nullptr;
    auto& entry = pageTables_[processId][page];
    if (forWrite) entry.dirty = true;
    return &physicalMemory_[static_cast<std::size_t>(entry.frameIndex * frameSize_ + address % frameSize_)];
}

// Little-endian. Each byte is fetched separately, since loading the second
// byte's page may evict the first byte's page when memory is tight.
std::uint16_t MemoryManager::readMemory(std::uint64_t processId, std::uint64_t address) {
    if (!isInitialized() || !isValidAddress(processId, address)) return 0;
    const auto* low = byteAt(processId, address, false);
    const std::uint16_t lo = low ? *low : 0;
    const auto* high = byteAt(processId, address + 1, false);
    const std::uint16_t hi = high ? *high : 0;
    return static_cast<std::uint16_t>(lo | (hi << 8));
}

void MemoryManager::writeMemory(std::uint64_t processId, std::uint64_t address, std::uint16_t value) {
    if (!isInitialized() || !isValidAddress(processId, address)) return;
    if (auto* low = byteAt(processId, address, true)) *low = static_cast<std::uint8_t>(value & 0xFF);
    if (auto* high = byteAt(processId, address + 1, true)) *high = static_cast<std::uint8_t>(value >> 8);
}

std::uint64_t MemoryManager::totalMemory() const { return totalMemory_; }

std::uint64_t MemoryManager::usedMemory() const {
    const auto occupied = std::count_if(frameTable_.begin(), frameTable_.end(),
                                        [](const FrameInfo& f) { return f.occupied; });
    return static_cast<std::uint64_t>(occupied) * frameSize_;
}

std::uint64_t MemoryManager::freeMemory() const { return totalMemory_ - usedMemory(); }
std::uint64_t MemoryManager::frameSize() const { return frameSize_; }
std::uint64_t MemoryManager::pagesPagedIn() const { return pagesIn_; }
std::uint64_t MemoryManager::pagesPagedOut() const { return pagesOut_; }

std::uint64_t MemoryManager::residentMemory(std::uint64_t processId) const {
    const auto table = pageTables_.find(processId);
    if (table == pageTables_.end()) return 0;
    const auto pages = std::count_if(table->second.begin(), table->second.end(),
                                     [](const PageTableEntry& e) { return e.valid; });
    return static_cast<std::uint64_t>(pages) * frameSize_;
}

void MemoryManager::setFlushInterval(std::chrono::milliseconds interval) { flushInterval_ = interval; }

void MemoryManager::backingStoreChanged() {
    storeDirty_ = true;
    flushBackingStore();
}

void MemoryManager::flushBackingStore(bool force) {
    using Clock = std::chrono::steady_clock;
    if (!storeDirty_) return;
    const auto start = Clock::now();
    if (!force && flushInterval_.count() > 0) {
        // Wait at least the interval, and at least 9x the last write's duration, so
        // rewriting a large store never takes more than ~10% of the scheduler's time.
        const auto wait = std::max<Clock::duration>(flushInterval_, 9 * lastFlushCost_);
        if (start - lastFlush_ < wait) return;
    }
    syncBackingStoreFile();
    storeDirty_ = false;
    lastFlush_ = Clock::now();
    lastFlushCost_ = lastFlush_ - start;
}

// Format:
//   PID=1 PAGE=2
//   00 00 2A 00 ...   (16 bytes per row)
void MemoryManager::syncBackingStoreFile() const {
    if (backingStorePath_.empty()) return;
    std::ofstream out(backingStorePath_, std::ios::trunc);
    if (!out) return;
    char hex[4];
    for (const auto& [key, bytes] : backingStore_) {
        out << "PID=" << key.first << " PAGE=" << key.second << '\n';
        for (std::size_t i = 0; i < bytes.size(); ++i) {
            std::snprintf(hex, sizeof(hex), "%02X", bytes[i]);
            out << hex << ((i % 16 == 15 || i + 1 == bytes.size()) ? '\n' : ' ');
        }
    }
}
