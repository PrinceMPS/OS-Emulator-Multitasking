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
        << "Running processes:\n"
        << std::left << std::setw(8) << "PID" << std::setw(20) << "Process"
        << std::right << "Memory Usage\n";
    for (const auto& process : snapshot.runningProcesses) {
        out << std::left << std::setw(8) << process.id << std::setw(20) << process.name
            << std::right << process.memoryUsage << " bytes\n";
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
