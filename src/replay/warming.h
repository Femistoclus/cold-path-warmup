#pragma once

#include "handler/replay.h"
#include "replay/input.h"

#include <optional>

namespace coldpath::replay {

enum class EMode { Spin, Shadow, Dynamic, Lazy, Hybrid, Replay };

EMode ParseMode(std::string_view name);

class TWarming
{
public:
    TWarming(const TInput& input, EMode mode, bool audit);
    void Remember(const TPacket& packet);
    void Warm();
    void CheckMirror() const;
    size_t Backlog() const
    {
        return Pending_.size() - Cursor_;
    }

    uint64_t Attempts = 0;
    uint64_t Runs = 0;
    uint64_t Builds = 0;

private:
    bool Prefetch();
    void Apply(const TPacket& packet);

    EMode Mode_;
    uint16_t Target_;
    bool Audit_;
    bool Dirty_ = true;
    std::array<const void*, 4096> Lines_{};
    size_t Count_ = 0;

    std::optional<handler::TMirror> Mirror_;
    std::vector<const TPacket*> Pending_;
    size_t Cursor_ = 0;
};

} // namespace coldpath::replay
