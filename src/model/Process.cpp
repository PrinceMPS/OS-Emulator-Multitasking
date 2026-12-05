#include "model/Process.hpp"
#include "model/MemoryManager.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>
#include <random>
#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <string>

namespace {
std::uint16_t clamp(std::int64_t value) {
    return static_cast<std::uint16_t>(std::clamp<std::int64_t>(value, 0, 65535));
}

std::string wallClock() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t time = std::chrono::system_clock::to_time_t(now);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &time);
#else
    localtime_r(&time, &local);
#endif
    char buffer[9]{};
    std::strftime(buffer, sizeof(buffer), "%H:%M:%S", &local);
    return buffer;
}
} // namespace



std::vector<Instruction> generateProgram(const std::string& processName,
                                         std::size_t count, std::uint32_t seed,
                                         std::uint64_t memorySize) {
    std::mt19937 random(seed);
    std::vector<Instruction> program;
    program.reserve(count);

    const auto randomAddress = [&]() -> std::uint64_t {
        // Any in-bounds uint16 address in [0, memorySize - 2], unaligned included, so
        // generated workloads also exercise accesses that straddle a page boundary.
        if (memorySize < 2) return 0;
        return static_cast<std::uint64_t>(random()) % (memorySize - 1);
    };

    for (std::size_t i = 0; i < count; ++i) {
        const auto value = static_cast<std::int64_t>(random() % 65536);
        switch (random() % 8) {
        case 0: program.push_back(Instruction::print("Hello world from " + processName + "!")); break;
        case 1: program.push_back(Instruction::declare("x", value)); break;
        case 2: program.push_back(Instruction::add("x", std::string("x"), value)); break;
        case 3: program.push_back(Instruction::subtract("x", std::string("x"), value)); break;
        // Keep generated workloads moving so concurrent jobs can expose memory
        // pressure; long random sleeps made a five-second paging run mostly idle.
        case 4: program.push_back(Instruction::sleep(random() % 4)); break;
        case 5: {
            const auto repeats = static_cast<std::uint32_t>(
                std::min<std::size_t>(count - i, 1 + random() % 3));
            program.push_back(Instruction::loop({Instruction::print(
                "Hello world from " + processName + "!")}, repeats));
            i += repeats - 1;
            break;
        }
        case 6:
            program.push_back(Instruction::read("x", randomAddress()));
            break;
        case 7:
            program.push_back(Instruction::write(randomAddress(), std::string("x")));
            break;
        }
    }
    return program;
}

namespace {
void validate(const std::vector<Instruction>& program, unsigned depth = 0) {
    for (const auto& instruction : program) {
        using Type = Instruction::Type;
        if (instruction.type == Type::For) {
            if (depth == 3) throw std::invalid_argument("FOR nesting exceeds three levels");
            validate(instruction.body, depth + 1);
        } else if (instruction.type == Type::Sleep) {
            const auto* ticks = std::get_if<std::int64_t>(&instruction.left);
            if (!ticks || *ticks < 0 || *ticks > 255)
                throw std::invalid_argument("SLEEP requires uint8 ticks");
        } else if (instruction.type == Type::Declare || instruction.type == Type::Add ||
                   instruction.type == Type::Subtract || instruction.type == Type::Read) {
            if (instruction.target.empty()) throw std::invalid_argument("Variable name is empty");
            if (instruction.type == Type::Read && !std::holds_alternative<std::int64_t>(instruction.left))
                throw std::invalid_argument("READ requires numeric address");
        } else if (instruction.type == Type::Write) {
            if (!std::holds_alternative<std::int64_t>(instruction.left))
                throw std::invalid_argument("WRITE requires numeric address");
            if (const auto* variable = std::get_if<std::string>(&instruction.right);
                variable && variable->empty()) {
                throw std::invalid_argument("Variable name is empty");
            }
        }
    }
}
}

