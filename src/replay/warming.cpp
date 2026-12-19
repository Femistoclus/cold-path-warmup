#include "replay/warming.h"

#include "handler/handler.h"

#include <algorithm>

namespace coldpath::replay {

EMode ParseMode(std::string_view name)
{
    static constexpr std::string_view Names[] = {"spin", "shadow", "dynamic", "lazy", "hybrid", "replay"};
    auto it = std::ranges::find(Names, name);
    if (it == std::end(Names)) {
        throw std::invalid_argument("expected spin, shadow, dynamic, lazy, hybrid or replay");
    }
    return static_cast<EMode>(it - Names);
}

TWarming::TWarming(const TInput& input, EMode mode, bool audit)
    : Mode_(mode)
    , Target_(input.Target)
    , Audit_(audit)
{
    if (Mode_ == EMode::Replay) {
        Pending_.reserve(input.Targets);
        Mirror_.emplace(Target_);
        for (const auto& packet : input.Snapshot) {
            if (packet.Locate == Target_) {
                Apply(packet);
            }
        }
    }
}

void TWarming::Apply(const TPacket& packet)
{
    ForEachMessage(packet, [&](auto message) {
        Mirror_->Apply(message);
    });
}

void TWarming::Remember(const TPacket& packet)
{
    if (packet.Locate == Target_) {
        Dirty_ = true;
        if (Mirror_ && !packet.Body.empty()) {
            Pending_.push_back(&packet);
        }
    }
}

bool TWarming::Prefetch()
{
    if (Dirty_ || Mode_ == EMode::Dynamic) {
        Count_ = handler::LivePrefetch(Lines_);
        if (Count_ == Lines_.size()) {
            throw std::runtime_error("prefetch list at capacity");
        }
        ++Builds;
        Dirty_ = false;
    } else if (Audit_) {
        std::array<const void*, 4096> current;
        if (handler::LivePrefetch(current) != Count_ ||
            !std::equal(current.begin(), current.begin() + Count_, Lines_.begin()))
        {
            throw std::runtime_error("stale prefetch list");
        }
    }
    for (size_t i = 0; i < Count_; ++i) {
        __builtin_prefetch(Lines_[i], 0, 3);
    }
    return Count_ != 0;
}

void TWarming::Warm()
{
    Attempts += Mode_ != EMode::Spin;
    switch (Mode_) {
        case EMode::Spin:
            break;
        case EMode::Replay:
            if (Cursor_ < Pending_.size()) {
                Apply(*Pending_[Cursor_++]);
                ++Runs;
            }
            break;
        case EMode::Shadow:
            Runs += handler::Shadow();
            break;
        case EMode::Hybrid:
            if (Attempts % 4 == 0) {
                Dirty_ = true;
                Runs += handler::Shadow();
                break;
            }
            [[fallthrough]];
        case EMode::Dynamic:
        case EMode::Lazy:
            Runs += Prefetch();
            break;
    }
}

void TWarming::CheckMirror() const
{
    if (Mirror_ && (Backlog() || !Mirror_->MatchesLiveSignals())) {
        throw std::runtime_error("mirror signals differ from live signals");
    }
}

} // namespace coldpath::replay
