#include "replay/input.h"

#include "handler/handler.h"
#include "handler/replay.h"

#include <algorithm>
#include <fcntl.h>
#include <filesystem>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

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
    : Recording(std::make_unique<feed::TRecording>(path))
    , OnlyTarget_(onlyTarget)
{
    const auto blocks = feed::SplitBlocks(*Recording);
    if (block == 0 || block > blocks.size() || !blocks[block - 1].HasEnd) {
        throw std::invalid_argument("expected a complete block (numbered from 1)");
    }
    Block = blocks[block - 1];
    const auto pairs = Recording->Meta().at("pairs").get<std::vector<std::string>>();
    const auto it = std::ranges::find(pairs, watch);
    if (it == pairs.end() || pairs.size() > UINT16_MAX || watch.empty() || watch.size() > 8) {
        throw std::invalid_argument("unknown or invalid --watch symbol");
    }
    Target = static_cast<uint16_t>(1 + (it - pairs.begin()));
    handler::LiveInit(watch);
    DataBegin_ = Block.Begin;
    size_t offset = DataBegin_;
    while (offset < Block.End) {
        const auto packet = Recording->Next(offset).value();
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
        const auto packet = Recording->Next(offset).value();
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

TInput TInput::Nasdaq(const std::string& path, std::string_view stock, uint64_t from, uint64_t seconds, bool onlyTarget)
{
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    struct stat info{};
    if (fd < 0 || fstat(fd, &info) != 0 || info.st_size <= 0) {
        throw std::runtime_error("cannot open the ITCH file");
    }
    const auto size = static_cast<size_t>(info.st_size);
    void* map = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (map == MAP_FAILED) {
        throw std::runtime_error("cannot map the ITCH file");
    }
    const auto* data = static_cast<const uint8_t*>(map);

    TInput input;
    input.OnlyTarget_ = onlyTarget;
    input.Block.FirstNs = from;
    handler::LiveInit(stock);
    const uint64_t end = from + seconds * 1'000'000'000;
    std::vector<size_t> begins;
    bool complete = false;
    for (size_t at = 0; at < size;) {
        const size_t length = size - at < 2 ? 0 : itch::ReadBigEndian(data + at, 2);
        if (length < 11 || length > size - at - 2) {
            throw std::runtime_error("truncated ITCH message");
        }
        const std::span message(data + at + 2, length);
        const size_t begin = at;
        at += length + 2;
        if (std::string_view("RAFECXDU").find(static_cast<char>(message[0])) == std::string_view::npos) {
            continue;
        }
        const uint64_t time = itch::ReadBigEndian(message.data() + itch::TimestampOffset, 6);
        if (time >= end) {
            complete = true;
            break;
        }
        if (time < from) {
            handler::ProcessMessage(message);
            continue;
        }
        input.Target = handler::WatchedLocate();
        const auto locate = static_cast<uint16_t>(itch::ReadBigEndian(message.data() + 1, 2));
        if (onlyTarget && locate != input.Target) {
            continue;
        }
        // The bodies are copied: the consumer must not take page faults on the file.
        begins.push_back(input.Bytes.size());
        input.Bytes.insert(input.Bytes.end(), data + begin, data + at);
        input.Packets.push_back({.TimeNs = time, .Seq = begin + 1, .Locate = locate, .Body = {}});
        input.Targets += locate == input.Target;
    }
    munmap(map, size);
    handler::CheckFeed();
    if (!complete || !input.Targets) {
        throw std::runtime_error("the file ends inside the window, or the window has no target messages");
    }
    begins.push_back(input.Bytes.size());
    for (size_t i = 0; i < input.Packets.size(); ++i) {
        input.Packets[i].Body = std::span(input.Bytes).subspan(begins[i], begins[i + 1] - begins[i]);
    }
    return input;
}

} // namespace coldpath::replay
