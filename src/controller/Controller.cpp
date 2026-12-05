#include "controller/Controller.hpp"
#include "model/Process.hpp"
#include "model/InstructionParser.hpp"

#include <sstream>
#include <limits>
#include <cstdint>
#include <utility>
#include <algorithm>
#include <variant>
#include "controller/commands/ScreenLsCommand.hpp"
#include "controller/commands/ReportUtilCommand.hpp"

namespace {
bool parseMemorySize(const std::string& s, std::uint64_t& value) {
    if (s.empty() || s.find_first_not_of("0123456789") != std::string::npos) return false;
    try { std::size_t used=0; value=std::stoull(s,&used); }
    catch (...) { return false; }
    return (value >= 64 && value <= 65536 && (value & (value-1)) == 0);
}

// Highest end (address + 2 bytes) touched by any READ/WRITE in the program.
std::uint64_t addressSpan(const std::vector<Instruction>& program) {
    std::uint64_t span = 0;
    for (const auto& instruction : program) {
        if (instruction.type == Instruction::Type::For) span = std::max(span, addressSpan(instruction.body));
        if (instruction.type != Instruction::Type::Read && instruction.type != Instruction::Type::Write) continue;
        const auto address = static_cast<std::uint64_t>(std::get<std::int64_t>(instruction.left));
        span = std::max(span, address > 65536 ? std::uint64_t{65538} : address + 2);
    }
    return span;
}

// Size for screen -c when none is given: the smallest power of two in [64, 65536]
// covering every address the instructions use (capped at 65536, so a larger
// address still raises an access violation).
std::uint64_t defaultMemorySize(const std::vector<Instruction>& program) {
    const auto span = addressSpan(program);
    std::uint64_t size = 64;
    while (size < span && size < 65536) size *= 2;
    return size;
}
}

Controller::Controller(Model& model, View& view)
    : model_(model),
      view_(view),
      screenLsCommand_(model_),
      reportUtilCommand_(model_) {}

std::string Controller::prompt() const {
    return attached_.empty() ? "main> " : attached_ + "> ";
}

std::vector<std::string> Controller::tokenize(const std::string& line) {
    std::vector<std::string> tokens;
    std::istringstream stream(line);
    std::string token;
    while (stream >> token) {
        tokens.push_back(token);
    }
    return tokens;
}

