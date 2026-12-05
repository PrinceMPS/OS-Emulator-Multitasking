#include "controller/Controller.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace fs = std::filesystem;
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}
void config(const std::string& scheduler, unsigned delay = 0,
            const std::string& memory = "max-overall-mem 1024\nmem-per-frame 64\n"
                                        "min-mem-per-proc 64\nmax-mem-per-proc 256\n") {
    std::ofstream out("config.txt");
    out << "num-cpu 2\nscheduler \"" << scheduler << "\"\nquantum-cycles 2\n"
        << "batch-process-freq 2\nmin-ins 1\nmax-ins 1\ndelays-per-exec " << delay << '\n' << memory;
}
template <typename Command>
bool waitOutput(Command& command, const std::string& text, const std::string& expected) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        if (command(text).second.find(expected) != std::string::npos) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}
bool waitFinished(Model& model, const std::string& name) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        if (model.processInfo(name).find("Finished!") != std::string::npos) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}
int main() {
    const auto original = fs::current_path();
    const auto fixture = original / "build" / ("menu-test-" + std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(fixture);
    fs::current_path(fixture);
    std::ostringstream output;
    auto* previous = std::cout.rdbuf(output.rdbuf());
    try {
        {
            Model model;
            View view;
            Controller controller(model, view);
            auto command = [&](const std::string& text) {
                output.str(""); output.clear();
                const bool running = controller.handleCommand(text);
                return std::make_pair(running, output.str());
            };
            require(command("help").second.find("Run initialize first") != std::string::npos, "Initialization gate");
            require(command("screen -s demo 256").second.find("Run initialize first") != std::string::npos, "Screen gate");
            require(command("screen -c demo 256 \"PRINT(\\\"a\\\")\"").second.find("Run initialize first") != std::string::npos, "Screen -c gate");
            require(command("vmstat").second.find("Run initialize first") != std::string::npos, "vmstat gate");
            require(command("initialize").second.find("failed") != std::string::npos, "Missing config");
            config("invalid");
            require(command("initialize").second.find("failed") != std::string::npos, "Invalid scheduler");
            config("rr", 0, ""); // MO1-only config: memory settings are required.
            require(command("initialize").second.find("failed") != std::string::npos, "Missing memory settings");
            for (const auto* memory : {
                     "max-overall-mem 1000\nmem-per-frame 64\nmin-mem-per-proc 64\nmax-mem-per-proc 256\n",
                     "max-overall-mem 1024\nmem-per-frame 32\nmin-mem-per-proc 64\nmax-mem-per-proc 256\n",
                     "max-overall-mem 1024\nmem-per-frame 64\nmin-mem-per-proc 64\nmax-mem-per-proc 131072\n",
                     "max-overall-mem 1024\nmem-per-frame 64\nmin-mem-per-proc 512\nmax-mem-per-proc 256\n",
                     "max-overall-mem 64\nmem-per-frame 128\nmin-mem-per-proc 64\nmax-mem-per-proc 256\n"}) {
                config("rr", 0, memory);
                require(command("initialize").second.find("failed") != std::string::npos, "Invalid memory setting");
            }
            config("rr", 8); // Delay exceeds quantum: preemption must not starve execution.
            require(command("initialize").second.find("Initialized:") != std::string::npos, "Initialize");
            require(command("initialize").second.find("Already initialized") != std::string::npos, "Repeated initialization");
            require(command("screen").second.find("Usage:") != std::string::npos, "Malformed screen");
            require(command("screen -r absent").second.find("not found") != std::string::npos, "Missing process");
            for (const auto* size : {"100", "32", "131072", "0", "abc", "-64", "256x"})
                require(command(std::string("screen -s bad ") + size).second == "invalid memory allocation\n",
                        "Invalid memory allocation");
            require(command("screen -s bad").second.find("Usage:") != std::string::npos, "screen -s needs memory");
            require(controller.prompt() == "main> ", "Invalid creation stays in main menu");
            command("screen -s demo 256");
            require(controller.prompt() == "demo> ", "Attach on creation");
            const auto details = command("process-smi").second;
            require(details.find("Process name: demo\nID: 1\nLogs:\n") == 0 &&
                    details.find("Current instruction line: ") != std::string::npos &&
                    details.find("Lines of code: ") != std::string::npos, "PDF process details");
            require(command("scheduler-start").second.find("Process screen commands") != std::string::npos, "Screen command isolation");
            require(command("exit").first && controller.prompt() == "main> ", "Detach does not terminate");
            require(command("screen -s demo 64").second.find("already exists") != std::string::npos, "Duplicate names");
            command("screen -r demo");
            require(controller.prompt() == "demo> ", "Reattach unfinished process");
            require(waitFinished(model, "demo"), "Background completion while attached");
            require(command("process-smi").second.find("Finished!") != std::string::npos, "Attached finished details");
            command("exit");
            require(command("screen -r demo").second.find("not found") != std::string::npos, "Finished screen unavailable");
            require(command("screen -ls").second.find("demo") != std::string::npos, "Finished process retained");
            require(command("report-util").second.find("csopesy-log.txt") != std::string::npos, "Report export");
            std::ifstream report("csopesy-log.txt");
            std::stringstream contents; contents << report.rdbuf();
            require(contents.str() == model.utilization(), "Report matches listing");
            // screen -c: spec sample attaches, runs, and keeps its PRINT output viewable.
            command("screen -c proc1 2048 \"DECLARE varA 10; DECLARE varB 5; ADD varA varA varB; "
                    "WRITE 0x500 varA; READ varC 0x500; PRINT(\\\"Result: \\\" + varC)\"");
            require(controller.prompt() == "proc1> ", "screen -c attaches");
            require(waitOutput(command, "process-smi", "Finished!"), "screen -c completion");
            require(command("process-smi").second.find("\"Result: 15\"") != std::string::npos, "screen -c result");
            require(command("screen -c other 256 \"PRINT(\\\"x\\\")\"").second.find("Process screen commands") !=
                    std::string::npos, "screen -c isolated inside a screen");
            command("exit");
            require(command("screen -c badproc 256 \"WRITE 0x500 42\"").first && controller.prompt() == "badproc> ",
                    "Violating process attaches");
            require(waitOutput(command, "process-smi", "0x500 invalid."), "Attached violation details");
            command("exit");
            const auto violation = command("screen -r badproc").second;
            require(violation.find("Process badproc shut down due to memory access violation error that occurred at ") == 0 &&
                    violation.find(". 0x500 invalid.\n") != std::string::npos && controller.prompt() == "main> ",
                    "screen -r violation message");
            require(command("screen -ls").second.find("Violated") != std::string::npos, "Violated status listed");
            for (const auto& bad : {std::string("screen -c x 256 \"\""), std::string("screen -c x 256 \"NOPE\""),
                                    std::string("screen -c x 256 \"PRINT(\\\"a\\\")"),
                                    std::string("screen -c x 256 PRINT"), std::string("screen -c x 256 1 \"PRINT(\\\"a\\\")\""),
                                    "screen -c x 256 \"" + std::string(51 * 13, ' ') + "\""})
                require(command(bad).second == "invalid command\n", "screen -c invalid command");
            std::string tooMany;
            for (int i = 0; i < 51; ++i) tooMany += "DECLARE x 1;";
            require(command("screen -c x 256 \"" + tooMany + "\"").second == "invalid command\n", "51 instructions");
            require(command("screen -c x 100 \"DECLARE x 1\"").second == "invalid memory allocation\n", "screen -c memory");
            require(controller.prompt() == "main> ", "Failed screen -c stays in main menu");
            // Spec sample omits the memory size: it defaults to fit 0x500 (2048 bytes).
            command("screen -c process2 \"DECLARE varA 10; DECLARE varB 5; ADD varA varA varB; "
                    "WRITE 0x500 varA; READ varC 0x500; PRINT(\\\"Result: \\\" + varC)\"");
            require(controller.prompt() == "process2> ", "screen -c without memory attaches");
            require(waitOutput(command, "process-smi", "Finished!"), "screen -c default-size completion");
            require(command("process-smi").second.find("\"Result: 15\"") != std::string::npos,
                    "screen -c default size fits addresses");
            command("exit");
            command("screen -c far \"WRITE 0x20000 1\""); // beyond 65536: still a violation
            require(waitOutput(command, "process-smi", "0x20000 invalid."), "Default size capped at 65536");
            command("exit");
            const auto smi = command("process-smi").second;
            require(smi.find("PROCESS-SMI") != std::string::npos && smi.find("Memory Usage:") != std::string::npos &&
                    smi.find("/ 1024") != std::string::npos, "Main-menu process-smi");
            const auto vm = command("vmstat").second;
            for (const auto* label : {"Total memory", "Used memory", "Free memory", "Idle CPU ticks",
                                      "Active CPU ticks", "Total CPU ticks", "Num paged in", "Num paged out"})
                require(vm.find(label) != std::string::npos, "vmstat field");
            require(vm.find("Total memory (bytes): 1024") != std::string::npos, "vmstat reads config");
            require(command("vmstat now").second.find("Usage:") != std::string::npos, "vmstat usage");
            command("scheduler-start");
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            command("scheduler-stop");
            require(std::regex_search(model.utilization(), std::regex("(^|\\n)p[0-9]+ ")), "Generated processes");
            require(!command("exit").first, "Main exit");
        }
        {
            config("fcfs");
            Model model;
            std::string message;
            require(model.initialize("config.txt", message), "FCFS initialization");
            require(model.createProcess("fcfs-demo", message), "FCFS creation");
            require(waitFinished(model, "fcfs-demo"), "FCFS background execution");
            require(!model.canAttach("fcfs-demo"), "Finished process attachment guard");
        }
        std::cout.rdbuf(previous);
        fs::current_path(original);
        std::cout << "All menu and screen tests passed.\n";
    } catch (const std::exception& error) {
        std::cout.rdbuf(previous);
        fs::current_path(original);
        std::cerr << "Menu test failed: " << error.what() << '\n';
        return 1;
    }
}
