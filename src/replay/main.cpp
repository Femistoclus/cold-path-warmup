#include "common/args.h"
#include "handler/handler.h"
#include "replay/fresh.h"
#include "replay/input.h"
#include "replay/queue.h"
#include "replay/waker.h"
#include "replay/warming.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <optional>
#include <thread>

namespace coldpath::replay {
namespace {
using TJson = nlohmann::json;

struct TSample
{
    uint64_t Id, Deadline, Published, Entry, Handled, Done, WarmTime, Attempts, Runs, Age, Target, Signals;
};

void Audit(const TInput& input, TWarming& policy, TJson& result)
{
    uint64_t trace = 1469598103934665603ULL;
    for (const auto& packet : input.Packets) {
        ForEachMessage(packet, handler::ProcessMessage);
        policy.Remember(packet);
        const auto before = handler::Summary();
        const auto signals = handler::RealSignals();
        const auto response = handler::ResponseHash();
        for (auto v : {packet.Seq, signals, response}) {
            trace = (trace ^ v) * 1099511628211ULL;
        }
        // Exercise both rebuilding and reusing a list, without looking ahead.
        policy.Warm();
        if (packet.Locate == input.Target) {
            policy.Warm();
        }
        policy.CheckMirror();
        if (handler::Summary() != before || handler::RealSignals() != signals || handler::ResponseHash() != response) {
            throw std::runtime_error("warm-up changed the live book or a response");
        }
    }
    result["trace"] = trace;
}

double Quantile(const std::vector<uint64_t>& sorted, double p)
{
    const double rank = (sorted.size() - 1) * p;
    const auto i = static_cast<size_t>(rank);
    return sorted[i] + (sorted[std::min(i + 1, sorted.size() - 1)] - sorted[i]) * (rank - i);
}

void Summarize(const std::vector<TSample>& samples, uint64_t start, const std::string& path, TJson& result)
{
    std::ofstream out;
    if (!path.empty()) {
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out.open(path);
        out << "id,deadline_ns,published_ns,entry_ns,handled_ns,done_ns,warm_ns,attempts,runs,age_ns,target,signals\n";
    }
    std::vector<uint64_t> rare, other;
    uint64_t warm = 0, maintenance = 0;
    for (const auto& r : samples) {
        if (!(r.Deadline <= r.Published && r.Published <= r.Entry && r.Entry <= r.Handled && r.Handled <= r.Done)) {
            throw std::runtime_error("out-of-order timestamps");
        }
        (r.Target ? rare : other).push_back(r.Done - r.Deadline);
        warm += r.WarmTime;
        maintenance += r.Done - r.Handled;
        if (out.is_open()) {
            out << r.Id << ',' << r.Deadline << ',' << r.Published << ',' << r.Entry << ',' << r.Handled << ','
                << r.Done << ',' << r.WarmTime << ',' << r.Attempts << ',' << r.Runs << ',' << r.Age << ',' << r.Target
                << ',' << r.Signals << '\n';
        }
    }
    if (out.is_open()) {
        out.close();
    }
    std::ranges::sort(rare);
    std::ranges::sort(other);
    result["p95_ns"] = Quantile(rare, .95);
    result["p99_ns"] = Quantile(rare, .99);
    if (!other.empty()) {
        result["other_p999_ns"] = Quantile(other, .999);
    }
    const auto duration = samples.back().Done - start;
    result["warm_pct"] = 100.0 * warm / duration;
    result["maintenance_pct"] = 100.0 * maintenance / duration;
}

void Measure(const TInput& input, TWarming& policy, const TArgs& args, TJson& result)
{
    const auto producer = args.Int("producer", -1);
    const auto consumer = args.Int("consumer", -1);
    const auto us = ParseNumber<uint64_t>(args.Get("period-us").value_or("400"));
    if (!us || us > UINT64_MAX / 1000 || producer == consumer) {
        throw std::invalid_argument("use distinct --producer and --consumer CPUs and a positive --period-us");
    }
    const bool warm = result.at("mode") != "spin";
    const auto period = us * 1000;
    const auto wakeUs = args.Int("wake-dram-us", 0);
    std::optional<TWaker> waker;
    if (wakeUs) {
        if (wakeUs < 100) {
            throw std::invalid_argument("--wake-dram-us must be at least 100");
        }
        waker.emplace(wakeUs * 1000);
    }
    uint64_t wakePaid = 0;
    Pin(consumer);
    std::vector<TSample> samples(input.Packets.size());
    TQueue queue;
    std::atomic<uint64_t> launch{0};
    std::atomic<int> ready{0};
    size_t maxQueue = 0;
    std::optional<TFreshCopies> fresh;
    if (args.Flag("fresh")) {
        fresh.emplace();
    }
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
        for (const auto& p : input.Packets) {
            const auto deadline = start + (p.TimeNs - input.Block.FirstNs);
            const TPacket* give = &p;
            if (fresh) {
                while (queue.Depth(tail) + 2 > TFreshCopies::Count && !stop.stop_requested()) {
                    Pause();
                }
                give = &fresh->Prepare(p, tail);
            }
            for (auto t = Now(); t < deadline && !stop.stop_requested(); t = Now()) {
                if (fresh) {
                    fresh->Touch(*give, t, deadline);
                }
                Pause();
            }
            if (stop.stop_requested()) {
                return;
            }
            const auto depth = queue.Push(*give, tail++);
            if (!depth) {
                ready.store(-1);
                return;
            }
            maxQueue = std::max(maxQueue, depth);
        }
    });
    while (!ready.load()) {
        Pause();
    }
    if (ready.load() < 0) {
        throw std::runtime_error("cannot pin producer");
    }
    const auto start = Now() + 10'000'000;
    launch.store(start);
    if (waker) {
        waker->Start(start);
    }
    uint64_t due = start + period, lastWarm = 0, paid = 0, attempts = 0, runs = 0;
    for (size_t i = 0; i < samples.size(); ++i) {
        while (queue.Empty(i)) {
            if (ready.load() < 0) {
                throw std::runtime_error("SPSC overflow");
            }
            const auto t = Now();
            if (waker && waker->Poll(t)) {
                wakePaid += Now() - t;
            }
            if (warm && t >= due) {
                const auto before = policy.Runs;
                policy.Warm();
                const auto end = Now();
                paid += end - t;
                if (policy.Runs != before) {
                    lastWarm = end;
                }
                due = end + period;
            }
            Pause();
        }
        const auto item = queue.Pop(i);
        const auto& packet = *item.Packet;
        const auto entry = Now();
        ForEachMessage(packet, handler::ProcessMessage);
        const auto handled = Now();
        policy.Remember(packet);
        const auto end = Now();
        due = end + period;
        samples[i] = {packet.Seq,
            start + (packet.TimeNs - input.Block.FirstNs),
            item.Published,
            entry,
            handled,
            end,
            paid,
            policy.Attempts - attempts,
            policy.Runs - runs,
            lastWarm ? entry - lastWarm : 0,
            packet.Locate == input.Target,
            handler::RealSignals()};
        attempts = policy.Attempts;
        runs = policy.Runs;
        paid = 0;
    }
    sender.join();
    result["max_queue"] = maxQueue;
    result["period_us"] = us;
    if (waker) {
        result["dram_wakes"] = waker->Reads;
        result["dram_wake_ns"] = wakePaid;
    }
    result["producer"] = producer;
    result["consumer"] = consumer;
    Summarize(samples, start, args.Text("out", ""), result);
}

