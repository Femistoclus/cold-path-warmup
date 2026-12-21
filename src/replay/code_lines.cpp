#include "replay/code_lines.h"

#include <algorithm>
#include <csignal>
#include <fstream>
#include <stdexcept>
#include <ucontext.h>

// Provided by the GNU linker.
extern "C" const char __executable_start[];
extern "C" const char etext[];

namespace coldpath::replay {
namespace {

std::vector<size_t> Steps;

size_t LineOf(const void* p)
{
    return (reinterpret_cast<uintptr_t>(p) - reinterpret_cast<uintptr_t>(__executable_start)) / 64;
}

void OnTrap(int /*signal*/, siginfo_t* /*info*/, void* context)
{
    const auto rip = static_cast<ucontext_t*>(context)->uc_mcontext.gregs[REG_RIP];
    const auto* p = reinterpret_cast<const char*>(rip);
    if (p >= __executable_start && p < etext && Steps.size() < Steps.capacity()) {
        Steps.push_back(LineOf(p));
    }
}

} // namespace

TCodeTrace::TCodeTrace()
{
    Steps.reserve(1 << 22);
    struct sigaction action{};
    action.sa_sigaction = OnTrap;
    action.sa_flags = SA_SIGINFO;
    if (sigaction(SIGTRAP, &action, nullptr) != 0) {
        throw std::runtime_error("cannot handle SIGTRAP");
    }
}

// The 128-byte offset keeps pushfq out of the red zone.
[[gnu::always_inline]] inline void SetTrap()
{
    __asm__ volatile("sub $128, %%rsp\n\tpushfq\n\torq $0x100, (%%rsp)\n\tpopfq\n\tadd $128, %%rsp" ::: "memory", "cc");
}

[[gnu::always_inline]] inline void ClearTrap()
{
    __asm__ volatile("sub $128, %%rsp\n\tpushfq\n\tandq $~0x100, (%%rsp)\n\tpopfq\n\tadd $128, %%rsp" ::
            : "memory", "cc");
}

void TCodeTrace::Begin()
{
    Steps.clear();
    SetTrap();
}

void TCodeTrace::End()
{
    ClearTrap();
    if (Steps.size() == Steps.capacity()) {
        throw std::runtime_error("the trace is too long");
    }
    std::ranges::sort(Steps);
    const auto rest = std::ranges::unique(Steps);
    Steps.erase(rest.begin(), rest.end());
    for (const auto line : Steps) {
        ++Lines_[line];
    }
    ++Records_;
}

void TCodeTrace::Save(const std::string& path) const
{
    std::ofstream out;
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out.open(path);
    out << Records_ << '\n';
    for (const auto& [line, records] : Lines_) {
        out << line << ' ' << records << '\n';
    }
    out.close();
}

std::vector<const void*> LoadCodeLines(const std::string& path)
{
    std::ifstream in(path);
    size_t total = 0, line = 0, records = 0;
    in >> total;
    const auto first = reinterpret_cast<uintptr_t>(__executable_start) / 64;
    std::vector<const void*> out;
    while (in >> line >> records) {
        if (records * 100 >= total) {
            out.push_back(reinterpret_cast<const void*>((first + line) * 64));
        }
    }
    if (out.empty()) {
        throw std::runtime_error("no code lines: record them with --trace first");
    }
    return out;
}

} // namespace coldpath::replay
