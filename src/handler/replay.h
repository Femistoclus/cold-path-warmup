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

// What the handler will need for a known next Add or Delete of the watched symbol. The live book stays as it was.
struct TForecast
{
    std::array<const void*, 512> Lines{};
    size_t Count = 0;
    TProbe Probe{}; // A dry pair with the price and side of the event
};

bool Forecast(std::span<const uint8_t> message, TForecast& next);
void CheckFeed();
uint16_t WatchedLocate();

} // namespace coldpath::handler
