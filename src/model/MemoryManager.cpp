#include "model/MemoryManager.hpp"

// #1 contract stubs. Member A replaces these in #3 / #4.

void MemoryManager::initialize(std::uint64_t totalMemory, std::uint64_t frameSize,
                               std::string backingStorePath) {
    totalMemory_ = totalMemory;
    frameSize_ = frameSize;
    backingStorePath_ = std::move(backingStorePath);
}
bool MemoryManager::isInitialized() const { return frameSize_ != 0; }
void MemoryManager::registerProcess(std::uint64_t processId, std::uint64_t memorySize) {
    processMemorySize_[processId] = memorySize;
}
void MemoryManager::releaseProcess(std::uint64_t processId) { processMemorySize_.erase(processId); }
bool MemoryManager::ensurePageLoaded(std::uint64_t, std::uint32_t) { return true; }
bool MemoryManager::isValidAddress(std::uint64_t processId, std::uint64_t address) const {
    auto it = processMemorySize_.find(processId);
    return it != processMemorySize_.end() && address + sizeof(std::uint16_t) <= it->second;
}
std::uint16_t MemoryManager::readMemory(std::uint64_t, std::uint64_t) { return 0; }
void MemoryManager::writeMemory(std::uint64_t, std::uint64_t, std::uint16_t) {}
std::uint64_t MemoryManager::totalMemory() const { return totalMemory_; }
std::uint64_t MemoryManager::usedMemory() const { return 0; }
std::uint64_t MemoryManager::freeMemory() const { return totalMemory_; }
std::uint64_t MemoryManager::frameSize() const { return frameSize_; }
std::uint64_t MemoryManager::pagesPagedIn() const { return 0; }
std::uint64_t MemoryManager::pagesPagedOut() const { return 0; }
int MemoryManager::findFreeFrame() const { return -1; }
int MemoryManager::evictPage() { return -1; }
std::uint8_t* MemoryManager::byteAt(std::uint64_t, std::uint64_t, bool) { return nullptr; }
void MemoryManager::syncBackingStoreFile() const {}
