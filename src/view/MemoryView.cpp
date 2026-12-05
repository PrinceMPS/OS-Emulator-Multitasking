#include "view/MemoryView.hpp"

#include <iomanip>
#include <sstream>

std::string MemoryView::renderProcessSmi(const SystemSnapshot& snapshot) {
    std::ostringstream out;
    const double utilization = snapshot.totalMemory
        ? 100.0 * static_cast<double>(snapshot.usedMemory) / static_cast<double>(snapshot.totalMemory)
        : 0.0;
    out << "| PROCESS-SMI V01.00 Driver Version: 01.00 |\n"
        << "CPU-Util: " << snapshot.cpuUtilization << "%\n"
        << "Memory Usage: " << snapshot.usedMemory << " / " << snapshot.totalMemory << "\n"
        << "Memory Util: " << std::fixed << std::setprecision(2) << utilization << "%\n"
        << "Processes in memory:\n"
        << std::left << std::setw(8) << "PID" << std::setw(20) << "Process"
        << std::setw(16) << "Memory Usage" << "Allocated\n";
    // Like nvidia-smi, list what each process occupies now: its resident pages.
    // These rows add up to the Memory Usage line above.
    for (const auto& process : snapshot.runningProcesses) {
        if (process.residentMemory == 0) continue;
        out << std::left << std::setw(8) << process.id << std::setw(20) << process.name
            << std::setw(16) << (std::to_string(process.residentMemory) + " bytes")
            << process.memoryUsage << " bytes\n";
    }
    return out.str();
}

std::string MemoryView::renderVmstat(const SystemSnapshot& snapshot) {
    std::ostringstream out;
    out << "Total memory (bytes): " << snapshot.totalMemory << '\n'
        << "Used memory (bytes): " << snapshot.usedMemory << '\n'
        << "Free memory (bytes): " << snapshot.freeMemory << '\n'
        << "Idle CPU ticks: " << snapshot.idleTicks << '\n'
        << "Active CPU ticks: " << snapshot.activeTicks << '\n'
        << "Total CPU ticks: " << snapshot.totalTicks << '\n'
        << "Num paged in: " << snapshot.pagesPagedIn << '\n'
        << "Num paged out: " << snapshot.pagesPagedOut << '\n';
    return out.str();
}
