#pragma once

#include "model/SystemSnapshot.hpp"
#include <string>

class MemoryView {
public:
    static std::string renderProcessSmi(const SystemSnapshot& snapshot);
    static std::string renderVmstat(const SystemSnapshot& snapshot);
};
