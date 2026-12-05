#include "model/InstructionParser.hpp"
#include "model/MemoryManager.hpp"
#include "model/Process.hpp"

#include <cassert>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>

namespace {
using I = Instruction;

bool rejects(const std::string& source) {
    try { InstructionParser::parse(source); }
    catch (const std::invalid_argument& error) { return std::string(error.what()) == "invalid command"; }
    return false;
}

std::string repeat(const std::string& instruction, int count) {
    std::string out;
    for (int i = 0; i < count; ++i) out += (i ? "; " : "") + instruction;
    return out;
}

// Runs a parsed program against a real memory manager until it stops.
std::unique_ptr<Process> run(const std::string& source, std::uint64_t memorySize,
                             MemoryManager& memory, std::uint64_t id) {
    memory.registerProcess(id, memorySize);
    auto process = std::make_unique<Process>(id, "parsed", InstructionParser::parse(source), memorySize, &memory);
    for (std::uint64_t tick = 0; tick < 1000 && process->state() != Process::State::Finished &&
                                 process->state() != Process::State::Violated; ++tick) {
        for (auto page : process->requiredPages(memory.frameSize())) assert(memory.ensurePageLoaded(id, page));
        process->step(tick);
    }
    return process;
}
} // namespace

int main() {
    // Spec sample, with the escaped quotes exactly as typed in screen -c.
    {
        const auto program = InstructionParser::parse(
            "DECLARE varA 10; DECLARE varB 5; ADD varA varA varB; WRITE 0x500 varA; "
            "READ varC 0x500; PRINT(\\\"Result: \\\" + varC)");
        assert(program.size() == 6);
        assert(program[0].type == I::Type::Declare && program[0].target == "varA");
        assert(std::get<std::int64_t>(program[0].left) == 10);
        assert(program[2].type == I::Type::Add);
        assert(program[3].type == I::Type::Write && std::get<std::int64_t>(program[3].left) == 0x500);
        assert(std::get<std::string>(program[3].right) == "varA");
        assert(program[4].type == I::Type::Read && program[4].target == "varC");
        assert(program[5].type == I::Type::Print && program[5].target == "Result: ");
        assert(program[5].printVariable && *program[5].printVariable == "varC");
    }

    // Splitting: trailing semicolon, whitespace, semicolons inside quotes and brackets.
    assert(InstructionParser::parse("DECLARE x 1;").size() == 1);
    assert(InstructionParser::parse("  DECLARE x 1 ;  PRINT(\"a\")  ").size() == 2);
    {
        const auto program = InstructionParser::parse("PRINT(\"a;b\"); PRINT(\"]\")");
        assert(program.size() == 2 && program[0].target == "a;b" && program[1].target == "]");
    }

    // Instruction count must be 1-50.
    assert(rejects("") && rejects("   ") && rejects(";") && rejects("; ;"));
    assert(InstructionParser::parse(repeat("DECLARE x 1", 50)).size() == 50);
    assert(rejects(repeat("DECLARE x 1", 51)));
    assert(rejects("FOR([" + repeat("DECLARE x 1", 51) + "], 2)"));
    assert(rejects(repeat("DECLARE x 1", 49) + "; FOR([DECLARE y 1; DECLARE z 1], 2)"));

    // Hex addresses.
    assert(std::get<std::int64_t>(InstructionParser::parse("READ x 0x1f")[0].left) == 0x1F);
    assert(std::get<std::int64_t>(InstructionParser::parse("WRITE 0X2000 42")[0].left) == 0x2000);
    assert(std::get<std::int64_t>(InstructionParser::parse("WRITE 0x0 42")[0].right) == 42);
    assert(rejects("READ x 500") && rejects("READ x 0x") && rejects("READ x 0xZZ"));
    assert(rejects("WRITE 0x10") && rejects("WRITE 0x10 1 2"));
    assert(std::get<std::int64_t>(InstructionParser::parse("WRITE 0x10 70000")[0].right) == 65535);

    // Operand and argument validation.
    assert(rejects("DECLARE x -1") && rejects("DECLARE x 1a") && rejects("DECLARE 5 3"));
    // uint16 literals clamp to 0..65535 rather than being rejected.
    assert(std::get<std::int64_t>(InstructionParser::parse("DECLARE x 65536")[0].left) == 65535);
    assert(std::get<std::int64_t>(InstructionParser::parse("DECLARE x 99999999999999999999999")[0].left) == 65535);
    assert(std::get<std::int64_t>(InstructionParser::parse("DECLARE x 00042")[0].left) == 42);
    assert(std::get<std::int64_t>(InstructionParser::parse("ADD x 1 70000")[0].right) == 65535);
    assert(rejects("SLEEP 256") && rejects("ADD x y") && rejects("NOPE x") && rejects("declare x 1"));
    assert(InstructionParser::parse("SLEEP 255")[0].type == I::Type::Sleep);
    assert(rejects("PRINT(\"unterminated)") && rejects("PRINT(\"a\" +)") && rejects("PRINT(\"a\" + y z)"));
    assert(rejects("PRINT(\"a\" - y)") && rejects("PRINT(a)"));

    // FOR([<instructions>], <repeats>), up to three nested levels.
    {
        const auto program = InstructionParser::parse("FOR([DECLARE x 1; FOR([ADD x x 1], 2)], 3)");
        assert(program.size() == 1 && program[0].type == I::Type::For && program[0].repeats == 3);
        assert(program[0].body.size() == 2 && program[0].body[1].type == I::Type::For);
        assert(program[0].body[1].repeats == 2);
    }
    assert(InstructionParser::parse("FOR( [PRINT(\"a\")] , 2)")[0].repeats == 2);
    assert(InstructionParser::parse("FOR([FOR([FOR([PRINT(\"a\")], 2)], 2)], 2)").size() == 1);
    assert(rejects("FOR([FOR([FOR([FOR([PRINT(\"a\")], 2)], 2)], 2)], 2)"));
    assert(rejects("FOR([PRINT(\"a\")])") && rejects("FOR([PRINT(\"a\"), 2])"));
    assert(rejects("FOR([PRINT(\"a\")], 2) x") && rejects("FOR([PRINT(\"a\")], x)") && rejects("FOR([], 2)"));

    // Parsed programs execute end to end against the memory manager.
    {
        const auto store = std::filesystem::path("build") / "parser-test-backing-store.txt";
        std::filesystem::create_directories("build");
        MemoryManager memory;
        memory.initialize(4096, 256, store.string());

        auto result = run("DECLARE varA 10; DECLARE varB 5; ADD varA varA varB; WRITE 0x500 varA; "
                          "READ varC 0x500; PRINT(\\\"Result: \\\" + varC)", 2048, memory, 1);
        assert(result->state() == Process::State::Finished);
        assert(result->logs().size() == 1 && result->logs()[0] == "Result: 15");

        auto bad = run("WRITE 0x500 42", 256, memory, 2);
        assert(bad->state() == Process::State::Violated && bad->violationAddress() == "0x500");
        assert(bad->violationTimestamp().size() == 8 && bad->violationTimestamp()[2] == ':');

        auto looped = run("DECLARE x 0; FOR([ADD x x 1; FOR([ADD x x 10], 2)], 3); PRINT(\"x=\" + x)",
                          64, memory, 3);
        assert(looped->state() == Process::State::Finished && looped->logs().back() == "x=63");

        std::filesystem::remove(store);
    }

    std::cout << "All instruction parser tests passed.\n";
}
