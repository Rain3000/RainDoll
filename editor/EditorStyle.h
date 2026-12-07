#pragma once

#include <imgui.h>

namespace aerig::ui
{
inline constexpr ImVec4 kAccent{0.79f, 0.92f, 0.47f, 1.0f};
inline constexpr ImVec4 kAccentSurface{0.25f, 0.30f, 0.16f, 1.0f};
inline constexpr ImVec4 kAccentHover{0.34f, 0.40f, 0.22f, 1.0f};
inline constexpr ImU32 kAccentInk = IM_COL32(201, 235, 120, 255);
inline constexpr ImU32 kTrackSelected = IM_COL32(112, 133, 74, 72);

enum class Icon
{
    Undo,
    Redo,
    Select,
    Bone,
    Move,
    Rotate,
    Scale,
    FirstFrame,
    PreviousFrame,
    NextFrame,
    LastFrame,
    Play,
    Pause,
};

void ApplyStyle();
bool EmphasisButton(const char* label, ImVec2 size, bool emphasized);
bool IconButton(const char* id, const char* tooltip, Icon icon, float size, bool active = false);
void DrawRigMark();
void DownChevron(ImDrawList* draw, ImVec2 position);
bool LabeledSwitch(const char* label, bool enabled);
void SelectionEdge(bool selected);
} // namespace aerig::ui
