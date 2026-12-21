// replay-parts: which part of the core's state makes the first call after a pause slow?
//
// The consumer of the replay knows when the next event of the watched pair is due. 10 us before it, it restores one
// thing: data, code, both, or everything by a dry run. The arms rotate from event to event, so after eight runs with
// --rotation 0..7 every event has been measured in every arm. This is an oracle and not a warming policy.
#include "bench/counters.h"
#include "common/args.h"
#include "handler/handler.h"
#include "handler/replay.h"
#include "replay/code_lines.h"
#include "replay/input.h"
#include "replay/queue.h"

#include <algorithm>
#include <bit>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <thread>

namespace coldpath::replay {
namespace {

using TJson = nlohmann::json;
using TLines = std::vector<const void*>;

enum class EArm { Base, Base2, Tlb, Data, Code, Both, Full, Hot };
constexpr std::array Names{"base", "base2", "tlb", "data", "code", "both", "full", "hot"};
constexpr uint64_t LeadNs = 10'000, HotStopNs = 1'500, ForecastGapNs = 300'000;

struct TSample
{
    uint64_t Id, Deadline, Published, Entry, Handled, RestoreBegin, RestoreEnd, Signals;
    EArm Arm;
    char Type;
    bench::TCounters::TValues Counters{};
};

// Eight arms in a random order for every eight events. The rotation shifts it by one.
std::vector<EArm> Schedule(size_t events, uint64_t rotation)
{
    std::vector<EArm> arms(events);
    std::minstd_rand rng(20261225);
    for (size_t i = 0; i < events; i += Names.size()) {
        std::array<EArm, Names.size()> order;
        for (size_t k = 0; k < order.size(); ++k) {
            order[k] = static_cast<EArm>(k);
        }
        std::ranges::shuffle(order, rng);
        for (size_t k = 0; k < order.size() && i + k < events; ++k) {
            arms[i + k] = order[(k + rotation) % order.size()];
        }
    }
    return arms;
}

// One line of every page in the list, never a line of the list: it brings back the translation and nothing else.
TLines OtherLines(std::span<const void* const> lines)
{
    std::map<uintptr_t, uint64_t> pages;
    for (const void* p : lines) {
        const auto a = reinterpret_cast<uintptr_t>(p);
        pages[a / 4096] |= 1ULL << (a / 64 % 64);
    }
    TLines out;
    for (const auto& [page, used] : pages) {
        const int line = ~used ? std::countr_one(used) : 63;
        out.push_back(reinterpret_cast<const void*>(page * 4096 + line * 64));
    }
    return out;
}

struct TOracle
{
    handler::TForecast Next;
    TLines DataPages, Code, CodePages;
    bool Ready = false;

    void Look(const TPacket& packet)
    {
        ForEachMessage(packet, [&](auto message) {
            Ready = handler::Forecast(message, Next);
        });
        DataPages = OtherLines(std::span<const void* const>(Next.Lines).first(Next.Count));
    }

    void PrefetchData() const
    {
        for (size_t i = 0; i < Next.Count; ++i) {
            __builtin_prefetch(Next.Lines[i], 0, 3);
        }
        const auto* stack = static_cast<const char*>(__builtin_frame_address(0));
        for (ptrdiff_t i = 0; i < 16; ++i) {
            __builtin_prefetch(stack - 64 * i, 0, 3);
        }
    }

