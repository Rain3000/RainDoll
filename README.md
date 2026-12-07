# RainDoll

**RainDoll** 是一款面向 **Adobe After Effects（Windows x64）** 的 2D 骨骼、图钉与 Spine 兼容动画效果插件（AE 效果名 `RainDoll`，匹配名 `AERig`）。

在 AE 的纯色层上添加 RainDoll 效果，点击效果控件中的 **`Open Editor`** 即可打开独立的深色工作区，在窗口内完成骨骼绑定、网格蒙皮、人偶图钉、物理模拟、自动飘动与关键帧动画；保存并关闭编辑器后，AE 合成会直接通过 **D3D11 离屏渲染 + SmartFX + 多帧渲染（MFR）+ 8/16/32bpc** 高质量输出画面，所有工程数据随 `.aep` 文件一起保存。

---

## 核心特性（v0.3.0）

- **双工作流模式**：
  - **人偶图钉模式（PinOnly）**：AE 人偶工具风格，零骨骼门槛，点击画面自动生成网格并放置位置 / 旋转 / 缩放 / 旋缩 / 固定图钉，支持 Eigen ARAP 稀疏求解、Starch/Overlap 笔刷与图钉飘动/物理。
  - **完整骨骼模式**：Spine 式骨骼层级、CDT 轮廓三角网格、自动权重与权重热力图笔刷、2-Bone / 多骨 IK、图钉与骨骼混用。
- **Spine 4.2 深度兼容**：
  - 支持 `Slot`（双色着色 tint-black、Normal/Additive/Multiply/Screen 混合模式）、7 类 `Attachment`（Region / Mesh / LinkedMesh / Clipping / Path / Point / BoundingBox）、多皮肤组合（Skins）、`DrawOrder` 动画、5 种骨骼继承模式、`TransformConstraint`、`PathConstraint`、`Deform` 顶点变形关键帧、事件（Events）与洋葱皮预览。
  - 支持 **Spine 4.x / 3.8 JSON + `.atlas`**、洁净室 **Spine 4.2 二进制 `.skel`** 双向导入导出，以及本机 Spine CLI 桥接导入 `.spine` 工程。
- **自动飘动与骨骼物理**：
  - 无状态 **AutoSway** 自动飘动（支持循环闭合、多预设、烘焙与撤销烘焙）。
  - 60 Hz 固定步长确定性 **骨骼物理 / 图钉物理**（支持实时预览、循环预热闭合、参数关键帧与 AE 只读缓存）。
- **AE 深度集成**：
  - 支持 **PSD（8/16/32 位 RGB/灰度）**、常见图片格式以及 **AE 预合成含效果导入与一键刷新**。
  - 支持 AE 2024+ 风格 **任意图层轨道遮罩（Track Matte）**、**AE 风格网格变形（Mesh Warp）**、图层 Solo 与时间轴多选批量打帧。
  - 支持 SmartFX、32bpc 浮点渲染、MFR 多线程渲染、降分辨率 / ROI 自适应、LZ4 磁盘帧缓存与 PNG 序列导出。
- **独立运行与稳定性**：
  - 内置不依赖 AE 的独立编辑器 `RainDollStandalone.exe`。
  - 内置崩溃捕获、紧急文档备份与一键恢复。

---

## 下载与安装（普通用户）

1. 前往本仓库右侧的 **[Releases](../../releases)** 页面，下载最新的 `RainDoll-v0.3.0-win64.zip` 并解压。
2. **先完全关闭 After Effects**。
3. 双击运行 `RainDollSetup.exe`，点击 **「一键安装 / 更新」**（默认安装到 Adobe 公共 `MediaCore` 目录，兼容 AE CC 2018 ～ 2026，无需额外安装 VC++ 运行库）。
4. 重新启动 After Effects，在纯色层上添加 **「效果 → RainDoll → RainDoll」** 即可开始使用。

完整使用说明见 [用户手册 (docs/USER_MANUAL.md)](docs/USER_MANUAL.md)。

---

## 从源码构建（开发者）

### 环境要求
- Windows 10 / 11（64 位 x64）
- Visual Studio 2022 / 2026（勾选「使用 C++ 的桌面开发」）与 CMake 3.28+
- **Adobe After Effects SDK**（因许可协议限制未包含在本仓库中，请从 Adobe 官网下载后解压至 `external/ae_sdk/`，确保 `external/ae_sdk/Examples/Headers` 存在）

### 编译与测试（PowerShell）

```powershell
# 配置（仅构建核心库测试可加 -DAE_RIG_BUILD_PLUGIN=OFF，无需 AE SDK）
cmake --preset vs2026-x64

# Release 编译（产出 build/bin/RainDoll.aex、RainDollStandalone.exe、RainDollSetup.exe）
cmake --build build --config Release

# 运行全部自动化测试（无需启动 AE）
ctest --test-dir build -C Release --output-on-failure

# 打包发布 ZIP（产出 build/release/RainDoll-v0.3.0-win64.zip）
powershell -NoProfile -ExecutionPolicy Bypass -File tools/package-release.ps1
```

更多构建细节见 [构建与安装指南 (docs/BUILD.md)](docs/BUILD.md)。

---

## 项目结构

```text
├── core/            # 纯 C++20 核心库（数据模型、骨骼/蒙皮/IK/ARAP/物理/飘动/Spine 导入导出/序列化，不依赖 AE SDK）
├── render/          # D3D11 离屏渲染器、LZ4 帧缓存与 PNG 序列导出
├── editor/          # Dear ImGui Docking 模态编辑器、命令撤销栈、崩溃恢复与 AI 桥接
├── ae/              # After Effects 效果插件入口（SmartFX / MFR / Sequence Data / 预合成导入）
├── tools/           # 独立编辑器 (standalone)、一键安装程序 (installer)、打包脚本与 MCP 桥接
├── tests/           # doctest / 假 AE 宿主 / 渲染与 Spine 回归测试
├── external/        # 第三方依赖（imgui、glm、Eigen、CDT、lz4、stb、nlohmann/json、psd_sdk、doctest）
└── docs/            # 使用手册、构建说明、变更日志与开发文档
```

---

## 致谢与第三方库

本项目使用以下开源库（详见 `external/`）：Dear ImGui、glm、Eigen、CDT、LZ4、stb_image、nlohmann/json、psd_sdk、doctest。
Spine 格式导入导出基于公开格式规范独立实现，不包含 `spine-runtimes` 源码。
