#include "replay/input.h"

#include "handler/handler.h"
#include "handler/replay.h"

#include <algorithm>
#include <filesystem>

namespace coldpath::replay {
namespace {

void Validate(const TPacket& packet)
{
    ForEachMessage(packet, [&](auto message) {
        if (itch::ReadBigEndian(message.data() + 1, 2) != packet.Locate) {
            throw std::runtime_error("mixed symbols in packet");
        }
    });
}

} // namespace

void CheckOutput(const std::string& recording, const std::string& output)
{
    if (!output.empty() && std::filesystem::exists(output) && std::filesystem::equivalent(recording, output)) {
        throw std::invalid_argument("output would overwrite the recording");
    }
}

TInput::TInput(const std::string& path, size_t block, std::string_view watch, bool onlyTarget)
    : Recording(path)
    , OnlyTarget_(onlyTarget)
{
    const auto blocks = feed::SplitBlocks(Recording);
    if (block == 0 || block > blocks.size() || !blocks[block - 1].HasEnd) {
        throw std::invalid_argument("expected a complete block (numbered from 1)");
    }
    Block = blocks[block - 1];
    const auto pairs = Recording.Meta().at("pairs").get<std::vector<std::string>>();
    const auto it = std::ranges::find(pairs, watch);
    if (it == pairs.end() || pairs.size() > UINT16_MAX || watch.empty() || watch.size() > 8) {
        throw std::invalid_argument("unknown or invalid --watch symbol");
    }
    Target = static_cast<uint16_t>(1 + (it - pairs.begin()));
    handler::LiveInit(watch);
    DataBegin_ = Block.Begin;
    size_t offset = DataBegin_;
    while (offset < Block.End) {
        const auto packet = Recording.Next(offset).value();
        if (packet.Seq != itch::SnapshotSequence) {
            break;
        }
        DataBegin_ = offset;
        if (OnlyTarget_ && packet.Locate != Target) {
            continue;
        }
        Validate(packet);
        Snapshot.push_back(packet);
        ForEachMessage(packet, handler::ProcessMessage);
    }
    handler::CheckFeed();
}

void TInput::ReadPackets(uint64_t seconds)
{
    Packets.reserve(Block.RealPackets);
    for (size_t offset = DataBegin_; offset < Block.End;) {
        const auto packet = Recording.Next(offset).value();
        if (packet.Seq == itch::EndOfBlock) {
            break;
        }
        if (packet.TimeNs < Block.FirstNs ||
            (!Packets.empty() && (packet.Seq <= Packets.back().Seq || packet.TimeNs < Packets.back().TimeNs)))
        {
            throw std::runtime_error("non-monotonic recording");
        }
        if (seconds && (packet.TimeNs - Block.FirstNs) / 1'000'000'000 >= seconds) {
            break;
        }
        if (OnlyTarget_ && packet.Locate != Target) {
            continue;
        }
        Validate(packet);
        Packets.push_back(packet);
        Targets += packet.Locate == Target;
    }
    if (!Targets) {
        throw std::runtime_error("no target packets in this interval");
    }
}

} // namespace coldpath::replay
