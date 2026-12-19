#include "bench/counters.h"

#include "common/print.h"

#include <cerrno>
#include <cpuid.h>
#include <cstring>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace coldpath::bench {
namespace {

struct TCounterSpec
{
    std::string_view Name;
    uint32_t Type;
    uint64_t Config;
};

constexpr uint64_t L1dReadMiss = uint64_t{PERF_COUNT_HW_CACHE_L1D} | (uint64_t{PERF_COUNT_HW_CACHE_OP_READ} << 8) |
    (uint64_t{PERF_COUNT_HW_CACHE_RESULT_MISS} << 16);

bool IsBroadwellServer()
{
    unsigned eax, ebx, ecx, edx;
    if (!__get_cpuid(0, &eax, &ebx, &ecx, &edx) || ebx != 0x756e6547 || edx != 0x49656e69 || ecx != 0x6c65746e ||
        !__get_cpuid(1, &eax, &ebx, &ecx, &edx))
    {
        return false;
    }
    return ((eax >> 8) & 15) == 6 && (((eax >> 12) & 0xf0) | ((eax >> 4) & 15)) == 0x4f;
}

std::vector<TCounterSpec> GroupSpecs(std::string_view group)
{
    if (group.starts_with("bdx-")) {
        if (!IsBroadwellServer()) {
            throw std::invalid_argument("bdx groups require Intel family 6 model 0x4f");
        }
        const TCounterSpec cycles{"cycles", PERF_TYPE_HARDWARE, PERF_COUNT_HW_CPU_CYCLES};
        if (group == "bdx-data") {
            return {cycles,
                {"l1_miss", PERF_TYPE_RAW, 0x08d1},
                {"l2_miss", PERF_TYPE_RAW, 0x10d1},
                {"l3_miss", PERF_TYPE_RAW, 0x20d1}};
        }
        if (group == "bdx-fetch") {
            return {cycles, {"ic_miss", PERF_TYPE_RAW, 0x0280}, {"baclears", PERF_TYPE_RAW, 0x1fe6}};
        }
        if (group == "bdx-tlb") {
            return {cycles,
                {"dtlb_stlb_hit_4k", PERF_TYPE_RAW, 0x2008},
                {"dtlb_walk_4k", PERF_TYPE_RAW, 0x0208},
                {"itlb_stlb_hit_4k", PERF_TYPE_RAW, 0x2085},
                {"itlb_walk_4k", PERF_TYPE_RAW, 0x0285}};
        }
        if (group == "bdx-uops") {
            return {cycles,
                {"dsb_uops", PERF_TYPE_RAW, 0x0879},
                {"mite_uops", PERF_TYPE_RAW, 0x0479},
                {"lsd_uops", PERF_TYPE_RAW, 0x01a8}};
        }
        if (group == "bdx-direction") {
            return {cycles, {"br_miss_cond", PERF_TYPE_RAW, 0x01c5}, {"br_cond", PERF_TYPE_RAW, 0x01c4}};
        }
        if (group == "bdx-indirect") {
            return {cycles, {"indirect_miss", PERF_TYPE_RAW, 0xa089}, {"indirect_calls", PERF_TYPE_RAW, 0xa088}};
        }
        throw std::invalid_argument("unknown Broadwell counter group");
    }
    if (group.size() != 1 || !std::string_view("abcdet").contains(group.front())) {
        throw std::invalid_argument("unknown counter group");
    }
    if (group != "a" && group != "t" && IsBroadwellServer()) {
        throw std::invalid_argument("select a bdx group on Broadwell server");
    }
    switch (group.front()) {
        case 'b':
            return {{"cycles", PERF_TYPE_HARDWARE, PERF_COUNT_HW_CPU_CYCLES},
                {"ref_cycles", PERF_TYPE_HARDWARE, PERF_COUNT_HW_REF_CPU_CYCLES},
                {"l1_miss", PERF_TYPE_RAW, 0x08d1},
                {"l2_miss", PERF_TYPE_RAW, 0x10d1},
                {"l3_miss", PERF_TYPE_RAW, 0x20d1},
                {"ic_miss", PERF_TYPE_RAW, 0x0283}};
        case 'c':
            return {{"cycles", PERF_TYPE_HARDWARE, PERF_COUNT_HW_CPU_CYCLES},
                {"code_l2_miss", PERF_TYPE_RAW, 0x2424},
                {"ic_stall", PERF_TYPE_RAW, 0x0483},
                {"baclears", PERF_TYPE_RAW, 0x01e6},
                {"itlb_walk", PERF_TYPE_RAW, 0x0e85}};
        case 't':
            // Core cycles only: a precise timer where TSC ticks in coarse steps (~10 ns on AMD Zen).
            return {{"cycles", PERF_TYPE_HARDWARE, PERF_COUNT_HW_CPU_CYCLES}};
        case 'd':
            return {{"cycles", PERF_TYPE_HARDWARE, PERF_COUNT_HW_CPU_CYCLES},
                {"dsb_uops", PERF_TYPE_RAW, 0x0879},
                {"mite_uops", PERF_TYPE_RAW, 0x0479},
                {"dtlb_walk", PERF_TYPE_RAW, 0x0e08},
                {"hit_pre_sw", PERF_TYPE_RAW, 0x014c}};
        case 'e':
            // Disruptor signatures; codes for Skylake / Coffee Lake.
            return {{"cycles", PERF_TYPE_HARDWARE, PERF_COUNT_HW_CPU_CYCLES},
                {"br_miss_cond", PERF_TYPE_RAW, 0x01c5},
                {"br_miss", PERF_TYPE_RAW, 0x00c5},
                {"dtlb_stlb_hit", PERF_TYPE_RAW, 0x2008},
                {"itlb_stlb_hit", PERF_TYPE_RAW, 0x2085},
                {"recovery", PERF_TYPE_RAW, 0x010d}};
        default:
            return {{"l1d_miss", PERF_TYPE_HW_CACHE, L1dReadMiss},
                {"llc_miss", PERF_TYPE_HARDWARE, PERF_COUNT_HW_CACHE_MISSES},
                {"br_miss", PERF_TYPE_HARDWARE, PERF_COUNT_HW_BRANCH_MISSES}};
    }
}

} // namespace

