#pragma once

#include "model/Process.hpp"
#include <string>
#include <vector>

class InstructionParser {
public:
    static std::vector<Instruction> parse(const std::string& source);
};
