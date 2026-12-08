# 更新日志

记录每个任务卡交付了什么。格式：日期 + 任务卡编号 + 内容 + 已知问题。

## 2026-12-08 — v0.3.1：Spine 风格「编辑网格: 描绘 (Trace)」实时交互与算法升级

- **核心描绘算法（[MeshGenerator.h](file:///D:/ae-rig/core/MeshGenerator.h) / [MeshGenerator.cpp](file:///D:/ae-rig/core/MeshGenerator.cpp)）**：
  - 新增 `SpineTraceParams` 与 `TraceMeshFromImageLayer()`，默认参数对齐 Spine 官方（细节 50 / 凹度 50 / 精致度 50 / Alpha阈值 8 / 填充 0），完整实现 5 项轮廓描绘参数：
    - **细节（Detail 0–100）**：采用严格外包边合并（相邻边外延交点）+ 中高细节长边细分，即便细节为 `0` 也保证完整包覆图像零裁切，拉满 `100` 时生成丰富密集轮廓顶点；
    - **凹度（Concavity 0–100）**：基于凸包 + 递归凹角雕刻，0 趋近纯凸包，100 深度贴合内凹区域；
    - **精致度（Refinement 0–100）**：基于原始轮廓弧的外包修正与切向平滑（防止弦切掉不透明像素、自动清理冗余共线点并防自交）；
    - **Alpha 阈值（0–255）**：控制半透明边缘裁切界限；
    - **填充（Padding -10..30 px）**：基于 $O(W\cdot H)$ 精确欧氏距离场实现圆形外扩与内缩（自动保护细长图案不被负填充完全腐蚀）。
- **编辑器实时描绘浮动窗口（[EditorApp.cpp](file:///D:/ae-rig/editor/EditorApp.cpp) / [EditorSession.cpp](file:///D:/ae-rig/editor/EditorSession.cpp)）**：
  - 视口网格工具条与属性面板点击 **「描绘 (Trace)...」** 后弹出 Spine 风格 **「编辑网格: 描绘」** 浮动窗口（含 `细节`、`凹度`、`精致度`、`Alpha阈值`、`填充`、`刷新`、实时 `顶点: N` 统计、`取消`、`确定`）。
  - 拖动任意滑块时在视口实时预览最新轮廓线框与顶点，支持 `Esc` 取消、点击「确定」走 `EditorSession::TraceMeshForLayer()` 命令栈提交（保留变形模式、支持 `Ctrl+Z` 撤销/重做）。
- **验证**：[core_mesh.cpp](file:///D:/ae-rig/tests/core_mesh.cpp) 与 [editor_session.cpp](file:///D:/ae-rig/tests/editor_session.cpp) 新增 5 项参数与撤销/重做回归测试。

## 2026-12-06 — v0.3.0 阶段 S3-B & S4：Spine 4.2 二进制 `.skel` 读写与 `.spine` 工程桥接导入

- **洁净室 Spine 4.2 二进制（`.skel`）导入与导出**：
  - 新增 [SpineBinary.h](file:///D:/ae-rig/core/SpineBinary.h) / [SpineBinary.cpp](file:///D:/ae-rig/core/SpineBinary.cpp)，不依赖任何 `spine-runtimes` 代码，完整实现 Spine 4.2 大端变长二进制格式读写（Header、字符串表、骨骼与 5 种继承模式、插槽/双色着色/混合模式、IK/Transform/Path/Physics 约束与位压缩标志、多皮肤与全部 7 类附件含 Euler 三角数网格、事件及全套动画时间线含 Deform/DrawOrder/Events/Bezier 曲线），自动加载同目录 `.atlas` 纹理图集。
  - 已使用官方 64 KB Spine 4.2 `spineboy-pro.skel` 实测逐字节完整解码，骨骼、插槽、皮肤、纹理与 **全部 11 段动画** 与 `spineboy-pro.json` 严格一致。
- **`.spine` 工程文件桥接与统一导入入口**：
  - 新增 [SpineProject.h](file:///D:/ae-rig/core/SpineProject.h) / [SpineProject.cpp](file:///D:/ae-rig/core/SpineProject.cpp)，支持自动检测本机 Spine CLI（`SPINE_CLI_PATH` 或标准安装目录）将 `.spine` 工程无损转换为 Spine 4.2 JSON + `.atlas` 并导入；未安装 Spine 时给出清晰提示安全降级。
  - 更新 [EditorApp.cpp](file:///D:/ae-rig/editor/EditorApp.cpp)：「文件」菜单统一为 **「导入 Spine (.json / .skel / .spine)...」**，并新增 **「导出 Spine 4.2 二进制 (.skel)...」**。
- **验证**：[core_spine_json.cpp](file:///D:/ae-rig/tests/core_spine_json.cpp) 新增 `.skel` 往返测试与 `spineboy-pro.skel` vs `spineboy-pro.json` 严格一致性回归；Release 全量编译通过，CTest **9/9 通过**，`RainDollStandalone.exe` 冒烟通过，已打包 `build/release/RainDoll-v0.3.0-win64.zip`（3.14 MB）。

## 2026-12-06 — v0.3.0 阶段 S3（JSON + `.atlas`）：Spine 4.x/3.8 JSON 与纹理图集双向导入导出

- **轻量 Spine `.atlas` 纹理图集解析器**：
  - 新增 [SpineAtlas.h](file:///D:/ae-rig/core/SpineAtlas.h) / [SpineAtlas.cpp](file:///D:/ae-rig/core/SpineAtlas.cpp)，支持 Spine 4.x（`bounds`/`offsets`/`scale`/`pma`）与 3.8（`xy`/`size`/`orig`/`offset`）图集格式；自动逆旋转（`rotate: 90/180/270`）、还原裁边（`orig`/`offsets`）并解除预乘（PMA）切片为独立直通 Alpha `ImageLayer`。
- **Spine 4.x / 3.8 JSON 导入与 Spine 4.2 JSON 导出**：
  - 新增 [SpineJson.h](file:///D:/ae-rig/core/SpineJson.h) / [SpineJson.cpp](file:///D:/ae-rig/core/SpineJson.cpp)，完整解析 `skeleton`、`bones`（含 5 种 `transform` 继承模式）、`slots`（含 `color`/`dark`/4 种 `blend`）、`skins`（兼容 4.x 数组与 3.8 对象格式，支持全部 7 类附件与加权/非加权网格）、`ik`、`transform`、`path`、`events`、`animations`（骨骼/插槽/附件/RGBA/RGBA2/DrawOrder/Events/Deform 及 4.x 贝塞尔曲线），自动匹配同目录 `.atlas` 与纹理，并支持将 RainDoll 工程导出为标准 Spine 4.2 JSON。
- **编辑器文件菜单接入**：
  - 更新 [EditorApp.cpp](file:///D:/ae-rig/editor/EditorApp.cpp)，在「文件」菜单新增 **「导入 Spine JSON (.json)...」** 与 **「导出 Spine 4.2 JSON...」**（导入后自动加载图集纹理、支持无默认贴图的多皮肤工程自动激活首个皮肤预览，全程支持 `Ctrl+Z` 撤销）。
- **真工程自动化验证**：
  - 新增 [core_spine_json.cpp](file:///D:/ae-rig/tests/core_spine_json.cpp)，已使用官方 Spine 4.2 样例工程 `mix-and-match-pro`（143 骨骼 / 80 插槽 / 34 皮肤 / 17 变换约束 / 4 路径约束 / 6 段动画）与 `spineboy-pro` 实测导入、动画求值与 `ARIG v24` 往返通过；Release 编译通过，CTest **9/9 通过**，已打包 `build/release/RainDoll-v0.3.0-win64.zip`（3.07 MB）。

## 2026-12-06 — v0.3.0 阶段 S2：Spine 4.2 变换/路径约束、裁剪多边形、骨骼继承模式、Deform 关键帧、事件与洋葱皮（ARIG v24）

- **骨骼 5 种 Transform Mode 与完整继承**：
  - 在 [RigDocument.h](file:///D:/ae-rig/core/RigDocument.h) 与 [BoneTransforms.cpp](file:///D:/ae-rig/core/BoneTransforms.cpp) 中实现 Spine 4.2 全部 5 种骨骼继承模式（`Normal` / `OnlyTranslation` / `NoRotationOrReflection` / `NoScale` / `NoScaleOrReflection`）与负缩放镜像正确处理。
- **变换约束（Transform Constraint）与路径约束（Path Constraint）**：
  - 新增 [SpineConstraints.h](file:///D:/ae-rig/core/SpineConstraints.h) / [SpineConstraints.cpp](file:///D:/ae-rig/core/SpineConstraints.cpp)，完整实现多目标骨骼 `TransformConstraint`（世界/局部、绝对/相对、位移/旋转/缩放/错切独立 Mix）、三次贝塞尔 `PathConstraint`（开放/闭合路径、`Fixed / Percent` 定位、`Length / Fixed / Percent / Proportional` 间距、`Tangent / Chain / ChainScale` 旋转模式），并在 [PoseEvaluator.cpp](file:///D:/ae-rig/core/PoseEvaluator.cpp) 中接入 `ResolveConstraintOrder()`，支持与 IK / Physics 自由交错排序。
- **顶点变形关键帧（Deform Timeline）与事件（Events）**：
  - 扩展 [RigAnimation.h](file:///D:/ae-rig/core/RigAnimation.h) 与 [DocumentSerialization.cpp](file:///D:/ae-rig/core/DocumentSerialization.cpp) 至 **`ARIG v24`**（空文档 132 字节，完整向下兼容 v1–v23 与 24 字节旧存档），新增 `DeformAnimationTrack`（支持 Hold / Linear / CubicBezier 顶点偏移插值）与 `EventData / EventKeyframe`（含 `int / float / string / audio / volume / balance` 及循环跨界触发采集）。
- **D3D11 模板缓冲裁剪多边形（Clipping Attachment）与 Deform 渲染**：
  - 扩展 [OffscreenRenderer.cpp](file:///D:/ae-rig/render/OffscreenRenderer.cpp)：新增 `DXGI_FORMAT_D24_UNORM_S8_UINT` 离屏模板缓冲与耳切法任意凹凸多边形三角化，按 DrawOrder 从 `ClippingAttachment` 裁剪至 `clipEndSlotId`；同步在 `Mesh / LinkedMesh` 渲染前叠加 `EvaluateDeformOffsets()` 顶点变形。
- **编辑器命令与界面**：
  - 扩展 [EditorSession.h](file:///D:/ae-rig/editor/EditorSession.h) / [SlotCommands.cpp](file:///D:/ae-rig/editor/SlotCommands.cpp) 与 [EditorApp.cpp](file:///D:/ae-rig/editor/EditorApp.cpp)：骨骼属性面板新增「继承模式」下拉框；层级面板新增「约束与事件 (Transform / Path / Events)」管理区；视口显示菜单新增 **洋葱皮（前后帧骨骼残影，青绿/洋红）** 开关；全部操作支持撤销/重做。
- **验证**：新增 [core_spine_constraints.cpp](file:///D:/ae-rig/tests/core_spine_constraints.cpp)、D3D11 Stencil Clipping 渲染单测（[render_frame_cache.cpp](file:///D:/ae-rig/tests/render_frame_cache.cpp)）与会话命令单测（[editor_session.cpp](file:///D:/ae-rig/tests/editor_session.cpp)）；Release 全量编译通过，CTest **9/9 通过**，已打包 `build/release/RainDoll-v0.3.0-win64.zip`（2.96 MB）。

## 2026-12-06 — v0.3.0 阶段 S1：Spine 核心数据模型（Slot / Attachment / Skin / DrawOrder）与渲染/编辑器接入（ARIG v23）

- **版本号升级至 v0.3.0**：同步更新 `ae/RigVersion.h`（`0.3.0 build 1`，PiPL `98305`）、`editor/CrashReporter.cpp`、`tools/installer/` 与 `tools/package-release.ps1`（产物 `build/release/RainDoll-v0.3.0-win64.zip`）。
- **核心数据模型与 `ARIG v23` 序列化**：
  - 扩展 [RigDocument.h](file:///D:/ae-rig/core/RigDocument.h) 与 [RigAnimation.h](file:///D:/ae-rig/core/RigAnimation.h)，新增 `Slot`（绑定骨骼、亮色着色 RGBA、双色着色 `darkColor` / tint-black、4 种混合模式 `Normal / Additive / Multiply / Screen`、当前激活附件）、7 类 Spine `Attachment`（`Region` / `Mesh` / `LinkedMesh` / `Clipping` / `Path` / `Point` / `BoundingBox`）、多皮肤系统 `Skin` / `activeSkinNames`（支持多皮肤叠加换装及皮肤骨骼/约束关联）、`SlotAnimationTrack`（附件切换帧 + RGBA/DarkColor 曲线）与 `DrawOrderKeyframe`（绘制顺序偏移帧）。
  - 新增 [SlotEvaluator.h](file:///D:/ae-rig/core/SlotEvaluator.h) / [SlotEvaluator.cpp](file:///D:/ae-rig/core/SlotEvaluator.cpp)，实现多皮肤附件解析（后激活覆盖先激活并回退 `default`）、`LinkedMesh` 联动父网格几何解析、Slot 时间线求值、DrawOrder 偏移排列、皮肤骨骼激活判定及 `ImageLayer → Attachment` 一键桥接。
  - 升级 [DocumentSerialization.cpp](file:///D:/ae-rig/core/DocumentSerialization.cpp) 至 **`ARIG v23`**（空文档 120 字节，完整向下兼容 v1–v22 与 24 字节旧存档）。
- **离屏与 AE 渲染器（D3D11）**：
  - 扩展 [OffscreenRenderer.cpp](file:///D:/ae-rig/render/OffscreenRenderer.cpp) 着色器与混合状态，完整支持 Spine 双色着色（tint-black）、4 种混合模式（Normal / Additive / Multiply / Screen）、`Region` / `Mesh` / `LinkedMesh` 插槽渲染与 DrawOrder 动画；已有纯图层文档与未转插槽的普通图层保持 100% 向后兼容。
- **编辑器接入（撤销/重做 + 视口 + 层级/属性面板）**：
  - 新增 [SlotCommands.cpp](file:///D:/ae-rig/editor/SlotCommands.cpp)，为插槽增删改/调序、图层一键转插槽、皮肤增删与多皮肤组合切换、附件绑定、插槽附件/颜色/绘制顺序关键帧提供完整命令栈 Undo/Redo 支持。
  - 更新 [EditorApp.cpp](file:///D:/ae-rig/editor/EditorApp.cpp)：层级面板新增「插槽与皮肤 (Spine Slots & Skins)」区、属性面板新增完整插槽属性与附件/颜色打帧工具、视口同步按 DrawOrder 与激活皮肤渲染插槽。
- **验证**：新增 `tests/core_slots.cpp`、D3D11 插槽渲染单测（`tests/render_frame_cache.cpp`）与会话命令单测（`tests/editor_session.cpp`）；Release 全量编译通过，CTest **9/9 通过**，`RainDollStandalone.exe` 冒烟通过，已打包 `build/release/RainDoll-v0.3.0-win64.zip`（2.89 MB）。

## 2026-12-06 — T10.6 发布前稳定性体检与 v0.2.0 发布收尾

- 完成发布前全项体检与归档（详见 [RELEASE_CHECKLIST.md](file:///D:/ae-rig/docs/RELEASE_CHECKLIST.md)）：
  - `dumpbin /DEPENDENTS` 验证 `RainDoll.aex` 与 `RainDollSetup.exe` 零外部 VC++ 运行库依赖（纯 Windows 系统 DLL）；
  - 核对 `C:\Program Files\Adobe\Common\Plug-ins\7.0\MediaCore\RainDoll\RainDoll.aex` 与构建产物 SHA-256 一致、无旧版 `Rig.aex` 冲突，AE 2026 `Plugin Loading.log` 干净加载无告警；
  - 补齐多孤岛外轮廓最小生成树桥接、左侧图层 AE 风格「眼睛 + 独奏圆点」、图钉先选中再增量拖拽、图钉/图层 `K` 键直接打帧与 `Delete` 删钉；
  - 全量 CTest **9/9 通过**，独立编辑器与安装程序冒烟通过，最终发布包 `build/release/RainDoll-v0.2.0-win64.zip`（2.63 MB）已就绪。

## 2026-12-06 — 图层位移/旋转/缩放关键帧与 AE 风格旋转/缩放/旋缩图钉（ARIG v18）

- **图层变换关键帧**：
  - 扩展 [RigAnimation.h](file:///D:/ae-rig/core/RigAnimation.h)、[DocumentSerialization.cpp](file:///D:/ae-rig/core/DocumentSerialization.cpp)（升级至 `ARIG` **v18**，向下兼容 v1–v17 与 24 字节旧存档）与 [PoseEvaluator.cpp](file:///D:/ae-rig/core/PoseEvaluator.cpp)，新增 `LayerAnimationTrack` 与 `EvaluateLayerTransformAtTime()`。
  - [OffscreenRenderer.cpp](file:///D:/ae-rig/render/OffscreenRenderer.cpp) 与编辑器视口同步支持普通图层与已绑网格图层的动画位移、旋转与缩放。
  - 动画模式下解锁图层变换编辑：支持直接在视口拖拽图层位置/四角缩放/旋转手柄自动打帧，属性面板提供位置/缩放/旋转 `◆` 打帧与右键删帧按钮，时间线摄影表新增 `[图层]` 关键帧轨道行（全部走命令系统支持撤销/重做）。
- **AE 风格图钉类型**：
  - 扩展 `PinKind` 与 [ArapDeformer.cpp](file:///D:/ae-rig/core/ArapDeformer.cpp)，完整区分 **位置图钉**（仅位置）、**旋转图钉**（仅旋转，锚定位置）、**缩放图钉**（仅缩放，锚定位置）、**旋缩图钉**（位置 + 旋转 + 缩放）与 **固定图钉**（刚度区域），解耦旋转与缩放权重互不干扰。
  - 编辑器视口与属性面板同步提供 5 类图钉工具、类型切换与独立旋转/缩放/旋缩手柄实时拖拽自动打帧。
- **验证**：Release 编译通过，CTest **9/9 通过**（新增旋转/缩放图钉 ARAP 测试、图层关键帧插值/v18 序列化/撤销回归），已重新打包 `RainDollSetup.exe` 与 `RainDoll-v0.2.0-win64.zip`。

## 2026-12-06 — T10.5 Windows 图形化一键安装程序与发布打包

- 新增 [tools/installer/](file:///D:/ae-rig/tools/installer/CMakeLists.txt)：
  - [InstallerCore.h](file:///D:/ae-rig/tools/installer/InstallerCore.h) / [InstallerCore.cpp](file:///D:/ae-rig/tools/installer/InstallerCore.cpp)：自动扫描 Adobe 公共 `MediaCore`（所有 AE 版本共用）及本机全部 `Adobe After Effects *` 版本目录与注册表安装路径；检测 `AfterFX.exe` 运行状态；安装时逐字节校验 `RainDoll.aex` 完整性、自动清理旧版 `Rig\Rig.aex` 避免匹配名冲突，并注册 Windows「设置 → 应用」卸载入口。
  - [main.cpp](file:///D:/ae-rig/tools/installer/main.cpp) 与 [installer.rc.in](file:///D:/ae-rig/tools/installer/installer.rc.in)：编译产出单文件深色主题安装程序 `build/bin/RainDollSetup.exe`（直接将 `RainDoll.aex` 嵌入为 RCDATA 资源，支持点击安装/卸载时自动请求 UAC 提权、浏览自定义目录及 `--uninstall`）。
- 新增一键发布打包脚本 [package-release.ps1](file:///D:/ae-rig/tools/package-release.ps1) 与 [package-release.cmd](file:///D:/ae-rig/tools/package-release.cmd)，自动生成可直接分发的 `build/release/RainDoll-v0.2.0-win64.zip`（含 `RainDollSetup.exe`、`RainDoll.aex` 与中文 `使用说明.txt`）。
- 新增自动化测试 [installer_logic.cpp](file:///D:/ae-rig/tests/installer_logic.cpp)，覆盖目录发现排序、沙箱安装校验、旧版 `Rig.aex` 清理、卸载及 `RainDollSetup.exe` 内嵌 `RainDoll.aex` 逐字节一致性检查；Release CTest **9/9 通过**，安装程序界面已截图验收。

## 2026-12-06 — T10.4 崩溃备份一键恢复闭环与飞书默认上报内置

- 在 [CrashReporter.h](file:///D:/ae-rig/editor/CrashReporter.h) / [CrashReporter.cpp](file:///D:/ae-rig/editor/CrashReporter.cpp) 新增飞书自定义机器人互动卡片排版与 Windows CNG HMAC-SHA256 签名校验（已通过真实飞书群连通测试），并通过已加入 `.gitignore` 的本地头文件 `editor/CrashReporterDefaults.local.h` 编译进 `RainDoll.aex` 作为分发默认上报地址（提供模板 [CrashReporterDefaults.local.h.example](file:///D:/ae-rig/editor/CrashReporterDefaults.local.h.example)）。
- 新增崩溃备份检索、待恢复标记、反序列化加载与删除接口（`ListCrashBackups`、`PeekPendingCrashBackup`、`LoadEmergencyDocumentBackup`、`DeleteCrashBackup`），以及走命令系统可一步撤销的 `EditorSession::ReplaceDocumentFromBackup()`。
- 编辑器启动时自动检测上次未处理的崩溃备份并弹出「发现上次崩溃备份」模态窗口（支持**恢复此备份 / 保留稍后处理 / 删除此备份**），并在顶栏「文件 → 恢复崩溃备份...」提供随时手动导入 `.arig` 备份的入口。
- [crash_reporter.cpp](file:///D:/ae-rig/tests/crash_reporter.cpp) 新增飞书卡片/签名校验与崩溃备份发现/加载/撤销重做全链路回归测试；Release CTest **8/8 通过**。

## 2026-12-06 — T10.3 崩溃与报错弹窗、紧急文档备份与诊断包导出

- 新增 [CrashReporter.h](file:///D:/ae-rig/editor/CrashReporter.h) / [CrashReporter.cpp](file:///D:/ae-rig/editor/CrashReporter.cpp) 与 [CrashDialog.h](file:///D:/ae-rig/editor/CrashDialog.h) / [CrashDialog.cpp](file:///D:/ae-rig/editor/CrashDialog.cpp)：
  - 使用 Win32 SEH + C++ 异常双层保护包裹编辑器线程、`ae/RigPlugin.cpp` 的 `EffectMain` 与独立编辑器入口，崩溃时自动写入标准 Windows `crash.dmp`（动态加载 `dbghelp.dll`）与调用堆栈，并尝试将当前文档序列化为紧急恢复备份（`%LOCALAPPDATA%\RainDoll\CrashBackups\<reportId>.arig`）；MFR 后台渲染线程发生异常时静默落盘不阻塞渲染池。
  - 原生深色主题 Win32 报错弹窗（不依赖 D3D11/ImGui，绝不向 AE 宿主泄漏 `WM_QUIT`），支持填写复现步骤与联系方式、预览技术摘要、一键导出标准 `.zip` 诊断包（含 `summary.txt`、`report.json`、`editor.log`、`crash.dmp`，不含用户原图/PSD）、一键复制摘要与打开紧急备份位置。
  - 预留在线上报接口（基于 WinHTTP，支持通用 Webhook JSON 与 Sentry DSN Envelope），读取 `%LOCALAPPDATA%\RainDoll\crash_reporter.json` 或环境变量 `RAINDOLL_REPORT_ENDPOINT`；未配置时点击「发送报告」自动打包本地 `.zip` 并打开文件夹。
- 在编辑器顶栏新增「帮助 → 报告问题 / 导出诊断包...」「测试崩溃弹窗（含紧急备份）...」，并在 PNG/PSD 导入失败、PNG 序列导出失败、保存失败与启动失败时接入弹窗；独立编辑器支持 `--test-error-dialog` / `--test-crash-dialog`。
- 新增自动化测试 [crash_reporter.cpp](file:///D:/ae-rig/tests/crash_reporter.cpp)，覆盖操作轨迹、C++ 异常与 `.arig` 紧急备份反序列化、SEH 崩溃与 `MDMP` 校验、`.zip` 导出、本地回环 WinHTTP POST 上报及原生弹窗无 `WM_QUIT` 回归；Release CTest **8/8 通过**。
- 已知问题：在线上报地址默认留空（离线/本地打包模式），后续确定 Sentry 或云函数地址后写入 `crash_reporter.json` 或内置默认端点即可启用一键联网发送；新版 `RainDoll.aex` 待通过 `tools/install-plugin.cmd` 更新到本机 AE。

## 2026-12-06 — RainDoll 改名与独立保存

- AE 效果和分类、编辑器及构建产物改名为 RainDoll，AE 效果匹配名仍为 `AERig`。
- 新增独立的「保存」「关闭」及 Ctrl+S。关闭时可以保存、放弃上次保存后的变更或返回编辑器。撤销和重做到保存位置时，取消未保存提示。

## 2026-12-06 — 按确认图校准编辑器布局

- 合并系统标题栏与命令栏，调整四块面板的比例和标题。视口适应画布时自动跟随面板尺寸，手动缩放或平移后保留取景。
- 骨骼属性采用单行位置与缩放，IK、飘动和物理可展开。时间线将播放、曲线和帧率排在同一行，默认显示关键帧和选中骨骼的分轨。
- 独立编辑器启动时显示探险家示例、选中左前臂并停在第 20 帧。Release 构建与 CTest 7/7 通过。

## 2026-12-06 — 发布前界面改版

- 将确认的设计落地为深石墨配色和青柠强调色，重排顶部命令、层级、视口、属性和全宽时间线。
- 层级新增骨骼筛选，视口新增竖向工具栏，低频设置收进菜单与折叠区。

## 2026-12-06 — T10.1 PNG 序列导出

- 新增「文件 → 导出 PNG 序列…」。后台以画布原尺寸和时间线帧率渲染当前动画，输出可作为 PNG 序列导入 AE 的直通透明帧。
- 支持进度和取消，完成后创建独立编号目录，重复导出保留已有文件。自动化回归覆盖实际 PNG 像素、透明度、帧数与取消清理。

## 2026-12-06 — T9.3 本机 HTTP 与 MCP 接入

- 增加 Windows 回环 HTTP 服务与 Python stdio MCP 脚本。可读取当前 Rig 文档和透明 PNG，并执行绑定、动画及撤销重做。
- 批量骨骼与关键帧命令以单步提交。自动网格权重、IK、自动飘动和物理预设复用编辑器命令与预设。
- CTest 7/7 通过，独立编辑器窗口通过 MCP 冒烟验证。新版插件已安装。AE 真机 MCP 验收见 [AI 接入指南](AI_BRIDGE.md)。

## 2026-12-06 — T9.2 修复预合成渲染完成后 DrawUI 卡死

- 首次导入与刷新都只从导入前已有的图层中匹配名称，避免新增图层后访问匹配表越界，并保留同一批次中的同名图层。
- 在导入结果互斥锁内发布完成状态并唤醒等待关闭的编辑器，消除收尾通知竞态。
- 八层导入、混合刷新和撤销回归通过。Release CTest 6/6 通过。已安装新版插件，用户确认 AE 2026 真机复测通过。

## 2026-12-06 — T9.2 AE 预合成图层导入（含图层效果）与一键刷新同步

- 新增 [RigPrecompImport.h](file:///D:/ae-rig/ae/RigPrecompImport.h) 与 [RigPrecompImport.cpp](file:///D:/ae-rig/ae/RigPrecompImport.cpp)，通过 AEGP API（`AEGP_RenderAndCheckoutLayerFrame`、`AEGP_MatteMode_STRAIGHT`、`AEGP_GetLayerToWorldXform`）枚举当前 AE 工程中的预合成并逐层渲染烘焙**已应用 AE 效果/遮罩/图层样式**后的直通 Alpha 像素，自动裁切透明边距并解析图层在预合成中的位置、缩放、旋转与不透明度（严格隔离在 `ae/` 模块内）。
- 扩展 [EditorSession.h](file:///D:/ae-rig/editor/EditorSession.h) / [EditorSession.cpp](file:///D:/ae-rig/editor/EditorSession.cpp) 新增 `ApplyHostLayers()`，以及 [EditorApp.h](file:///D:/ae-rig/editor/EditorApp.h) / [EditorApp.cpp](file:///D:/ae-rig/editor/EditorApp.cpp) / [RigPlugin.cpp](file:///D:/ae-rig/ae/RigPlugin.cpp) 宿主桥接与编辑器顶部工具栏「**导入 AE 预合成**」「**刷新预合成**」按钮及预合成选择弹窗；刷新预合成时按图层名原地更新像素，完整保留已有的骨骼、网格、权重、图钉与动画关键帧并支持一步撤销。
- 在 [editor_session.cpp](file:///D:/ae-rig/tests/editor_session.cpp) 新增 `ApplyHostLayers` 导入与保权重刷新回归测试；Release CTest **6/6 通过**，`RigStandalone.exe --autoclose 1500` 正常退出。
- 已知问题：预合成导入为在点击导入/刷新时刻静态烘焙 AE 图层效果的当前/首帧像素，不会在渲染播放时动态联动预合成内部逐帧变化（需更新效果时点击「刷新预合成」）；后续提交 `900db6e`/`4b23937`/`ad6b3a8` 已解决 AE 2026 注册与项目枚举异常并通过 `HostThreadDispatcher` 让 8/8 层 AE 单帧渲染在 1 秒内返回 `ok`，但渲染完成后编辑器 UI 线程在 `DrawUI (phase=3)` 处卡死未响应（原始复现日志见 [HANDOFF.md](file:///D:/ae-rig/docs/HANDOFF.md)）；第 9 阶段新增任务 **T9.3（AI 本机 HTTP + MCP Server 接口）** 待随后实现。

## 2026-12-06 — T9.1 LZ4 预渲染磁盘帧缓存、过期检测与 AE 并发读缓存渲染

- 引入官方 LZ4 v1.10.0（[external/lz4/](file:///D:/ae-rig/external/lz4/VERSION.txt)，BSD-2-Clause）并新增 [FrameCache.h](file:///D:/ae-rig/render/FrameCache.h) / [FrameCache.cpp](file:///D:/ae-rig/render/FrameCache.cpp)，支持将当前动画逐帧离屏渲染并 LZ4 压缩写入 `%LOCALAPPDATA%\AeRig\PreRenderCache\`（可通过环境变量 `AE_RIG_CACHE_DIR` 覆盖）。
- 缓存绑定文档 64 位内容哈希 + 尺寸 + 帧率 + 时长 + 循环开关，编辑工程或改变规格后自动判定为「已过期」并退回实时渲染；支持 AE MFR 多线程无锁只读读取、1/2 等降分辨率双线性缩放、SmartFX 局部 ROI 输出，以及运动模糊子帧自动回退实时高精度渲染。
- 编辑器顶部工具栏新增「预渲染」，文档属性新增「预渲染缓存 (LZ4)」面板（状态提示、占用空间、`AE 优先使用预渲染缓存` 开关与 `清理缓存`），并支持后台预渲染进度条与中途取消；新增 `rig_frame_cache`（CTest **6/6 通过**）。
- 已知问题：第 9 阶段主干预渲染缓存能力已完整就绪；第 10 阶段（PNG 序列导出、骨骼 ↔ 图钉近似转换工具与最终稳定发布整理）待后续实现，最新版插件仍待安装到 AE 真机验证。

## 2026-12-06 — T8.2 AE SmartFX、32bpc 浮点渲染与降分辨率/ROI 自适应

- 扩展 AE 效果插件与离屏 D3D11 渲染管线，同步在 [RigPiPL.r](file:///D:/ae-rig/ae/RigPiPL.r) 与 [RigPlugin.cpp](file:///D:/ae-rig/ae/RigPlugin.cpp) 启用 `PF_OutFlag2_SUPPORTS_SMART_RENDER` 与 `PF_OutFlag2_FLOAT_COLOR_AWARE`（`0x48801400`），实现 `PF_Cmd_SMART_PRE_RENDER` 与 `PF_Cmd_SMART_RENDER`。
- 新增 32bpc 浮点（`PF_PixelFloat`）输出与兜底填色支持，并在 [OffscreenRenderer.cpp](file:///D:/ae-rig/render/OffscreenRenderer.cpp) 支持 AE 1/2、1/4 预览降分辨率缩放与 SmartFX 局部裁剪区域（ROI）视口偏移映射，保持蒙皮/旋转/普通图层与全分辨率 1:1 对齐。
- [ae_host_sim.cpp](file:///D:/ae-rig/tests/ae_host_sim.cpp) 新增 SmartFX 8/16/32bpc、1/2 降分辨率、ROI 切片偏移以及 4 线程并发 MFR 32bpc 模拟测试，全量测试通过。
- 已知问题：第 8 阶段核心与 AE 插件能力已完整落地；第 9 阶段（LZ4 预渲染磁盘缓存与性能）尚未实现；最新版插件仍待安装到真实 AE 并完成 8/16/32bpc 与降分辨率真机手测。

## 2026-12-05 — 绑骨后自动权重计算与一键自动权重按钮补全

- 修复在网格或权重模式下绑定骨骼后因未写入初始权重或「绑定并自动分配权重」被禁用而导致切换动画时图层不动的问题。
- 在「编辑网格」顶部工具条、「编辑权重」顶部工具条与网格属性面板三处均提供醒目的「**自动权重 (Auto)**」/「**按已绑骨骼自动权重 (Auto)**」按钮，并让「绑定并自动分配权重」在未 `Shift` 选骨时自动读取当前网格已绑骨骼。
- 在结束「绑定骨骼 (Bind)」（点击切换按钮、右键、`Esc`、切换变换工具或切到 `Animate` 模式）时，若当前网格尚无任何顶点权重且已绑定骨骼，自动执行初始权重计算。

## 2026-12-05 — 解决 WARP Present 卡顿黑屏并新增 Spine 风格网格绑骨流程

- 通过运行日志定位到 D3D11 软件渲染（WARP）使用 `Present(0, 0)` 无上限空转帧率淹没桌面合成器导致偶发 5 秒 `Present` 卡死及显示重置黑屏（`phase=6` / `WM_DISPLAYCHANGE`），现改为 `Present(1, 0)` 并加入 ~60 Hz 帧率限速节流、精简密集顶点描边分段数。
- 为「编辑网格」模式顶部工具条直接新增 Spine 风格的「**绑定骨骼 (Bind)**」「**自动权重 (Auto)**」与「**编辑权重**」工作流，与「编辑权重」的绑骨模式共用统一逻辑：开启「绑定骨骼 (Bind)」后，可在视口或层级面板左键点选绑定/再次点击解绑、`Alt + 左键` 一键绑定含全部子孙骨骼、在空白处拖框批量绑定（`Shift + 框选` 切换解绑），已绑定骨骼在视口内按对应权重色彩高亮显示，右键或 `Esc` 一键完成绑骨。

## 2026-12-05 — 编辑器视口性能、网格选中高亮与骨骼多选交互优化

- 修复编辑网格/按住 `Shift`/`Alt` 时编辑器每帧深拷贝大尺寸图层像素以及同步 `fflush()` 日志导致的严重卡顿。
- 强化网格选中顶点视觉高亮（暗色外圈 + 亮黄环 + 亮洋红实心核）、框选过程青色实时预览圈以及顶部工具栏「已选 N 个顶点」计数提示。
- 修复移动/旋转/缩放工具下 `Alt + 左键` 被骨骼 Gizmo 拦截或误触发拖拽的问题（通过 `IsAltHeld`/`IsShiftHeld` 结合系统键状态稳定识别），确保 `Alt + 左键` 可直接选中骨骼及其全部子孙骨骼。
- 为骨骼与网格/权重顶点统一补全 `Shift` 反选逻辑：`Shift` 左键或 `Shift` 框选已选中的骨骼时取消选中、未选中时加入多选，支持 `Shift + Alt` 整枝反选。

## 2026-12-05 — T8.1 图钉飘动、图钉物理与时间线图钉关键帧行

- 核心模型与序列化升级至 `ARIG` v17（空文档 104 字节，向后兼容 v1–v16 与旧版 24 字节存档）：新增 `PinSwayParams`、`PinPhysicsParams` 与 `PinPhysicsClipCache` / `RigDocument::pinPhysicsCaches`。
- 新增无状态图钉自动飘动（支持单图钉与参考 AE AutoSway 的根→尖端渐进延迟波浪式「图钉链 AutoSway 飘动」，含轻柔长发/飘带/短发/裙摆/旗帜 5 套一键预设与一键清除）与 60 Hz 固定步长图钉物理模拟（支持绑定骨骼的混合驱动惯性、风力/重力、3 圈预热循环首尾闭合，编辑器 Animate 播放自动实时预览、「应用并关闭」时随骨骼物理自动烘焙为只读缓存供 AE 多帧乱序渲染）。
- 属性面板新增位置/弯曲图钉的「图钉自动飘动」（含图钉链 AutoSway 控制）与「图钉物理」开关和参数滑块；修复 Animate 下操作图钉属性面板后悬空引用导致的崩溃；时间线摄影表（Dope Sheet）新增 `[图钉] <名称>` 通道行，支持直接点击 `◆` 打帧、点击菱形跳转时间以及右键删帧。
- 已知问题：AE 32bpc 浮点输出与 SmartFX 深入评估（第 8 阶段后续卡）及 LZ4 预渲染磁盘缓存（第 9 阶段）待后续迭代；最新插件仍待安装到 AE 并完成真机手测。

## 2026-12-05 — T7.2 编辑器图钉交互、固定/重叠刷与图钉关键帧动画

- 新增图钉关键帧轨道（`AnimationClip::pinTracks`，`ARIG` v16，向后兼容 v1–v15）与三角面重叠深度排序（`SortMeshTrianglesByOverlap()`），AE 离屏渲染与编辑器视口均按时间求值图钉并按重叠深度绘制。
- 新增 `editor/PinCommands.cpp` 与 `SelectionKind::Pin`，支持图钉增删改、一键重置姿态、骨骼绑定、固定区域刷（Starch）、重叠层次刷（Overlap）与图钉关键帧（全部支持撤销/重做）。
- 编辑器网格属性新增「编辑图钉 (Pin)」，视口工具栏支持位置/弯曲/固定三类图钉放置、拖拽与笔刷涂抹；Animate 下可在视口直接拖动位置/弯曲图钉实时变形并自动 K 帧，也可在属性面板 `◆` 打帧/删帧。
- 已知问题：图钉飘动与图钉物理、以及将图钉关键帧直接绘制进时间线摄影表/曲线行（目前可在图钉属性面板打帧/删帧与自动 K 帧）可在后续迭代或第 8 阶段按需补全；第 7 阶段主干功能已就绪，下一步可推进第 8 阶段（骨骼与图钉混用深化、AE SmartFX/32bpc 评估）与第 9 阶段（预渲染缓存）。

## 2026-12-05 — T7.1 核心图钉数据模型与 2D ARAP 稀疏求解器

- 引入 `Eigen 3.4.0`（commit `3147391d946bb4b6c68edd901f2add6ac1f31f8c`，来源 `https://gitlab.com/libeigen/eigen.git`，MPL-2.0 许可）至 `external/eigen/`。
- 扩展核心 `Pin` 与 `Mesh` 数据模型（支持位置 Position、弯曲 Bend、固定 Starch 三类图钉以及逐顶点刚度 `vertexStiffness` 与前后重叠深度 `vertexOverlapDepth`），序列化升级至 `ARIG` v15（空文档保持 100 字节，向后兼容 v1–v14 与旧版 24 字节存档）。
- 新增 `core/ArapDeformer.h/.cpp`：实现预分解的 2D ARAP 稀疏求解器及统一变形入口 `DeformMesh()`，并将 `render/OffscreenRenderer.cpp` 与 `editor/EditorApp.cpp` 接入该管线；新增 `tests/core_arap.cpp`（6 组测试用例）。
- 已知问题：T7.1 交付核心算法、序列化与渲染管线底座，编辑器视口中的图钉放置/拖拽交互、固定涂抹、重叠深度渲染与图钉动画关键帧将在 T7.2/T7.3 实现。

## 2026-12-05 — T6.3 物理参数关键帧、全局参数、重置与约束排序

- 新增全局物理参数（惯性、强度、阻尼、质量、风力、重力、混合度）及单约束「全局」继承开关，可在文档属性或骨骼物理面板底部统一调节并立即作用于所有勾选继承的骨骼。
- 在 Animate 模式下支持为单骨骼或全局物理的 7 项参数打关键帧（支持「自动 K 帧」、`◆` 打帧与右键删帧），并新增「重置物理 (Reset) ◆」与「全局重置 (Reset) ◆」用于在切镜头或瞬移帧清空速度与偏移。
- 层级面板新增「约束顺序」（Setup 下可用 `↑`/`↓` 调整 IK 与物理约束的先后顺序），核心预模拟与求值流水线严格按该顺序交错计算；序列化升级至 `ARIG` v14（兼容 v1–v13 与早期 24 字节存档）。
- 已知问题：物理参数关键帧目前通过属性面板 `◆` 按钮编辑，暂未接入时间线摄影表/曲线视图的通道行（第 6 阶段后续可按需扩展）；第 6 阶段核心规划功能已齐备，下一步按规划进入第 7 阶段（图钉与 ARAP 变形），最新插件仍待安装到 AE 并完成真机手测。

## 2026-12-05 — T6.2 物理参数面板与骨链预设

- 新增 `editor/PhysicsPresets.h` 与 `editor/PhysicsCommands.cpp`（`SetPhysicsConstraint`、`ApplyPhysicsChainPreset`），提供 10 套骨链物理预设（长发、短发、刘海、马尾、裙摆、披风、耳饰、尾巴、胸部、绳子），支持根部到尖端参数自动渐变并整批一步撤销。
- 属性面板在选中已挂载物理的骨骼时展开「骨骼物理」面板，可调节启用开关、作用通道（位移 X/Y、旋转、缩放 X、斜切 X）、惯性、强度、阻尼、质量、风力、重力、速度限制、角度限制与混合度，支持单个预设套用与实时预览刷新；层级面板新增「一键应用骨链预设…」入口。
- 已知问题：物理参数关键帧、全局风/重力共享、重置关键帧及与 IK 等约束的排序留待第 6 阶段后续任务卡实现；尚未重新安装到本机 AE 插件目录与完成 AE 真机手测。

## 2026-12-05 — 批量添加骨骼物理

- 「给所选骨骼添加物理」会为 Setup 中所有缺少物理约束的选中骨骼添加约束，整批操作可一步撤销。

## 2026-12-05 — Delete 删除所选关键帧

- 时间线获得焦点时，Delete 按当前视图删除选中关键帧。摄影表删除该骨骼在该时刻的各通道关键帧，曲线编辑器只删除选中的通道点。多选删除共用一步撤销。

## 2026-12-05 — 骨骼物理实时预览

- Animate 中拖动父骨骼或 IK 目标时，按固定时间步推进物理。未缓存的动画可直接实时播放，拖动时间线与「应用并关闭」按需自动准备可乱序读取的结果。
- 物理使用经过 IK 的姿态作为输入，偏移也在 IK 后应用。ARIG v13 保留旧约束设置并丢弃 v12 的旧物理缓存，应用工程时自动重新生成。

## 2026-12-05 — 默认画布改为透明

- 新建 Rig 画布默认透明。编辑器以棋盘格显示透明区域，AE 输出透明 Alpha。
- 已保存的背景色随工程读取。可在层级面板选中文档，再点属性中的「画布设为透明」清除当前背景。

## 2026-12-05 — T6.1 骨骼物理与预模拟

- 新增每骨骼的惯性、弹簧、阻尼和混合模型。基础约束默认使用旋转响应。按动画段预模拟时会沿父子关系传递运动，循环段预热后闭合首尾。
- 层级面板新增「骨骼物理」入口，可添加默认约束、对当前动画预模拟并播放预览。骨骼、关键帧或飘动变化时，受影响的缓存失效。参数面板、预设与参数动画留给后续任务卡。
- ARIG v12 保存约束和只读变换缓存，可读取 v1–v11 及旧颜色记录。AE 按渲染时间插值读取缓存，支持跳帧和 MFR 的独立取帧。

## 2026-12-05 — 修正骨骼摆角的关节弯曲

- 摆角模式按各段骨长与幅度曲线分配局部弯曲。各关节可先后弯曲，保持骨长，细分骨链时总摆幅有上限。「弯曲强度」控制弧度，原有延迟、相位和烘焙继续使用同一求值器。

## 2026-12-05 — 增加骨节轨迹飘动

- 参考 AutoSway 公开说明中的点位摆幅、轨迹圆度与逐点错时，为骨骼加入「骨节轨迹」。根和末端可各自固定，骨骼沿各点轨迹变换，继续通过原有权重蒙皮。
- 新建约束及预设默认使用轨迹模式。旧约束载入时沿用「骨骼摆角」，可在属性里选择模式。ARIG v11 增加模式、末端摆幅和圆度，兼容旧存档。
- 烘焙写入轨迹实际使用的局部变换通道，可撤销。自动测试覆盖椭圆回程、根末端固定、乱序 AE 渲染、烘焙以及旧格式迁移。

## 2026-12-05 — 修正飘动传递与蒙皮弯曲

- 飘动按相邻骨节目标摆角的差值弯曲，避免父子骨骼重复叠加同一方向的转角。每节延迟控制波峰的传递时间，起始相位整体移动波形，首尾相位差仍可单独调节。
- 新图层自动绑定时生成带轮廓和内部顶点的细分矩形网格。已有四点网格可手动点「细分并重新绑定」，并可一步撤销。
- `ARIG` v10 保存新增调节项，仍支持 v1–v9。旧约束保留原有首尾相位差，每节延迟与起始相位初始为零。

## 2026-12-05 — T5.2 自动飘动编辑与烘焙

- 在 Setup 选中单根骨骼或连续骨链后，可在层级面板添加飘动。提供长发、刘海、裙摆、披风、旗帜、绳子、植物七个预设，以及方向反转和 Animate 实时调参。
- 按当前帧率把选中约束烘焙到所有动画段的旋转轨道，再关闭该约束。一次撤销可恢复原关键帧和实时控制。

## 2026-12-05 — 限定自动绑定范围

- 在 Setup 中同时选中图层和至少一根骨骼后，才能点击「绑定并自动分配权重」。图层属性、网格属性和视口权重工具栏使用同一选择范围。
- 按住 Shift 在层级面板追加选择。按钮只重算当前图层对所选骨骼的权重，图层缺少网格时自动创建矩形网格，整个操作可一步撤销。

## 2026-12-05 — T5.1 自动飘动核心

- 骨骼链可按正弦波与种子噪声计算局部转角，叠加在关键帧和工作姿态上，再求解 IK。支持根到尖端的幅度与相位变化、端点固定、混合和循环周期对齐。
- AE 无动画段的文档也能随时间驱动飘动。新存档使用 `ARIG` v9，仍可读取 v1–v8 和 24 字节的早期存档。
- Release 构建成功，CTest **5/5 通过**。飘动编辑界面、预设和烘焙计划在 T5.2 实现。

## 2026-12-05 — T4.3 AE 时间轴同步播放（第 4 阶段开发完成）

- `core/RigDocument.h` 新增 `activeAnimationIndex` 与 `loopAnimation` 持久化当前播放动画段与循环状态，序列化升级至 `ARIG` v8（向后兼容 v1..v7 与旧版 24 字节记录）。
- `ae/RigPlugin.cpp` 与 `ae/RigPiPL.r` 同步启用 `PF_OutFlag_NON_PARAM_VARY`（`0x02000014`，经 `static_assert` 锁定），使 AE 按时间轴逐帧重新渲染动画而不是缓存成单帧；打开编辑器时自动读取并锁定跟随 **AE 合成帧率（FPS）、图层时间线总长度与当前时间指示器位置**（时间线栏显示 `AE同步: XX.XXfps | XX.XXs (N帧)`，独立程序仍可手动调节），渲染时传入 `in_data->current_time / in_data->time_scale` 驱动 `render/OffscreenRenderer` 按时间采样动画并蒙皮出图。
- `tests/ae_host_sim.cpp` 新增多帧 AE 动画播放校验（第 0 帧与第 15 帧蒙皮图层随骨骼关键帧同步位移）；Release 完整测试 **5/5 通过**，独立核心测试 **1/1 通过**，`RigStandalone` 实机冒烟通过。

## 2026-12-05 — T4.2 Blender 风格曲线编辑器（Graph Editor）与空格键播放/暂停

- 修复轻按 **`Space`（空格键）** 即可直接播放/暂停动画，同时保留「按住空格+左键拖动」平移视口互不冲突。
- `editor/EditorSession` 新增原子 2D 关键帧编辑命令 `EditBoneKeyframe2D`。
- `editor/EditorApp` 在时间线面板新增 **Blender 风格曲线编辑器（`摄影表` | `曲线编辑器` 切换）**：红 X / 绿 Y / 蓝旋转 F-Curve 通道过滤、中键平移与滚轮分轴缩放、可 2D 拖拽关键帧、Blender 黄色贝塞尔手柄实时雕刻曲线、以及 `贝塞尔 / 线性 / 阶梯` 与 `缓入缓出 / 缓出 / 缓入 / 回弹` 一键预设。
- Release 完整测试 **5/5 通过**，独立核心测试 **1/1 通过**，`RigStandalone` 实机冒烟通过。

## 2026-12-05 — T4.1 多段动画、摄影表时间线、播放/循环、自动 K 帧与洋葱皮

- `core/PoseEvaluator` 新增 `EvaluateDocumentPoseAtTime()` 与 `EvaluateDocumentSkinningAtTime()`，接入 `AnimationSampler` 按当前时间实时采样动画并叠加 IK 与蒙皮。
- `editor/EditorSession` 新增全套可撤销动画段与关键帧命令（新建/重命名/删动画段、单通道与整骨骼打帧、拖动改时间、曲线设置、删帧）。
- `editor/EditorApp` 实现完整摄影表时间线（帧标尺擦洗、播放/暂停/循环、红灯「自动K帧」、`K` 快捷打帧、菱形关键帧左右拖拽改时间与右键删除），并在视口新增前后帧红/蓝骨架洋葱皮残影。
- Release 完整测试 **5/5 通过**，独立核心测试 **1/1 通过**，`RigStandalone` 实机冒烟通过。

## 2026-12-05 — T3.4 实时蒙皮渲染（编辑器 + AE 渲染器 1:1 对齐）与 Spine 风格 IK 约束拖拽

- `core/` 新增 `IkConstraint`、`BonePose` 与统一姿态求值模块 `core/PoseEvaluator.h/.cpp`（绑定姿态 + Animate 工作姿态 + 多 IK 约束 `mix` 混合），序列化升级至 `ARIG` v5（向后兼容 v1/v2/v3/v4 与旧版 24 字节记录）。
- `render/OffscreenRenderer.cpp` 新增 D3D11 动态蒙皮三角形渲染管线：绑定网格的图层在 AE 中按 `EvaluateDocumentSkinning` + `SkinMesh` 实时变形出图，与编辑器视口 1:1 对齐。
- `editor/EditorSession` 与 `editor/EditorApp` 接入实时纹理三角形蒙皮绘制、Animate 模式骨骼姿态调整与「重置姿态」、以及 Spine 风格 IK 工作流（骨骼属性一键「创建 2 骨 IK 约束」、视口洋红/黄色十字目标直接拖拽实时弯曲、正向/反向弯曲切换与混合度滑块，全部可撤销）。
- Release 完整测试 **5/5 通过**，独立核心测试 **1/1 通过**，`RigStandalone` 实机冒烟通过；第 3 阶段（骨骼、网格、权重、实时蒙皮与 IK）开发完成。

## 2026-12-05 — T3.3 Spine 风格权重绑定：自动权重、权重笔刷与饼图/热力图可视化

- 新增纯核心模块 `core/WeightPaint.h/.cpp`：实现按骨骼线段距离的自动权重（每顶点最多 4 骨自动归一化）、4 种权重笔刷模式（叠加 / 减去 / 替换 / 平滑，支持柔和衰减）以及基于三角邻接的全网格权重平滑。
- `editor/EditorSession` 新增全套可撤销权重命令：`AutoWeightMesh`、`SetMeshVertexWeights`（整笔拖拽合并为单步撤销）、`SmoothMeshWeights`、`UnbindBoneFromMesh`。
- `editor/EditorApp` 接入 Spine 风格 Weights 工作流：图层属性栏一键进入「编辑权重」，网格属性栏支持 12 色绑定骨骼列表、点选骨骼绑定（Bind）、自动权重与平滑；视口支持 **Spine 多骨彩色饼图（Vertex Pie Charts）** 与 **单骨热力图** 切换、实时笔刷光圈、`[`/`]` 调笔刷大小及右键骨骼快切。
- 新增 `tests/core_weight_paint.cpp` 与 `EditorSession` 权重命令测试；Release 完整测试 **5/5 通过**，独立核心测试 **1/1 通过**，`RigStandalone` 实机冒烟通过。

## 2026-12-05 — T3.2 补强：Spine 风格网格编辑工作流（Edit Mesh）与本地/父级/世界三轴切换

- 视口工具栏新增显眼的 Spine 风格坐标轴三态切换按钮：`坐标轴: 本地 | 父级 | 世界`（Local / Parent / World），移动/旋转/缩放操控轴实时跟随切换。
- 网格编辑工作流全面对齐 Spine 的 Edit Mesh 方案：
  - `Mesh` 新增 `hullVertexCount` 区分外轮廓（Hull）与内部点，序列化升级至 `ARIG` v4（向后兼容 v1/v2/v3 与旧版 24 字节记录）；手动编辑重剖分时严格保留闭合外轮廓约束边，不再填平凹形区域。
  - 图层属性面板直接提供 `☑ 网格 (Mesh)` 勾选框与「编辑网格」按钮；进入编辑模式后视口弹出 Spine 风格子工具栏：`修改 (拖动点)`、`创建 (点边/加点)`、`删除 (点顶点)`、`追踪轮廓 (Trace)`、`重置矩形 (Reset)`、`完成编辑`。
  - 线框视觉区分外轮廓（橙色）与内部网格边（青绿色），「创建」模式下悬停外轮廓边黄色高亮，点击即在边上插入轮廓顶点。
- Release 完整测试 **5/5 通过**，独立核心测试 **1/1 通过**，`RigStandalone` 实机冒烟通过。

## 2026-12-05 — T3.2 透明通道自动生成网格（CDT 三角剖分）与视口顶点编辑

- 引入 [artem-ogre/CDT](https://github.com/artem-ogre/CDT)（commit `2a67cbd`，MPL-2.0，纯头文件）并 vendor 到 `external/cdt/`（版本记录在 `external/cdt/VERSION.txt`）。
- `core/RigDocument.h` 的 `Mesh` 新增 `layerId` 字段，序列化升级至 `ARIG` v3（保持对 `ARIG` v1/v2 和旧版 24 字节颜色记录的向后兼容）；新增 `core/MeshGenerator` 实现从图像透明通道提取外轮廓、生成内部网格点、CDT 约束三角剖分与手动重剖分。
- `editor/EditorSession` 与 `editor/EditorApp` 接入网格生成、变形模式切换、视口线框绘制，以及手动增删/拖动顶点（左键拖动、`Shift+左键` 加点、右键删点，全部可撤销）。
- 新增 `tests/core_mesh.cpp` 与 `EditorSession` 网格命令测试；Release 完整测试 **5/5 通过**，独立核心测试 **1/1 通过**。

## 2026-12-05 — T3.1 补强：Spine 风格骨骼操控轴（移动/旋转/缩放 Gizmo）与中文输入法快捷键修复

- 视口新增选中骨骼的 Spine 风格交互操控轴与「坐标：局部 / 世界」切换：移动轴（红 X / 绿 Y 单轴箭头 + 中心 XY 自由方块）、旋转环（圆环 + 手柄 + 实时角度读数）、缩放轴（SX / SY 单轴手柄 + 中心等比缩放 + 实时读数）。
- 修复开启中文输入法（如微软拼音）时字母快捷键被拦截成 `VK_PROCESSKEY` 导致失效的问题：改由 Win32 硬件扫描码兜底识别物理按键，在非文本输入状态下全部快捷键稳定响应。
- Release 完整测试 **5/5 通过**，`RigStandalone` 实机冒烟通过。

## 2026-12-05 — T3.1 视口骨骼绘制、创建/变换工具与父子层级编辑

- `editor/EditorSession` 新增全套可撤销骨骼命令：`CreateBone`、`RenameBone`、`SetBoneTransform`、`SetBoneLength`、`ReparentBone`（防环路且保持世界姿态不变）与 `DeleteBone`（子骨骼自动挂回父级并清理引用）。
- `editor/EditorApp.cpp` 实现 Spine 风格骨骼可视化（渐细菱形骨骼 + 关节圆点 + 父子连线 + 悬停/选中高亮）及视口直接拖拽工具：`V` 选择、`N` 创建骨骼、`W` 移动、`E` 旋转、`R` 缩放、`Delete` 删除；属性面板开放骨骼全部变换与父级切换。
- `tests/editor_session.cpp` 新增骨骼命令与换父级世界坐标不变性单元测试；Release 完整测试 **5/5 通过**，`RigStandalone` 实机冒烟通过。

## 2026-12-05 — T2.5 修复：改用 AE 官方非扁平 Sequence Data + MFR 扁平化接口

- 修复在真机 AE 2026 中点「应用并关闭」后画面仍显示默认橙色的问题：AE 在 `PF_Cmd_USER_CHANGED_PARAM` 中不会接收被 `PF_RESIZE_HANDLE` 移动后的 `out_data->sequence_data`。
- `ae/RigPlugin.cpp` 与 `ae/RigPiPL.r` 改为遵循 AE SDK 官方 `PathMaster` 模式：启用 `PF_OutFlag_SEQUENCE_DATA_NEEDS_FLATTENING` + `PF_OutFlag2_SUPPORTS_GET_FLATTENED_SEQUENCE_DATA`（与 PiPL 通过 `static_assert` 对齐），内存态持有固定大小非扁平句柄原地更新文档，通过 `PF_Cmd_GET_FLATTENED_SEQUENCE_DATA` / `PF_Cmd_SEQUENCE_FLATTEN` / `PF_Cmd_SEQUENCE_RESETUP` 在 UI 线程、MFR 渲染线程和工程文件之间同步变长 `ARIG` v2 数据。
- 更新 `tests/ae_host_sim.cpp` 完整覆盖扁平化/解包生命周期，Release 完整测试 **5/5 通过**。

## 2026-12-05 — T2.5 AE 完整文档序列化（ARIG v2）与多图层 D3D11 渲染对齐

- `render/OffscreenRenderer` 新增 `RenderDocumentToRgba()`：支持透明混合、按底到顶顺序、精确画布像素坐标与不透明度绘制多图层文档，内置 MFR 线程安全的有上限 D3D11 纹理缓存，确保 AE 出图与编辑器视口显示一致。
- `ae/RigPlugin.cpp` 将 Sequence Data 从固定 24 字节升级为变长 `ARIG` v2 完整文档序列化（通过 `PF_RESIZE_HANDLE` 动态扩容），自动无损迁移旧版 24 字节 v0/v1 与 `ARIG` v1 工程，并加入 MFR 线程安全的反序列化文档缓存。
- `tests/ae_host_sim.cpp` 新增多图层渲染像素校验（位置/遮挡/隐藏层）、`ARIG` v2 保存重开往返与旧版 24 字节迁移测试；Release 完整测试 **5/5 通过**。
- 第 2 阶段（T2.1–T2.5）开发完成，待负责人更新插件并在 AE 2026 中验收后进入第 3 阶段（骨骼与绑定）。

## 2026-12-05 — T2.4 修复：点击图层显隐复选框崩溃与大纹理复用优化

- 修复 `editor/EditorApp.cpp` 在层级面板遍历 `doc.layers` 及属性面板渲染期间直接提交命令，导致 `DocumentHistory` 扩容后原 `doc`/`layer` 引用悬空（use-after-free）引发崩溃的问题：层级面板改为遍历结束后延迟提交命令，属性面板提前拷贝标量字段。
- 优化 `SyncLayerTextures()`：仅显隐/位置/不透明度变化导致快照深拷贝时，通过像素内容哈希复用已有 D3D11 纹理，不再重复上传 4K 大图。
- Release 完整测试 **5/5 通过**，`RigStandalone` 实机冒烟通过。

## 2026-12-05 — T2.4 修复：16 位 PSD 解析失败与二次导入崩溃

- 修复 `external/psd_sdk/Psd/PsdParseLayerMaskSection.cpp` 解析 16/32 位 PSD（`Lr16`/`Lr32` 块）时传递 `sectionOffset=0, sectionLength=0` 导致读取错位与后续释放触发堆损坏的问题，并对 `Layer` 数组增加零初始化兜底。
- `core/PsdImport.cpp` 改为 `psd::NativeFile` 流式按需读取，降低 200MB~2GB 大 PSD 的内存占用，并在提取通道前校验 `fileOffset`。
- 新增 16 位多图层 PSD 自动化回归测试；实测 `F:\fate\1.psd`（含连续二次导入）、`2.psd`、`3.psd`、`4.psd`、`26.psd` 全部正常解析，Release 完整测试 **5/5 通过**、核心独立测试 **1/1 通过**。

## 2026-12-05 — T2.4 PSD 多图层导入与重新导入更新

- 引入 [MolecularMatters/psd_sdk](https://github.com/MolecularMatters/psd_sdk)（commit `bfa1173`，2-clause BSD License）并 vendor 到 `external/psd_sdk/`（版本与来源记录在 `external/psd_sdk/VERSION.txt`，离线可编译）。
- 新增 `core/PsdImport`：支持 8/16/32 位 RGB 与灰度 PSD 解析，完整保留图层顺序、精确像素位置、UTF-16 中文图层名、以及文件夹继承可见性与不透明度。
- `editor/EditorSession` 新增原子可撤销的 `ImportPsdLayers` 命令：支持首次导入全部图层，以及「重新导入 PSD」按图层名更新图像像素并保留已调位置/显隐/不透明度/顺序。
- 编辑器菜单与工具栏新增「导入 PSD」（`Ctrl+Shift+I`）与「重新导入 PSD」入口。
- 新增 `tests/core_psd.cpp` 真实多图层 PSD 往返测试及 `EditorSession` 重新导入测试；Release 完整测试 **5/5 通过**，独立核心测试 **1/1 通过**。
- 已知问题：暂不支持 CMYK/特殊混合模式/剪贴蒙版；AE 侧完整文档序列化与渲染器多图层对齐将在 T2.5 完成。

## 2026-12-05 — T2.3 核心图像图层模型、PNG 导入与视口 D3D11 纹理渲染

- `core/` 新增 `ImageLayer` 数据模型，序列化格式升级至 `ARIG` v2（完整保存图像图层并校验像素字节数，保持对 `ARIG` v1 和旧版 24 字节颜色记录的向后兼容）；新增 `core/ImageImport` PNG 解码器（支持中文路径）。
- `editor/EditorSession` 新增图层选中及全部可撤销命令（导入、删除、可见性、位置、不透明度、调序）。
- 编辑器新增「导入 PNG」（`Ctrl+I` / 工具栏按钮）、层级面板图层显隐列表、属性面板图层编辑，以及视口 D3D11 纹理缓存与实时图层绘制；`RigStandalone.exe` 内置示例图层方便直接预览。
- Release 完整测试 **5/5 通过**，独立核心测试 **1/1 通过**，`RigStandalone` 实机冒烟通过。
- 已知问题：PSD 多图层导入将在 T2.4 实现；AE 侧完整文档持久化与渲染对齐将在 T2.5 实现。

## 2026-12-05 — T2.2 2D 画布视口相机（平移/缩放/复位、网格与棋盘格背景）

- 新增纯 C++ `editor/ViewportCamera`，提供画布/视口坐标变换、适应画布、100% 复位、平移、以鼠标为中心的缩放（5%–3200%）与自适应网格步长计算。
- 升级编辑器视口面板：支持中键或 `空格 + 左键` 拖动平移、滚轮缩放、`F` 适应画布、`0` 复位 100%、`Ctrl++/-` 缩放；绘制自适应坐标网格、透明棋盘格、画布边框、中心准星与尺寸标注，底部状态栏实时显示缩放比例与鼠标画布坐标。
- `tests/editor_session.cpp` 新增 `ViewportCamera` 单元测试；Release 完整测试 **5/5 通过**，`RigStandalone` 实机冒烟通过。
- 已知问题：图层贴图渲染与 PNG/PSD 导入将在 T2.3 / T2.4 接入。

## 2026-12-05 — T2.1 停靠式编辑器主框架、命令撤销/重做与独立测试程序

- 新增 `editor/EditorSession`：将编辑器接入 `core/` 的 `RigDocument` 与 `DocumentHistory`，统一管理撤销/重做、Setup/Animate 模式、选中项和面板显隐。
- 升级 `editor/EditorApp` 为 Dear ImGui Docking 停靠式主框架：顶部菜单栏、工具栏、默认四面板布局（视口 / 层级 / 属性 / 时间线）、支持重置布局与窗口最大化，接入 `Ctrl+Z` / `Ctrl+Y` / `Ctrl+Shift+Z` / `Tab` / `Ctrl+Enter` / `Esc` 快捷键。
- `ae/RigPlugin.cpp` 切换至 `RunDocumentEditor()`，自动传入当前 AE 图层宽高作为画布尺寸。
- 新增不依赖 AE 的独立编辑器测试程序 `tools/standalone/`（编译产物 `build/bin/RigStandalone.exe`，内置示例骨骼/网格/动画便于直接预览）。
- 新增 `tests/editor_session.cpp` 单元测试；Release 完整测试 **5/5 通过**，核心独立测试 **1/1 通过**。
- 已知问题：视口平移/缩放与网格背景将在 T2.2 实现；AE 完整文档持久化将在 T2.5 接入。

## 2026-12-05 — T1.6 核心撤销与重做

- 新增 `DocumentHistory`。文档命令先编辑草稿，提交后可撤销或重做。失败、取消和异常保留原文档及历史。
- 历史使用快照，重做直接恢复结果。撤销后提交新编辑会清除旧重做分支，默认保留 64 步。
- 第 1 阶段核心库任务全部完成。Release 完整测试 4/4 通过，核心套件 40 个用例、1063 条断言通过。验收范围记入 [进度记录](PROGRESS.md)。

## 2026-12-05 — T1.5 核心文档序列化与迁移

- 新增带版本号的 `ARIG` v1 字节格式，完整读写颜色、骨骼、网格、权重、图钉及带关键帧和曲线的动画。
- 核心读取器兼容旧的 24 字节颜色记录，保留旧 v1 的 RGBA，并按原规则将 v0 恢复为默认颜色。新增往返、迁移和损坏数据测试。
- Release 独立核心测试 1/1、完整测试 4/4 通过。核心测试共 33 个用例、912 条断言。

## 2026-12-05 — T1.4 动画采样

- 文档支持多段动画。骨骼可分别为平移、旋转、缩放和斜切添加关键帧，支持保持、线性和三次贝塞尔曲线。
- 采样器独立保存一段动画和绑定姿态，可在任意时间求值并直接生成骨骼局部姿态。支持循环播放和首尾钳制，保留关键帧中写入的多圈旋转。
- Release 独立核心测试 1/1、完整测试 4/4 通过。核心测试共 24 个用例、334 条断言。

## 2026-12-05 — T1.3 两骨与多骨链 IK 求解

- 两骨链支持解析求解及正反方向弯曲。多骨链采用 FABRIK，并在直链停滞时根据剩余骨段的可达距离构造姿态。
- 求解保留骨骼的平移、缩放和斜切，返回局部旋转、实际末端坐标和误差。不可达目标根据链的可达半径处理。
- 新增数值测试，用正向骨骼变换复核末端位置，并检查对其他骨骼及姿态字段的影响。
- Release 独立核心测试 1/1、完整测试 4/4 通过。核心测试共 17 个用例、238 条断言。

## 2026-12-05 — T1.2 骨骼世界变换与线性混合蒙皮

- 核心库支持按骨骼层级求解世界变换，并以绑定姿态和当前姿态计算网格蒙皮。新增数值测试覆盖多根骨架、乱序父子关系、四骨权重混合和无效数据。
- 引入 [GLM 1.0.3](https://github.com/g-truc/glm/releases/tag/1.0.3)（MIT 或 Happy Bunny License），源码与版本信息保存在 `external/glm`，可离线编译。
- Release 验证中，独立核心测试 1/1、完整测试 4/4 通过。核心测试共 10 个用例、106 条断言。

## 2026-12-05 — T1.1 核心数据模型与测试

- 新增独立的 `aerig_core` 目标，定义文档 v1、骨骼层级、网格、三角形索引、顶点权重和图钉。
- AE 读写原有的 24 字节 Sequence Data v1。假宿主测试对比第 0 阶段的字节布局，并检查保存和重开后的颜色。
- 引入 [doctest v2.5.3](https://github.com/doctest/doctest/releases/tag/v2.5.3)（MIT），测试文档默认值和复制后的数据独立性。使用 `AE_RIG_BUILD_PLUGIN=OFF` 可在没有 AE SDK 的环境下单独编译和运行核心测试。
- Release 验证使用 VS 2026 的 MSVC 和 Ninja。独立核心构建 1/1、完整构建 4/4 通过。

## 2026-12-05 — T0.6 D3D11 离屏渲染 + 多帧渲染（MFR）

### 做了什么

- **渲染改成 D3D11 离屏渲染**（新模块 `render/`，不依赖 AE SDK）：
  - `render/OffscreenRenderer.cpp`：进程级 D3D11 设备（硬件优先，失败自动退回 WARP），
    把内嵌 PNG 画到离屏纹理（背景色 + 居中 50% 图案），再用 staging 纹理读回 RGBA8；
  - 线程安全：设备/纹理都在 **mutex 保护的进程级单例**里，满足 MFR 多线程同时渲染的要求
    （AGENTS.md：渲染路径不得有无锁的全局可变状态）；
  - 诊断：设环境变量 `AE_RIG_RENDER_LOG=1` 会写 `%TEMP%\ae_rig_render.log`（默认关闭，避免渲染 I/O）；
    显卡兼容问题可用 `AE_RIG_RENDER_WARP=1` 强制软件渲染。
- **内置测试 PNG**：`assets/test_pattern.png`（128×128，四周黑边、左半红、右半绿）→ 自动生成
  `ae/EmbeddedImage.h` 字节数组编进插件；新增第三方 `external/stb/stb_image.h`（v2.34，PNG 解码）。
- **插件 Render**：文档颜色做背景 + 中央 50% 内嵌 PNG；写入 8bpc / 16bpc 输出；
  D3D11 失败时兜底纯色填充（不让 AE 报错）。
- **多帧渲染（MFR）**：
  - GlobalSetup 增加 `PF_OutFlag2_SUPPORTS_THREADED_RENDERING`，PiPL 的 Global_OutFlags_2 同步为 0x48000000；
  - MFR 下渲染时 `in_data->sequence_data` 是 NULL，Render 改用 `PF_EffectSequenceDataSuite`
    读取只读的文档数据（这是 AE 文档明确要求的做法）。
- **测试更新**（`tests/ae_host_sim.cpp`）：
  - 渲染检查改为「背景色 + 图案」采样：8bpc/16bpc 背景色、图案左半红、右半绿；
  - 新增「声明支持 MFR」标志检查；改色/未知版本/应用后/重开工程等检查同步更新。

### 验证结果（AI 在真机 AE 2026 中操作）

- **AE 里显示图片**：打开工程/合成，画面显示「文档颜色背景 + 中央红/绿测试图案」，
  AE 正常响应、无弹窗。
- **渲染输出视频无崩溃**：
  - 新建合成 + 纯色层 + Rig 效果（保证磁盘缓存未命中），加入渲染队列用 H.264 输出；
  - 渲染状态 **DONE**，生成 3 秒 1280×720 MP4；
  - 把渲染出的 MP4 重新导入 AE 打开：画面确实是「背景色 + 红/绿图案」的画面；
  - 渲染过程中插件渲染被 **两个不同的渲染线程**（tid 不同）调用，确认 MFR 多线程生效；
  - D3D11 硬件设备初始化成功，输出采样 `bg=(242,107,31) left=(255,0,0) right=(0,255,0)` 正确。
- `ctest --test-dir build -C Release` → **3/3 通过**。
- 插件已安装，AE 已正常关闭。

### 已知问题 / 说明

- **AE 自带的「带有 Alpha 的 TIFF 序列」输出模板在本机会卡住/报错**：用**不带本插件**的普通合成
  做对照实验也失败，确认是 AE 环境/模板问题，与本插件无关（所以视频验证改用 H.264 MP4）。
- 编辑器默认 WARP、渲染默认硬件 D3D11；如果个别显卡上渲染异常，可设 `AE_RIG_RENDER_WARP=1` 排查。
- 仍只支持 8/16 bpc（经典效果）；SmartFX / 32 bpc 按规划放到后续阶段（AGENTS 的长期要求）。

## 2026-12-05 — T0.5 Sequence Data 持久化验证（保存/重开、复制图层互不影响）

### 做了什么

- **真机端到端验证**（AI 操控电脑在真实 AE 2026 中完成）：
  - 把纯色层复制一份（`comp.layer(1).duplicate()`），给其中一层应用蓝色、另一层保持默认橙色；
  - 保存工程 → 退出 AE → 重新打开工程；
  - 结果：两层颜色都**原样保留**（蓝 / 橙），且**互不影响**（隐藏上层能看到下层还是原来的颜色）。
- 代码补强：新增旧版本数据升级入口 `UpgradeDocumentIfNeeded()`（在 `PF_Cmd_SEQUENCE_RESETUP` 里调用）：
  - 当前版本 1 的数据直接通过；
  - 未来版本（更大版本号）不改动数据，读取时安全回退默认值，避免破坏用户工程；
  - 更老版本（版本 0/无版本号）写成当前版本默认文档，并留好逐级迁移的代码位置。
- 离线回归测试新增：
  - 「文档能导出为字节流」→ 新宿主读回字节 → RESETUP → RENDER 输出保存的颜色（模拟保存/重开工程）；
  - 「旧版本数据（version 0）RESETUP 后被升级到当前版本 1」；
  - 重开工程用的句柄也会正确释放（无泄漏）。

### 验证结果

- `ctest --test-dir build -C Release` → **3/3 通过**（`rig_host_sim` 现共 48 项检查全部 PASS）。
- 真机 AE 验证结论：**保存、重开 AE 后颜色还在；复制图层后两份互不影响**（T0.5 验收点满足）。
- 插件已重新安装。

### 已知问题 / 后续事项

- 复制**整个合成**、跨工程复制粘贴图层还没单独验证（AE 的序列数据复制机制和单层复制相同，后续阶段再补测）。
- 颜色显示与选择器数值仍有 AE 色彩管理带来的差异（与 T0.4 相同的已知问题）。

## 2026-12-05 — T0.4 补完：真机 AE 端到端验证通过（修 3 个真机问题）

由 AI 直接操控电脑在真实 After Effects 2026 里完成了完整验证（打开工程/合成、点按钮开编辑器、
在编辑器里选颜色、应用并关闭、检查 AE 是否存活与画面是否变色），过程中发现并修复了 3 个问题：

### 问题 1：PiPL 版本号与代码版本号不一致 → AE「效果版本不匹配」弹窗

- 现象：应用 Rig 效果时 AE 弹出「效果 Rig 具有不匹配的版本。代码版本为 0.2，PiPL 版本为 1.1」，
  这个模态弹窗会卡住脚本和后续操作。
- 修复：新增 `ae/RigVersion.h` 作为版本号唯一来源；`ae/RigPiPL.r` 用其中的 `RIG_PIPL_VERSION_NUMBER`，
  代码用 `RIG_*_VERSION` 经 `PF_VERSION` 编码；`RigPlugin.cpp` 里加 `static_assert` 保证两者一致
  （忘同步会直接编译失败）。PiPL 生成时把 `.r` 所在目录加入 cl 预处理 include 路径。

### 问题 2：PiPL 的 Global_OutFlags_2 与代码不一致 → AE「全局出点标记不匹配」弹窗

- 现象：修完版本号后，AE 又弹「效果 Rig 具有全局出点标记 2 不匹配。代码标记为 40000000，PiPL 标记为 0」。
- 原因：代码在 GlobalSetup 设置了 `PF_OutFlag2_STRINGS_ARE_UTF8`（0x40000000），但 PiPL 里 Global_OutFlags_2 写的是 0。
- 修复：`ae/RigPiPL.r` 的 `AE_Effect_Global_OutFlags_2` 改为 0x40000000，并注释说明必须与代码一致。

### 问题 3：编辑器在 AE 里用硬件 D3D11 会死锁（卡在 Present）

- 现象：编辑器窗口打开后很快「未响应」，日志看门狗显示 `phase=6`（卡在 `Present`），AE 最终被 Windows 结束。
- 定位：`%TEMP%\ae_rig_editor.log` 记录到卡在 Present；独立运行编辑器则完全正常。
  换 `Present(0,0)` 仍卡；最终确认是 **AE 进程（OpenGL 界面 + 主线程被模态阻塞）里硬件 D3D11 呈现的死锁**。
- 修复：编辑器默认改用 **WARP（软件 D3D11）渲染**——界面很简单，WARP 完全够用（实测 6000+ 帧无卡顿）；
  想实验硬件渲染可设环境变量 `AE_RIG_EDITOR_HW=1`（可能仍会卡，仅用于排查）。
- 同时改进：日志在创建窗口前就打开（能记录使用哪种驱动）；关闭/失败路径正确关闭日志。

### 验证结果（AI 在本机真实 AE 中操作）

- 自动流程：启动 AE → 打开测试工程 → 打开合成 → 打开「效果控件」→ 点「打开编辑器」→
  编辑器窗口显示并连续渲染数千帧 → 在颜色板里点选颜色 → 点「应用并关闭」→
  AE 仍然存活、合成画面**立即变成所选颜色**。
- 连续做了 3 轮（绿、蓝、红），每轮都：编辑器不卡、AE 不退出、画面立刻变色；
  其中也覆盖了负责人报告的「点一下没反应、再改一次又未响应」场景。
- `ctest --test-dir build -C Release` → **3/3 通过**。

### 已知问题

- **画面颜色与选择器颜色略有差异**：AE 的色彩管理会把插件写入的像素按工作空间解释后再显示；
  T0.4 只要求「应用后马上变色」，精确颜色回显留到后续（core/render 阶段统一处理色彩空间）。
- 编辑器仍为模态：打开期间 AE 主窗口会显示「未响应」，关闭后恢复（E3D 同样如此）。
- 编辑器默认 WARP 是权宜方案；后续如果需要更复杂的编辑器画面，再研究硬件 D3D11 呈现的替代方案
  （例如离屏渲染 + GDI 呈现，或 DXGI flip 模型）。

## 2026-12-05 — T0.3 修复：编辑器改到独立线程运行（解决在 AE 里点几下后卡死）

### 问题

负责人在 AE 里打开编辑器后：点一下颜色板没反应、要多点几下才行；再次编辑时窗口又「未响应」，
AE 最终被 Windows 判定“停止交互”并结束。

### 诊断（来自 `%TEMP%\ae_rig_editor.log`）

日志显示卡死发生在一次 `WM_LBUTTONDOWN` 之后：渲染帧数停在 105 不再增加，
最后记录的消息是 `WM_NCHITTEST`；Windows 事件日志同时出现 AfterFX 的 Application Hang。

### 修复

1. **编辑器改到独立线程运行**（关键改动）：`RunColorEditor()` 现在创建一个工作线程，
   由它创建窗口 / D3D11 / ImGui 并跑消息循环；AE 的主线程只负责阻塞等待，不再参与编辑器循环。
   这样编辑器完全不受 AE 主线程状态（消息队列、GPU 上下文、可能持有的锁）影响。
2. 增加**阶段日志**：写 `%TEMP%\ae_rig_editor.log` 时记录当前阶段
   （消息分发 / ImGui NewFrame / DrawUI / Render / Present），看门狗报告卡住时会写明 phase，
   下次若再出问题可以直接定位到具体一步。
3. 用 `AttachThreadInput` 把编辑器窗口强制切到前台并给焦点，解决“第一下点击被系统吃掉”的问题。
4. 保留之前的所有修改：只处理自己窗口消息、按 Esc 退出、关闭窗口不留 `WM_QUIT`。

### 验证结果

- 编译通过；`ctest --test-dir build -C Release` → **3/3 通过**。
- 本机用真实鼠标对编辑器做了多次点击 + 拖动压测：窗口响应正常、正常退出（约 3000 帧无卡住）。
- 插件已重新安装。待负责人在 AE 中复测。

### 如果还卡住

把 `C:\Users\laer2\AppData\Local\Temp\ae_rig_editor.log` 发来即可，日志里的 `phase=` 会指出卡在哪一步
（1=消息分发，2~5=ImGui 渲染阶段，6=D3D11 Present）。

## 2026-12-05 — T0.4 「应用并关闭」写回颜色、版本号 +1、AE 立即重渲染

### 做了什么

- `ae/RigPlugin.cpp`：
  - 新增 `StoreDocument()`：把文档写回 Sequence Data；
  - 用户点「应用并关闭」时：把编辑器里选的颜色写进文档 → 隐藏版本号参数 +1 →
    给版本号参数打 `PF_ChangeFlag_CHANGED_VALUE` → 同时设 `PF_OutFlag_FORCE_RERENDER`，
    让 AE 丢掉旧缓存、马上重新渲染这一层；
  - 点「取消」：不写任何数据，画面不变。
- `editor/`：自动化测试用字段（`autoCloseAsApply` / `autoCloseColor`），
  让离线测试可以模拟“应用并关闭”并指定选中的颜色；插件新增对应测试环境变量
  （`AE_RIG_EDITOR_AUTOCLOSE_APPLY`、`AE_RIG_EDITOR_AUTOCLOSE_COLOR`，正常使用不设置）。
- `tests/ae_host_sim.cpp`：新增 T0.4 路径测试：
  - 点「应用并关闭」返回成功；
  - 编辑器颜色被写回文档；
  - 隐藏版本号 7 → 8；
  - 版本号参数被标记为已改变；
  - 返回了 `PF_OutFlag_FORCE_RERENDER`；
  - 之后的 RENDER 输出新颜色。

### 验证结果

- 编译通过；`ctest --test-dir build -C Release` → **3/3 通过**；
  `rig_host_sim` 共 39 项检查全部 PASS（含新增的 T0.4 6 项）。
- 插件已重新安装到 AE（`Plug-ins\Rig\Rig.aex`）。
- 待负责人手动确认：选个新颜色 → 应用并关闭 → 纯色层**马上**变成该颜色。

### 已知问题 / 后续事项

- 颜色是直接写进图层像素的（8/16bpc）；AE 显示时若开了色彩管理，肉眼颜色可能与选择器略有差异，属正常。
- 缓存里旧帧的清理依赖 AE 的 FORCE_RERENDER；如果个别情况发现画面没立刻更新，
  拖一下时间线或按空格刷新即可（请反馈）。

## 2026-12-05 — T0.3 修复：点颜色板后编辑器窗口「未响应」

### 问题

负责人打开编辑器后点一下颜色选择器，窗口变成「未响应」。

### 原因（高度怀疑）

编辑器的消息循环用了 `PeekMessage(..., nullptr, ...)`，会把**AE 自己窗口的消息**
也在插件还没返回时一起分发掉。AE 处于“被插件阻塞”的状态，这些消息的处理函数被重入，
很可能在 AE 内部死锁，于是整个线程（包括我们的窗口）都不再处理消息，表现为未响应。
单独运行编辑器测试时没有 AE 的消息，所以复现不了。

### 修复

- `editor/EditorApp.cpp`：消息循环改成 `PeekMessage(&msg, hwnd_, ...)`，**只处理我们自己窗口的消息**，
  不再碰 AE 的窗口消息（插件返回后由 AE 自己处理）。
- 增加“按 Esc 取消/关闭”的保险：万一界面异常，用户也能退出，不会卡死在窗口里。
- 增加诊断日志与看门狗：每次打开编辑器写入 `%TEMP%\ae_rig_editor.log`（很小），
  记录窗口创建、消息（除高频消息）、渲染帧数；如果 UI 线程超过 5 秒没响应，
  看门狗会记录最后处理的消息号，方便下次定位。

### 验证结果

- 编译通过；`ctest --test-dir build -C Release` → **3/3 通过**；
  日志确认编辑器窗口能正常创建、渲染（数百帧）并关闭。
- 插件已重新安装到 AE，待负责人复测：点颜色板是否还会未响应。

### 已知问题

- 如果仍然未响应，请把 `C:\Users\laer2\AppData\Local\Temp\ae_rig_editor.log` 发给 AI，
  里面会记录最后一次处理的消息号和卡住的时长。

## 2026-12-05 — T0.3 修复：点「应用并关闭」后 AE 直接退出

### 问题

负责人点编辑器的「应用并关闭」后，After Effects 进程直接消失（不是崩溃弹窗，而是整个 AE 退出）。

### 原因

`editor/EditorApp.cpp` 在窗口销毁（`WM_DESTROY`）时调用了 `PostQuitMessage(0)`。
因为编辑器窗口是在 **AE 的 UI 线程**里创建的，这个 `WM_QUIT` 被投递进了 AE 自己的消息队列；
插件返回后 AE 的消息循环收到 `WM_QUIT`，就按正常退出流程关掉了（所以看起来像“AE 没了”）。
单独运行编辑器测试时进程本来就要退出，所以这个问题在离线测试里没暴露。

### 修复

- `editor/EditorApp.cpp`：`WM_DESTROY` 里不再调用 `PostQuitMessage`，退出完全由编辑器自己的
  `closeRequested_` 标志控制；并加注释说明原因，防止以后改回去。
- 新增回归测试（在 `tests/ae_host_sim.cpp` 里）：模拟点击「打开编辑器」→ 窗口打开（自动关闭）→
  检查调用返回后**宿主线程消息队列里没有残留 WM_QUIT**。这个断言在旧代码上会失败。
- 给插件增加测试专用钩子：环境变量 `AE_RIG_EDITOR_AUTOCLOSE_MS=<毫秒>` 可让编辑器窗口自动关闭
  （正常使用不会设置）。

### 验证结果

- 编译通过；`ctest --test-dir build -C Release` → **3/3 通过**，其中 `rig_host_sim` 新增的检查：
  - 按钮点击 `USER_CHANGED_PARAM` 返回成功；
  - 编辑器窗口确实打开过（耗时 ≥0.7 秒）；
  - 关闭后没有残留 `WM_QUIT`。
- 插件已重新安装到 AE，待负责人再测一次「打开编辑器 → 应用并关闭 / 取消」，确认 AE 不再退出。

## 2026-12-05 — T0.3 模态编辑器窗口（Win32 + D3D11 + Dear ImGui）

### 做了什么

- 新增 `editor/` 模块（不包含任何 AE SDK 头文件，可被以后的独立编辑器和插件共用）：
  - `EditorApp.h/.cpp`：Win32 窗口 + D3D11 设备/交换链 + Dear ImGui，打开一个**模态**窗口；
  - 界面：颜色选择器（含色相条、透明度、RGBA 数值）+「应用并关闭」「取消」按钮；
  - 支持中文显示（自动加载微软雅黑等系统字体，失败则退回默认字体）。
- 新增第三方依赖 Dear ImGui（docking 分支，1.93.2 WIP），vendor 到 `external/imgui/`：
  只保留 core + Win32/DX11 backend，版本与 commit 记录在 `external/imgui/VERSION.txt`。
- 插件接入：`ae/RigPlugin.cpp` 在「打开编辑器」按钮的 `PF_Cmd_USER_CHANGED_PARAM` 里调用
  `RunColorEditor()`，用文档颜色作为初始值，窗口关闭后 AE 才继续（和 E3D 的 Scene Setup 一样是模态）。
  打开失败时把错误写进 AE 的提示信息，不会让 AE 崩溃。
- 新增测试 `tests/editor_smoke.cpp`：真的打开一次编辑器窗口（D3D11 + ImGui），自动关闭，
  检查窗口/设备创建成功并至少渲染过一帧。
- CMake：新增 `external/imgui`（透明静态库 `imgui`）和 `editor`（静态库 `aerig_editor`）目标，
  插件链接 `aerig_editor`；插件体积从约 147 KB 变为约 835 KB（含 ImGui 与编辑器代码）。

### 验证结果

- 编译通过；`ctest --test-dir build -C Release` → **3/3 通过**（插件冒烟、假宿主、编辑器窗口）。
- 编辑器窗口在本机实际打开并截图确认：中文标题/说明正常、颜色选择器正常、两个按钮可见；
  窗口自动关闭后进程正常退出（`RigEditorSmoke 8000` 退出码 0）。
- 插件依赖检查：只依赖系统 DLL（d3d11、D3DCOMPILER_47、IMM32、USER32、GDI32、KERNEL32、SHELL32），
  仍然使用静态 CRT，不需要额外运行库。
- 真实 AE 26.2.1 中确认插件重新加载成功（Plugin Loading.log 显示加载无报错）。
- 待负责人手动确认：在 AE 里点「打开编辑器」按钮能弹出窗口；点「取消」画面不变。

### 已知问题 / 后续事项

- **T0.3 阶段「应用并关闭」还不会改颜色**：它只是关闭窗口；把颜色写回文档、版本号 +1、
  请求 AE 重渲染是 T0.4。
- 编辑器窗口打开期间 AE 会表现为“卡住”，这是模态窗口的正常行为（和 E3D Scene Setup 一样），
  关闭窗口后恢复。
- 窗口用 D3D11 硬件渲染；如果显卡驱动异常会退回 WARP 软件渲染，再失败则弹错误提示。
- 本机下载 ImGui 时原本配置的 git 代理 127.0.0.1:7890 没启动，已改用直连下载；以后如果再升级 ImGui 需要注意这点。

## 2026-12-05 — T0.2 效果面板按钮、隐藏版本号、按文档颜色渲染

### 做了什么

- 效果面板新增「打开编辑器」按钮（AE 按钮参数，带 SUPERVISE；点击回调已接好，T0.3 才会真正开窗口）。
- 新增隐藏的版本号参数（`PF_PUI_INVISIBLE` 滑块，默认 0），放在工程里但不显示在效果控件面板，
  关闭编辑器时 +1 用来让 AE 重渲染（T0.4 使用）。
- 新增 Rig 文档数据（`ae/RigDocument.h`，纯 C++、带版本号），存进 Sequence Data（随 AE 工程保存）：
  - 版本 1 的布局：`version, reserved0, rgba 颜色`；
  - 默认颜色：橙色 `(0.95, 0.42, 0.12, 1.0)`；
  - 读取时校验版本号，不认识的版本安全回退默认值，不崩溃。
- 渲染改为「用文档里的颜色填满输出」，8bpc / 16bpc 都支持。
- 参数名/按钮名改为 UTF-8 中文（GlobalSetup 设置 `PF_OutFlag2_STRINGS_ARE_UTF8`）。
- 新增离线「假宿主」测试 `tests/ae_host_sim.cpp`：加载 Rig.aex，自己伪造 AE 的调用环境，
  验证参数表、Sequence Data、8/16bpc 渲染颜色、改色后渲染跟着变、未知版本回退、句柄释放。

### 验证结果

- 编译通过；CTest 2/2 通过。
- 假宿主测试 30 项全部 PASS：
  - 参数总数 3（输入层 + 按钮 + 版本号）；按钮名字「打开编辑器」且带 SUPERVISE；
  - 版本号滑块隐藏（PF_PUI_INVISIBLE）且默认 0；
  - 文档版本 1，Sequence Data 创建/接管/释放正常（无句柄泄漏）；
  - 8bpc 输出 (242,107,31,255)、16bpc 输出 (31130,13763,3932,32768)；
  - 把文档颜色改成纯红后渲染输出纯红；版本号改成 999 时回退默认橙色且不报错。
- 真实 AE 26.2.1 中已确认：效果可以添加，参数列表中能看到「打开编辑器」按钮和隐藏版本号参数。
  自动截图/渲染验证脚本在 AE 2026 里不稳定（`-r` 命令行运行脚本时好时坏），
  所以最终以离线假宿主测试 + 手动验证为准。

### 已知问题 / 后续事项

- 点击「打开编辑器」按钮目前没有任何反应（T0.3 才打开窗口）。
- 关闭编辑器后写回颜色/版本号+1/请求重渲染是 T0.4。
- 效果控件面板里不应出现「版本号（内部使用）」，如果出现了请反馈。

## 2026-12-05 — T0.1 搭建仓库与 CMake，编译出可在 AE 中加载的效果插件

### 做了什么

- 新增完整 CMake 构建系统（C++20、仅 Windows x64、VS 2026 预设）：
  - `CMakeLists.txt`、`CMakePresets.json`；
  - `cmake/AeSdk.cmake`：定位 AE SDK、定位 MSVC 的 cl.exe、自动生成 PiPL 资源、插件目标公共设置。
- 新增最小可加载的效果插件 `ae/`：
  - 效果名称 `Rig`，分类 `Rig`，匹配名 `AERig`，入口 `EffectMain`；
  - 支持 8bpc / 16bpc（deep color aware），渲染为原样输出（占位，画面不变）；
  - 实现 AE 新版插件信息入口 `PluginDataEntryFunction2`；
  - PiPL 资源由官方 `PiPLtool.exe` 在配置阶段自动生成并嵌入 DLL。
- 新增不依赖 AE 的冒烟测试 `tests/`：检查 DLL 可加载、入口导出、PiPL 资源、名称/分类/匹配名/API 版本，
  由 CTest 运行。
- 新增安装脚本：`tools/install-plugin.cmd`、`tools/uninstall-plugin.cmd`（自动申请管理员权限，
  把插件装到 AE 的 Plug-ins\Rig 目录）。
- 更新文档：`docs/BUILD.md`（编译 / 测试 / 安装 / 排错，面向非程序员）、`docs/PROGRESS.md`、`AGENTS.md` 环境说明。

### 验证结果

- Release 编译通过，产物 `build/bin/Rig.aex`（约 145 KB，仅依赖 KERNEL32.dll，静态 CRT）。
- 冒烟测试 16 项全部通过：导出 `EffectMain` / `PluginDataEntryFunction2`，PiPL 资源 282 字节，
  名称 `Rig`、分类 `Rig`、匹配名 `AERig`、API 版本 13.29。
- 已在真实 After Effects 26.2.1 中自动验证：插件被 AE 识别并加载（Plugin Loading.log 无报错）；
  脚本新建合成 + 纯色层并添加 `AERig` 效果成功（`PASS name=Rig match=AERig`）。
- 负责人可再按 docs/BUILD.md 第 4 节亲眼确认「效果 → Rig → Rig」。

### 已知问题 / 后续事项

- T0.1 的效果是「空壳」：没有参数，渲染时原样输出，加在纯色层上画面不会变化，属预期。
- 效果暂不支持 32bpc（需要 SmartFX，计划在后续任务卡处理）。
- 若 AE 效果菜单里看不到 Rig，先看 `%APPDATA%\Adobe\After Effects\26.2\Plugin Loading.log`。
