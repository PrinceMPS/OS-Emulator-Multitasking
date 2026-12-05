#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>
#include <utility>

class MemoryManager;

using Operand = std::variant<std::int64_t, std::string>;

// Programs are constructed by the application, not parsed from console input.
struct Instruction {
    enum class Type { Print, Declare, Add, Subtract, Sleep, For, Read, Write };
    Type type;
    std::string target;
    Operand left = std::int64_t{0};
    Operand right = std::int64_t{0};
    std::optional<std::string> printVariable;
    std::vector<Instruction> body;
    std::uint32_t repeats = 0;

    explicit Instruction(Type kind, std::string name = {}) : type(kind), target(std::move(name)) {}

    static Instruction print(std::string message, std::optional<std::string> variable = std::nullopt);
    static Instruction declare(std::string variable, std::int64_t value);
    static Instruction add(std::string target, Operand left, Operand right);
    static Instruction subtract(std::string target, Operand left, Operand right);
    static Instruction sleep(unsigned ticks);
    static Instruction loop(std::vector<Instruction> body, std::uint32_t repeats);
    // READ stores the address in `left`; WRITE stores the address in `left`, value in `right`.
    static Instruction read(std::string variable, std::uint64_t address);
    static Instruction write(std::uint64_t address, Operand value);
};

// Seeded generation makes workloads reproducible. Count is executed leaf instructions,
// including loop iterations; loop-control nodes do not consume execution ticks.
std::vector<Instruction> generateProgram(const std::string& processName,
                                         std::size_t count, std::uint32_t seed,
                                         std::uint64_t memorySize = 64);

class Process {
public:
    static constexpr std::size_t maxVariables = 32; // 64-byte symbol table / 2 bytes per uint16

    enum class State { Ready, Sleeping, Finished, Violated };
    enum class StepResult { Executed, Sleeping, Finished };

    Process(std::uint64_t id, std::string name, std::vector<Instruction> program,
            std::uint64_t memorySize = 64, MemoryManager* memoryManager = nullptr);
    // Deferred program: `factory` runs on the first ensureLoaded() or step(), so a
    // process waiting in the ready queue holds no instructions. Used for generated
    // workloads, where thousands of processes can be queued at once.
    // Explicit wrapper, so `Process(id, name, {})` still means an empty program.
    struct ProgramFactory {
        explicit ProgramFactory(std::function<std::vector<Instruction>()> build) : make(std::move(build)) {}
        std::function<std::vector<Instruction>()> make;
    };
    Process(std::uint64_t id, std::string name, ProgramFactory factory,
            std::uint64_t memorySize = 64, MemoryManager* memoryManager = nullptr);
    // Builds a deferred program now; no-op if already loaded. The scheduler calls this
    // when the process gets a core, before asking requiredPages().
    void ensureLoaded();
    // Execute at most one leaf instruction. Calls while sleeping do no work.
    // After SLEEP(X) at tick T, execution is eligible at T + X (next call for X=0).
    StepResult step(std::uint64_t tick);
    State state() const { return state_; }
    std::uint64_t id() const { return id_; }
    const std::string& name() const { return name_; }
    const std::vector<std::string>& logs() const { return logs_; }
    const std::unordered_map<std::string, std::uint16_t>& variables() const { return variables_; }
    std::uint64_t executedInstructions() const { return executed_; }
    std::uint64_t wakeTick() const { return wakeTick_; }
    std::uint64_t memorySize() const { return memorySize_; }
    const std::string& violationTimestamp() const { return violationTimestamp_; }
    const std::string& violationAddress() const { return violationAddress_; }
    // Virtual pages the next leaf instruction touches (page 0 for the symbol table,
    // plus the target page(s) of an in-bounds READ/WRITE).
    std::vector<std::uint32_t> requiredPages(std::uint64_t frameSize) const;

private:
    struct Frame {
        const std::vector<Instruction>* instructions;
        std::size_t index;
        std::uint32_t remaining;
    };
    // Stack frames point into this process's program, which is never modified while
    // loaded. It is released (freed) once the process finishes or is shut down.
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;
    Process(Process&&) = delete;
    Process& operator=(Process&&) = delete;

    void normalize();
    void releaseProgram();
    bool canWriteVariable(const std::string& variable) const;
    std::uint16_t readVariable(const std::string& variable) const;
    std::int64_t resolve(const Operand& operand);
    std::uint64_t id_;
    std::string name_;
    std::vector<Instruction> program_;
    std::function<std::vector<Instruction>()> factory_; // set until a deferred program is loaded
    std::vector<Frame> stack_;
    std::unordered_map<std::string, std::uint16_t> variables_;
    std::vector<std::string> logs_;
    State state_ = State::Ready;
    std::uint64_t wakeTick_ = 0;
    std::uint64_t executed_ = 0;
    std::uint64_t memorySize_ = 64;
    MemoryManager* memoryManager_ = nullptr;
    std::string violationTimestamp_;
    std::string violationAddress_;
};
