#pragma once

#include "replay/runtime.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <sys/mman.h>
#include <vector>
#include <x86intrin.h>

namespace coldpath::replay {

// Keeps the DRAM out of self-refresh from the idle loop of the busy-poll thread. Every period it prefetches 16 lines
// that are certainly not in the cache, spread over all channels, and does not wait for them. The lines are flushed
// half a period later, well before their next use.
class TWaker
{
public:
    explicit TWaker(uint64_t periodNs)
        : Period_(periodNs)
        , Data_(static_cast<char*>(std::aligned_alloc(4096, Size)), &std::free)
    {
        if (!Data_ || mlock(Data_.get(), Size) != 0) {
            throw std::runtime_error("cannot lock the waker's memory");
        }
        std::memset(Data_.get(), 1, Size);
        for (uint32_t i = 0; i < Size; i += Stride) {
            Order_.push_back(i);
            _mm_clflush(Data_.get() + i);
        }
        std::shuffle(Order_.begin(), Order_.end(), std::minstd_rand(11));
    }

    void Start(uint64_t now)
    {
        Due_ = now + Period_;
    }

    // True if it did anything.
    bool Poll(uint64_t now)
    {
        if (now < Due_) {
            return false;
        }
        // Two halves of 8 lines: the 10 fill buffers of the core are never all taken.
        const size_t from = At_ + (Phase_ % 2) * Half;
        for (size_t i = 0; i < Half; ++i) {
            const char* line = Data_.get() + Order_[(from + i) % Order_.size()];
            if (Phase_ < 2) {
                __builtin_prefetch(line, 0, 3);
            } else {
                _mm_clflush(line);
            }
        }
        // read, read, flush, flush: the halves are 2 us apart, the pairs half a period apart
        const uint64_t wait[] = {Gap, Period_ / 2, Gap, Period_ / 2 - 2 * Gap};
        Due_ = now + wait[Phase_];
        Reads += Phase_ == 0;
        if (++Phase_ == 4) {
            Phase_ = 0;
            At_ = (At_ + 2 * Half) % Order_.size();
        }
        return true;
    }

    uint64_t Reads = 0;

private:
    static constexpr size_t Stride = 128, Size = 2048 * Stride, Half = 8;
    static constexpr uint64_t Gap = 2000;
    uint64_t Period_, Due_ = UINT64_MAX;
    std::unique_ptr<char, void (*)(void*)> Data_;
    std::vector<uint32_t> Order_;
    size_t At_ = 0, Phase_ = 0;
};

} // namespace coldpath::replay