    [[gnu::noinline]] void Restore(EArm arm, const TPacket& packet, uint64_t deadline) const
    {
        // In every arm. In a real system the network card has just written the message to the cache.
        __builtin_prefetch(&packet, 0, 3);
        for (size_t i = 0; i < packet.Body.size(); i += 32) {
            __builtin_prefetch(packet.Body.data() + i, 0, 3);
        }
        switch (arm) {
            case EArm::Base:
            case EArm::Base2:
                break;
            case EArm::Tlb:
                for (const auto* pages : {&DataPages, &CodePages}) {
                    for (const void* p : *pages) {
                        (void)*static_cast<const volatile char*>(p);
                    }
                }
                break;
            case EArm::Data:
                PrefetchData();
                break;
            case EArm::Both:
                PrefetchData();
                [[fallthrough]];
            case EArm::Code:
                for (const void* p : Code) {
                    __builtin_prefetch(p, 0, 2);
                }
                break;
            case EArm::Full:
            case EArm::Hot:
                do {
                    handler::RunProbe(Next.Probe);
                    PrefetchData();
                } while (arm == EArm::Hot && Now() + HotStopNs < deadline);
        }
    }
};

void Write(const std::string& path, const std::vector<TSample>& samples, std::span<const std::string_view> counters)
{
    std::ofstream out;
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out.open(path);
    out << "id,arm,type,deadline_ns,published_ns,entry_ns,handled_ns,restore_begin_ns,restore_end_ns,signals";
    for (const auto name : counters) {
        out << ',' << name;
    }
    out << '\n';
    for (const auto& r : samples) {
        out << r.Id << ',' << Names[static_cast<size_t>(r.Arm)] << ',' << r.Type << ',' << r.Deadline << ','
            << r.Published << ',' << r.Entry << ',' << r.Handled << ',' << r.RestoreBegin << ',' << r.RestoreEnd << ','
            << r.Signals;
        for (size_t i = 0; i < counters.size(); ++i) {
            out << ',' << r.Counters[i];
        }
        out << '\n';
    }
    out.close();
}

void Measure(const TInput& input, const TArgs& args, TJson& result)
{
    const auto producer = args.Int("producer", -1), consumer = args.Int("consumer", -1);
    if (producer == consumer) {
        throw std::invalid_argument("use distinct --producer and --consumer CPUs");
    }
    const auto& packets = input.Packets;
    const auto arms = Schedule(packets.size(), args.Int("rotation", 0));
    TOracle oracle;
    oracle.Code = LoadCodeLines(args.Text("code", ""));
    oracle.CodePages = OtherLines(oracle.Code);
    Pin(consumer);
    std::vector<TSample> samples(packets.size());
    TQueue queue;
    std::atomic<uint64_t> launch{0};
    std::atomic<int> ready{0};
    std::jthread sender([&](std::stop_token stop) {
        try {
            Pin(producer);
        } catch (...) {
            ready.store(-1);
            return;
        }
        ready.store(1);
        while (!launch.load() && !stop.stop_requested()) {
            Pause();
        }
        const auto start = launch.load();
        size_t tail = 0;
        for (const auto& p : packets) {
            const auto deadline = start + (p.TimeNs - input.Block.FirstNs);
            while (Now() < deadline && !stop.stop_requested()) {
                Pause();
            }
            if (stop.stop_requested()) {
                return;
            }
            if (!queue.Push(p, tail++)) {
                ready.store(-1);
                return;
            }
        }
    });
    while (!ready.load()) {
        Pause();
    }
    std::optional<bench::TCounters> pmu;
    if (const auto group = args.Get("group")) {
        pmu = bench::TCounters::Open(*group, false);
        if (!pmu) {
            throw std::runtime_error("cannot open the counters");
        }
    }
    bench::TCounters::TValues before{}, after{};
    const auto start = Now() + 10'000'000;
    launch.store(start);
    for (size_t i = 0; i < packets.size(); ++i) {
        const auto deadline = start + (packets[i].TimeNs - input.Block.FirstNs);
        auto& r = samples[i];
        while (queue.Empty(i)) {
            if (ready.load() < 0) {
                throw std::runtime_error("the producer failed");
            }
            const auto t = Now();
            if (oracle.Ready && !r.RestoreBegin && t + LeadNs >= deadline) {
                r.RestoreBegin = t;
                oracle.Restore(arms[i], packets[i], deadline);
                r.RestoreEnd = Now();
            }
            Pause();
        }
        if (pmu) {
            pmu->Read(before);
        }
        const auto item = queue.Pop(i);
        const auto entry = Now();
        ForEachMessage(*item.Packet, handler::ProcessMessage);
        const auto handled = Now();
        if (pmu) {
            pmu->Read(after);
            for (size_t k = 0; k < after.size(); ++k) {
                r.Counters[k] = after[k] - before[k];
            }
        }
        r.Id = item.Packet->Seq;
        r.Deadline = deadline;
        r.Published = item.Published;
        r.Entry = entry;
        r.Handled = handled;
        r.Signals = handler::RealSignals();
        r.Arm = arms[i];
        r.Type = item.Packet->Body.size() > 2 ? static_cast<char>(item.Packet->Body[2]) : '-';
        oracle.Ready = false;
        if (i + 1 < packets.size() && start + (packets[i + 1].TimeNs - input.Block.FirstNs) > Now() + ForecastGapNs) {
            oracle.Look(packets[i + 1]);
        }
    }
    sender.join();
    Write(args.Text("out", ""), samples, pmu ? pmu->Names() : std::span<const std::string_view>{});
    result["code_lines"] = oracle.Code.size();
    result["late"] = std::ranges::count_if(samples, [](const auto& r) {
        return r.RestoreEnd > r.Deadline;
    });
}

void Run(int argc, char** argv)
{
    const TArgs args(argc,
        argv,
        {{"recording",
             "watch",
             "block",
             "seconds",
             "trace",
             "code",
             "rotation",
             "group",
             "producer",
             "consumer",
             "out"},
            {}});
    const auto trace = args.Text("trace", ""), out = args.Text("out", "");
    if (!args.Positional().empty() || !args.Get("recording") || trace.empty() == out.empty()) {
        throw std::invalid_argument(
            "replay-parts --recording FILE (--trace LINES | --code LINES --out CSV --rotation N "
            "--producer CPU --consumer CPU [--group bdx-fetch])");
    }
    CheckOutput(args.Text("recording", ""), trace + out);
    TInput input(args.Text("recording", ""), args.Int("block", 1), args.Text("watch", "ltcbtc"), true);
    input.ReadPackets(args.Int("seconds", 90));
    TJson result = {{"packets", input.Packets.size()}};
    if (!trace.empty()) {
        TCodeTrace lines;
        for (const auto& packet : input.Packets) {
            lines.Record([&] {
                ForEachMessage(packet, handler::ProcessMessage);
            });
        }
        lines.Save(trace);
    } else {
        Measure(input, args, result);
    }
    handler::CheckFeed();
    result["signals"] = handler::RealSignals();
    result["orders"] = handler::FinalOrderHash();
    std::cout << result.dump() << '\n';
}

} // namespace
} // namespace coldpath::replay

int main(int argc, char** argv)
try {
    coldpath::replay::Run(argc, argv);
} catch (const std::exception& e) {
    std::cerr << "replay-parts: " << e.what() << '\n';
    return 1;
}
