#pragma once

#include "replay/input.h"
#include "replay/runtime.h"

#include <array>
#include <cstring>
#include <memory>

namespace coldpath::replay {

// The recording lies in the DRAM, while in a real system the message has just been written to the cache. This copies
// the next packet and touches the copy every 50 us, so that the consumer always finds it in the cache of the producer.
class TFreshCopies
{
public:
    static constexpr size_t Count = 16;

    const TPacket& Prepare(const TPacket& packet, size_t tail)
    {
        auto& copy = Copies_[tail % Count];
        if (packet.Body.size() > copy.Bytes.size()) {
            throw std::runtime_error("packet too long for --fresh");
        }
        std::memcpy(copy.Bytes.data(), packet.Body.data(), packet.Body.size());
        copy.Packet = packet;
        copy.Packet.Body = std::span(copy.Bytes).first(packet.Body.size());
        Next_ = 0;
        return copy.Packet;
    }

    // Never right before the event: the consumer must not meet this load.
    void Touch(const TPacket& packet, uint64_t now, uint64_t deadline)
    {
        if (now < Next_ || deadline - now < 2'000) {
            return;
        }
        (void)*reinterpret_cast<const volatile uint8_t*>(&packet);
        for (size_t i = 0; i < packet.Body.size(); i += 64) {
            (void)static_cast<const volatile uint8_t&>(packet.Body[i]);
        }
        Next_ = now + 50'000;
    }

private:
    struct alignas(64) TCopy
    {
        TPacket Packet;
        std::array<uint8_t, 8192 - sizeof(TPacket)> Bytes;
    };
    std::unique_ptr<TCopy[]> Copies_ = std::make_unique<TCopy[]>(Count);
    uint64_t Next_ = 0;
};

} // namespace coldpath::replay
