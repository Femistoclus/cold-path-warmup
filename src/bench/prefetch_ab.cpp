#include "bench/counters.h"
#include "common/args.h"
#include "handler/handler.h"
#include "handler/replay.h"
#include "replay/input.h"
#include "replay/runtime.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <numeric>
#include <random>
#include <x86intrin.h>

namespace coldpath::bench {
namespace {

using replay::Now;
using TLines = std::array<const void*, 4096>;

enum class EArm { Hot, Spin, Tick, List, ListPf, Walk, WalkPf, Copy, CopyPf };
constexpr std::array Names{"hot", "spin", "tick", "A", "B", "C", "D", "copy", "copy_pf"};

template <bool Issue>
[[gnu::noinline]] void Visit(const TLines& lines, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        const auto* address = lines[i];
        asm volatile("" : : "r"(address) : "memory");
        if constexpr (Issue) {
            __builtin_prefetch(address, 0, 3);
        }
    }
}

struct TSample
{
    int Rep;
    EArm Arm;
    uint64_t Warm, Late, Lead, Elapsed;
    TCounters::TValues Delta{};
};

void Write(const std::string& path, const std::vector<TSample>& samples, const std::optional<TCounters>& pmu)
{
    std::ofstream out;
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out.open(path);
    out << "rep,arm,warm_ns,late_ns,lead_ns,handler_ns";
    if (pmu) {
        for (auto name : pmu->Names()) {
            out << ',' << name;
        }
    }
    out << '\n';
    for (const auto& r : samples) {
        out << r.Rep << ',' << Names[static_cast<size_t>(r.Arm)] << ',' << r.Warm << ',' << r.Late << ',' << r.Lead
            << ',' << r.Elapsed;
        if (pmu) {
            for (size_t j = 0; j < pmu->Names().size(); ++j) {
                out << ',' << r.Delta[j];
            }
        }
        out << '\n';
    }
    out.close();
}

void Run(int argc, char** argv)
{
    const TArgs args(argc,
        argv,
        {{"recording", "watch", "block", "cpu", "seed", "trials", "group", "evict", "out"}, {}});
    const auto eviction = args.Text("evict", "stream");
    const auto group = args.Text("group", "time");
    const auto reps = ParseNumber<int>(args.Get("trials").value_or("1000"));
    if (!args.Positional().empty() || !args.Get("recording") || !args.Get("out") || reps <= 0 ||
        (eviction != "flush" && eviction != "stream"))
    {
        throw std::invalid_argument(
            "prefetch-ab --recording FILE --cpu N --out CSV [--evict stream|flush] [--trials N]");
    }
    replay::CheckOutput(args.Text("recording", ""), args.Text("out", ""));
    replay::Pin(args.Int("cpu", -1));
    std::mt19937 rng(ParseNumber<uint32_t>(args.Get("seed").value_or("41")));
    const replay::TInput input(args.Text("recording", ""),
        ParseNumber<size_t>(args.Get("block").value_or("1")),
        args.Text("watch", "ltcbtc"));
    const auto first = handler::Summary();
    const auto orders = handler::FinalOrderHash();
    for (int i = 0; i < 64; i++) {
        if (!handler::Shadow()) {
            throw std::runtime_error("empty book");
        }
    }
    TLines reference{}, active{};
    const size_t n = handler::LivePrefetch(reference);
    if (!n || n == reference.size() || handler::Summary() != first || orders != handler::FinalOrderHash()) {
        throw std::runtime_error("invalid preparation");
    }
    const auto event = handler::MakeProbe();

    // Random cycle over 4 MiB, one dependent load per cache line.
    constexpr size_t Slots = 65536;
    std::vector<uint32_t> stream(Slots * 16), order(Slots);
    std::iota(order.begin(), order.end(), 0);
    std::shuffle(order.begin(), order.end(), rng);
    for (size_t i = 0; i < Slots; i++) {
        stream[16 * order[i]] = 16 * order[(i + 1) % Slots];
    }
    uint32_t pos = 0;
    std::vector<TSample> samples;
    samples.reserve(Names.size() * reps);
    auto pmu = group == "time" ? std::nullopt : TCounters::Open(group, false);
    if (group != "time" && !pmu) {
        throw std::runtime_error("PMU unavailable");
    }
    std::array arms{EArm::Hot,
        EArm::Spin,
        EArm::Tick,
        EArm::List,
        EArm::ListPf,
        EArm::Walk,
        EArm::WalkPf,
        EArm::Copy,
        EArm::CopyPf};
    for (int rep = -5; rep < reps; ++rep) {
        std::shuffle(arms.begin(), arms.end(), rng);
        for (auto arm : arms) {
            handler::RunProbe(event);
            if (handler::LivePrefetch(active) != n ||
                !std::equal(active.begin(), active.begin() + n, reference.begin()))
            {
                throw std::runtime_error("prefetch list drift");
            }
            if (arm != EArm::Hot) {
                if (eviction == "flush") {
                    for (size_t i = 0; i < n; ++i) {
                        _mm_clflush(active[i]);
                    }
                    _mm_mfence();
                } else {
                    for (size_t i = 0; i < Slots; ++i) {
                        pos = stream[pos];
                    }
                    asm volatile("" : "+r"(pos) : : "memory");
                }
            }

            // Give each treatment the same deadline, including the no-op controls.
            const auto deadline = Now() + 12'000;
            const auto start = Now();
            size_t count = n;
            if (arm == EArm::Walk || arm == EArm::WalkPf) {
                count = handler::LivePrefetch(active);
            }
            if (arm == EArm::Copy || arm == EArm::CopyPf) {
                std::copy_n(reference.begin(), n, active.begin());
            }
            if (arm == EArm::List || arm == EArm::Walk || arm == EArm::Copy) {
                Visit<false>(active, count);
            }
            if (arm == EArm::ListPf || arm == EArm::WalkPf || arm == EArm::CopyPf) {
                Visit<true>(active, count);
            }
            if (arm == EArm::Tick) {
                asm volatile("" ::: "memory");
            }
            const auto end = Now();
            while (Now() < deadline) {
                _mm_pause();
            }
            TCounters::TValues before{}, after{};
            const auto entry = Now();
            if (pmu) {
                _mm_lfence();
                pmu->Read(before);
                _mm_lfence();
            }
            handler::RunProbe(event);
            if (pmu) {
                _mm_lfence();
                pmu->Read(after);
                _mm_lfence();
            }
            const auto exit = Now();
            handler::CheckFeed();
            if (count != n || !std::equal(active.begin(), active.begin() + n, reference.begin()) ||
                handler::Summary() != first)
            {
                throw std::runtime_error("addresses or book changed");
            }
            if (rep < 0) {
                continue;
            }
            TSample sample{rep, arm, end - start, entry - deadline, entry - end, exit - entry};
            if (pmu) {
                for (size_t j = 0; j < pmu->Names().size(); j++) {
                    sample.Delta[j] = after[j] - before[j];
                }
            }
            samples.push_back(sample);
        }
    }
    if (pmu) {
        const auto c = pmu->Coverage();
        if (!c.Running || c.Enabled != c.Running) {
            throw std::runtime_error("incomplete counter coverage");
        }
    }
    if (orders != handler::FinalOrderHash()) {
        throw std::runtime_error("orders changed");
    }
    Write(args.Text("out", ""), samples, pmu);
    std::cout << "lines=" << n << " samples=" << samples.size() << '\n';
}
} // namespace
} // namespace coldpath::bench

int main(int argc, char** argv)
try {
    coldpath::bench::Run(argc, argv);
} catch (const std::exception& e) {
    std::cerr << "prefetch-ab: " << e.what() << '\n';
    return 1;
}
