#include "EditorStyle.h"

namespace aerig::ui
{
void ApplyStyle()
{
    ImGui::StyleColorsDark();
    auto& style = ImGui::GetStyle();
    style.WindowPadding = {10, 8};
    style.FramePadding = {9, 5};
    style.ItemSpacing = {8, 6};
    style.ItemInnerSpacing = {6, 4};
    style.IndentSpacing = 16;
    style.WindowRounding = style.ChildRounding = 0;
    style.FrameRounding = style.GrabRounding = style.TabRounding = 4;
    style.FrameBorderSize = 1;
    style.PopupRounding = 5;
    style.PopupBorderSize = 1;
    style.ScrollbarSize = 11;
    style.SeparatorTextBorderSize = 1;
    style.SeparatorTextPadding = {6, 5};

    auto* c = style.Colors;
    c[ImGuiCol_Text] = {0.92f, 0.92f, 0.89f, 1};
    c[ImGuiCol_TextDisabled] = {0.64f, 0.66f, 0.64f, 1};
    c[ImGuiCol_WindowBg] = {0.13f, 0.135f, 0.14f, 1};
    c[ImGuiCol_ChildBg] = {0.12f, 0.13f, 0.13f, 1};
    c[ImGuiCol_PopupBg] = {0.17f, 0.18f, 0.18f, 1};
    c[ImGuiCol_Border] = {0.25f, 0.26f, 0.25f, 1};
    c[ImGuiCol_BorderShadow] = {0, 0, 0, 0};
    c[ImGuiCol_FrameBg] = {0.16f, 0.17f, 0.17f, 1};
    c[ImGuiCol_FrameBgHovered] = {0.23f, 0.24f, 0.23f, 1};
    c[ImGuiCol_FrameBgActive] = kAccentSurface;
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgCollapsed] = {0.16f, 0.17f, 0.17f, 1};
    c[ImGuiCol_TitleBgActive] = {0.18f, 0.19f, 0.18f, 1};
    c[ImGuiCol_MenuBarBg] = {0.12f, 0.13f, 0.13f, 1};
    c[ImGuiCol_Button] = {0.18f, 0.19f, 0.19f, 1};
    c[ImGuiCol_ButtonHovered] = {0.25f, 0.26f, 0.24f, 1};
    c[ImGuiCol_ButtonActive] = kAccentSurface;
    c[ImGuiCol_Header] = {0.17f, 0.18f, 0.18f, 1};
    c[ImGuiCol_HeaderHovered] = {0.23f, 0.26f, 0.21f, 1};
    c[ImGuiCol_HeaderActive] = kAccentHover;
    c[ImGuiCol_CheckMark] = c[ImGuiCol_SliderGrabActive] = kAccent;
    c[ImGuiCol_SliderGrab] = {0.57f, 0.65f, 0.43f, 1};
    c[ImGuiCol_Separator] = c[ImGuiCol_Border];
    c[ImGuiCol_SeparatorHovered] = kAccentHover;
    c[ImGuiCol_SeparatorActive] = kAccent;
    c[ImGuiCol_Tab] = c[ImGuiCol_TabDimmed] = c[ImGuiCol_TitleBg];
    c[ImGuiCol_TabHovered] = c[ImGuiCol_ButtonHovered];
    c[ImGuiCol_TabSelected] = c[ImGuiCol_TabDimmedSelected] = c[ImGuiCol_TitleBgActive];
    c[ImGuiCol_TabSelectedOverline] = kAccent;
    c[ImGuiCol_TabDimmedSelectedOverline] = {0.39f, 0.45f, 0.32f, 1};
    c[ImGuiCol_DockingPreview] = {0.66f, 0.79f, 0.40f, 0.45f};
    c[ImGuiCol_DockingEmptyBg] = c[ImGuiCol_MenuBarBg];
    c[ImGuiCol_TextSelectedBg] = {0.44f, 0.56f, 0.27f, 0.65f};
    c[ImGuiCol_NavCursor] = kAccent;
    c[ImGuiCol_ModalWindowDimBg] = {0.04f, 0.05f, 0.05f, 0.68f};
}

bool EmphasisButton(const char* label, ImVec2 size, bool emphasized)
{
    if (emphasized)
    {
        ImGui::PushStyleColor(ImGuiCol_Button, kAccent);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{0.86f, 0.96f, 0.62f, 1});
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, kAccent);
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.11f, 0.15f, 0.08f, 1});
    }
    const bool pressed = ImGui::Button(label, size);
    if (emphasized)
    {
        ImGui::PopStyleColor(4);
    }
    return pressed;
}

