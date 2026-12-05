#include "view/ProcessReportView.hpp"
#include "view/MemoryView.hpp"
#include "model/Model.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <random>
#include <sstream>
#include <stdexcept>
#include <unordered_map>

SystemSnapshot Model::getSnapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);

    SystemSnapshot snap;
    unsigned used = 0;
    for (const auto& core : cores_) if (core.entry) ++used;
    snap.coresUsed = used;
    snap.coresAvailable = static_cast<uint32_t>(cores_.size() - used);
    snap.cpuUtilization = cores_.empty() ? 0 : static_cast<uint32_t>((100.0 * used) / cores_.size());
    snap.totalMemory = memoryManager_.totalMemory();
    snap.usedMemory = memoryManager_.usedMemory();
    snap.freeMemory = memoryManager_.freeMemory();
    snap.pagesPagedIn = memoryManager_.pagesPagedIn();
    snap.pagesPagedOut = memoryManager_.pagesPagedOut();
    snap.idleTicks = idleTicks_;
    snap.activeTicks = activeTicks_;
    snap.totalTicks = idleTicks_ + activeTicks_;

    for (const auto& entry : processes_) {
        const auto& process = *entry->process;
        const auto& ts = entry->timestamp;
        const bool terminated = process.state() == Process::State::Finished ||
                                process.state() == Process::State::Violated;
        auto& list = terminated ? snap.finishedProcesses : snap.runningProcesses;
        list.emplace_back(process.name(), ts, terminated ? -1 : entry->core,
                          process.executedInstructions(), entry->total);
        auto& item = list.back();
        item.id = process.id();
        item.memoryUsage = entry->memorySize;
        item.residentMemory = terminated ? 0 : memoryManager_.residentMemory(process.id());
        if (process.state() == Process::State::Violated) item.status = "Violated";
        else if (process.state() == Process::State::Finished) item.status = "Finished";
        else item.status = entry->core >= 0 ? "Running" :
            process.state() == Process::State::Sleeping && process.wakeTick() > tick_ ? "Sleeping" : "Ready";
    }
    return snap;
}

namespace {
std::string currentTimestamp() {
    auto now = std::chrono::system_clock::now();
    auto in_time_t = std::chrono::system_clock::to_time_t(now);
    std::tm bt{};
#if defined(_WIN32)
    localtime_s(&bt, &in_time_t);
#else
    localtime_r(&in_time_t, &bt);
#endif
    char buf[64];
    std::strftime(buf, sizeof(buf), "%m/%d/%Y %I:%M:%S%p", &bt);
    return std::string(buf);
}

Configuration readConfig(const std::string& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("Cannot open " + path);
    std::unordered_map<std::string, std::string> values;
    std::string line;
    while (std::getline(file, line)) {
        std::istringstream row(line);
        std::string key, value, extra;
        if (!(row >> key)) continue;
        if (!(row >> value) || row >> extra || !values.emplace(key, value).second)
            throw std::runtime_error("Invalid or duplicate configuration: " + key);
    }
    const std::vector<std::string> keys = {"num-cpu", "scheduler", "quantum-cycles",
        "batch-process-freq", "min-ins", "max-ins",
        "max-overall-mem", "mem-per-frame", "min-mem-per-proc", "max-mem-per-proc"};
    if (values.size() != keys.size() + 1) throw std::runtime_error("Expected eleven configuration settings");
    for (const auto& key : keys)
        if (!values.count(key)) throw std::runtime_error("Missing configuration: " + key);
    if (values.count("delay-per-exec") == values.count("delays-per-exec"))
        throw std::runtime_error("Missing or duplicate configuration: delay-per-exec");
    auto number = [&](const std::string& key, std::uint64_t low, std::uint64_t high) {
        const auto& value = values.at(key);
        if (value.empty() || value.find_first_not_of("0123456789") != std::string::npos)
            throw std::runtime_error("Invalid number for " + key);
        const auto result = std::stoull(value);
        if (result < low || result > high) throw std::runtime_error("Out of range: " + key);
        return static_cast<std::uint64_t>(result);
    };
    constexpr std::uint64_t maximum = std::uint64_t{1} << 32;
    Configuration result;
    result.cpus = static_cast<unsigned>(number("num-cpu", 1, 128));
    result.scheduler = values.at("scheduler");
    if (result.scheduler.size() >= 2 && result.scheduler.front() == '"' && result.scheduler.back() == '"')
        result.scheduler = result.scheduler.substr(1, result.scheduler.size() - 2);
    if (result.scheduler != "fcfs" && result.scheduler != "rr")
        throw std::runtime_error("scheduler must be fcfs or rr");
    result.quantum = number("quantum-cycles", 0, maximum);
    result.batchFrequency = number("batch-process-freq", 1, maximum);
    result.minInstructions = number("min-ins", 1, maximum);
    result.maxInstructions = number("max-ins", 1, maximum);
    result.delay = number(values.count("delay-per-exec") ? "delay-per-exec" : "delays-per-exec", 0, maximum);
    if (result.minInstructions > result.maxInstructions)
        throw std::runtime_error("min-ins must not exceed max-ins");
    // MO2: every memory setting is a power of two in [2^6, 2^16] bytes.
    auto memory = [&](const std::string& key) {
        const auto value = number(key, 8, 65536);  // NOTE: Specs say that values should be [2^6, 2^16]. 
                                                   // As given specifications in quiz questions are out of range, however, the minimum is adjusted to 2^3 (8).
        if (value & (value - 1)) throw std::runtime_error(key + " must be a power of two");
        return value;
    };
    result.maxOverallMem = memory("max-overall-mem");
    result.memPerFrame = memory("mem-per-frame");
    result.minMemPerProc = memory("min-mem-per-proc");
    result.maxMemPerProc = memory("max-mem-per-proc");
    if (result.memPerFrame > result.maxOverallMem)
        throw std::runtime_error("mem-per-frame must not exceed max-overall-mem");
    if (result.minMemPerProc > result.maxMemPerProc)
        throw std::runtime_error("min-mem-per-proc must not exceed max-mem-per-proc");
    return result;
}

std::uint64_t instructionCount(const std::vector<Instruction>& program) {
    std::uint64_t count = 0;
    for (const auto& instruction : program)
        count += instruction.type == Instruction::Type::For
            ? instruction.repeats * instructionCount(instruction.body) : 1;
    return count;
}
}

