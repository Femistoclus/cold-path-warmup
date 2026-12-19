#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <span>

namespace coldpath::handler {

// A second dry-run book owns its market and parser. Packet storage belongs to the recording.
class TMirror
{
public:
    explicit TMirror(uint16_t target);
    ~TMirror();
    void Apply(std::span<const uint8_t> message);
    bool MatchesLiveSignals() const;

private:
    struct TState;
    std::unique_ptr<TState> State_;
};

// Construct once outside the timed region of the fixed-book benchmark.
struct TProbe
{
    std::array<uint8_t, 36> Add;
    std::array<uint8_t, 19> Delete;
};

TProbe MakeProbe();
void RunProbe(const TProbe& probe);
void CheckFeed();

} // namespace coldpath::handler
