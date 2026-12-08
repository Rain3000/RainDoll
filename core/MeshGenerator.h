#pragma once

#include "RigDocument.h"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace aerig
{
struct MeshGenParams
{
    // 透明通道阈值（0..255）：alpha >= alphaThreshold 视为不透明像素。
    std::uint8_t alphaThreshold = 16;
    // 外轮廓简化容差（图层像素）：越小轮廓越贴合，顶点越多。
    float contourSimplifyPx = 8.0f;
    // 轮廓向外扩张像素（避免抗锯齿边缘被裁切）。
    float outsetPx = 3.0f;
    // Spine Trace 默认只生成外轮廓（Hull），不自动生成内部点；勾选后才按间距生成内部点。
    bool generateInteriorPoints = false;
    // 内部均匀采样点间距（图层像素，仅在 generateInteriorPoints == true 时生效）。
    float interiorGridSpacingPx = 48.0f;
};

// Spine 风格「编辑网格: 描绘 (Trace)」参数。
struct SpineTraceParams
{
    // 细节 (0..100)：控制外轮廓顶点数量与贴合细致程度，越高顶点越多。
    float detail = 50.0f;
    // 凹度 (0..100)：0 趋近凸包，100 深度贴合内凹区域。
    float concavity = 50.0f;
    // 精致度 (0..100)：控制外包修正与顶点分布优化强度。
    float refinement = 50.0f;
    // Alpha 阈值 (0..255)：alpha >= alphaThreshold 视为不透明像素。
    std::uint8_t alphaThreshold = 8;
    // 填充 (px，支持负值收缩与正值外扩，如 -10..30)。
    int paddingPx = 0;

    bool operator==(const SpineTraceParams&) const = default;
};

// 从图像图层的透明通道自动提取外轮廓、生成内部点并执行 CDT 约束三角剖分。
// 输出顶点位置在画布空间，前 hullVertexCount 个顶点构成闭合外轮廓，UV 在 [0, 1] 纹理空间。
std::optional<Mesh> GenerateMeshFromImageLayer(const ImageLayer& layer, const MeshGenParams& params = {});

// Spine 风格自动网格描绘（细节 / 凹度 / 精致度 / Alpha 阈值 / 填充）。
// 生成紧贴轮廓的外轮廓（Hull）并执行 CDT 约束三角剖分。
std::optional<Mesh> TraceMeshFromImageLayer(const ImageLayer& layer, const SpineTraceParams& params = {});

// 生成紧贴图层矩形的网格。默认四个顶点，自动绑定可细分长边和内部。
std::optional<Mesh> CreateQuadMeshForImageLayer(const ImageLayer& layer, std::uint32_t longAxisSegments = 1);

// 在保留当前外轮廓（Hull）不变的前提下，在轮廓内部均匀自动补充内部顶点并重新三角剖分。
bool PopulateInteriorVertices(Mesh& mesh, const ImageLayer* layer, float spacingPx = 48.0f);

// 对顶点集合执行保留外轮廓边的 CDT 约束三角剖分（前 hullVertexCount 个顶点构成外轮廓）。
std::vector<std::uint32_t> RetriangulateMeshVertices(std::span<const Vertex> vertices,
                                                     std::uint32_t hullVertexCount = 0);

// 根据画布坐标与绑定图像图层计算标准 [0, 1] 纹理 UV。
Vec2 ComputeVertexUvForLayer(Vec2 canvasPos, const ImageLayer& layer) noexcept;
} // namespace aerig