Model::~Model() {
    { std::lock_guard<std::mutex> lock(mutex_); stopping_ = true; }
    changed_.notify_all();
    if (worker_.joinable()) worker_.join();
    memoryManager_.flushBackingStore(true); // Leave the final state on disk.
}

bool Model::initialize(const std::string& path, std::string& message) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (initialized_) { message = "Already initialized."; return false; }
    try {
        config_ = readConfig(path);
        memoryManager_.initialize(config_.maxOverallMem, config_.memPerFrame);
        // Rewrite the backing-store file at most every 100 ms instead of on every fault.
        memoryManager_.setFlushInterval(std::chrono::milliseconds(100));
        cores_.resize(config_.cpus);
        worker_ = std::thread(&Model::run, this);
        initialized_ = true;
        message = "Initialized: " + std::to_string(config_.cpus) + " CPUs, scheduler " + config_.scheduler + ".";
        return true;
    } catch (const std::exception& error) {
        message = std::string("Initialization failed: ") + error.what();
        return false;
    }
}

bool Model::initialized() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return initialized_;
}

void Model::enqueue(Entry* entry) {
    ready_.push_back(entry);
    entry->queued = true;
}

void Model::create(const std::string& name, std::uint64_t memorySize) {
    std::mt19937 random(static_cast<std::uint32_t>(nextId_));
    const auto count = std::uniform_int_distribution<std::uint64_t>(
        config_.minInstructions, config_.maxInstructions)(random);
    const auto seed = static_cast<std::uint32_t>(random());
    // Unit tests may mark a model initialized without configuring a memory manager.
    MemoryManager* memory = memoryManager_.isInitialized() ? &memoryManager_ : nullptr;
    auto entry = std::make_unique<Entry>();
    // The program is generated when the process first gets a core, not now: with
    // batch-process-freq 1, thousands of queued processes would otherwise each hold
    // a full program (about 300 KB for 1000-2000 instructions).
    entry->process = std::make_unique<Process>(nextId_, name,
        Process::ProgramFactory([name, count, seed, memorySize] {
            return generateProgram(name, static_cast<std::size_t>(count), seed, memorySize);
        }),
        memorySize, memory);
    entry->total = count; // generateProgram yields exactly `count` executed instructions
    entry->memorySize = memorySize;
    entry->delay = config_.delay;
    entry->timestamp = currentTimestamp();
    processes_.push_back(std::move(entry));
    memoryManager_.registerProcess(nextId_, memorySize);
    try { enqueue(processes_.back().get()); names_.insert(name); }
    catch (...) { memoryManager_.releaseProcess(nextId_); processes_.pop_back(); throw; }
    ++nextId_;
}

