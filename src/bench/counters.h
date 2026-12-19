#pragma once

#include <array>
#include <cstdint>
#include <linux/perf_event.h>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <x86intrin.h>

namespace coldpath::bench {

// rdpmc without a syscall: read() itself evicted part of the caches (Liu & Weaver 2017).
class TCounters
{
public:
    static constexpr size_t MaxCounters = 6;
    using TValues = std::array<uint64_t, MaxCounters>;

    static std::optional<TCounters> Open(std::string_view group, bool countKernel);
    TCounters(TCounters&& other) noexcept;
    ~TCounters();

    struct TCoverage
    {
        uint64_t Enabled;
        uint64_t Running;
    };
    TCoverage Coverage() const;

    std::span<const std::string_view> Names() const
    {
        return {Names_.data(), Size_};
    }

    void Read(TValues& values) const
    {
        for (size_t i = 0; i < Size_; ++i) {
            const volatile perf_event_mmap_page* page = Events_[i].Page;
            uint32_t seq = 0;
            uint32_t index = 0;
            do {
                seq = page->lock;
                if (seq & 1U) {
                    continue;
                }
                __asm__ volatile("" ::: "memory");
                index = page->index;
                if (index != 0) {
                    const unsigned shift = 64U - page->pmc_width;
                    const auto pmc = static_cast<int64_t>(__rdpmc(index - 1) << shift) >> shift;
                    values[i] = static_cast<uint64_t>(page->offset) + static_cast<uint64_t>(pmc);
                }
                __asm__ volatile("" ::: "memory");
            } while ((seq & 1U) || page->lock != seq);
            if (index == 0) {
                throw std::runtime_error("inactive perf counter in measurement window");
            }
        }
    }

private:
    TCounters() = default;
    struct TEvent
    {
        int Fd = -1;
        perf_event_mmap_page* Page = nullptr;
    };
    std::array<TEvent, MaxCounters> Events_{};
    std::array<std::string_view, MaxCounters> Names_{};
    size_t Size_ = 0;
};

} // namespace coldpath::bench
