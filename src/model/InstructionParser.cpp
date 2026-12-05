#include "model/InstructionParser.hpp"

#include <cctype>
#include <cstdint>
#include <algorithm>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace {
std::string trim(const std::string& s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    return s.substr(first, s.find_last_not_of(" \t\r\n") - first + 1);
}
[[noreturn]] void invalid() { throw std::invalid_argument("invalid command"); }

std::vector<std::string> splitTop(const std::string& s) {
    std::vector<std::string> out;
    std::size_t start = 0;
    unsigned depth = 0;
    bool quoted = false, escaped = false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (quoted) {
            if (c == '"' && !escaped) quoted = false;
            if (c == '\\' && !escaped) escaped = true; else escaped = false;
        } else if (c == '"') quoted = true;
        else if (c == '[') ++depth;
        else if (c == ']') { if (!depth) invalid(); --depth; }
        else if (c == ';' && depth == 0) { out.push_back(trim(s.substr(start, i-start))); start = i+1; }
    }
    if (quoted || depth) invalid();
    auto tail = trim(s.substr(start));
    if (!tail.empty()) out.push_back(std::move(tail));
    return out;
}
std::uint64_t number(const std::string& s, std::uint64_t max, unsigned base = 10) {
    if (s.empty()) invalid();
    if (base == 10 && s.find_first_not_of("0123456789") != std::string::npos) invalid();
    std::size_t used = 0;
    try { auto n = std::stoull(s, &used, base); if (used != s.size() || n > max) invalid(); return n; }
    catch (...) { invalid(); }
}
std::uint64_t hex(const std::string& s) {
    if (s.size() < 3 || s[0] != '0' || (s[1] != 'x' && s[1] != 'X')) invalid();
    for (std::size_t i=2;i<s.size();++i) if (!std::isxdigit(static_cast<unsigned char>(s[i]))) invalid();
    return number(s.substr(2), std::numeric_limits<std::uint64_t>::max(), 16);
}
std::vector<std::string> words(const std::string& s) {
    std::istringstream in(s); std::vector<std::string> v; std::string w;
    while (in >> w) v.push_back(w);
    return v;
}
// A uint16 literal: digits only; values above 65535 clamp to 65535, as uint16 values do.
std::int64_t literal(const std::string& s) {
    if (s.empty() || s.find_first_not_of("0123456789") != std::string::npos) invalid();
    const auto digits = s.find_first_not_of('0');
    if (digits == std::string::npos) return 0;
    if (s.size() - digits > 5) return 65535;
    return std::min<std::int64_t>(std::stoll(s.substr(digits)), 65535);
}
// A variable name is one non-empty token without whitespace or syntax characters.
bool isName(const std::string& s) {
    return !s.empty() && s.find_first_of(" \t\r\n,;()[]\"+") == std::string::npos &&
           !std::all_of(s.begin(), s.end(), [](unsigned char c){ return std::isdigit(c); });
}
Operand operand(const std::string& s) {
    if (s.empty()) invalid();
    if (std::all_of(s.begin(), s.end(), [](unsigned char c){return std::isdigit(c);}))
        return literal(s);
    if (!isName(s)) invalid();
    return s;
}
std::vector<Instruction> parseTop(const std::string&, unsigned);
// Index of the ']' matching the '[' at `open`, skipping quoted text.
std::size_t matchBracket(const std::string& s, std::size_t open) {
    unsigned level = 0; bool quoted = false, esc = false;
    for (std::size_t i = open; i < s.size(); ++i) {
        const char c = s[i];
        if (quoted) {
            if (c == '"' && !esc) quoted = false;
            esc = (c == '\\' && !esc);
        } else if (c == '"') quoted = true;
        else if (c == '[') ++level;
        else if (c == ']' && --level == 0) return i;
    }
    invalid();
}
// If `s` is `<keyword>(<args>)`, optionally with spaces before '(', returns the trimmed args.
bool call(const std::string& s, const std::string& keyword, std::string& args) {
    if (s.compare(0, keyword.size(), keyword) != 0) return false;
    const auto open = s.find_first_not_of(" \t", keyword.size());
    if (open == std::string::npos || s[open] != '(') return false;
    if (s.back() != ')') invalid();
    args = trim(s.substr(open + 1, s.size() - open - 2));
    return true;
}
Instruction parseOne(const std::string& raw, unsigned depth) {
    auto s = trim(raw);
    std::string args;
    // FOR([<instructions>], <repeats>), nested at most three levels deep.
    if (call(s, "FOR", args)) {
        if (depth >= 3 || args.empty() || args[0] != '[') invalid();
        const auto close = matchBracket(args, 0);
        auto rest = trim(args.substr(close + 1));
        if (rest.empty() || rest[0] != ',') invalid();
        auto body = parseTop(args.substr(1, close - 1), depth + 1);
        auto reps = number(trim(rest.substr(1)), std::numeric_limits<std::uint32_t>::max());
        return Instruction::loop(std::move(body), static_cast<std::uint32_t>(reps));
    }
    // PRINT("<text>") or PRINT("<text>" + <variable>).
    if (call(s, "PRINT", args)) {
        if (args.size() < 2 || args[0] != '"') invalid();
        std::size_t close = std::string::npos; bool esc = false;
        for (std::size_t i = 1; i < args.size(); ++i) {
            if (args[i] == '"' && !esc) { close = i; break; }
            esc = (args[i] == '\\' && !esc);
        }
        if (close == std::string::npos) invalid();
        auto message = args.substr(1, close - 1);
        auto rest = trim(args.substr(close + 1));
        if (rest.empty()) return Instruction::print(message);
        if (rest[0] != '+') invalid();
        auto variable = trim(rest.substr(1));
        if (!isName(variable)) invalid();
        return Instruction::print(message, variable);
    }
    auto v=words(s); if(v.empty())invalid();
    const bool namesTarget=v[0]=="DECLARE"||v[0]=="ADD"||v[0]=="SUBTRACT"||v[0]=="READ";
    if(namesTarget&&(v.size()<2||!isName(v[1])))invalid();
    if(v[0]=="DECLARE"&&v.size()==3)return Instruction::declare(v[1],literal(v[2]));
    if((v[0]=="ADD"||v[0]=="SUBTRACT")&&v.size()==4)return v[0]=="ADD"?Instruction::add(v[1],operand(v[2]),operand(v[3])):Instruction::subtract(v[1],operand(v[2]),operand(v[3]));
    if(v[0]=="SLEEP"&&v.size()==2)return Instruction::sleep(static_cast<unsigned>(number(v[1],255)));
    if(v[0]=="READ"&&v.size()==3)return Instruction::read(v[1],hex(v[2]));
    if(v[0]=="WRITE"&&v.size()==3)return Instruction::write(hex(v[1]),operand(v[2]));
    invalid();
}
std::vector<Instruction> parseTop(const std::string& s, unsigned depth) {
    auto parts=splitTop(s); if(parts.empty()||parts.size()>50)invalid(); std::vector<Instruction> out;
    for(const auto& p:parts) out.push_back(parseOne(p,depth));
    return out;
}
std::size_t leafCount(const std::vector<Instruction>& program) {
    std::size_t count = 0;
    for (const auto& instruction : program) {
        if (instruction.type == Instruction::Type::For) count += leafCount(instruction.body);
        else ++count;
        if (count > 50) return count;
    }
    return count;
}
}
std::vector<Instruction> InstructionParser::parse(const std::string& source) {
    std::string normalized;
    normalized.reserve(source.size());
    for (std::size_t i=0;i<source.size();++i) {
        if (source[i]=='\\' && i+1<source.size() && source[i+1]=='"') { normalized.push_back('"'); ++i; }
        else normalized.push_back(source[i]);
    }
    auto program = parseTop(normalized,0);
    if (leafCount(program) > 50) invalid();
    return program;
}