// Power-of-two size in [min-mem-per-proc, max-mem-per-proc], seeded by process ID.
std::uint64_t Model::rollMemorySize() const {
    unsigned low = 0, high = 0;
    while (low < 63 && (std::uint64_t{1} << low) < config_.minMemPerProc) ++low;
    while (high < 63 && (std::uint64_t{2} << high) <= config_.maxMemPerProc) ++high;
    if (low > high) return config_.minMemPerProc;
    std::mt19937 random(static_cast<std::uint32_t>(nextId_ * 2654435761u));
    return std::uint64_t{1} << std::uniform_int_distribution<unsigned>(low, high)(random);
}

// Demand paging: fault in every page the next instruction needs before it runs.
bool Model::pagesReady(const Process& process) {
    if (!memoryManager_.isInitialized()) return true;
    for (auto page : process.requiredPages(memoryManager_.frameSize()))
        if (!memoryManager_.ensurePageLoaded(process.id(), page)) return false;
    return true;
}

bool Model::createProcess(const std::string& name, std::string& message) {
    std::lock_guard<std::mutex> lock(mutex_);
    return tryCreate(name, rollMemorySize(), message);
}

bool Model::createProcess(const std::string& name, std::uint64_t memorySize, std::string& message) {
    std::lock_guard<std::mutex> lock(mutex_);
    return tryCreate(name, memorySize, message);
}

bool Model::tryCreate(const std::string& name, std::uint64_t memorySize, std::string& message) {
    if (!initialized_) { message = "Run initialize first."; return false; }
    if (name.empty()) { message = "Process name cannot be empty."; return false; }
    if (names_.count(name)) { message = "Process " + name + " already exists."; return false; }
    try { create(name, memorySize); }
    catch (const std::exception& error) { message = std::string("Cannot create process: ") + error.what(); return false; }
    message = "Created process " + name + ".";
    return true;
}

bool Model::createProcessWithInstructions(const std::string& name, std::uint64_t memorySize,
                                          std::vector<Instruction> program, std::string& message) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_) { message = "Run initialize first."; return false; }
    if (name.empty()) { message = "Process name cannot be empty."; return false; }
    if (names_.count(name)) { message = "Process " + name + " already exists."; return false; }
    try {
        const auto total = instructionCount(program);
        auto entry = std::make_unique<Entry>();
        entry->process = std::make_unique<Process>(nextId_, name, std::move(program), memorySize, &memoryManager_);
        entry->total = total; entry->memorySize = memorySize; entry->delay = config_.delay;
        entry->timestamp = currentTimestamp();
        processes_.push_back(std::move(entry));
        try { memoryManager_.registerProcess(nextId_, memorySize); enqueue(processes_.back().get()); names_.insert(name); }
        catch (...) { memoryManager_.releaseProcess(nextId_); processes_.pop_back(); throw; }
        ++nextId_; message = "Created process " + name + "."; return true;
    } catch (const std::exception& error) { message = std::string("Cannot create process: ") + error.what(); return false; }
}

ViolationInfo Model::getViolation(const std::string& name) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& entry : processes_) {
        const auto& process=*entry->process;
        if (process.name()==name && process.state()==Process::State::Violated)
            return {true,process.violationTimestamp(),process.violationAddress()};
    }
    return {};
}
std::string Model::processSmiReport() const {
    return MemoryView::renderProcessSmi(getSnapshot());
}
std::string Model::vmstatReport() const {
    return MemoryView::renderVmstat(getSnapshot());
}

bool Model::canAttach(const std::string& name) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& entry : processes_)
        if (entry->process->name() == name)
            return entry->process->state() != Process::State::Violated;
    return false;
}

std::string Model::processInfo(const std::string& name) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& entry : processes_) {
        const auto& process = *entry->process;
        if (process.name() != name) continue;
        std::ostringstream out;
        out << "Process name: " << name << "\nID: " << process.id() << "\nLogs:\n";
        for (const auto& log : entry->formattedLogs) out << log << '\n';
        out << '\n';
        if (process.state() == Process::State::Finished) out << "Finished!\n";
        else if (process.state() == Process::State::Violated)
            out << "Process " << name << " shut down due to memory access violation error that occurred at "
                << process.violationTimestamp() << ". " << process.violationAddress() << " invalid.\n";
        else out << "Current instruction line: " << process.executedInstructions()
                 << "\nLines of code: " << entry->total << '\n';
        return out.str();
    }
    return "Process " + name + " not found.";
}

