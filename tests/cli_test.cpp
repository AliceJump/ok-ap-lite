#include "command_line.h"
#include <cstdio>
#include <initializer_list>

namespace {
lite::StartOptions parse(std::initializer_list<const wchar_t*> args) {
    return lite::parseArgs(static_cast<int>(args.size()),args.begin());
}
}
int main() {
    const auto opts=parse({L"tool",L"-h",L"-e",L"-t",L"4",L"--debug"});
    if (!opts.valid || opts.job!=4 || !opts.exitAfter || !opts.headless || !opts.debug || opts.help) return 1;
    for (auto invalid : {L"0",L"-1",L"9",L"名称",L""})
        if(parse({L"tool",L"-t",invalid}).valid) return 1;
    if(parse({L"tool",L"-t",L"1",L"--timeout-hours",L"12"}).timeoutHours!=12 ||
       parse({L"tool",L"-t",L"1",L"--timeout-hours",L"13"}).valid ||
       parse({L"tool",L"--timeout-hours",L"1"}).valid) return 1;
    if(parse({L"tool",L"-t"}).valid || parse({L"tool",L"-e"}).valid ||
       parse({L"tool",L"-t",L"2",L"-t",L"1"}).valid ||
       !parse({L"tool",L"--help"}).help || parse({L"tool",L"-h"}).help) return 1;
    std::puts("CLI task indices, headless mode and help verified.");
    return 0;
}
