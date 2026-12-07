# RainDoll 项目总结、交接文档与未来规划

> 更新于 **2026-12-06**（分支 `main`，版本 **v0.3.0**，文档格式 `ARIG v24`）。
> 工程目录：`D:\ae-rig`。接手前请先阅读 [开发规则](../AGENTS.md)，并按需查阅 [项目规划](PLAN.md)、[用户手册](USER_MANUAL.md)、[构建与安装](BUILD.md)、[AI 接入指南](AI_BRIDGE.md) 与 [发布检查单](RELEASE_CHECKLIST.md)。
>
> **协作约定**：项目负责人不会写代码；所有需求拆解、C++ 实现、Release 编译、CTest 回归、安装包打包与 Git 提交均由 AI 负责，并用简洁中文汇报结果。

---

## 一、当前成果与总体进度

RainDoll（AE 效果名 `RainDoll`，匹配名 `AERig`）目前 **v0.3.0（Spine 4.2 全面对标路线 S1–S4）已全部核心落地**，Release 全量编译通过，**CTest 9/9 全部通过**，安装包 `build/release/RainDoll-v0.3.0-win64.zip`（约 3.14 MB）已就绪。

### 1.1 已完成模块总览

| 阶段 / 模块 | 状态 | 核心能力 |
|---|---|---|
| **基础架构与编辑器（阶段 0–4）** | **已完成** | AE 效果打开独立线程 D3D11/ImGui 模态编辑器并写回 Sequence Data；支持独立运行 `RainDollStandalone.exe`；PSD/PNG/JPG/BMP/GIF/TGA/WIC 图像导入、骨骼创建与父子层级、CDT 三角网格生成与顶点编辑、自动权重/权重刷、2-Bone IK、多段动画、摄影表、曲线编辑器、AE 帧率/时长同步。 |
| **自动飘动（阶段 5）** | **已完成** | 骨骼链/图钉链自动飘动（AutoSway）、循环闭合、多套预设、烘焙与撤销烘焙；支持视口框选/多选子集单独生成飘动。 |
| **骨骼物理（阶段 6）** | **已完成** | 60 Hz 固定步长确定性模拟、实时预览、自动生成 AE 只读缓存、循环预热闭合、10 套渐变骨链预设、全局参数与继承、参数关键帧、`Reset` 键、IK/物理约束排序。 |
| **人偶图钉与 ARAP 混用（阶段 7）** | **已完成** | Eigen 3.4.0 2D ARAP 稀疏求解器；5 类图钉（位置/弯曲/旋转/缩放/固定）、Starch/Overlap 笔刷、图钉绑骨骼、图钉关键帧与时间线行、图钉 AutoSway 与 60 Hz 物理。 |
| **AE SmartFX / 32bpc / 降分辨率（阶段 8）** | **已完成** | SmartFX 管线、`32bpc` 浮点输出、降分辨率与局部 ROI 自适应；AE CC 2018–2026 旧接口兼容（`AEGP_LayerSuite8` / `CompSuite10` / `StreamSuite5`）。 |
| **LZ4 帧缓存、预合成导入与 AI MCP（阶段 9）** | **已完成** | LZ4 v1.10.0 磁盘帧缓存 + 64 位内容哈希过期检测 + AE MFR 并发读；AE 预合成含效果导入与跨重开**一键刷新预合成**（自动对齐发光/阴影等边界扩张，自动重建网格并反距离加权迁移权重/硬度/重叠深度、保留图钉）；本机回环 HTTP + Python MCP（实验性）。 |
| **发布与稳定性工程（阶段 10）** | **已完成** | PNG 序列导出、深石墨+青柠绿界面改版、崩溃捕获与一键恢复、飞书诊断包上报、Windows 图形化一键安装程序 `RainDollSetup.exe`、发布打包脚本 `tools/package-release.ps1` 与用户手册 `docs/USER_MANUAL.md`。 |
| **近期新增核心特性（v0.2.0 增量）** | **已完成** | ① **图层 Solo** 持久化并同步至 AE 渲染；② **Windows 风格多选**（`Ctrl`/`Shift`/`Ctrl+A`）与一键批量打帧（`K`）；③ **AE 2024+ 风格任意图层轨道遮罩（Track Matte）**（Alpha/反转/亮度/反转，遮罩层关眼仍生效，视口与 AE 渲染同步）；④ **AE 风格单图钉工作模式（`PinOnly`）** + 启动模式选择弹窗；⑤ **Spine 风格 `CreateBone` 建骨**（点现有骨骼切父级、右键空白取消父级）；⑥ **AE 风格网格变形（Mesh Warp）**（可调行列数 Coons Patch 三次贝塞尔曲面、`Alt` 断开对称切线、动画关键帧、与骨骼/图钉/轨道遮罩叠加渲染，`ARIG v22`）；⑦ 绕过非输入状态 Win32 `TranslateMessage` 解决中文输入法 `Shift` 卡顿，修复 `DrawViewportPanel` 悬空引用崩溃。 |
| **Spine 核心模型（v0.3.0 阶段 S1）** | **已完成** | 新增 `Slot`（骨骼绑定、RGBA 着色、双色着色 tint-black、Normal/Additive/Multiply/Screen 混合模式）、7 类 Spine `Attachment`（Region/Mesh/LinkedMesh/Clipping/Path/Point/BoundingBox）、多皮肤组合（`Skin` / `activeSkinNames`）、`SlotAnimationTrack` 与 `DrawOrderKeyframe`（`ARIG v23`，完全向下兼容 v1–v22）；`OffscreenRenderer` 与编辑器视口/层级/属性面板全链路接入。 |
| **Spine 约束与高级动画（v0.3.0 阶段 S2）** | **已完成** | 5 种骨骼 `BoneTransformMode`、变换约束（`TransformConstraint`）、三次贝塞尔路径约束（`PathConstraint`）、D3D11 模板缓冲裁剪多边形（`ClippingAttachment` 至 `clipEndSlotId`）、顶点变形关键帧（`DeformAnimationTrack`）、事件（`EventData / EventKeyframe`）与视口洋葱皮（前后帧残影）；序列化升级至 `ARIG v24`（空文档 132 字节，完全向下兼容 v1–v23）。 |
| **Spine JSON + `.atlas` + `.skel` + `.spine` 全格式兼容（v0.3.0 阶段 S3–S4）** | **已完成** | [SpineAtlas.cpp](file:///D:/ae-rig/core/SpineAtlas.cpp)（自动切片/去旋转/还裁边/解 PMA）+ [SpineJson.cpp](file:///D:/ae-rig/core/SpineJson.cpp)（Spine 4.x/3.8 JSON 导入与 4.2 导出）+ [SpineBinary.cpp](file:///D:/ae-rig/core/SpineBinary.cpp)（洁净室 Spine 4.2 `.skel` 二进制读写）+ [SpineProject.cpp](file:///D:/ae-rig/core/SpineProject.cpp)（`.spine` 工程 CLI 桥接与统一导入）；已用官方 `mix-and-match-pro.json`、`spineboy-pro.json` 与 `spineboy-pro.skel`（全 11 段动画）实测回归通过。 |

### 1.2 近期关键提交记录

| 提交 | 内容 |
|---|---|
| `e0f8256` | 新增 AE 风格 **Mesh Warp（网格变形）**（`ARIG v22`、Coons Patch 求值、视口贝塞尔网与切线交互、关键帧插值、AE 渲染同步、单元测试） |
| `d7e02bf` | 更新用户手册 `docs/USER_MANUAL.md` |
| `db785e2` | 跨编辑器重开保持「刷新预合成」可用；移除测试崩溃菜单 |
| `19cb545` | AE 预合成智能刷新：支持发光/阴影扩张边界对齐、网格重建与权重/硬度/图钉迁移 |
| `bd5866e` | 修复 `DrawViewportPanel` 帧内修改文档导致的 `previewDoc`/`previewBones` 悬空引用崩溃 |
| `eca7ce0` | 新增 AE 风格单图钉工作模式（`WorkspaceMode::PinOnly`，`ARIG v21`）与启动模式选择弹窗 |
| `a0b3cec` | 解决 `Shift` 多选骨骼时的输入法卡顿与 Animate 模式冗余文档拷贝 |
| `6dfa0bd` | 新增 AE 2024+ 风格任意图层轨道遮罩（Track Matte，`ARIG v20`） |
| `740c206` | 持久化图层 Solo（`ARIG v19`）+ 图层/时间线多选与批量打帧 |
| `4f591a2` | 兼容 AE CC 2018–2026 的 AEGP 旧版 Suite 接口 |

---

## 二、核心代码结构与关键约束

### 2.1 关键入口
- **数据模型与序列化**：`core/RigDocument.h`、`core/RigAnimation.h`、`core/SlotEvaluator.h/.cpp`、`core/SpineConstraints.h/.cpp`、`core/DocumentSerialization.h/.cpp`（当前版本 `ARIG v24`，空文档 132 字节，完全向下兼容 `v1–v23`）。
- **求值与变形管线**：
  - `core/PoseEvaluator.cpp`：关键帧 → 骨骼飘动 → `ResolveConstraintOrder()` 交错求值 IK 与骨骼物理 → 蒙皮 → 图钉关键帧/飘动/物理 → ARAP 变形。
  - `core/MeshWarp.h/.cpp`：三次贝塞尔双线性 Coons Patch 求值、关键帧插值与网格三角化。
- **离屏与 AE 渲染**：`render/OffscreenRenderer.cpp`（D3D11，支持蒙皮网格、Mesh Warp、Track Matte 双通道、32bpc、ROI/降分辨率）。
- **编辑器**：`editor/EditorSession.h/.cpp`（所有文档变更必须经由 `EditorSession` 命令栈以支持 Undo/Redo）、`editor/EditorApp.cpp`（独立线程 D3D11 + ImGui）。
- **AE 宿主桥接**：`ae/RigPlugin.cpp`、`ae/RigPrecompImport.cpp`。

### 2.2 必须遵守的红线（踩坑经验）
1. **悬空引用红线**：在 `EditorApp.cpp` 中，**严禁**跨越任何 `Session().*` 文档修改调用持有 `const RigDocument&`、`const ImageLayer*`、`const std::vector<Bone>&` 等引用/指针；调用前拷贝所需字段，调用后重新 `Session().FindLayer(...)` / `Session().Document()`。
2. **AEGP 线程与头文件红线**：`ae/` 之外严禁引入 AE SDK 头文件；`RigPrecompImport.cpp` 只能 `#include "AE_GeneralPlug.h"`（严禁同时含 `AE_GeneralPlugOld.h`）；所有 AEGP 调用必须经 `HostThreadDispatcher` 投递到 AE 主 UI 线程。
3. **二进制序列化注意**：`DocumentBinary.h` 中的 `io.Enum(...)` 固定写入 **4 字节 `uint32_t`**（非 1 字节）。升级 `kDocumentFormatVersion` 时必须保留旧版本 `case` 并确保向后兼容测试通过。
4. **敏感/本地文件**：严禁提交 `editor/CrashReporterDefaults.local.h` 或 `external/ae_sdk/`。

### 2.3 本机编译、测试与打包命令（Windows PowerShell 5.1）

```powershell
Set-Location 'D:\ae-rig'
$cmakeBin = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin'

# 1. Release 编译
& "$cmakeBin\cmake.exe" --build D:\ae-rig\build --config Release

# 2. 全量单元测试（当前 9/9）
& "$cmakeBin\ctest.exe" --test-dir D:\ae-rig\build -C Release --output-on-failure

# 3. 打包发布 ZIP（产物：D:\ae-rig\build\release\RainDoll-v0.3.0-win64.zip）
powershell -NoProfile -ExecutionPolicy Bypass -File D:\ae-rig\tools\package-release.ps1

# 4. 独立版快速冒烟
.\build\bin\RainDollStandalone.exe --autoclose 1500
```

---

## 三、未来工作方向：全面对标 Spine 全功能 + 兼容 Spine 工程

> **核心战略目标**：把 **Spine（4.2 标准）的所有核心功能**完整做到 RainDoll 里，并实现 **Spine 工程与运行时格式的兼容（导入 & 导出）**，使 RainDoll 既能在 After Effects 内直接制作并无损渲染 Spine 级 2D 骨骼动画，又能与 Spine 生态（美术工程、游戏引擎 Runtime）无缝互通。

建议按以下 **四个阶段** 循序渐进推进（每阶段均保持 `ARIG` 向下兼容与全量 CTest 通过）：

### 阶段 S1：Spine 核心数据模型升级（Slot / Attachment / Skin / DrawOrder）— **已完成（v0.3.0）**
当前 RainDoll 采用「`ImageLayer` + 可选 1:1 `Mesh`」模型，与 Spine 的「Bone → Slot → Attachment / Skin」分层存在结构差异。这是兼容 Spine 的地基：
1. **插槽（Slot）抽象**：
   - 新增 `Slot` 结构：绑定 `boneId`、槽颜色 `color`（RGBA）、双色着色 `darkColor`（RGB tint-black）、混合模式 `BlendMode`（Normal / Additive / Multiply / Screen）、当前激活 `attachmentName`。
   - 保持对旧 `ImageLayer` 项目的自动迁移/兼容视图（旧图层等价于默认 Slot + 单 Region/Mesh 附件）。
2. **多类型附件（Attachment）**：
   - `RegionAttachment`（矩形贴图附件，带局部偏移/旋转/缩放）、`MeshAttachment`（自由三角网格与权重）、`LinkedMesh`（共享顶点与权重、仅换贴图/UV 的联动网格）、`ClippingAttachment`（多边形裁剪区）、`PathAttachment`（贝塞尔路径）、`PointAttachment`（挂点）、`BoundingBoxAttachment`（碰撞盒）。
3. **皮肤系统（Skins）**：
   - 支持 `default` 皮肤 + 多套命名皮肤（`Skin` 映射 `slot -> attachmentName -> Attachment`），支持皮肤关联骨骼/约束（Skin Bones / Skin Constraints）及编辑器内多皮肤组合预览（换装工作流）。
4. **渲染与时间线扩展**：
   - `OffscreenRenderer` 与视口同步支持 Slot 颜色/双色着色、4 种混合模式、附件切换关键帧（Attachment Timeline）以及 **绘制顺序动画（Draw Order Timeline）**。

### 阶段 S2：补齐 Spine 全套约束与动画高级功能 — **已完成（v0.3.0）**
在现有 **2-Bone IK** 与 **骨骼物理（Physics Constraint）** 基础上，补齐 Spine 4.2 其余全部约束与动画工具：
1. **变换约束（Transform Constraint）**：支持多目标骨骼的位置/旋转/缩放/错切混合（Mix）、局部/世界模式、相对模式（Relative）。
2. **路径约束（Path Constraint）**：支持在视口编辑闭合/开放贝塞尔路径，骨骼链沿路径排列、Spacing Mode（Length / Fixed / Percent / Proportional）、Rotate Mode（Tangent / Chain / ChainScale）与路径位置/间距关键帧。
3. **裁剪多边形（Clipping Attachment）**：支持任意多边形在渲染管线中裁剪从当前 Slot 到指定 `endSlot` 之间的所有插槽（与现有 AE Track Matte 并存，分别服务 Spine 兼容与 AE 合成工作流）。
4. **骨骼 Transform Mode 与完整继承**：支持 `Normal` / `OnlyTranslation` / `NoRotationOrReflection` / `NoScale` / `NoScaleOrReflection` 五种 Spine 变换继承模式及负缩放镜像。
5. **网格高级编辑与顶点变形关键帧（Deform Timeline）**：
   - 网格内部点手动增删、自定义边线（Edges）连线、权重平滑/修剪/自动归一化；
   - 支持在时间线上直接对网格顶点位移打关键帧（Deform / FFD），与骨骼蒙皮叠加求值。
6. **动画与制作体验补齐**：
   - **事件（Events）**（支持 `int` / `float` / `string` / `audio` 载荷，时间线标记与编辑）；
   - **洋葱皮（Ghosting / Onion Skinning）**（前后帧残影显示）；
   - **多轨动画预览（Preview / AnimationState）**（支持多段动画叠加轨道与 Mix 淡入淡出测试）；
   - 曲线编辑器完善（多选关键帧、曲线预设库、Stepped/Linear/Bezier 快捷键）。

### 阶段 S3：Spine 格式双向兼容（JSON 4.x + `.atlas` + `.skel`）— **已完成（v0.3.0）**
1. **Spine JSON（4.0 / 4.1 / 4.2）导入与导出（优先落地）**：
   - **导入**：解析 `skeleton`、`bones`、`slots`、`skins`（全部附件类型）、`ik`、`transform`、`path`、`physics`、`events`、`animations`（骨骼/插槽/附件/双色/Deform/DrawOrder/IK/Transform/Path/Physics/Event 全部时间线及 4.x 贝塞尔曲线格式）。
   - **图集（`.atlas`）与散图加载**：编写轻量 `.atlas` 解析器，支持多页纹理、旋转区域（`rotate: 90`）、裁边还原（`orig`/`offset`）以及散图目录自动匹配。
   - **导出**：将 RainDoll 工程导出为标准 **Spine 4.2 JSON + 纹理/图集**，可直接被官方 `spine-runtimes`（Unity / Unreal / Godot / Cocos / Web）加载。
2. **Spine 二进制格式（`.skel` 4.x）支持**：
   - 参考官方开源 `spine-runtimes` 的 `SkeletonBinary` 规范，实现 `.skel` 无损读取与写出。
3. **兼容性与降级提示**：
   - 导入时若遇到暂未支持或超版本的字段，给出清晰的导入报告弹窗并安全降级，绝不崩溃；同时支持将 RainDoll 独有特性（如 AE 图钉、Mesh Warp、AutoSway）在导出 Spine 时自动烘焙为标准 `Deform` 或骨骼关键帧。

### 阶段 S4：`.spine` 工程文件兼容与生态打通 — **已完成（v0.3.0）**
1. **`.spine` 工程文件支持**：
   - 调研并实现 `.spine` 工程文件的读取与转换策略（优先支持常见 3.8 / 4.0 / 4.1 / 4.2 结构；同时提供可选的本地 Spine CLI 桥接转换作为兜底方案），让用户可以直接在 RainDoll 中打开美术交付的 `.spine` 工程。
2. **自动化回归矩阵**：
   - 在 `tests/` 中建立 Spine 4.2 样例工程回归测试集（覆盖多皮肤、LinkedMesh、Clipping、IK/Transform/Path/Physics 约束、DrawOrder、Deform 与 JSON/Binary 往返一致性），并验证在 AE 宿主内 SmartFX + 32bpc + 缓存渲染像素一致。

---

## 四、给下一位 AI 的快速上手建议

1. 启动后先运行 `git status` 与上面的 **编译 + CTest 9/9** 确认基线全绿。
2. 开始 **阶段 S1** 前，先阅读 `core/RigDocument.h`、`core/PoseEvaluator.cpp` 与 `render/OffscreenRenderer.cpp`，设计好 `Slot` / `Attachment` / `Skin` 的数据结构以及从现有 `ImageLayer` 无损升级的兼容层，避免破坏现有 AE 预合成导入、Track Matte、PinOnly 和 Mesh Warp 工作流。
3. 每个子阶段完成后务必：更新单元测试 → Release 编译 → CTest 全通过 → 打包 `RainDoll-v0.2.0-win64.zip` → 提交 Git 并同步更新本交接文档与 `docs/USER_MANUAL.md`。