std::string Model::utilization() const {
    return ProcessReportView::renderToString(getSnapshot());
}

std::string Model::setGenerating(bool enabled) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_) return "Run initialize first.";
    if (generating_ == enabled) return enabled ? "Process generation is already running." : "Process generation is already stopped.";
    generating_ = enabled;
    nextBatch_ = tick_ + config_.batchFrequency;
    return enabled ? "Process generation started." : "Process generation stopped; existing processes continue.";
}

void Model::run() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stopping_) {
        if (changed_.wait_for(lock, std::chrono::milliseconds(1), [this] { return stopping_; })) break;
        advance();
    }
}

void Model::advance() {
    ++tick_;
    if (generating_ && tick_ >= nextBatch_) {
        std::string name;
        auto suffix = nextId_;
        do name = "p" + std::to_string(suffix++); while (names_.count(name));
        try { create(name, rollMemorySize()); } catch (const std::exception&) { generating_ = false; }
        nextBatch_ = tick_ + config_.batchFrequency;
    }
    // Wake sleepers whose time has come, queued in creation (ID) order.
    std::vector<Entry*> woken;
    for (auto it = sleeping_.begin(); it != sleeping_.end();) {
        Entry* entry = *it;
        if (entry->process->state() != Process::State::Sleeping) { it = sleeping_.erase(it); continue; }
        if (entry->process->wakeTick() <= tick_ && !entry->queued && entry->core < 0) {
            woken.push_back(entry);
            it = sleeping_.erase(it);
        } else ++it;
    }
    std::sort(woken.begin(), woken.end(),
              [](const Entry* a, const Entry* b) { return a->process->id() < b->process->id(); });
    for (auto* entry : woken) enqueue(entry);
    // Avoid dispatching more processes concurrently than there are physical
    // frames. Otherwise a one-frame configuration can report every CPU busy
    // while all cores continuously replace the same frame between instructions.
    std::size_t dispatchLimit = cores_.size();
    if (memoryManager_.isInitialized() && memoryManager_.frameSize() > 0) {
        dispatchLimit = std::min<std::size_t>(dispatchLimit,
            memoryManager_.totalMemory() / memoryManager_.frameSize());
    }
    for (std::size_t index = 0; index < dispatchLimit; ++index) {
        auto& core = cores_[index];
        if (!core.entry && !ready_.empty()) {
            core.entry = ready_.front(); ready_.pop_front();
            core.entry->process->ensureLoaded();
            core.entry->queued = false;
            core.entry->core = static_cast<int>(index);
            core.slice = 0;
        }
    }
    // Dispatch all cores before executing, preventing a requeued process from
    // running on a second core during the same tick.
    for (auto& core : cores_) {
        if (!core.entry) { ++idleTicks_; continue; }
        ++activeTicks_;
        ++core.slice;
        bool executed = false;
        if (core.entry->delay) --core.entry->delay;
        else if (pagesReady(*core.entry->process)) {
            const auto oldLogCount = core.entry->process->logs().size();
            core.entry->process->step(tick_);
            const auto& logs = core.entry->process->logs();
            for (auto i = oldLogCount; i < logs.size(); ++i)
                core.entry->formattedLogs.push_back("(" + currentTimestamp() + ") Core:" +
                    std::to_string(core.entry->core) + " \"" + logs[i] + "\"");
            core.entry->delay = config_.delay;
            executed = true;
        }
        auto state = core.entry->process->state();
        if (executed && (state == Process::State::Finished || state == Process::State::Violated)) {
            memoryManager_.releaseProcess(core.entry->process->id());
            core.entry->core = -1; core.entry = nullptr;
        } else if (executed && state == Process::State::Sleeping) {
            sleeping_.push_back(core.entry);
            core.entry->core = -1; core.entry = nullptr;
        } else if (config_.scheduler == "rr" && core.slice >= config_.quantum) {
            enqueue(core.entry);
            core.entry->core = -1; core.entry = nullptr;
        }
    }
    memoryManager_.flushBackingStore(); // Writes pending changes once the interval has passed.
}
