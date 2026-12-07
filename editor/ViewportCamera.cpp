#include "ViewportCamera.h"

#include <algorithm>
#include <cmath>

namespace aerig
{
namespace
{
float ClampZoom(float zoom) noexcept
{
    if (!std::isfinite(zoom))
    {
        return 1.0f;
    }
    return std::clamp(zoom, ViewportCamera::kMinZoom, ViewportCamera::kMaxZoom);
}
} // namespace

Vec2 ViewportCamera::CenterCanvas() const noexcept
{
    return centerCanvas_;
}

float ViewportCamera::Zoom() const noexcept
{
    return zoom_;
}

void ViewportCamera::SetCenterCanvas(Vec2 center) noexcept
{
    if (std::isfinite(center.x) && std::isfinite(center.y))
    {
        centerCanvas_ = center;
    }
}

void ViewportCamera::SetZoom(float zoom) noexcept
{
    zoom_ = ClampZoom(zoom);
}

Vec2 ViewportCamera::CanvasToViewport(Vec2 canvasPos, float viewportWidth, float viewportHeight) const noexcept
{
    const float halfW = viewportWidth * 0.5f;
    const float halfH = viewportHeight * 0.5f;
    return Vec2{
        halfW + (canvasPos.x - centerCanvas_.x) * zoom_,
        halfH + (canvasPos.y - centerCanvas_.y) * zoom_,
    };
}

Vec2 ViewportCamera::ViewportToCanvas(Vec2 viewportPos, float viewportWidth, float viewportHeight) const noexcept
{
    const float halfW = viewportWidth * 0.5f;
    const float halfH = viewportHeight * 0.5f;
    return Vec2{
        centerCanvas_.x + (viewportPos.x - halfW) / zoom_,
        centerCanvas_.y + (viewportPos.y - halfH) / zoom_,
    };
}

void ViewportCamera::FitCanvas(float canvasWidth,
                               float canvasHeight,
                               float viewportWidth,
                               float viewportHeight,
                               float paddingPixels) noexcept
{
    const float safeCanvasW = std::max(1.0f, canvasWidth);
    const float safeCanvasH = std::max(1.0f, canvasHeight);
    centerCanvas_ = Vec2{safeCanvasW * 0.5f, safeCanvasH * 0.5f};

    const float pad = std::max(0.0f, paddingPixels);
    const float availW = std::max(16.0f, viewportWidth - pad * 2.0f);
    const float availH = std::max(16.0f, viewportHeight - pad * 2.0f);

    const float fitZoom = std::min(availW / safeCanvasW, availH / safeCanvasH);
    zoom_ = ClampZoom(fitZoom);
}

void ViewportCamera::ResetZoom100(float canvasWidth, float canvasHeight) noexcept
{
    centerCanvas_ = Vec2{std::max(1.0f, canvasWidth) * 0.5f, std::max(1.0f, canvasHeight) * 0.5f};
    zoom_ = 1.0f;
}

void ViewportCamera::PanByScreenDelta(Vec2 deltaScreenPixels) noexcept
{
    if (!std::isfinite(deltaScreenPixels.x) || !std::isfinite(deltaScreenPixels.y))
    {
        return;
    }
    centerCanvas_.x -= deltaScreenPixels.x / zoom_;
    centerCanvas_.y -= deltaScreenPixels.y / zoom_;
}

void ViewportCamera::ZoomAtViewportPoint(float zoomFactor,
                                         Vec2 viewportAnchor,
                                         float viewportWidth,
                                         float viewportHeight) noexcept
{
    if (!std::isfinite(zoomFactor) || zoomFactor <= 0.0f)
    {
        return;
    }

    const Vec2 canvasBefore = ViewportToCanvas(viewportAnchor, viewportWidth, viewportHeight);
    const float newZoom = ClampZoom(zoom_ * zoomFactor);
    if (std::fabs(newZoom - zoom_) < 1e-7f)
    {
        return;
    }

    zoom_ = newZoom;
    const float halfW = viewportWidth * 0.5f;
    const float halfH = viewportHeight * 0.5f;
    centerCanvas_.x = canvasBefore.x - (viewportAnchor.x - halfW) / zoom_;
    centerCanvas_.y = canvasBefore.y - (viewportAnchor.y - halfH) / zoom_;
}

float ViewportCamera::ComputeGridStep(float zoom, float minScreenSpacing) noexcept
{
    const float safeZoom = ClampZoom(zoom);
    const float safeMinSpacing = std::max(4.0f, minScreenSpacing);
    const float minCanvasStep = safeMinSpacing / safeZoom;

    // 按 1 / 2 / 5 × 10^n 阶梯向上取整，保证刻度规整。
    const float exponent = std::floor(std::log10(std::max(1e-3f, minCanvasStep)));
    const float base = std::pow(10.0f, exponent);
    const float normalized = minCanvasStep / base;

    if (normalized <= 1.0f)
    {
        return base;
    }
    if (normalized <= 2.0f)
    {
        return 2.0f * base;
    }
    if (normalized <= 5.0f)
    {
        return 5.0f * base;
    }
    return 10.0f * base;
}
} // namespace aerig