bool IconButton(const char* id, const char* tooltip, Icon icon, float size, bool active)
{
    const auto tint = (active || icon == Icon::Play) ? kAccent : ImGui::GetStyleColorVec4(ImGuiCol_Text);
    ImGui::PushStyleColor(ImGuiCol_Button, active ? kAccentSurface : ImVec4{0, 0, 0, 0});
    ImGui::PushStyleColor(ImGuiCol_Border, active ? kAccentHover : ImVec4{0, 0, 0, 0});
    const bool pressed = ImGui::Button(id, {size, size});
    ImGui::PopStyleColor(2);
    if (ImGui::IsItemVisible())
    {
        auto* draw = ImGui::GetWindowDrawList();
        const auto min = ImGui::GetItemRectMin();
        const float unit = size / 24.0f;
        const ImU32 color = ImGui::GetColorU32(tint);
        const auto point = [&](float x, float y) { return ImVec2{min.x + x * unit, min.y + y * unit}; };
        const auto line = [&](float x, float y, float u, float v) {
            draw->AddLine(point(x, y), point(u, v), color, 1.45f * unit);
        };
        const auto dot = [&](float x, float y) {
            draw->AddCircle(point(x, y), 2.0f * unit, color, 12, 1.25f * unit);
        };
        switch (icon)
        {
        case Icon::Undo:
        case Icon::Redo:
        {
            const auto flip = [&](float x) { return icon == Icon::Undo ? x : 24 - x; };
            draw->AddBezierCubic(point(flip(6), 9), point(flip(19), 7), point(flip(22), 18),
                                 point(flip(10), 17), color, 1.5f * unit);
            line(flip(6), 9, flip(10), 5);
            line(flip(6), 9, flip(10), 13);
            break;
        }
        case Icon::Select:
        {
            const ImVec2 arrow[]{point(7, 5), point(17, 13), point(12, 14), point(10, 19)};
            draw->AddPolyline(arrow, 4, color, ImDrawFlags_Closed, 1.5f * unit);
            break;
        }
        case Icon::Bone:
            line(8, 16, 16, 8);
            dot(6.5f, 17.5f);
            dot(17.5f, 6.5f);
            break;
        case Icon::Move:
            line(5, 12, 19, 12);
            line(12, 5, 12, 19);
            line(12, 5, 9, 8); line(12, 5, 15, 8);
            line(12, 19, 9, 16); line(12, 19, 15, 16);
            line(5, 12, 8, 9); line(5, 12, 8, 15);
            line(19, 12, 16, 9); line(19, 12, 16, 15);
            break;
        case Icon::Rotate:
            draw->PathArcTo(point(12, 12), 6.2f * unit, 0.0f, 5.2f, 20);
            draw->PathStroke(color, 0, 1.5f * unit);
            line(18, 12, 15, 10); line(18, 12, 20, 9);
            break;
        case Icon::Scale:
            draw->AddRect(point(6, 6), point(18, 18), color, unit, 1.5f * unit);
            line(9, 15, 15, 9); line(12, 9, 15, 9); line(15, 9, 15, 12);
            break;
        case Icon::FirstFrame:
        case Icon::PreviousFrame:
        case Icon::NextFrame:
        case Icon::LastFrame:
        {
            const bool backwards = icon == Icon::FirstFrame || icon == Icon::PreviousFrame;
            const auto flip = [&](float x) { return backwards ? x : 24.0f - x; };
            if (icon == Icon::FirstFrame || icon == Icon::LastFrame)
            {
                line(flip(7), 6, flip(7), 18);
            }
            draw->AddTriangleFilled(point(flip(17), 6), point(flip(9), 12), point(flip(17), 18), color);
            break;
        }
        case Icon::Play:
            draw->AddTriangleFilled(point(9, 6), point(18, 12), point(9, 18), color);
            break;
        case Icon::Pause:
            draw->AddRectFilled(point(8, 6), point(10.5f, 18), color);
            draw->AddRectFilled(point(13.5f, 6), point(16, 18), color);
            break;
        }
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort))
    {
        ImGui::SetTooltip("%s", tooltip);
    }
    return pressed;
}

void DrawRigMark()
{
    const auto p = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetFrameHeight();
    const float y = p.y + (h - 14.0f) * 0.5f;
    ImGui::Dummy({23, h});
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddQuadFilled({p.x, y + 14}, {p.x + 8, y}, {p.x + 16, y}, {p.x + 8, y + 14}, kAccentInk);
    draw->AddQuadFilled({p.x + 11, y + 14}, {p.x + 17, y + 4}, {p.x + 23, y + 4},
                        {p.x + 17, y + 14}, kAccentInk);
}

void DownChevron(ImDrawList* draw, ImVec2 p)
{
    draw->AddTriangleFilled({p.x - 4, p.y - 2}, {p.x + 4, p.y - 2}, {p.x, p.y + 3},
                            ImGui::GetColorU32(ImGuiCol_Text));
}

bool LabeledSwitch(const char* label, bool enabled)
{
    constexpr float switchWidth = 34.0f;
    constexpr float switchHeight = 17.0f;
    const auto labelSize = ImGui::CalcTextSize(label);
    const float height = ImGui::GetFrameHeight();
    const bool pressed = ImGui::InvisibleButton(label, {labelSize.x + 9.0f + switchWidth, height},
                                                ImGuiButtonFlags_EnableNav);
    const auto min = ImGui::GetItemRectMin();
    const ImVec2 track{min.x + labelSize.x + 9.0f, min.y + (height - switchHeight) * 0.5f};
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddText({min.x, min.y + (height - labelSize.y) * 0.5f}, ImGui::GetColorU32(ImGuiCol_Text), label);
    draw->AddRectFilled(track, {track.x + switchWidth, track.y + switchHeight},
                        enabled ? IM_COL32(110, 132, 58, 255) : IM_COL32(68, 71, 73, 255), switchHeight * 0.5f);
    if (ImGui::IsItemFocused())
    {
        draw->AddRect(track, {track.x + switchWidth, track.y + switchHeight}, kAccentInk, switchHeight * 0.5f);
    }
    draw->AddCircleFilled({track.x + (enabled ? switchWidth - 9.0f : 9.0f), track.y + switchHeight * 0.5f},
                          6.1f, IM_COL32(230, 233, 223, 255));
    return pressed;
}

void SelectionEdge(bool selected)
{
    if (selected && ImGui::IsItemVisible())
    {
        const auto a = ImGui::GetItemRectMin();
        const auto b = ImGui::GetItemRectMax();
        ImGui::GetWindowDrawList()->AddRectFilled({a.x, a.y + 2}, {a.x + 2, b.y - 2}, kAccentInk);
    }
}
} // namespace aerig::ui