TCounters::TCounters(TCounters&& other) noexcept
    : Events_(std::exchange(other.Events_, {}))
    , Names_(other.Names_)
    , Size_(std::exchange(other.Size_, 0))
{ }

TCounters::~TCounters()
{
    for (const auto& event : Events_) {
        if (event.Page) {
            munmap(event.Page, static_cast<size_t>(sysconf(_SC_PAGESIZE)));
        }
        if (event.Fd >= 0) {
            close(event.Fd);
        }
    }
}

TCounters::TCoverage TCounters::Coverage() const
{
    struct
    {
        uint64_t Value;
        TCoverage Times;
    } result{};
    if (read(Events_[0].Fd, &result, sizeof(result)) != sizeof(result)) {
        throw std::runtime_error("cannot read perf group coverage");
    }
    return result.Times;
}

std::optional<TCounters> TCounters::Open(std::string_view group, bool countKernel)
{
    TCounters counters;
    int leader = -1;
    for (const TCounterSpec& spec : GroupSpecs(group)) {
        perf_event_attr attr{};
        attr.size = sizeof(attr);
        attr.type = spec.Type;
        attr.config = spec.Config;
        attr.pinned = leader < 0 ? 1 : 0;
        attr.disabled = leader < 0 ? 1 : 0;
        attr.read_format = PERF_FORMAT_TOTAL_TIME_ENABLED | PERF_FORMAT_TOTAL_TIME_RUNNING;
        attr.exclude_kernel = countKernel ? 0 : 1;
        attr.exclude_hv = 1;
        const auto fd = static_cast<int>(syscall(SYS_perf_event_open, &attr, 0, -1, leader, 0));
        void* page = fd < 0 ? MAP_FAILED
                            : mmap(nullptr, static_cast<size_t>(sysconf(_SC_PAGESIZE)), PROT_READ, MAP_SHARED, fd, 0);
        auto& event = counters.Events_.at(counters.Size_);
        event.Fd = fd;
        if (page != MAP_FAILED) {
            event.Page = static_cast<perf_event_mmap_page*>(page);
        }
        if (!event.Page || !event.Page->cap_user_rdpmc) {
            const std::string reason = std::format("counter {} unavailable: {}",
                spec.Name,
                !event.Page ? std::strerror(errno) : "no cap_user_rdpmc");
            if (group.starts_with("bdx-")) {
                throw std::runtime_error(reason);
            }
            Eprintln("{}; continuing without counters", reason);
            return std::nullopt;
        }
        counters.Names_[counters.Size_] = spec.Name;
        ++counters.Size_;
        if (leader < 0) {
            leader = fd;
        }
    }
    if (ioctl(leader, PERF_EVENT_IOC_ENABLE, PERF_IOC_FLAG_GROUP) != 0) {
        throw std::runtime_error("cannot enable perf group");
    }
    return counters;
}

} // namespace coldpath::bench
