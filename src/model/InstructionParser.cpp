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
Operand operand(const std::string& s) {
    if (s.empty()) invalid();
    if (std::all_of(s.begin(), s.end(), [](unsigned char c){return std::isdigit(c);}))
        return static_cast<std::int64_t>(number(s, 65535));
    if (s.find_first_of(" \t,()[]") != std::string::npos) invalid();
    return s;
}
std::vector<Instruction> parseTop(const std::string&, unsigned);
Instruction parseOne(const std::string& raw, unsigned depth) {
    auto s = trim(raw);
    if (s.rfind("FOR([",0)==0) {
        if (depth >= 3 || s.size()<8 || s.substr(s.size()-2)!="])") invalid();
        auto inside=s.substr(5,s.size()-7); unsigned level=0; bool q=false, esc=false; std::size_t comma=std::string::npos;
        for(std::size_t i=0;i<inside.size();++i){char c=inside[i]; if(q){if(c=='"'&&!esc)q=false;if(c=='\\'&&!esc)esc=true;else esc=false;}else if(c=='"')q=true;else if(c=='[')++level;else if(c==']'){if(!level)invalid();--level;}else if(c==','&&!level){comma=i;break;}}
        if(comma==std::string::npos) invalid();
        auto body=parseTop(inside.substr(0,comma),depth+1);
        auto reps=number(trim(inside.substr(comma+1)),std::numeric_limits<std::uint32_t>::max());
        return Instruction::loop(std::move(body),static_cast<std::uint32_t>(reps));
    }
    if (s.rfind("PRINT(\"",0)==0 && s.back()==')') {
        std::string content=s.substr(7,s.size()-8), text; std::size_t close=std::string::npos; bool esc=false;
        for(std::size_t i=0;i<content.size();++i){ if(content[i]=='"'&&!esc){close=i;break;} if(content[i]=='\\'&&!esc)esc=true;else esc=false; }
        if(close==std::string::npos) invalid();
        auto msg=content.substr(0,close); for(std::size_t i=0;i<msg.size();++i){if(msg[i]=='\\'&&i+1<msg.size()&&msg[i+1]=='"')continue;text+=msg[i];}
        auto rest=trim(content.substr(close+1)); if(rest.empty())return Instruction::print(msg);
        if(rest[0]!='+'||trim(rest.substr(1)).empty())invalid();
        return Instruction::print(msg,trim(rest.substr(1)));
    }
    auto v=words(s); if(v.empty())invalid();
    if(v[0]=="DECLARE"&&v.size()==3)return Instruction::declare(v[1],number(v[2],65535));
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
