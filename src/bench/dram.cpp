// dram probe       how long does a DRAM read take after a pause in which nobody reads the memory?
// dram keep-awake  read 64 random lines every period from another core, or do the same work without DRAM (--placebo)
#include "common/args.h"
#include "replay/runtime.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <csignal>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <string>
#include <sys/mman.h>
#include <vector>
#include <x86intrin.h>

namespace coldpath::bench {
namespace {

using replay::Now;
constexpr size_t PageSize = 4096;

volatile std::sig_atomic_t Stopped = 0;

uint64_t Tsc()
{
    unsigned aux = 0;
    _mm_lfence();
    const auto t = __rdtscp(&aux);
    _mm_lfence();
    return t;
}

void Read(const char* p)
{
    (void)*static_cast<const volatile char*>(p);
}

// Locked memory and its lines in random order. Every other line is skipped: the adjacent-line prefetcher may load it.
// Line 0 of each page is left out: the probe uses it to load the TLB.
struct TLines
{
    std::unique_ptr<char, void (*)(void*)> Data;
    std::vector<uint32_t> Order;

    explicit TLines(size_t size)
        : Data(static_cast<char*>(std::aligned_alloc(PageSize, size)), &std::free)
    {
        if (!Data || mlock(Data.get(), size) != 0) {
            throw std::runtime_error("cannot lock memory");
        }
        std::memset(Data.get(), 1, size);
        for (uint32_t i = 0; i < size; i += 128) {
            if (i % PageSize != 0) {
                Order.push_back(i);
            }
        }
        std::ranges::shuffle(Order, std::mt19937(1));
    }
    char* At(size_t i) const
    {
        return Data.get() + Order[i % Order.size()];
    }
    void Flush(size_t from, size_t count) const
    {
        for (size_t i = 0; i < count; ++i) {
            _mm_clflush(At(from + i));
        }
        _mm_mfence();
    }
    // Every line holds the address of the next one.
    void Link() const
    {
        for (size_t i = 0; i < Order.size(); ++i) {
            char* next = At(i + 1);
            std::memcpy(At(i), &next, sizeof(next));
        }
    }
};

void Probe(const TArgs& args)
{
    const TLines dram(4 << 20), cache(1 << 20);
    dram.Link();
    cache.Link();
    struct TCase
    {
        std::string_view Level;
        uint64_t PauseUs;
    };
    std::vector<TCase> cases;
    for (const uint64_t us : {200, 500, 700, 800, 1000, 1500, 3000, 5000, 20000}) {
        cases.push_back({"dram", us});
    }
    for (uint64_t us = 840; us <= 910; us += 5) {
        cases.push_back({"dram", us});
    }
    for (const uint64_t us : {200, 800, 1000, 5000}) {
        cases.push_back({"l3", us});
        cases.push_back({"l2", us});
    }
    struct TResult
    {
        TCase Case;
        double Ns;
    };
    std::vector<TResult> results;
    results.reserve(1 << 20); // Growing it would touch the memory.
    replay::Pin(args.Int("cpu", -1));
    const auto n0 = Now(), t0 = Tsc();
    while (Now() - n0 < 200'000'000) {
    }
    const double ticks = static_cast<double>(Tsc() - t0) / static_cast<double>(Now() - n0);

    dram.Flush(0, dram.Order.size());
    std::mt19937 rng(5);
    size_t d = 0, c = 0;
    const auto end = Now() + args.Int("seconds", 45) * 1'000'000'000;
    while (Now() < end) {
        std::ranges::shuffle(cases, rng);
        for (const auto& now : cases) {
            const bool fromDram = now.Level == "dram";
            const auto& lines = fromDram ? dram : cache;
            const size_t at = fromDram ? d : c;
            if (!fromDram) { // Load the line, then push it out of L2, or only out of L1.
                const size_t push = now.Level == "l3" ? lines.Order.size() : 1024;
                for (size_t i = 0; i < push; ++i) {
                    Read(lines.At(at + i));
                }
            }
            const char* line = lines.At(at);
            Read(reinterpret_cast<const char*>(reinterpret_cast<uintptr_t>(line) / PageSize * PageSize));
            _mm_mfence();
            const auto until = Tsc() + static_cast<uint64_t>(now.PauseUs * 1000 * ticks);
            while (__rdtsc() < until) {
                _mm_pause();
            }
            const auto begin = Tsc();
            Read(line);
            results.push_back({now, static_cast<double>(Tsc() - begin) / ticks});
            if (fromDram) {
                dram.Flush(at, 1);
            }
            ++(fromDram ? d : c);
        }
    }
    std::ofstream out;
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out.open(args.Text("out", ""));
    out << "level,pause_us,ns\n";
    for (const auto& r : results) {
        out << r.Case.Level << ',' << r.Case.PauseUs << ',' << r.Ns << '\n';
    }
    out.close();
}

void KeepAwake(const TArgs& args)
{
    constexpr size_t Count = 64;
    const bool placebo = args.Flag("placebo");
    const uint64_t period = args.Int("period-us", 500) * 1000, jitter = args.Int("jitter-us", 0) * 1000;
    if (period < 100'000 || jitter >= period) {
        throw std::invalid_argument("--period-us must be at least 100 and larger than --jitter-us");
    }
    // The placebo reads a buffer that fits L3 and not L2, and flushes lines that are not in the cache.
    const TLines dram(4 << 20), cache(512 << 10);
    std::vector<uint64_t> log;
    log.reserve(placebo ? 0 : 1 << 20);
    std::mt19937 rng(7);
    std::uniform_int_distribution<uint64_t> shift(0, 2 * jitter);
    std::signal(SIGTERM, [](int) {
        Stopped = 1;
    });
    std::signal(SIGINT, [](int) {
        Stopped = 1;
    });
    replay::Pin(args.Int("cpu", -1));
    dram.Flush(0, dram.Order.size());
    size_t at = 0, visits = 0;
    for (uint64_t due = Now() + period; !Stopped;) {
        const auto t = Now();
        if (t < due) {
            _mm_pause();
            continue;
        }
        for (size_t i = 0; i < Count; ++i) {
            Read((placebo ? cache : dram).At(at + i));
        }
        dram.Flush(at, Count);
        at += Count;
        ++visits;
        if (!placebo) {
            log.push_back(t);
        }
        due += period - jitter + shift(rng);
    }
    if (const auto path = args.Get("out")) {
        std::ofstream out;
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out.open(std::string(*path));
        for (const auto t : log) {
            out << t << '\n';
        }
        out.close();
    }
    std::cout << "{\"visits\": " << visits << "}\n";
}

} // namespace
} // namespace coldpath::bench

int main(int argc, char** argv)
try {
    const coldpath::TArgs args(argc, argv, {{"cpu", "seconds", "out", "period-us", "jitter-us"}, {"placebo"}});
    const auto& what = args.Positional();
    if (what.size() == 1 && what[0] == "probe" && args.Get("out")) {
        coldpath::bench::Probe(args);
    } else if (what.size() == 1 && what[0] == "keep-awake") {
        coldpath::bench::KeepAwake(args);
    } else {
        throw std::invalid_argument("dram probe --cpu N --out CSV [--seconds N] | "
                                    "dram keep-awake --cpu N [--period-us N] [--jitter-us N] [--placebo] [--out LOG]");
    }
} catch (const std::exception& e) {
    std::cerr << "dram: " << e.what() << '\n';
    return 1;
}