Instruction Instruction::print(std::string message, std::optional<std::string> variable) {
    Instruction result{Type::Print, std::move(message)};
    result.printVariable = std::move(variable);
    return result;
}
Instruction Instruction::declare(std::string variable, std::int64_t value) {
    Instruction result{Type::Declare, std::move(variable)};
    result.left = value;
    return result;
}
Instruction Instruction::add(std::string target, Operand left, Operand right) {
    Instruction result{Type::Add, std::move(target)};
    result.left = std::move(left);
    result.right = std::move(right);
    return result;
}
Instruction Instruction::subtract(std::string target, Operand left, Operand right) {
    auto result = add(std::move(target), std::move(left), std::move(right));
    result.type = Type::Subtract;
    return result;
}
Instruction Instruction::sleep(unsigned ticks) {
    if (ticks > 255) throw std::invalid_argument("SLEEP requires uint8 ticks");
    Instruction result{Type::Sleep, {}};
    result.left = static_cast<std::int64_t>(ticks);
    return result;
}
Instruction Instruction::loop(std::vector<Instruction> body, std::uint32_t repeats) {
    Instruction result{Type::For, {}};
    result.body = std::move(body);
    result.repeats = repeats;
    return result;
}

Instruction Instruction::read(std::string variable, std::uint64_t address) {
    Instruction result{Type::Read, std::move(variable)};
    result.left = static_cast<std::int64_t>(address);
    return result;
}
Instruction Instruction::write(std::uint64_t address, Operand value) {
    Instruction result{Type::Write, {}};
    result.left = static_cast<std::int64_t>(address);
    result.right = std::move(value);
    return result;
}

Process::Process(std::uint64_t id, std::string name, std::vector<Instruction> program,
                 std::uint64_t memorySize, MemoryManager* memoryManager)
    : id_(id), name_(std::move(name)), program_(std::move(program)),
      memorySize_(memorySize), memoryManager_(memoryManager) {
    validate(program_);
    stack_.push_back({&program_, 0, 1});
    normalize();
}

Process::Process(std::uint64_t id, std::string name, ProgramFactory factory,
                 std::uint64_t memorySize, MemoryManager* memoryManager)
    : id_(id), name_(std::move(name)), factory_(std::move(factory.make)),
      memorySize_(memorySize), memoryManager_(memoryManager) {}

void Process::ensureLoaded() {
    if (!factory_) return;
    auto factory = std::move(factory_);
    factory_ = nullptr;
    program_ = factory();
    validate(program_);
    stack_.push_back({&program_, 0, 1});
    normalize();
}

void Process::releaseProgram() {
    stack_.clear();
    std::vector<Instruction>().swap(program_); // actually return the memory
    factory_ = nullptr;
}

void Process::normalize() {
    if (state_ == State::Violated) return;
    while (!stack_.empty()) {
        auto& frame = stack_.back();
        if (frame.index == frame.instructions->size()) {
            if (--frame.remaining != 0) frame.index = 0;
            else stack_.pop_back();
            continue;
        }
        const auto& instruction = (*frame.instructions)[frame.index];
        if (instruction.type != Instruction::Type::For) return;
        ++frame.index;
        if (instruction.repeats && !instruction.body.empty())
            stack_.push_back({&instruction.body, 0, instruction.repeats});
    }
    state_ = State::Finished;
    variables_.clear();
    releaseProgram();
}

bool Process::canWriteVariable(const std::string& variable) const {
    return variables_.count(variable) > 0 || variables_.size() < maxVariables;
}

std::uint16_t Process::readVariable(const std::string& variable) const {
    const auto it = variables_.find(variable);
    return it != variables_.end() ? it->second : 0;
}

std::int64_t Process::resolve(const Operand& operand) {
    if (const auto* literal = std::get_if<std::int64_t>(&operand)) return clamp(*literal);
    const auto& name = std::get<std::string>(operand);
    const auto it = variables_.find(name);
    if (it != variables_.end()) return it->second;
    if (variables_.size() < maxVariables) return variables_[name] = 0;
    return 0;
}

