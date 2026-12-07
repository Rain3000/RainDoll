#pragma once

#include "AiBridgeServer.h"

#include <cstddef>
#include <optional>

namespace aerig
{
class EditorSession;

struct AiBridgeView
{
    int width;
    int height;
    double fps;
    double timeSeconds;
    std::optional<std::size_t> activeClip;
    double hostDurationSeconds;
    bool loop;
};

AiBridgeResponse HandleAiBridgeRequest(EditorSession& session, const AiBridgeView& view,
                                       const AiBridgeRequest& request);
} // namespace aerig
