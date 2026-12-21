#pragma once

#include "common/itch.h"
#include "feed/recording.h"

#include <memory>
#include <stdexcept>

namespace coldpath::replay {

using TPacket = feed::TRecordedPacket;

void CheckOutput(const std::string& recording, const std::string& output);

template <class F>
void ForEachMessage(const TPacket& packet, F apply)
{
    auto body = packet.Body;
    while (!body.empty()) {
        if (body.size() < 2) {
            throw std::runtime_error("truncated ITCH length");
        }
        const size_t size = itch::ReadBigEndian(body.data(), 2);
        body = body.subspan(2);
        if (size < 11 || size > body.size()) {
            throw std::runtime_error("truncated ITCH message");
        }
        apply(body.first(size));
        body = body.subspan(size);
    }
}

struct TInput
{
    // Packet spans refer to the read-only mapping in Recording, or to Bytes for a Nasdaq day.
    std::unique_ptr<feed::TRecording> Recording;
    std::vector<uint8_t> Bytes;
    feed::TBlock Block{};
    uint16_t Target = 0;
    std::vector<TPacket> Snapshot;
    std::vector<TPacket> Packets;
    size_t Targets = 0;

    TInput(const std::string& path, size_t block, std::string_view watch, bool onlyTarget = false);
    void ReadPackets(uint64_t seconds);
    // One window of a raw ITCH 5.0 day. Everything before it goes to the books first.
    static TInput
    Nasdaq(const std::string& path, std::string_view stock, uint64_t from, uint64_t seconds, bool onlyTarget);

private:
    TInput() = default;
    bool OnlyTarget_ = false;
    size_t DataBegin_ = 0;
};

} // namespace coldpath::replay