void Run(int argc, char** argv)
{
    const TArgs args(argc,
        argv,
        {{"recording",
             "watch",
             "block",
             "scope",
             "mode",
             "seconds",
             "period-us",
             "producer",
             "consumer",
             "out",
             "wake-dram-us",
             "itch",
             "from"},
            {"audit", "fresh"}});
    const auto watch = args.Text("watch", "ltcbtc");
    const auto scope = args.Text("scope", "all");
    const auto name = args.Text("mode", "spin");
    const auto mode = ParseMode(name);
    const auto block = ParseNumber<size_t>(args.Get("block").value_or("1"));
    const auto seconds = ParseNumber<uint64_t>(args.Get("seconds").value_or("0"));
    const bool audit = args.Flag("audit");
    const auto day = args.Text("itch", "");
    if (!args.Positional().empty() || args.Get("recording").has_value() == !day.empty() || (!day.empty() && !seconds) ||
        (scope != "one" && scope != "all") || (audit && args.Get("out")))
    {
        throw std::invalid_argument("replay (--recording FILE | --itch FILE --from SECOND --seconds N) [--scope "
                                    "all|one] [--mode MODE] (--audit | --producer CPU "
                                    "--consumer CPU [--out CSV])");
    }
    CheckOutput(day.empty() ? args.Text("recording", "") : day, args.Text("out", ""));
    if (audit) {
        handler::EnableResponseAudit();
    }
    if (!day.empty() && mode == EMode::Replay) {
        throw std::invalid_argument("--mode replay needs the snapshot of a recording");
    }
    auto input = day.empty() ? TInput(args.Text("recording", ""), block, watch, scope == "one")
                             : TInput::Nasdaq(day, watch, args.Int("from", 0) * 1'000'000'000, seconds, scope == "one");
    if (day.empty()) {
        input.ReadPackets(seconds);
    }
    TWarming policy(input, mode, audit);
    TJson result = {{"watch", watch},
        {"block", block},
        {"scope", scope},
        {"mode", name},
        {"seconds", seconds},
        {"audit", audit},
        {"packets", input.Packets.size()},
        {"rare", input.Targets}};
    if (audit) {
        Audit(input, policy, result);
    } else {
        Measure(input, policy, args, result);
    }
    handler::CheckFeed();
    result["signals"] = handler::RealSignals();
    result["orders"] = handler::FinalOrderHash();
    result["attempts"] = policy.Attempts;
    result["runs"] = policy.Runs;
    result["builds"] = policy.Builds;
    result["backlog"] = policy.Backlog();
    std::cout << result.dump() << '\n';
}
} // namespace
} // namespace coldpath::replay

int main(int argc, char** argv)
try {
    coldpath::replay::Run(argc, argv);
} catch (const std::exception& e) {
    std::cerr << "replay: " << e.what() << '\n';
    return 1;
}
