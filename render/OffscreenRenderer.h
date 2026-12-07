#pragma once

// 离屏 D3D11 渲染器（T0.6）。
//
// 职责：用 D3D11 把一张内嵌 PNG 渲染到离屏纹理，再读回 CPU 像素。
// 不依赖、也不包含任何 After Effects SDK 头文件（符合 AGENTS.md 的目录规则）。
//
// 线程安全：所有 D3D11 资源放在进程级单例里，用 std::mutex 串行化访问，
// 满足多帧渲染（MFR）时多个渲染线程同时调用 RenderPngToRgba() 的要求
// （AGENTS.md：渲染路径不得有无锁的全局可变状态）。

#include "RigDocument.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace aerig::render
{
struct PngRenderRequest
{
    // 输出尺寸（像素）。
    int width = 0;
    int height = 0;
    // 背景色（RGBA，0..1）。
    float background[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    // 内嵌 PNG 的字节数据。
    const unsigned char* pngBytes = nullptr;
    std::size_t pngSize = 0;
    // 图案占画面的比例（0..1），居中显示。
    float imageScale = 0.5f;
};

struct DocumentRenderRequest
{
    // 输出尺寸（像素），与 AE 当前渲染目标尺寸一致（SmartFX ROI 时可小于完整画布）。
    int width = 0;
    int height = 0;
    // 完整未降采样的设计画布尺寸（像素；为 0 时默认等于 width/height）。
    int canvasWidth = 0;
    int canvasHeight = 0;
    // 当前降采样倍率下的完整图层尺寸（像素；为 0 时默认等于 width/height）。
    int fullRenderWidth = 0;
    int fullRenderHeight = 0;
    // SmartFX 局部区域（ROI）左上角在降采样图层坐标中的偏移（像素）。
    int roiOffsetX = 0;
    int roiOffsetY = 0;
    // 待渲染的核心文档（背景色 + 按底到顶顺序排列的可见图像图层）。
    const aerig::RigDocument* document = nullptr;
    // AE 合成当前时间（秒）。启用 evaluateAnimation 时按该时间求值动画与飘动。
    double timeSeconds = 0.0;
    bool evaluateAnimation = false;
    // 可选：预先计算好的 RigDocument 内容哈希（为 0 时必要时由 FrameCache 按需计算）。
    std::uint64_t docHash = 0;
};

// 渲染结果：RGBA8，逐行紧凑排列（每行 width*4 字节，第一行是画面顶部）。
bool RenderPngToRgba(const PngRenderRequest& request, std::vector<std::uint8_t>& outRgba, std::string& errorMessage);

// 渲染完整核心文档（背景色 + 所有可见 ImageLayer，坐标/顺序/不透明度与编辑器视口完全一致）。
bool RenderDocumentToRgba(const DocumentRenderRequest& request,
                          std::vector<std::uint8_t>& outRgba,
                          std::string& errorMessage);

// 释放进程级 D3D11 资源（测试用；正常使用时进程退出由静态析构处理）。
void Shutdown();

// 往渲染诊断日志（%TEMP%\ae_rig_render.log）写一行（供插件记录渲染路径用）。
void LogNote(const char* message);

} // namespace aerig::render
