#pragma once

#include "replay/input.h"
#include "replay/runtime.h"

#include <array>
#include <atomic>

namespace coldpath::replay {

// One producer, one consumer. Packet storage stays valid until both threads finish.
class TQueue
{
public:
    struct TItem
    {
        const TPacket* Packet;
        uint64_t Published;
    };

    size_t Push(const TPacket& packet, size_t tail)
    {
        const size_t depth = Depth(tail);
        if (depth >= Capacity) {
            return 0;
        }
        Slots_[tail % Capacity] = {&packet, Now()};
        Tail_.store(tail + 1, std::memory_order_release);
        return depth + 1;
    }

    size_t Depth(size_t tail) const
    {
        return tail - Head_.load(std::memory_order_acquire);
    }

    bool Empty(size_t head) const
    {
        return Tail_.load(std::memory_order_acquire) == head;
    }

    TItem Pop(size_t head)
    {
        const auto item = Slots_[head % Capacity];
        Head_.store(head + 1, std::memory_order_release);
        return item;
    }

private:
    static constexpr size_t Capacity = 8192;
    alignas(128) std::atomic<size_t> Tail_{0};
    alignas(128) std::atomic<size_t> Head_{0};
    alignas(128) std::array<TItem, Capacity> Slots_{};
};

} // namespace coldpath::replay