Process::StepResult Process::step(std::uint64_t tick) {
    if (state_ == State::Finished || state_ == State::Violated) return StepResult::Finished;
    if (state_ == State::Sleeping && tick < wakeTick_) return StepResult::Sleeping;
    ensureLoaded();
    state_ = State::Ready;
    // A final SLEEP retains variables until its wake tick.
    normalize();
    if (state_ == State::Finished || state_ == State::Violated) return StepResult::Finished;
    auto& frame = stack_.back();
    const auto& instruction = (*frame.instructions)[frame.index++];
    using Type = Instruction::Type;
    switch (instruction.type) {
    case Type::Print:
        logs_.push_back(instruction.target + (instruction.printVariable
            ? std::to_string(readVariable(*instruction.printVariable)) : ""));
        break;
    case Type::Declare:
        if (canWriteVariable(instruction.target))
            variables_[instruction.target] = clamp(resolve(instruction.left));
        break;
    case Type::Add:
    case Type::Subtract: {
        if (!canWriteVariable(instruction.target)) break;
        variables_.emplace(instruction.target, 0);
        const auto lhs = resolve(instruction.left);
        const auto rhs = resolve(instruction.right);
        variables_[instruction.target] = clamp(
            instruction.type == Type::Add ? lhs + rhs : lhs - rhs);
        break;
    }
    case Type::Sleep: {
        const auto ticks = static_cast<std::uint64_t>(std::get<std::int64_t>(instruction.left));
        if (tick > std::numeric_limits<std::uint64_t>::max() - ticks)
            wakeTick_ = std::numeric_limits<std::uint64_t>::max();
        else wakeTick_ = tick + ticks;
        state_ = State::Sleeping;
        break;
    }
    case Type::For: break; // normalize handles loop control without expanding the program.
    case Type::Read:  // #1 contract stub; Member B implements in #6.
    case Type::Write: {
        const auto signedAddress = std::get<std::int64_t>(instruction.left);
        const bool nonNegative = signedAddress >= 0;
        const auto address = nonNegative 
        ? static_cast<std::uint64_t>(signedAddress) : std::uint64_t{0};

        const bool valid = nonNegative &&
        (memoryManager_
            ? memoryManager_->isValidAddress(id_, address)
            : (address <= memorySize_ &&
            memorySize_ - address >= sizeof(std::uint16_t)));

        if (!valid){
            state_ = State::Violated;
            violationTimestamp_ = wallClock();

            std::ostringstream formatted;
            formatted << "0x" << std::hex << address;
            violationAddress_ = formatted.str();

            variables_.clear();
            break;
        }

        if (instruction.type == Type::Read) {
            const std::uint16_t value = 
                memoryManager_ ? memoryManager_->readMemory(id_, address) : 0;
            if (canWriteVariable(instruction.target))
                variables_[instruction.target] = value;
        } else {
            const std::uint16_t value = clamp(resolve(instruction.right));
            if (memoryManager_)
                memoryManager_->writeMemory(id_, address, value);
        }
        break;
    }
    }
    ++executed_;
    if (state_ == State::Violated) releaseProgram();
    else if (state_ != State::Sleeping) normalize();
    return state_ == State::Violated ? StepResult::Finished : StepResult::Executed;
}

// #1 contract stub; Member B implements in #6.
std::vector<std::uint32_t> Process::requiredPages(std::uint64_t frameSize) const {
    std::vector<std::uint32_t> pages;
    if (frameSize == 0 || stack_.empty() ||
        state_ == State::Finished || state_ == State::Violated)
        return pages;

    const auto& frame = stack_.back();
    if (frame.index >= frame.instructions->size())
        return pages;

    const auto& instruction = (*frame.instructions)[frame.index];
    using Type = Instruction::Type;

    auto addPage = [&pages](std::uint64_t page) {
        const auto value = static_cast<std::uint32_t>(page);
        if (std::find(pages.begin(), pages.end(), value) == pages.end())
            pages.push_back(value);
    };

    bool writeUsesVariable = false;
    if (instruction.type == Type::Write) {
        const auto* name = std::get_if<std::string>(&instruction.right);
        writeUsesVariable = name && !name->empty();
    }

    const bool touchesSymbolTable =
        instruction.type == Type::Declare ||
        instruction.type == Type::Add ||
        instruction.type == Type::Subtract ||
        instruction.type == Type::Read ||
        (instruction.type == Type::Print && instruction.printVariable.has_value()) ||
        writeUsesVariable;

    if (touchesSymbolTable)
        addPage(0);

    if (instruction.type == Type::Read || instruction.type == Type::Write) {
        const auto* signedAddress = std::get_if<std::int64_t>(&instruction.left);
        if (signedAddress && *signedAddress >= 0) {
            const auto address = static_cast<std::uint64_t>(*signedAddress);
            if (address <= memorySize_ &&
                memorySize_ - address >= sizeof(std::uint16_t)) {
                addPage(address / frameSize);
                addPage((address + 1) / frameSize);
            }
        }
    }

    return pages;
}