bool Controller::handleCommand(const std::string& line) {
    std::vector<std::string> tokens = tokenize(line);

    if (tokens.empty()) {
        return true;
    }

    const std::string& command = tokens[0];

    if (!attached_.empty()) {
        if (command == "exit" && tokens.size() == 1) {
            attached_.clear();
            view_.clearScreen();
            view_.showMessage("Main menu. Type help for commands.");
        } else if (command == "process-smi" && tokens.size() == 1) {
            view_.showMessage(model_.processInfo(attached_));
        } else {
            view_.showMessage("Process screen commands: process-smi, exit (return to main menu).");
        }
        return true;
    }

    if (command == "exit") {
        if (tokens.size() != 1) { view_.showMessage("Usage: exit"); return true; }
        return false;
    }

    if (command == "initialize") {
        if (tokens.size() != 1) { view_.showMessage("Usage: initialize"); return true; }
        std::string message;
        model_.initialize("config.txt", message);
        view_.showMessage(message);
        return true;
    }

    if (!model_.initialized()) {
        view_.showMessage("Run initialize first. Only initialize and exit are available.");
        return true;
    }

    if (command == "screen-ls") {
        return screenLsCommand_.execute(tokens);
    }

    if (command == "screen" && tokens.size() >= 2 && tokens[1] == "-c") {
        const auto quote = line.find('"');
        if (quote == std::string::npos) { view_.showMessage("invalid command"); return true; }
        // screen -c <name> [<mem>] "<instructions>"; <mem> defaults to fit the instructions.
        std::istringstream head(line.substr(0, quote));
        std::string screen, flag, name, mem, extra;
        if (!(head >> screen >> flag >> name) || ((head >> mem) && (head >> extra))) { view_.showMessage("invalid command"); return true; }
        std::uint64_t memorySize = 0;
        if (!mem.empty() && !parseMemorySize(mem, memorySize)) { view_.showMessage("invalid memory allocation"); return true; }
        bool escaped=false; std::size_t close=std::string::npos;
        for (std::size_t i=quote+1;i<line.size();++i) {
            if (line[i]=='"' && !escaped) { close=i; break; }
            if (line[i]=='\\' && !escaped) escaped=true; else escaped=false;
        }
        if (close==std::string::npos) { view_.showMessage("invalid command"); return true; }
        const auto trailing=line.find_first_not_of(" \t\r\n",close+1);
        if (trailing!=std::string::npos) { view_.showMessage("invalid command"); return true; }
        std::vector<Instruction> program;
        try { program=InstructionParser::parse(line.substr(quote+1,close-quote-1)); }
        catch (...) { view_.showMessage("invalid command"); return true; }
        if (mem.empty()) memorySize = defaultMemorySize(program);
        std::string message;
        if (!model_.createProcessWithInstructions(name,memorySize,std::move(program),message)) {
            view_.showMessage(message);
            return true;
        }
        // Attach like screen -s, so PRINT output stays viewable via process-smi after completion.
        attached_=name; view_.clearScreen(); view_.showMessage(model_.processInfo(name));
        view_.showMessage("Type process-smi for updated details and logs; exit to return to the main menu.");
        return true;
    }

    if (command == "screen") {
        if (tokens.size() == 2 && tokens[1] == "-ls") {
            return screenLsCommand_.execute(tokens);
        } else if (tokens.size() == 4 && tokens[1] == "-s") {
            const auto& name=tokens[2]; std::uint64_t memorySize;
            if (!parseMemorySize(tokens[3],memorySize)) { view_.showMessage("invalid memory allocation"); return true; }
            std::string message;
            if (!model_.createProcess(name,memorySize,message)) { view_.showMessage(message); return true; }
            attached_=name; view_.clearScreen(); view_.showMessage(model_.processInfo(name));
            view_.showMessage("Type process-smi for updated details and logs; exit to return to the main menu.");
        } else if (tokens.size() == 3 && tokens[1] == "-r") {
            const auto& name = tokens[2];
            if (!model_.canAttach(name)) {
                auto vio=model_.getViolation(name);
                view_.showMessage(vio.violated ? "Process " + name + " shut down due to memory access violation error that occurred at " + vio.timestamp + ". " + vio.hexAddress + " invalid." : "Process " + name + " not found.");
                return true;
            }
            attached_ = name;
            view_.clearScreen();
            view_.showMessage(model_.processInfo(name));
            view_.showMessage("Type process-smi for updated details and logs; exit to return to the main menu.");
        } else {
            view_.showMessage("Usage: screen -s <name> <mem> | screen -c <name> [<mem>] \"<instructions>\" | screen -r <name> | screen -ls");
        }
        return true;
    }

    if (command == "process-smi") {
        if (tokens.size()!=1) { view_.showMessage("Usage: process-smi"); return true; }
        view_.showMessage(model_.processSmiReport()); return true;
    }
    if (command == "vmstat") {
        if (tokens.size()!=1) { view_.showMessage("Usage: vmstat"); return true; }
        view_.showMessage(model_.vmstatReport()); return true;
    }

    if (command == "scheduler-start") {
        view_.showMessage(tokens.size() == 1 ? model_.setGenerating(true) : "Usage: scheduler-start");
        return true;
    }

    if (command == "scheduler-stop") {
        view_.showMessage(tokens.size() == 1 ? model_.setGenerating(false) : "Usage: scheduler-stop");
        return true;
    }

    if (command == "report-util") {
        if (tokens.size() != 1) { view_.showMessage("Usage: report-util"); return true; }
        return reportUtilCommand_.execute(tokens);
    }

    if (command == "help") {
        if (tokens.size() != 1) { view_.showMessage("Usage: help"); return true; }
        view_.showHelp();
        return true;
    }

    if (command == "process-demo") {
        if (tokens.size() != 1) {
            view_.showMessage("Usage: process-demo");
            return true;
        }
        using I = Instruction;
        view_.showMessage("Process demo: predetermined instructions, one step per CPU tick.");
        view_.showMessage("Program: DECLARE(x,10), ADD(x,x,5), PRINT(x), SUBTRACT(x,x,20), PRINT(x),");
        view_.showMessage("         FOR([FOR([ADD(x,x,1), PRINT(x)],2)],2), SLEEP(3), PRINT(done)");
        Process process(1, "demo", {
            I::declare("x", 10), I::add("x", std::string("x"), std::int64_t{5}),
            I::print("Value after ADD: ", "x"),
            I::subtract("x", std::string("x"), std::int64_t{20}),
            I::print("Value after SUBTRACT (clamped): ", "x"),
            I::loop({I::loop({I::add("x", std::string("x"), std::int64_t{1}),
                             I::print("Nested loop x: ", "x")}, 2)}, 2),
            I::sleep(3), I::print("Hello world from demo!")});
        std::size_t shown = 0;
        for (std::uint64_t tick = 0; process.state() != Process::State::Finished; ++tick) {
            const auto result = process.step(tick);
            const std::string prefix = "[tick " + std::to_string(tick) + "] ";
            if (result == Process::StepResult::Sleeping) {
                view_.showMessage(prefix + "Sleeping; CPU available for another process.");
            } else if (process.state() == Process::State::Sleeping) {
                view_.showMessage(prefix + "SLEEP: yielded CPU until tick " + std::to_string(process.wakeTick()));
            } else {
                view_.showMessage(prefix + "Executed instruction " + std::to_string(process.executedInstructions()));
            }
            while (shown < process.logs().size()) view_.showMessage("  " + process.logs()[shown++]);
        }
        view_.showMessage("Finished! Process variables released; logs retained.");
        return true;
    }

    view_.showMessage("Unknown command: " + command + " (type 'help')");
    return true;
}
