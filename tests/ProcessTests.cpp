#include "model/MemoryManager.hpp"
#include "model/Process.hpp"

#include <cassert>
#include <functional>
#include <filesystem>
#include <iostream>
#include <stdexcept>

using I = Instruction;

int main() {
    Process arithmetic(1, "math", {
        I::declare("x", 65535), I::add("x", std::string("x"), std::int64_t{1}),
        I::print("upper=", "x"), I::subtract("x", std::int64_t{0}, std::int64_t{1}),
        I::print("lower=", "x"), I::add("y", std::string("missing"), std::int64_t{12}),
        I::print("auto=", "y"), I::declare("negative", -100), I::print("clamp=", "negative")});
    for (unsigned tick = 0; tick < 9; ++tick) arithmetic.step(tick);
    assert((arithmetic.logs() == std::vector<std::string>{"upper=65535", "lower=0", "auto=12", "clamp=0"}));
    assert(arithmetic.state() == Process::State::Finished);
    assert(arithmetic.variables().empty());
    assert(arithmetic.step(100) == Process::StepResult::Finished);

    Process sleeper(2, "sleep", {I::declare("x", 9), I::sleep(3), I::print("x=", "x")});
    sleeper.step(0);
    sleeper.step(1);
    assert(sleeper.state() == Process::State::Sleeping);
    assert(sleeper.step(3) == Process::StepResult::Sleeping);
    assert(sleeper.executedInstructions() == 2);
    assert(sleeper.variables().at("x") == 9);
    sleeper.step(4);
    assert(sleeper.logs().at(0) == "x=9");
    assert(sleeper.state() == Process::State::Finished);

    Process loops(3, "loops", {I::loop({I::loop({I::loop({I::print("hello")}, 2)}, 3)}, 4),
                               I::loop({I::print("never")}, 0)});
    for (unsigned tick = 0; tick < 24; ++tick) loops.step(tick);
    assert(loops.logs().size() == 24);
    assert(loops.state() == Process::State::Finished);
    bool rejected = false;
    try { Process invalid(4, "invalid", {I::loop({I::loop({I::loop({I::loop({}, 1)}, 1)}, 1)}, 1)}); }
    catch (const std::invalid_argument&) { rejected = true; }
    assert(rejected);
    rejected = false;
    try { I::sleep(256); } catch (const std::invalid_argument&) { rejected = true; }
    assert(rejected);
    Process empty(5, "empty", {});
    assert(empty.state() == Process::State::Finished);
    Process zeroSleep(6, "zero", {I::sleep(0), I::print("awake")});
    zeroSleep.step(0);
    zeroSleep.step(1);
    assert(zeroSleep.logs().size() == 1);
    Process finalSleep(7, "final", {I::declare("x", 1), I::sleep(255)});
    finalSleep.step(0);
    finalSleep.step(1);
    assert(finalSleep.step(255) == Process::StepResult::Sleeping);
    finalSleep.step(256);
    assert(finalSleep.state() == Process::State::Finished);
    assert(finalSleep.variables().empty());
    Process generated(8, "generated", generateProgram("generated", 100, 42));
    for (unsigned tick = 0; tick < 100000 && generated.state() != Process::State::Finished; ++tick)
        generated.step(tick);
    assert(generated.state() == Process::State::Finished);
    for (const auto& log : generated.logs()) assert(log == "Hello world from generated!");

    // Task #5: memorySize, violation defaults, READ/WRITE factory validation, 32-variable cap.
    {
        std::vector<Instruction> program;
        for (unsigned i = 0; i < 31; ++i)
            program.push_back(I::declare("v" + std::to_string(i), static_cast<std::int64_t>(i)));
        program.push_back(I::add("v31", std::string("missing"), std::int64_t{5}));   // takes slot 32; missing ignored
        program.push_back(I::declare("v32", 99));                                     // ignored (cap reached)
        program.push_back(I::add("v33", std::string("missing2"), std::int64_t{7}));   // ignored
        program.push_back(I::subtract("v34", std::string("v0"), std::int64_t{1}));    // ignored
        program.push_back(I::print("ghost=", "undeclared"));                          // read-only, does not insert
        program.push_back(I::declare("v0", 777));                                     // existing var updates
        program.push_back(I::add("v1", std::string("v1"), std::string("missing3")));  // existing var updates, missing3 ignored
        program.push_back(I::subtract("v2", std::string("v2"), std::int64_t{1}));     // existing var updates
        program.push_back(I::sleep(1)); // pause before Finished clears variables_

        Process capped(9, "capped", std::move(program), 256);
        assert(capped.memorySize() == 256);
        assert(capped.violationTimestamp().empty() && capped.violationAddress().empty());
        for (unsigned tick = 0; tick < 40; ++tick) capped.step(tick);
        assert(capped.state() == Process::State::Sleeping);
        assert(capped.variables().size() == Process::maxVariables);
        assert(capped.variables().at("v31") == 5);
        assert(capped.variables().at("v0") == 777);
        assert(capped.variables().at("v1") == 1);
        assert(capped.variables().at("v2") == 1);
        assert(capped.variables().count("v32") == 0);
        assert(capped.variables().count("v33") == 0);
        assert(capped.variables().count("v34") == 0);
        assert(capped.variables().count("missing") == 0);
        assert(capped.variables().count("undeclared") == 0);
        assert((capped.logs() == std::vector<std::string>{"ghost=0"}));
        capped.step(40);
        assert(capped.state() == Process::State::Finished);
        assert(capped.variables().empty());

        const auto readIns = I::read("dest", 0x100);
        assert(readIns.type == I::Type::Read && readIns.target == "dest" &&
               std::get<std::int64_t>(readIns.left) == 0x100);
        const auto writeIns = I::write(0x200, std::string("dest"));
        assert(writeIns.type == I::Type::Write &&
               std::get<std::int64_t>(writeIns.left) == 0x200 &&
               std::get<std::string>(writeIns.right) == "dest");
        Process rwValid(10, "rwValid", {readIns, writeIns}, 1024);
        assert(rwValid.memorySize() == 1024);

        rejected = false;
        try { Process badRead(11, "badRead", {I::read("", 0x100)}); }
        catch (const std::invalid_argument&) { rejected = true; }
        assert(rejected);
        rejected = false;
        try { Process badWrite(12, "badWrite", {I::write(0x100, std::string(""))}); }
        catch (const std::invalid_argument&) { rejected = true; }
        assert(rejected);
    }

    // Task #6: READ/WRITE execution, requiredPages, and generated memory accesses.
    {
        const auto storeA = (std::filesystem::temp_directory_path() /
                             "csopesy-process-test-a.txt").string();
        const auto storeB = (std::filesystem::temp_directory_path() /
                             "csopesy-process-test-b.txt").string();

        // A valid uint16 write/read round trip through the MemoryManager.
        {
            MemoryManager memory;
            memory.initialize(256, 64, storeA); // 4 frames
            memory.registerProcess(1, 64);

            Process rw(1, "rw", {
                I::write(62, std::int64_t{0xBEEF}),
                I::read("v", 62),
                I::print("v=", "v")
            }, 64, &memory);

            for (unsigned tick = 0; tick < 3; ++tick) rw.step(tick);
            assert((rw.logs() == std::vector<std::string>{"v=48879"}));
            assert(rw.state() == Process::State::Finished);
            assert(rw.violationTimestamp().empty() && rw.violationAddress().empty());
        }

        // A uint16 access at memorySize - 1 is out of bounds and shuts the process down.
        {
            MemoryManager memory;
            memory.initialize(256, 64, storeB);
            memory.registerProcess(2, 64);

            Process bad(2, "bad", {
                I::declare("x", 7),
                I::write(64, std::string("x"))
            }, 64, &memory);

            assert(bad.step(0) == Process::StepResult::Executed);
            assert(bad.step(1) == Process::StepResult::Finished);
            assert(bad.state() == Process::State::Violated);
            assert(bad.violationAddress() == "0x40");

            const auto timestamp = bad.violationTimestamp();
            assert(timestamp.size() == 8 && timestamp[2] == ':' && timestamp[5] == ':');
            assert(bad.variables().empty());
            assert(bad.step(2) == Process::StepResult::Finished);
        }

        // The next instruction's symbol-table and data pages are reported.
        {
            Process pages(3, "pages", {I::write(63, std::string("x"))}, 128);
            assert((pages.requiredPages(64) == std::vector<std::uint32_t>{0, 1}));

            Process readPage(4, "readPage", {I::read("v", 62)}, 64);
            assert((readPage.requiredPages(64) == std::vector<std::uint32_t>{0}));

            Process outOfBounds(5, "oob", {I::write(1000, std::int64_t{1})}, 64);
            assert(outOfBounds.requiredPages(64).empty());
            assert(outOfBounds.requiredPages(0).empty());

            Process literal(6, "literal", {I::print("no memory access")}, 64);
            assert(literal.requiredPages(64).empty());
        }

        // READ cannot insert a 33rd variable into the symbol table.
        {
            std::vector<Instruction> program;
            for (int i = 0; i < 32; ++i)
                program.push_back(I::declare("v" + std::to_string(i), i));
            program.push_back(I::read("extra", 0));
            program.push_back(I::sleep(1));

            Process cappedRead(7, "cappedRead", std::move(program), 64);
            for (unsigned tick = 0; tick < 34; ++tick) cappedRead.step(tick);
            assert(cappedRead.state() == Process::State::Sleeping);
            assert(cappedRead.variables().size() == Process::maxVariables);
            assert(cappedRead.variables().count("extra") == 0);
        }

        // Generated programs include in-bounds READ/WRITE instructions.
        {
            bool sawRead = false, sawWrite = false, sawUnaligned = false;
            for (unsigned seed = 0; seed < 50; ++seed) {
                const auto program = generateProgram("generated-memory", 50, seed, 64);
                for (const auto& instruction : program) {
                    if (instruction.type != I::Type::Read && instruction.type != I::Type::Write)
                        continue;
                    sawRead = sawRead || instruction.type == I::Type::Read;
                    sawWrite = sawWrite || instruction.type == I::Type::Write;
                    const auto address = std::get<std::int64_t>(instruction.left);
                    assert(address >= 0 && address <= 62);
                    sawUnaligned = sawUnaligned || address % 2 == 1;
                }

                Process generated(100 + seed, "generated-memory", program, 64);
                for (unsigned tick = 0; tick < 100000 &&
                     generated.state() != Process::State::Finished; ++tick) {
                    generated.step(tick);
                }
                assert(generated.state() == Process::State::Finished);
            }
            assert(sawRead && sawWrite && sawUnaligned);
        }

        std::filesystem::remove(storeA);
        std::filesystem::remove(storeB);
    }

    // Deferred programs: identical execution to an eagerly built program, and the
    // generated leaf count is exact (the scheduler reports it as the total).
    {
        std::function<std::uint64_t(const std::vector<I>&)> leaves = [&](const std::vector<I>& program) {
            std::uint64_t n = 0;
            for (const auto& instruction : program)
                n += instruction.type == I::Type::For ? instruction.repeats * leaves(instruction.body) : 1;
            return n;
        };
        for (std::uint32_t seed = 0; seed < 200; ++seed) {
            const std::size_t count = 1 + seed % 37;
            assert(leaves(generateProgram("lazy", count, seed, 256)) == count);
        }
        bool built = false;
        Process lazy(300, "lazy", Process::ProgramFactory([&] {
            built = true;
            return generateProgram("lazy", 60, 7, 256);
        }), 256);
        Process eager(301, "lazy", generateProgram("lazy", 60, 7, 256), 256);
        assert(!built && lazy.state() == Process::State::Ready && lazy.requiredPages(64).empty());
        lazy.ensureLoaded();
        assert(built && lazy.requiredPages(64) == eager.requiredPages(64));
        for (std::uint64_t tick = 0; tick < 100000 && eager.state() != Process::State::Finished; ++tick) {
            eager.step(tick);
            lazy.step(tick);
            assert(lazy.state() == eager.state() && lazy.executedInstructions() == eager.executedInstructions());
        }
        assert(lazy.state() == Process::State::Finished && lazy.executedInstructions() == 60);
        assert(lazy.logs() == eager.logs());
        // step() also loads a deferred program on its own.
        Process selfLoading(302, "self", Process::ProgramFactory([] {
            return std::vector<I>{I::print("hi")};
        }));
        selfLoading.step(0);
        assert(selfLoading.state() == Process::State::Finished && selfLoading.logs().at(0) == "hi");
    }

    std::cout << "All process instruction tests passed.\n";
}
