#pragma once

#include "RigDocument.h"

namespace aerig
{
// 2D 画布视口相机（纯 C++，不依赖 ImGui / Win32 / AE SDK）。
//
// 坐标系约定：
//   - 画布空间（Canvas Space）：左上角为 (0, 0)，右下角为 (canvasWidth, canvasHeight)，
//     与 AE 图层像素坐标及 PSD 图层坐标一致。
//   - 视口空间（Viewport Space）：视口控件左上角为 (0, 0)，右下角为 (viewportWidth, viewportHeight)。
class ViewportCamera
{
public:
    static constexpr float kMinZoom = 0.05f;
    static constexpr float kMaxZoom = 32.0f;

    Vec2 CenterCanvas() const noexcept;
    float Zoom() const noexcept;

    void SetCenterCanvas(Vec2 center) noexcept;
    void SetZoom(float zoom) noexcept;

    Vec2 CanvasToViewport(Vec2 canvasPos, float viewportWidth, float viewportHeight) const noexcept;
    Vec2 ViewportToCanvas(Vec2 viewportPos, float viewportWidth, float viewportHeight) const noexcept;

    void FitCanvas(float canvasWidth,
                   float canvasHeight,
                   float viewportWidth,
                   float viewportHeight,
                   float paddingPixels = 32.0f) noexcept;
    void ResetZoom100(float canvasWidth, float canvasHeight) noexcept;

    void PanByScreenDelta(Vec2 deltaScreenPixels) noexcept;
    void ZoomAtViewportPoint(float zoomFactor,
                             Vec2 viewportAnchor,
                             float viewportWidth,
                             float viewportHeight) noexcept;

    // 根据当前缩放比例计算合适的世界空间网格步长（像素），使屏幕网格间距保持清晰可读。
    static float ComputeGridStep(float zoom, float minScreenSpacing = 28.0f) noexcept;

private:
    Vec2 centerCanvas_{960.0f, 540.0f};
    float zoom_ = 1.0f;
};
} // namespace aerig
