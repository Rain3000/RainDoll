# 进度记录

当前状态、AE 手测清单和下一张任务卡见 [开发交接](HANDOFF.md)。下方保留各任务完成时的记录。

## 环境准备
- [x] Visual Studio 2026 / C++ 工具链
- [x] CMake（VS 自带）
- [x] Git
- [x] 项目目录与规则文件
- [x] After Effects SDK（已放入 external/ae_sdk/，Examples 模板可用）

## 第 0 阶段
- [x] T0.1 搭建仓库与 CMake，编译出效果插件并能在 AE 中加载（2026-12-05）
- [x] T0.2 打开编辑器按钮 + 隐藏版本号参数 + 输出文档颜色（2026-12-05）
- [x] T0.3 模态 ImGui 窗口（Win32 + D3D11，颜色选择器 + 应用并关闭/取消）（2026-12-05）
- [x] T0.4 应用并关闭后写回数据、版本号 +1、AE 立即重渲染（2026-12-05）
- [x] T0.5 Sequence Data 持久化：保存/重开、复制图层互不影响（2026-12-05）
- [x] T0.6 D3D11 离屏渲染 + 多帧渲染（2026-12-05）

## 第 1 阶段
- [x] T1.1 建立核心数据模型和 doctest 测试（2026-12-05）
- [x] T1.2 骨骼世界变换与线性混合蒙皮（2026-12-05）
- [x] T1.3 两骨与多骨链 IK 求解（2026-12-05）
- [x] T1.4 动画采样（2026-12-05）
- [x] T1.5 核心序列化 v1 与旧版本迁移框架（2026-12-05）
- [x] T1.6 命令系统（撤销/重做）骨架（2026-12-05）

## 第 2 阶段
- [x] T2.1 停靠式编辑器主框架、命令撤销/重做、快捷键与独立测试程序（2026-12-05）
- [x] T2.2 2D 画布视口相机（平移/缩放/复位、网格背景、画布边框）（2026-12-05）
- [x] T2.3 核心图像资源模型与 PNG 导入、视口纹理渲染（2026-12-05）
- [x] T2.4 PSD 导入（引入 psd_sdk，保留图层位置/顺序/可见性，支持重新导入）（2026-12-05）
- [x] T2.5 AE 序列化升级为完整核心文档 + 渲染器与编辑器显示对齐（2026-12-05，真机 AE 2026 验收通过）

## 第 3 阶段
- [x] T3.1 视口骨骼可视化、创建/选择/变换工具、父子关系调整与撤销重做（2026-12-05）
- [x] T3.2 图像网格生成（透明通道轮廓 + CDT 三角剖分）与顶点编辑（2026-12-05）
- [x] T3.3 自动权重、权重笔刷与权重热力图（2026-12-05）
- [x] T3.4 实时蒙皮渲染（编辑器 + AE 渲染器对齐）与 IK 约束拖拽（2026-12-05，第 3 阶段完成待真机验收）
- [x] 自动绑定仅使用同时选中的图层和骨骼，支持一步撤销（2026-12-05）

## 第 4 阶段
- [x] T4.1 多段动画管理、摄影表时间线、关键帧编辑、播放/循环、自动 K 帧与洋葱皮（2026-12-05）
- [x] T4.2 Blender 风格曲线编辑器（Graph Editor：F-Curve、贝塞尔手柄与插值模式）（2026-12-05）
- [x] T4.3 AE 时间轴播放同步（按 AE 合成帧率/图层时长/当前时间同步，2026-12-05，第 4 阶段完成待真机验收）

## 第 5 阶段
- [x] T5.1 自动飘动的数据模型、无状态求值、循环对齐和存档迁移（2026-12-05）
- [x] T5.2 自动飘动编辑界面、预设、烘焙和撤销烘焙（2026-12-05）

## 第 6 阶段
- [x] T6.1 骨骼物理核心、固定步长预模拟、只读缓存与基础入口（2026-12-05）
- [x] 实时拖拽、直接播放与自动跳帧/应用缓存（2026-12-05）
- [x] T6.2 参数面板与骨链预设（2026-12-05）
- [x] T6.3 物理参数关键帧、全局参数、重置与约束排序（2026-12-05）

## 第 7 阶段
- [x] T7.1 核心图钉数据模型、Eigen ARAP 稀疏求解器与变形管线集成（2026-12-05）
- [x] T7.2 编辑器图钉交互、弯曲/固定/重叠刷与动画关键帧（2026-12-05）

## 第 8 阶段
- [x] T8.1 图钉飘动、图钉物理与时间线图钉关键帧行（2026-12-05）
- [x] T8.2 AE SmartFX、32bpc 浮点渲染与降分辨率/ROI 自适应（2026-12-06）

## 第 9 阶段
- [x] T9.1 LZ4 预渲染磁盘帧缓存、过期检测与 AE 并发读缓存渲染（2026-12-06）
- [x] T9.2 AE 预合成图层导入（含图层效果）与一键刷新同步（已修复导入卡死，用户确认 AE 真机复测通过）
- [x] T9.3 AI 接入接口（回环 HTTP + MCP stdio，自动化、独立编辑器与真实 AE 基础 MCP 验收通过）

## 第 10 阶段
- [x] T10.1 PNG 序列导出（Release 回归通过）
- 已取消 T10.2 骨骼与图钉近似双向转换（按用户决定）
- [x] 发布前界面改版与确认图对照校准（Release 回归通过）
- [x] T10.3 崩溃与关键报错弹窗、紧急文档备份、诊断包导出与预留在线上报（Release 8/8 通过）
- [x] T10.4 崩溃备份一键恢复闭环 + 本地内置飞书默认上报配置（Release 8/8 通过）
- [x] T10.5 Windows 图形化一键安装程序 RainDollSetup.exe 与发布打包脚本（Release 9/9 通过）
- [x] T10.6 发布前二进制/依赖体检、AE 2026 加载验收与 v0.2.0 发布清单（Release 9/9 通过，第 10 阶段完成）

---

## T0.1 详情（2026-12-05）

### 做了什么

- 建立 CMake 构建系统（C++20 / 仅 Windows x64 / VS 2026 预设），
  用官方 `PiPLtool.exe` 在配置阶段自动生成 PiPL 资源并嵌入 DLL。
- 编译出最小可加载效果插件 `Rig.aex`：名称 `Rig`、分类 `Rig`、匹配名 `AERig`，
  渲染为原样输出（占位），支持 8bpc/16bpc。
- 增加不依赖 AE 的冒烟测试（16 项检查），接入 CTest。
- 增加一键安装/卸载脚本（自动申请管理员权限，装到 AE 的 `Plug-ins\Rig\`）。
- 文档：`docs/BUILD.md`（编译/测试/安装/排错）、`docs/CHANGELOG.md`。

### 关键文件

```
CMakeLists.txt / CMakePresets.json / cmake/AeSdk.cmake
ae/CMakeLists.txt / ae/RigPlugin.h / ae/RigPlugin.cpp
ae/RigStrings.h / ae/RigStrings.cpp / ae/RigPiPL.r
tests/CMakeLists.txt / tests/ae_plugin_smoke.cpp
tools/install-plugin.cmd / tools/install-plugin.ps1 / tools/uninstall-plugin.cmd
```

### 验证

- `cmake --preset vs2026-x64` + `cmake --build build --config Release` 成功。
- 产物：`build/bin/Rig.aex`（约 145 KB，仅依赖 KERNEL32.dll，静态 CRT，无 VC 运行库依赖）。
- `ctest --test-dir build -C Release` → 1/1 通过（16 项检查全 PASS）：
  DLL 可加载、`EffectMain`/`PluginDataEntryFunction2` 已导出、PiPL 资源存在（282 字节）、
  名称/分类/匹配名/入口/API 版本/Reserved Info 正确。
- **在真实 After Effects 26.2.1 中自动验证通过**（已安装到 AE 的 Plug-ins\Rig）：
  - AE 的 `Plugin Loading.log` 显示 `Rig.aex` 被识别并成功加载，无报错；
  - 用 AE 脚本新建合成 + 纯色层并调用 `addProperty("AERig")`，返回
    `PASS name=Rig match=AERig`（效果属性数 1，即只有隐含输入层），说明效果已注册、
    可以加到纯色层上，且没有崩溃；
  - 验证用的临时脚本已删除，没有留在系统里。
- 待负责人亲眼确认：AE 效果菜单出现「效果 → Rig → Rig」（步骤见 docs/BUILD.md 第 4 节）。

### 遇到的问题与处理

1. **无法写入 D:\ae-rig**：最初 DSH 会话沙箱只允许写默认工作区。
   已告知负责人，负责人把会话权限切换为完全访问后解决。
2. **SDK 工具头编译失败**：`AEFX_ChannelDepthTpl.h` 需要 `u_char`/`u_short`/`PF_TABLE_BITS` 等旧式定义，
   在 `WIN32_LEAN_AND_MEAN` 下这些 typedef 缺失。按官方 `Skeleton.h` 在 `RigPlugin.h` 中补齐后通过。
3. **`.aex` 输出到了 `build/ae/Release/` 而不是 `build/bin/`**：VS 生成器下 MODULE 库（DLL）
   的落盘位置还受 `LIBRARY_OUTPUT_DIRECTORY` 控制，需与 `RUNTIME_`/`ARCHIVE_` 一起设置。
4. **冒烟测试枚举资源编译失败**：`EnumResourceTypesW` 的回调类型是 `LPWSTR`（不是 `LPCWSTR`），签名必须完全一致。
5. **PiPL 预处理的输出编码**：PowerShell 重定向 `cl` 输出会写成 UTF-16 破坏内容；
   改为 `cl /P` 直接生成文件，再由 CMake 读取、去掉 `#line` 标记后写入 `.rc`。

### 已知问题

- 效果还没有参数（效果控件面板为空）——T0.2 再加。
- 暂不支持 32bpc（需要 SmartFX，后续任务卡处理）。
- 本机启动 AE 时会弹出「磁盘缓存文件夹空间不足」警告（点击确定即可继续），
  这是 AE 磁盘缓存设置/硬盘空间的问题，与本插件无关。
- AE 的 `-r` 命令行运行脚本在本机不稳定（会把脚本参数丢掉），自动验证最终改为
  先把 AE 启动好、再用 `-r` 发给已运行的实例完成。

### 下一步建议

- 负责人先按 `docs/BUILD.md` 安装并确认「效果 → Rig → Rig」可见；
- 确认后进入 T0.2（按钮 + 隐藏版本号 + 输出文档颜色），不要一次做多张卡。

---

## T0.2 详情（2026-12-05）

### 做了什么

- 效果面板新增「打开编辑器」按钮（带 SUPERVISE，点击会收到 PF_Cmd_USER_CHANGED_PARAM；真正的窗口在 T0.3）。
- 新增隐藏的版本号参数（`PF_PUI_INVISIBLE`，默认 0），不显示在效果控件面板，T0.4 关闭编辑器时 +1 触发重渲染。
- 新增文档数据 `ae/RigDocument.h`（纯 C++、带版本号、默认橙色），存进 Sequence Data：
  `PF_Cmd_SEQUENCE_SETUP` 创建，`SEQUENCE_RESETUP` 接管 AE 传回的数据，`SEQUENCE_SETDOWN` 释放。
- 渲染改为用文档颜色填满输出，支持 8bpc / 16bpc；版本号不认识时回退默认色。
- 参数名/按钮名使用 UTF-8 中文（`PF_OutFlag2_STRINGS_ARE_UTF8`）。

### 关键文件

```
ae/RigDocument.h        文档数据（版本号 + 颜色；以后搬进 core/）
ae/RigPlugin.h/.cpp     参数表、Sequence Data、渲染颜色
ae/RigStrings.h/.cpp    新增「打开编辑器」「版本号（内部使用）」字符串
tests/ae_host_sim.cpp   新的离线假宿主测试（不需要启动 AE）
tests/CMakeLists.txt    注册第二个测试
```

### 验证

- 编译通过；`ctest --test-dir build -C Release` → **2/2 通过**。
- 假宿主测试 `rig_host_sim` 30 项全 PASS：
  - GLOBAL_SETUP：版本、16bpc、UTF-8 标志；
  - PARAMS_SETUP：2 个参数（按钮 / 隐藏滑块），总数 3，按钮名「打开编辑器」，滑块 `PF_PUI_INVISIBLE`、默认 0；
  - SEQUENCE_SETUP/RESETUP/SETDOWN：创建 / 接管 / 释放，句柄无泄漏；
  - RENDER：8bpc 输出 (242,107,31,255)，16bpc 输出 (31130,13763,3932,32768)；
  - 改文档颜色为纯红后渲染纯红；文档版本改成 999 时回退默认橙色且不报错。
- 真实 AE 26.2.1 中确认：效果可添加，ExtendScript 能读到「打开编辑器」和「版本号（内部使用）」两个参数
  （前一次自动验证日志）。
- 待负责人手动确认：添加效果后纯色层变成默认橙色，效果控件里只有「打开编辑器」按钮。

### 遇到的问题与处理

1. **AE 2026 的脚本自动验证不稳定**：`AfterFX.exe -r script.jsx` 时好时坏（有时根本不执行），
   `comp.openInViewer()` 会让脚本挂起，`saveFrameToPng()` 在 AE 2026 里会抛异常。
   多次尝试后改为：把核心逻辑抽成「假宿主测试」（tests/ae_host_sim.cpp），离线验证参数/文档/渲染，
   不再依赖 AE 脚本，稳定性大幅提高。
2. **按钮/滑块宏依赖名为 in_data 的变量**：`PF_ADD_*` 宏内部展开用 `in_data`，
   参数写成 `/*in_data*/` 会编译失败；改为具名参数 `(void)in_data;`。
3. **中文字符串显示**：必须在 GlobalSetup 设置 `PF_OutFlag2_STRINGS_ARE_UTF8`，否则中文可能乱码。
4. **隐藏参数**：AE 没有专门的 `PF_ADD_HIDDEN`，用 `def.ui_flags = PF_PUI_INVISIBLE` 实现。

### 已知问题

- 点击按钮没有反应（T0.3 才打开编辑器窗口）。
- 渲染路径目前是「纯色填充」占位；T0.6 会换成 D3D11 离屏渲染。
- 真机 AE 自动化脚本不稳定，后续验证以「离线测试 + 手动验证」为主。

### 下一步建议

- 负责人先手动确认 T0.2：加效果后纯色层变橙色、效果控件有「打开编辑器」按钮、没有多出「版本号」滑块；
- 确认后进入 T0.3（点击按钮打开模态 ImGui 窗口 + 颜色选择器 + 应用并关闭/取消）。

---

## T0.3 详情（2026-12-05）

### 做了什么

- 新增 `editor/` 模块（**不包含 AE SDK 头文件**）：
  - `EditorApp.h`：`RunColorEditor()` 接口（初始颜色 → 用户选择），纯 C++；
  - `EditorApp.cpp`：Win32 窗口 + D3D11 设备/交换链 + Dear ImGui，模态消息循环；
  - 界面：颜色选择器（色相条 + 透明度 + RGB 数值）+「应用并关闭」「取消」；
  - 自动加载系统中文黑体（微软雅黑/黑体/宋体），中文显示正常；找不到字体则退回默认字体。
- 引入 Dear ImGui（docking 1.93.2 WIP，commit `5635ee0`）到 `external/imgui/`，只保留 core + Win32/DX11 backend。
- 插件接入：按钮点击（`PF_Cmd_USER_CHANGED_PARAM`）→ 读取文档颜色 → 打开模态编辑器 →
  关闭后返回；窗口打开失败时给 AE 错误提示，不崩溃。T0.3 不写回数据（T0.4 做）。
- 新增 `tests/editor_smoke.cpp`：真实打开窗口、自动关闭、检查是否渲染成功。

### 关键文件

```
editor/EditorApp.h/.cpp     编辑器窗口（Win32 + D3D11 + ImGui）
editor/CMakeLists.txt       静态库 aerig_editor
external/imgui/             vendored Dear ImGui（含 VERSION.txt 记录版本）
ae/RigPlugin.cpp            按钮点击 -> RunColorEditor()
tests/editor_smoke.cpp      编辑器窗口冒烟测试
CMakeLists.txt / ae/CMakeLists.txt  接入新的库
```

### 验证

- `ctest --test-dir build -C Release` → **3/3 通过**：
  - rig_plugin_smoke（DLL/PiPL/入口）
  - rig_host_sim（参数、文档数据、8/16bpc 渲染）
  - rig_editor_smoke（真实打开编辑器窗口，渲染一帧后自动关闭）
- 编辑器窗口截图确认：中文标题和说明正常、颜色选择器正常、「应用并关闭」「取消」按钮可见。
- 插件依赖只含系统 DLL，静态 CRT，无额外运行库。
- 真实 AE 26.2.1：插件重新加载成功（Plugin Loading.log 无报错）。
- 待负责人手动确认：AE 里点按钮能弹出窗口；点「取消」画面不变；窗口打开时 AE 会“卡住”属正常模态行为。

### 遇到的问题与处理

1. **ImGui 下载**：本机 git 配置的代理 `127.0.0.1:7890` 没运行，克隆失败；改用直连（`-c http.proxy= -c https.proxy=`）成功。
2. **ImGui 1.93 去掉了 `IMGUI_DISABLE_OBSOLETE_FUNCTIONS` 下的中文 glyph range 接口**：一开始在 imgui 目标里定义了这个宏，
   导致 `GetGlyphRangesChineseSimplifiedCommon()` 不存在；去掉该宏后正常。
3. **`LoadCursorW(nullptr, IDC_ARROW)` 编译失败**：`IDC_ARROW` 是 LPSTR 宏，改用 `LoadCursorA`。
4. **窗口布局**：最初颜色选择器占满剩余空间，把底部按钮挤出窗口；改为先算好底部区域高度、
   颜色选择器放进固定高度的 Child 区域，并禁用滚动条。
5. **AE 关闭时弹出的“警告”对话框没能通过自动点击关掉**：强制结束 AE 后，下次启动可能显示「崩溃修复选项」，
   点「继续」即可。
6. **（已修复）点「应用并关闭」后 AE 直接退出**：窗口 `WM_DESTROY` 里调用了 `PostQuitMessage(0)`，
   把 `WM_QUIT` 留给了 AE 的消息队列，插件返回后 AE 就自己退出了。
   修复：去掉 `PostQuitMessage`；并新增回归测试「按钮点击后宿主队列不能残留 WM_QUIT」，
   该测试在修复前会失败。已重新安装插件，待负责人复测。
7. **（修复中）点颜色板后编辑器窗口「未响应」**：怀疑消息循环把 AE 自己窗口的消息也在插件返回前分发，
   导致 AE 内部重入死锁。已改为只处理我们窗口的消息（`PeekMessage(..., hwnd_, ...)`），
   并加 Esc 退出、`%TEMP%\ae_rig_editor.log` 诊断日志 + 5 秒看门狗。待负责人复测。

### 已知问题

- 「应用并关闭」在 T0.3 只是关闭窗口，**不改画面**（写回是 T0.4）。
- 编辑器窗口打开期间 AE 会暂停（模态），关闭后恢复。
- 编辑器目前只有颜色选择器，正式界面（骨骼/网格/时间线）是后续阶段。

### 下一步建议

- 负责人按 docs/BUILD.md 第 4 节验证：点「打开编辑器」弹窗、点「取消」画面不变；
- 确认后进入 T0.4：点「应用并关闭」后把颜色写回 Sequence Data、版本号 +1、请求 AE 重渲染。

---

## T0.4 详情（2026-12-05）

### 做了什么

- `ae/RigPlugin.cpp`：
  - 新增 `StoreDocument()`，把文档（版本号 + 颜色）写回 Sequence Data；
  - 点「应用并关闭」时：颜色写回文档 → 隐藏版本号参数 +1 →
    `params[RIG_VERSION]->uu.change_flags |= PF_ChangeFlag_CHANGED_VALUE` →
    `out_data->out_flags |= PF_OutFlag_FORCE_RERENDER`（双保险，让 AE 丢缓存立即重渲染）；
  - 点「取消」：不写任何数据，画面不变。
- `editor/EditorApp`: 增加仅测试用的自动关闭行为（cancelled / applied + 指定颜色），
  供离线测试模拟“应用并关闭”。
- 插件增加测试环境变量钩子（正常使用不设置）：
  `AE_RIG_EDITOR_AUTOCLOSE_MS`、`AE_RIG_EDITOR_AUTOCLOSE_APPLY`、`AE_RIG_EDITOR_AUTOCLOSE_COLOR`。
- `tests/ae_host_sim.cpp` 新增 T0.4 路径 6 项检查。

### 验证

- 编译通过；`ctest --test-dir build -C Release` → **3/3 通过**。
- `rig_host_sim` 共 39 项检查全 PASS，其中 T0.4 相关：
  - 点「应用并关闭」返回成功；
  - 编辑器的绿色被写回文档；
  - 隐藏版本号 7 → 8；
  - 版本号参数带 `PF_ChangeFlag_CHANGED_VALUE`；
  - `out_flags` 带 `PF_OutFlag_FORCE_RERENDER`；
  - 之后的 RENDER 输出绿色 (0,255,0)。
- 插件已重新安装到 AE。待负责人手动确认：选新颜色 → 应用并关闭 → 纯色层马上变色。

### 遇到的问题与处理

1. 测试环境变量一开始用 `_putenv_s` 设置，但插件与测试程序各自静态链接 CRT，
   CRT 的环境变量副本不互通，导致自动关闭钩子没生效（测试卡在窗口）。
   改为插件用 Win32 `GetEnvironmentVariableA` 读取、测试用 `SetEnvironmentVariableA` 设置。

### 补充修复（2026-12-05，T0.3/T0.4 期间）

- 负责人反馈：在 AE 里点几下颜色板后编辑器「未响应」，Windows 结束 AE。
- 用日志定位：卡死发生在一次 WM_LBUTTONDOWN 之后，帧数停在 105；同时系统事件日志有 AfterFX Application Hang。
- 处理：
  1. 编辑器改为**独立线程**运行（AE 主线程只等待），彻底隔离 AE 主线程状态；
  2. 消息循环只处理自身窗口消息、按 Esc 退出、不残留 WM_QUIT（此前修复）；
  3. 增加阶段日志（`%TEMP%\ae_rig_editor.log` 里的 phase 字段）与 5 秒看门狗；
  4. 用 AttachThreadInput 强制窗口到前台并给焦点，修“第一下点击被吃掉”。
- 本机真实鼠标点击/拖动压测通过（3000+ 帧无卡住）；待负责人在 AE 里复测。
### 下一步建议

- 负责人按 docs/BUILD.md 第 4 节第 7 步验证「应用并关闭后马上变色」；
- 确认后进入 T0.5（Sequence Data 持久化：保存/重开 AE、复制图层互不影响）。

---

## 真机端到端验证（2026-12-05，AI 操控本机完成）

负责人反馈编辑器在 AE 里「点一下没反应、再改一次未响应」后，AI 直接操控电脑在真实 After Effects 2026 中
从头到尾验证并修复。

### 验证流程（全部自动化：启动/点击/选色/应用/截图/查日志）

1. 启动 AE，打开测试工程 `build\ae-auto\RigAuto.aep`（含纯色层 + Rig 效果）；
2. 打开合成、打开「效果控件」，点「打开编辑器」；
3. 编辑器窗口出现并连续渲染数千帧（无看门狗报警）；
4. 在颜色板里点选颜色（第一下就生效）；
5. 点「应用并关闭」→ AE 仍存活、纯色层立即变色；
6. 连续重复 3 轮（绿、蓝、红）全部通过。

### 过程中发现并修复的真机问题

1. **PiPL 版本号与代码不一致**：AE 弹「效果版本不匹配」（代码 0.2 vs PiPL 1.1），模态弹窗会卡住操作。
   修复：新增 `ae/RigVersion.h` 作为版本号唯一来源，`static_assert` 保证代码与 PiPL 一致。
2. **PiPL Global_OutFlags_2 不一致**：AE 弹「全局出点标记不匹配」（代码 0x40000000 vs PiPL 0）。
   修复：PiPL 里补上 UTF-8 标志。
3. **硬件 D3D11 Present 在 AE 进程里死锁**：看门狗日志显示 `phase=6`（卡在 Present），
   独立运行正常。修复：编辑器默认改用 WARP 软件渲染（实测 6000+ 帧流畅）；
   环境变量 `AE_RIG_EDITOR_HW=1` 可强制硬件（仅排查用）。

### 验证结论

- T0.4 验收点满足：**选颜色 → 应用并关闭 → 纯色层马上变色**，且 AE 不退出、编辑器不卡。
- `ctest` 3/3 通过。
- 已知：AE 色彩管理会让显示颜色与选择器数值略有差异（不影响「变色」验收，后续统一处理）。


---

## T0.5 详情（2026-12-05）

### 做了什么

- **真机验证**（AI 操控 AE 完成）：
  1. 打开测试工程，复制纯色层（两层各带 Rig 效果）；
  2. 给顶层应用蓝色，底层保持默认橙色；
  3. 隐藏顶层 → 画面仍是橙色（说明两层的数据确实独立）；
  4. 保存工程、退出 AE、重新打开工程 → 顶层仍是蓝色，底层仍是橙色（持久化成功）。
- 代码补强：
  - 新增 `UpgradeDocumentIfNeeded()`，在 `PF_Cmd_SEQUENCE_RESETUP` 里调用：
    版本相同直接通过；未来版本不改数据（读取时安全回退默认值）；更老版本写成当前默认文档，
    并留好逐级迁移位置（AGENTS.md 的“新版本必须能读旧版本”要求）。
- 离线测试新增（都在 `tests/ae_host_sim.cpp`）：
  - 保存/重开往返：导出文档字节 → 新宿主读回 → RESETUP → RENDER 输出保存的颜色；
  - 旧版本（version 0）数据 RESETUP 后升级到版本 1；
  - 重开工程的文档句柄正确释放（无泄漏）。

### 验证结果

- `ctest --test-dir build -C Release` → **3/3 通过**；`rig_host_sim` 共 48 项检查全部 PASS。
- 真机 AE：保存/重开颜色保留、复制图层互不影响（T0.5 验收点满足）。
- 插件已重新安装。

### 已知问题

- 复制整个合成、跨工程复制粘贴图层暂未单独验证（机制与单层复制相同，后续补）。
- AE 色彩管理导致的显示颜色差异仍然存在（已知，不影响持久化）。

### 下一步建议

- 进入 T0.6：效果内用 D3D11 离屏渲染一张内置 PNG 并输出；开启多帧渲染（MFR），
  验证 AE 渲染输出视频不崩溃。

---

## T0.6 详情（2026-12-05）

### 做了什么

- 新增 `render/` 模块（D3D11，不依赖 AE SDK）：
  - 进程级 D3D11 设备（硬件优先、失败退回 WARP）+ 离屏渲染目标 + staging 读回；
  - 线程安全：设备/纹理放在 **mutex 保护的进程级单例**里，符合「渲染路径不得有无锁的全局可变状态」；
  - `AE_RIG_RENDER_LOG=1` 写诊断日志，`AE_RIG_RENDER_WARP=1` 强制软件渲染。
- 新增内置测试 PNG：`assets/test_pattern.png` → `ae/EmbeddedImage.h`（128×128 黑边 + 左红右绿），
  并引入 `external/stb/stb_image.h` 做 PNG 解码。
- 插件 Render 改为：文档颜色背景 + 中央 50% 内嵌 PNG，输出 8/16bpc；D3D11 失败时兜底纯色。
- 开启多帧渲染（MFR）：
  - GlobalSetup 设置 `PF_OutFlag2_SUPPORTS_THREADED_RENDERING`，PiPL 的 Global_OutFlags_2 同步 0x48000000；
  - MFR 下渲染时 `in_data->sequence_data` 为 NULL → Render 改用 `PF_EffectSequenceDataSuite` 读只读文档数据。
- `tests/ae_host_sim.cpp`：渲染检查改为背景色 + 图案采样（8/16bpc），并新增 MFR 标志检查。

### 验证结果（AI 真机操作 AE 2026）

- AE 合成窗口：显示「背景色 + 中央红/绿图案」，插件渲染正常、AE 无弹窗。
- 渲染视频：新建合成（避开磁盘缓存）→ 渲染队列 → H.264 MP4：
  - 状态 **DONE**，生成 3 秒 1280×720 视频；
  - 把 MP4 重新导入 AE 打开，画面内容 = 背景色 + 红/绿图案；
  - 渲染日志显示插件渲染被 **两个不同线程**调用（MFR 生效），输出采样 `bg=(242,107,31) left=(255,0,0) right=(0,255,0)`。
- `ctest --test-dir build -C Release` → **3/3 通过**。

### 已知问题

- AE 自带的 TIFF 序列输出模板在本机会卡/报错（无插件对照同样失败）→ 与插件无关，验证改用 MP4。
- 32bpc / SmartFX 仍未实现（经典效果只支持 8/16bpc），按规划后续阶段做。
- 个别显卡如果 D3D11 渲染异常，可用 `AE_RIG_RENDER_WARP=1` 强制软件渲染排查。

### 下一步建议

- 第 0 阶段（T0.1~T0.6）全部完成 ✅。
- 已根据真机验收结果进入第 1 阶段。

---

## T1.1 详情（2026-12-05）

- `core/` 定义附有版本号的文档、骨骼层级、网格、顶点、每顶点最多四个骨骼权重及可绑定骨骼的图钉。
- AE 的 Sequence Data 沿用第 0 阶段的 24 字节 v1 格式，自动化测试逐字节比较保存结果，并验证重开后的背景色。
- 使用 VS 2026 的 MSVC 和 Ninja 构建 Release。独立核心构建 1/1 通过，doctest 3 个用例共 39 条断言通过。完整构建 4/4 通过，覆盖插件加载、假宿主、编辑器窗口和核心文档。
- 本卡的验收使用自动化测试。运行方法见 [编译与测试](BUILD.md)。

---

## T1.2 详情（2026-12-05）

- 层级求解按骨骼 ID 查找父级，支持任意存储顺序和多个根。世界变换由父级世界矩阵与骨骼局部矩阵相乘，支持平移、旋转、缩放和双轴斜切。
- 蒙皮使用姿态世界矩阵乘以绑定世界矩阵的逆，再按每顶点最多四个有效骨骼权重做归一化混合。没有有效权重的顶点使用原始坐标，仅图钉模式跳过骨骼变形。
- 独立核心构建 1/1、完整构建 4/4 通过。核心测试共 10 个用例、106 条断言，覆盖乱序层级、循环引用、四骨权重、绑定姿态、无效权重和不可逆的绑定矩阵。
- 本卡交付核心算法。运行 [核心库测试](BUILD.md#没有-ae-sdk-时单独测试核心库) 即可验证数值结果，骨骼操作界面按计划在后续任务接入。

---

## T1.3 详情（2026-12-05）

- 两骨链使用解析法，可选肘部弯曲方向。多骨链使用 FABRIK，在共线停滞时按剩余骨段的可达距离构造姿态。
- 求解结果仅更新链上骨骼的局部旋转。超出内外可达半径的目标在链根父级的坐标空间内钳制；末端误差在文档空间计算。
- 链上有子关节的骨骼需使用等幅缩放及相同的双轴斜切角；支持反射和任意可逆的外部父级变换。零长骨段和无效层级会拒绝求解。
- Release 独立核心构建 1/1、完整构建 4/4 通过。核心测试共 17 个用例、238 条断言。
- 运行 [核心库测试](BUILD.md#没有-ae-sdk-时单独测试核心库) 可验证两种弯曲方向、超出范围的目标、直链折叠、非均匀父级和无效输入。编辑器拖拽接入按项目计划安排在后续阶段。

---

## T1.4 详情（2026-12-05）

- 文档可包含多段动画，分别为骨骼的局部平移、旋转、缩放和双轴斜切保存关键帧。无关键帧的分量沿用绑定值，越过某分量的首尾关键帧时取对应端点。旋转按原始弧度插值，支持多圈转动。
- 插值支持保持、线性和三次贝塞尔。贝塞尔以横轴求解时间参数，再计算纵轴插值值，支持回弹曲线。
- 采样器创建时校验并复制选定动画段与绑定姿态。它可按任意顺序求值，支持循环和首尾钳制，输出可直接传给骨骼世界变换求解。
- Release 独立核心构建 1/1、完整构建 4/4 通过。核心测试共 24 个用例、334 条断言。复查方式见 [编译与测试](BUILD.md#没有-ae-sdk-时单独测试核心库)。
- T1.4 提供核心内存模型和采样能力。保存动画到 AE 工程所需的序列化由 T1.5 实施，编辑器时间线按后续阶段接入。

---

## T1.5 详情（2026-12-05）

- 核心文档使用带 `ARIG` 标记和版本号的小端字节流，覆盖模型中的颜色、骨骼、网格、权重、图钉、动画段及曲线。
- 核心读取器可以导入 24 字节旧颜色记录。旧 v1 保留颜色，v0 使用默认颜色。读取失败可区分未知版本和无法解析的数据，不返回半份文档。
- 数值测试覆盖逐字段往返、固定字节布局、旧版迁移、截断和异常计数。新格式的字段顺序和复查方法见 [编译与测试](BUILD.md)。
- Release 独立核心构建 1/1、完整构建 4/4 通过。核心测试共 33 个用例、912 条断言。
- AE 工程保存继续使用现有颜色记录。骨骼与动画的工程持久化将在编辑器与核心接入时使用这套格式。

---

## T1.6 详情（2026-12-05）

- 新增核心文档命令和历史。一个命令可以原子地修改多个文档字段，失败、取消或异常时丢弃草稿并保留撤销与重做历史。
- 撤销和重做恢复已提交的快照。撤销后成功执行新命令会清除旧的重做分支。历史默认保留 64 步，可按会话配置。
- 编辑器快捷键、菜单和拖拽交互按计划在第 2 阶段接入。

## 第 1 阶段验收（2026-12-05）

| 任务 | 验收覆盖 |
|---|---|
| T1.1 | 核心文档默认值、数据复制，以及旧 AE 颜色布局 |
| T1.2 | 父子骨骼世界变换、四骨权重混合和无效权重处理 |
| T1.3 | 两骨双向弯曲、多骨链和可达范围，使用正向变换复查末端 |
| T1.4 | 三种插值、随机跳帧、循环边界和多段动画 |
| T1.5 | 完整文档字节往返、旧版颜色迁移和损坏数据拒绝 |
| T1.6 | 多字段编辑、失败和异常回滚、重做分支与历史容量 |

VS 2026 Release 完整构建通过，CTest 4/4 通过。独立核心构建的 CTest 1/1 通过，核心套件共 40 个用例、1063 条断言。

运行 [核心库测试](BUILD.md#没有-ae-sdk-时单独测试核心库) 可以复查数值和数据行为。下一阶段按项目计划进入编辑器框架。

---

## T2.1 详情（2026-12-05）

### 做了什么

- 新增纯 C++ 编辑器会话层 `editor/EditorSession.h/.cpp`（不依赖 Win32/D3D11/ImGui/AE SDK）：
  - 接管 `core/` 的 `RigDocument` 与 `DocumentHistory`（撤销/重做），追踪未应用修改状态与文档代数；
  - 管理 Setup / Animate 模式切换、选中项（文档/骨骼/网格/动画，撤销导致目标消失时自动安全回退）以及面板显隐状态。
- 将 `editor/EditorApp.h/.cpp` 升级为 Dear ImGui Docking 停靠式主框架：
  - 新增 `RunDocumentEditor()` 接口（保留 `RunColorEditor()` 兼容旧测试）；
  - 顶部菜单栏（文件/编辑/视图，含「重置默认布局」与面板开关）、顶部工具栏（Setup / Animate 切换、撤销/重做按钮与提示、未应用状态标识、应用并关闭/取消）；
  - 默认四面板停靠布局：视口（Viewport）、层级（Hierarchy，递归骨骼树/网格/动画）、属性（Inspector，文档颜色编辑器走命令系统可撤销 + 骨骼/网格/动画属性查看）、时间线（Timeline 占位）；
  - 快捷键：`Ctrl+Z` 撤销、`Ctrl+Y` / `Ctrl+Shift+Z` 重做、`Tab` 切换 Setup/Animate、`Ctrl+Enter` 应用并关闭、`Esc` 取消；支持窗口最大化。
- `ae/RigPlugin.cpp` 改调 `RunDocumentEditor()` 并传入当前 AE 图层尺寸作为画布尺寸。
- 新增独立编辑器测试程序 `tools/standalone/`（产物 `build/bin/RigStandalone.exe`），不依赖 AE 即可直接打开带示例骨骼/网格/动画的完整编辑器界面。
- 新增 `tests/editor_session.cpp`（doctest），覆盖模式切换、背景色命令撤销/重做、重做分支清理、未保存状态与选中项自动清理。

### 验证

- Release 完整构建通过，产出 `build/bin/Rig.aex` 与 `build/bin/RigStandalone.exe`。
- `ctest --test-dir build -C Release` → **5/5 通过**（`rig_core_document`、`rig_plugin_smoke`、`rig_host_sim`、`rig_editor_smoke`、`rig_editor_session`）。
- 独立核心构建（`AE_RIG_BUILD_PLUGIN=OFF`）→ **1/1 通过**。
- 实机运行 `RigStandalone.exe --autoclose` 正常创建 1296×839 窗口、WARP 稳定渲染 387 帧并退出码 0。

### 已知问题

- 视口目前为静态画布预览框，平移/缩放/棋盘格与坐标系在 T2.2 实现。
- AE 工程保存仍沿用 24 字节颜色记录，完整核心文档序列化将在 T2.5 接入。
- 本次尚未覆盖安装到 AE 的 `Plug-ins\Rig\` 目录（需要 UAC 权限）；负责人可先运行 `RigStandalone.exe` 体验界面，或双击 `tools\install-plugin.cmd` 更新 AE 插件。

---

## T2.2 详情（2026-12-05）

### 做了什么

- 新增纯 C++ 2D 视口相机 `editor/ViewportCamera.h/.cpp`（不依赖 ImGui/Win32/AE SDK）：
  - 确立画布坐标系：左上角 `(0, 0)` 到 `(canvasWidth, canvasHeight)`，与 AE 图层及 PSD 像素坐标一致；
  - 支持画布/视口双向坐标变换、自适应居中缩放（`FitCanvas`）、100% 复位、屏幕位移平移、以任意锚点（鼠标指针）为中心的缩放（范围 5%–3200%）以及按缩放自动分级的网格步长计算。
- 升级 `editor/EditorApp.cpp` 的视口面板：
  - 交互：中键拖动或 `空格 + 左键` 拖动平移（手型光标）、滚轮以鼠标为中心缩放、`F` 适应画布、`0` / `Ctrl+0` 复位 100%、`Ctrl++` / `Ctrl+-` 缩放；
  - 视觉：自适应网格 + 原点 X/Y 轴、画布区域透明棋盘格（仅绘制可见交集，不卡顿）、文档背景色填充、画布边框、中心十字准星与尺寸标注；
  - 视口顶部新增「适应画布 (F)」「100% (0)」「网格」「棋盘格」快捷按钮与开关；底部新增状态栏实时显示缩放比例与鼠标画布坐标。
- `tests/editor_session.cpp` 新增 `ViewportCamera` 单元测试（坐标往返、适应画布、平移、锚点缩放不变性、极限缩放钳制、网格步长）。

### 验证

- Release 完整构建通过，`ctest --test-dir build -C Release` → **5/5 通过**。
- 实机运行 `RigStandalone.exe --autoclose 1500` 正常渲染并退出（退出码 0）。

### 已知问题

- 视口目前仅绘制背景色与画布辅助线，PNG/PSD 图层渲染将在 T2.3 / T2.4 接入。

---

## T2.3 详情（2026-12-05）

### 做了什么

- 扩展核心数据模型与序列化格式：
  - `core/RigDocument.h` 新增 `ImageLayer`（ID、名称、宽高、画布左上角位置、不透明度、可见性、RGBA8 像素），文档版本号升至 **v2**；
  - `core/DocumentBinary.h/.cpp` 新增 `Bool` 与 `ByteArray` 读写；
  - `core/DocumentSerialization.h/.cpp` 升至 `ARIG` **v2**，读写 `ImageLayer` 并校验像素字节数，同时继续兼容旧的 `ARIG` v1 与第 0 阶段 24 字节颜色记录。
- 新增核心 PNG 解码器 `core/ImageImport.h/.cpp`（复用 `external/stb/stb_image.h`，静态内部链接不与 `render/` 冲突），支持内存字节流与含中文路径的本地 PNG 文件解码。
- `editor/EditorSession` 新增图层选中（`SelectionKind::Layer`）与全套可撤销命令：导入图层、删除图层、切换可见性、修改位置、修改不透明度、调整图层上下顺序。
- `editor/EditorApp.cpp` 接入 D3D11 纹理缓存与 PNG 导入工作流：
  - 菜单「文件 → 导入 PNG...」（`Ctrl+I`）及工具栏「导入 PNG」按钮弹出 Win32 文件选择器（期间暂停看门狗，避免浏览文件误报）；
  - 层级面板新增「图像图层」分组（按 Photoshop/AE 习惯从顶到底显示，带内联显隐勾选框）；
  - 属性面板支持编辑选中图层的可见性、位置 (X, Y)、不透明度、上下移层与删除（全部走命令系统可撤销）；
  - 视口按底到顶顺序渲染所有可见图像图层的 D3D11 纹理，并用青色选框高亮当前选中图层。
- `tools/standalone/main.cpp` 内置一个居中 256×256 示例图像图层，打开独立程序即可直接查看纹理渲染与图层属性编辑。

### 验证

- Release 完整构建通过，`ctest --test-dir build -C Release` → **5/5 通过**；独立核心构建（`AE_RIG_BUILD_PLUGIN=OFF`）→ **1/1 通过**。
- 新增测试覆盖：`ARIG` v1 向后兼容、v2 图像图层往返与像素长度校验、`assets/test_pattern.png` 真实 PNG 解码、以及 `EditorSession` 全部图层命令与撤销/重做。
- 实机运行 `RigStandalone.exe --autoclose 1500` 正常上传并渲染 D3D11 图层纹理后干净退出。

### 已知问题

- 尚不支持 PSD 导入（T2.4 实现）；AE 侧渲染仍待 T2.5 升级完整文档序列化后对齐显示。

---

## T2.4 详情（2026-12-05）

### 做了什么

- 引入第三方库 `MolecularMatters/psd_sdk`（commit `bfa1173`，2-clause BSD 许可）并 vendor 到 `external/psd_sdk/`（仅保留 Windows 所需源文件，静态 CRT `/MT`，支持完全离线编译）。
- 新增核心 PSD 解析器 `core/PsdImport.h/.cpp`：
  - 支持 RGB 与灰度模式的 8 / 16 / 32 位 PSD 文件，支持含中文路径的磁盘文件与内存字节流；
  - 保留原 PSD 图层顺序（底到顶）、精确像素坐标 `(left, top)`、尺寸、UTF-16 中文图层名、父级文件夹继承可见性与不透明度。
- `editor/EditorSession` 新增 `ImportPsdLayers()` 原子可撤销命令：
  - 首次导入：按原始顺序一次性追加全部 PSD 图层（单步 `Ctrl+Z` 可整体撤销）；
  - 重新导入（更新图片）：按图层名匹配更新像素与尺寸，同时保留用户已调整的位置、可见性、不透明度与顺序；PSD 中新增的图层自动追加。
- `editor/EditorApp.cpp` 接入 PSD 导入工作流：
  - 菜单「文件 → 导入 PSD...」（`Ctrl+Shift+I`）、「重新导入 PSD（更新图片）」、「选择 PSD 重新导入...」；
  - 顶部工具栏新增「导入 PSD」「重新导入 PSD」按钮；自动记住上次导入的 PSD 路径，若 PSD 画布与当前画布尺寸不同则整体居中并保持各图层原始相对位置。
- 新增 `tests/core_psd.cpp`（用 `psd_sdk` 实时生成真实多图层 PSD 文件并往返校验坐标/顺序/像素）及 `EditorSession` 重新导入单元测试。

### 验证

- Release 完整构建通过，`ctest --test-dir build -C Release` → **5/5 通过**；独立核心构建（`AE_RIG_BUILD_PLUGIN=OFF`）→ **1/1 通过**。
- 实机运行 `RigStandalone.exe --autoclose 1500` 正常渲染并退出。

### 已知问题

- 仅支持 RGB / 灰度模式 PSD（CMYK 需先在 Photoshop 中转 RGB）；图层混合模式（如正片叠底/滤色）和剪贴蒙版暂按普通 Alpha 混合显示。
- AE 侧完整文档持久化与渲染器多图层绘制将在下一张卡 T2.5 完成。

### 补充修复（2026-12-05，16 位 PSD 与大文件崩溃修复）

- **问题**：导入 `F:\fate\` 中的 16 位 PSD（如 `1.psd`、`2.psd`、`3.psd`、`4.psd`）时提示「PSD 中未找到可导入的像素图层」，再次导入时程序崩溃。
- **根因**：
  1. `psd_sdk` 解析 16/32 位 PSD 的 `Lr16`/`Lr32` 图层块时，递归调用 `ParseLayer()` 误传了 `sectionOffset=0, sectionLength=0`，导致每个图层的附加数据长度被截断为 0，读取流错位；
  2. 流错位提前返回后，未初始化的后续 `Layer` 结构体在释放时触发堆损坏，导致下一次导入崩溃。
- **修复**：
  1. 修正 `external/psd_sdk/Psd/PsdParseLayerMaskSection.cpp` 中 `Lr16`/`Lr32` 的段偏移与长度参数，并在分配 `Layer` 数组后零初始化；
  2. `core/PsdImport.cpp` 的 `LoadPsdFile` 改为使用 `psd::NativeFile` 流式按需读取（不再把 200MB~2GB 大 PSD 整份读进内存），并在提取图层前校验通道 `fileOffset`；
  3. 新增 16 位多图层 PSD 回归测试；实测 `F:\fate\1.psd`（连续两次）、`2.psd`、`3.psd`、`4.psd`、`26.psd` 全部成功导入且无崩溃，`ctest` 5/5 通过。
- **补充修复（点击图层显示/隐藏复选框崩溃）**：
  - 根因：在层级面板遍历 `doc.layers` 或属性面板绘制控件时直接调用 `SetLayerVisibility()`，`DocumentHistory` 扩容使原 `doc`/`layer` 引用失效（use-after-free）。
  - 修复：层级面板改为在遍历结束后延迟执行文档命令，属性面板提前拷贝标量字段；同时在 `SyncLayerTextures()` 增加像素哈希复用，切换显隐/位置/不透明度时不再重复上传大尺寸 GPU 纹理。

---

## T2.5 详情（2026-12-05）

### 做了什么

- **多图层 D3D11 离屏渲染器**（`render/OffscreenRenderer.h/.cpp`）：
  - 新增 `RenderDocumentToRgba()`，接入 `aerig_core`，按画家顺序（底 → 顶）将文档中的所有可见 `ImageLayer` 以精确画布像素坐标、透明混合（Straight Alpha）与图层不透明度绘制到离屏目标，与编辑器视口显示完全一致；
  - 新增有上限（最多 64 张纹理）的进程级 MFR 线程安全纹理缓存，避免 AE 预览和渲染队列每帧重复上传大图。
- **AE Sequence Data 升级为完整核心文档（`ARIG` v2）**（`ae/RigPlugin.cpp`）：
  - `SequenceSetup`、`UserChangedParam`（应用并关闭）与 `SequenceResetup` 统一改用变长 `ARIG` v2 字节流读写，通过 `PF_RESIZE_HANDLE` 自动伸缩句柄；
  - 自动兼容并升级旧工程：第 0 阶段 24 字节 v0/v1 颜色记录与 `ARIG` v1 在 `SequenceResetup` 时无损迁移到当前 `ARIG` v2；
  - 新增 MFR 线程安全的反序列化文档缓存（`std::shared_ptr<const RigDocument>`），避免每帧重复反序列化几十 MB 的 PSD 图层；
  - `Render()` 改调 `RenderDocumentToRgba()`，支持 8/16bpc 输出与纯色兜底。
- **离线假宿主测试升级**（`tests/ae_host_sim.cpp`）：
  - 补全 `host_resize_handle` 模拟；
  - 新增多图层渲染校验（纯蓝背景 + 底层红 + 顶层绿遮挡重叠 + 隐藏层黄不绘制）、`ARIG` v2 保存/重开往返、旧版 24 字节 v0/v1 自动升级迁移与零句柄泄漏检查。

### 验证

- Release 完整构建通过，产物 `build/bin/Rig.aex`、`build/bin/RigStandalone.exe`。
- `ctest --test-dir build -C Release` → **5/5 通过**（含 `rig_host_sim` 多图层 D3D11 渲染与旧版迁移全项 PASS）。
- 待负责人安装更新插件（双击 `tools/install-plugin.cmd`）并在 AE 2026 中亲手验证「导入 PSD → 应用并关闭 → AE 画面一致 → 保存重开保留」。

### 补充修复（2026-12-05，AE 中点「应用并关闭」后仍显示默认橙色）

- **问题**：在真机 AE 2026 中导入 PSD 并点「应用并关闭」后，合成画面仍然停留在默认橙色。
- **根因**：`PF_Cmd_USER_CHANGED_PARAM` 期间 AE 不会接收 `out_data->sequence_data` 的句柄替换/移动；直接对扁平句柄做 `PF_RESIZE_HANDLE` 扩容（40 字节 → 数十 MB）导致句柄移动后 AE 渲染线程未拿到新数据。
- **修复**：改为 AE SDK 官方 `PathMaster` 的「非扁平内存句柄 + 扁平化接口」架构：
  - `GlobalSetup` 与 `ae/RigPiPL.r` 同步启用 `PF_OutFlag_SEQUENCE_DATA_NEEDS_FLATTENING`（`0x02000010`）与 `PF_OutFlag2_SUPPORTS_GET_FLATTENED_SEQUENCE_DATA`（`0x48800000`），加 `static_assert` 保证代码与 PiPL 永不漂移；
  - 内存态 `sequence_data` 为固定 16 字节 `RigUnflatSequenceData`（持有 `RigDocument*`），点「应用并关闭」原地替换 `*document` 绝不移动句柄；
  - 实现 `PF_Cmd_GET_FLATTENED_SEQUENCE_DATA`、`PF_Cmd_SEQUENCE_FLATTEN` 与 `PF_Cmd_SEQUENCE_RESETUP`，由 AE 自动在 UI 线程、MFR 渲染线程、复制图层和工程保存间同步变长 `ARIG` v2 数据；
  - 渲染直接读取非扁平内存文档（零拷贝、零反序列化），`ctest` 5/5 全部通过。

---

## T3.1 详情（2026-12-05）

### 做了什么

- `editor/EditorSession` 新增全套可撤销骨骼编辑命令与视口工具状态（`ViewportTool`）：
  - `CreateBone`、`RenameBone`、`SetBoneTransform`、`SetBoneLength`、`ReparentBone`（自动检测环路并重算局部矩阵保持世界姿态不跳动）、`DeleteBone`（直接子骨骼自动挂回父级并保持世界姿态，同时清理网格权重/图钉/动画轨道引用）。
- `editor/EditorApp.cpp` 新增 Spine 风格骨骼绘制与视口直接交互：
  - 视口实时绘制渐细菱形骨骼、关节圆点、父子虚线连接以及悬停/选中高亮；
  - 视口工具栏与 Spine 风格快捷键：`V` 选择、`N` 创建骨骼（在视口按住左键拖出骨骼，若已选中骨骼则自动作为子骨骼连成链）、`W` 移动、`E` 旋转、`R` 缩放、`Delete` 删除；
  - 层级面板新增「+ 根骨骼」「+ 子骨骼」快捷按钮；属性面板开放骨骼名称、父级下拉切换、长度、位置、旋转、缩放、斜切编辑与删除（全部走命令系统支持 `Ctrl+Z` / `Ctrl+Y`）。
- `tests/editor_session.cpp` 新增骨骼创建、重命名、调长、防环路换父级（校验世界坐标不变）、删除并重挂子骨骼以及撤销/重做单元测试。

### 验证

- Release 完整构建通过，`ctest --test-dir build -C Release` → **5/5 通过**，`RigStandalone.exe` 冒烟正常。

### 已知问题

- 网格生成、权重绑定、蒙皮变形渲染与 IK 约束拖拽将在 T3.2–T3.4 依次接入。

### 补充完善（2026-12-05，Spine 风格操控轴 Gizmo + 中文输入法快捷键修复）

- 为选中骨骼新增完整的 Spine 风格视口操控轴（支持「坐标：局部 / 世界」切换）：
  - **移动轴 (`W`)**：红 X / 绿 Y 箭头支持沿单轴锁定拖动，中心方块支持自由 XY 拖动；
  - **旋转环 (`E`)**：蓝色旋转圆环 + 方向手柄，拖动时实时显示旋转角度增量；
  - **缩放轴 (`R`)**：红 SX / 绿 SY 方形手柄支持单轴缩放，中心方块支持等比缩放，拖动时实时显示缩放数值；
  - **选择模式 (`V`)**：显示轻量局部 X/Y 方向指示轴。
- 修复中文输入法下快捷键失效：在 Win32 `WM_KEYDOWN` 通过硬件扫描码（`MapVirtualKeyW(scanCode, MAPVK_VSC_TO_VK)`）还原物理按键，即使开启微软拼音输入法，`V`/`N`/`W`/`E`/`R`/`F`/`0`/`Tab`/`Ctrl+Z`/`Ctrl+Y`/`Delete` 也能稳定触发；在文本框输入中文名称时自动禁用快捷键不冲突。

---

## T3.2 详情（2026-12-05）

### 做了什么

- 引入第三方库 `artem-ogre/CDT`（commit `2a67cbd`，MPL-2.0 许可，纯头文件）并 vendor 到 `external/cdt/`，离线可编译。
- 核心模型与序列化升级：
  - `core/RigDocument.h` 的 `Mesh` 新增 `layerId` 字段绑定对应图像图层，文档版本号升级至 **v3**；
  - `core/DocumentSerialization.cpp` 升级至 `ARIG` **v3**，同时完整兼容旧的 `ARIG` v1、v2 及第 0 阶段 24 字节颜色记录。
- 新增核心网格生成器 `core/MeshGenerator.h/.cpp`：
  - `GenerateMeshFromImageLayer()`：从图像图层的透明通道提取最大 256px 掩码（4K 大图也能毫秒级生成）、膨胀保护抗锯齿边缘、Moore 邻域追踪外轮廓、Ramer-Douglas-Peucker 简化、在轮廓内生成均匀内部网格点，再调用 `CDT` 约束三角剖分输出画布空间顶点与 `[0, 1]` 纹理 UV；
  - `RetriangulateMeshVertices()`：支持手动增删/移动顶点后自动 Delaunay 重剖分。
- `editor/EditorSession` 新增全套可撤销网格命令：`GenerateMeshForLayer`、`AddMeshVertex`、`MoveMeshVertex`、`RemoveMeshVertex`、`SetMeshDeformationMode`、`DeleteMesh`。
- `editor/EditorApp.cpp` 接入网格工作流：
  - 图层属性面板新增「生成网格（自动轮廓）」按钮及轮廓精度/内部网格间距滑块；
  - 视口新增「网格线框」开关，实时绘制全部网格的三角线框与顶点；
  - 选中网格并勾选「在视口编辑顶点」后支持：左键拖动顶点、`Shift + 左键` 加点、右键删点，全部自动重剖分并走撤销栈。
- 新增 `tests/core_mesh.cpp`（L 形凹轮廓透明通道网格生成与重剖分测试）、`ARIG` v1/v2 向后兼容与 v3 往返测试，以及 `EditorSession` 网格命令单元测试。

### 验证

- Release 完整构建通过：`ctest --test-dir build -C Release` → **5/5 通过**；独立核心构建（`AE_RIG_BUILD_PLUGIN=OFF`）→ **1/1 通过**；`RigStandalone.exe` 实机冒烟通过。

---

## T4.2 详情（2026-12-05）

### 做了什么

- **空格键播放/暂停修复**（`editor/EditorApp.cpp`）：
  - 区分「轻按空格」与「按住空格+左键平移视口」：松开空格时若未用于平移视口，立即切换播放/暂停（并自动切入 Animate 模式），与 AE / Blender 手感一致。
- **Blender 风格曲线编辑器（Graph Editor）**（`editor/EditorSession.h/.cpp`、`editor/EditorApp.cpp`）：
  - 时间线面板新增 **`摄影表` | `曲线编辑器`** 一键切换；
  - 左侧 F-Curve 通道栏采用 Blender 标准色标（红=位移 X、绿=位移 Y、蓝=旋转角度、橙=缩放 X、薄荷=缩放 Y），支持逐通道开关与「仅选中骨骼」过滤；
  - 右侧深色网格画布实时绘制贝塞尔 / 线性 / 阶梯 F-Curve，支持中键平移、滚轮横轴缩放、`Shift+滚轮` 纵轴缩放、`Ctrl+滚轮` 等比缩放与「适应曲线 (Frame)」；
  - 选中关键帧后显示 **Blender 黄色贝塞尔切线手柄**，可直接拖拽手柄实时雕刻缓动（含回弹曲线），也可 2D 拖拽关键帧同时改时间与数值（新增原子命令 `EditBoneKeyframe2D`），右键删除关键帧；
  - 顶部提供 **`贝塞尔` / `线性` / `阶梯`** 插值切换以及 **`缓入缓出` / `缓出` / `缓入` / `回弹`** 一键预设。
- **自动化测试**：`tests/editor_session.cpp` 新增 `EditBoneKeyframe2D` 与 `SetBoneKeyframeCurve` 单元测试。

### 验证

- Release 完整构建通过：`ctest --test-dir build -C Release` → **5/5 通过**；独立核心构建（`AE_RIG_BUILD_PLUGIN=OFF`）→ **1/1 通过**；`RigStandalone.exe` 实机冒烟通过。

### 已知问题

- 网格目前仅用于轮廓编辑与线框展示，自动权重/权重笔刷在 T3.3 实现，蒙皮变形后的真实贴图绘制与 IK 拖拽在 T3.4 实现。

### 补充重构（2026-12-05，Spine 风格网格编辑工作流 + 本地/父级/世界三轴切换）

- **骨骼坐标轴三态切换**（`editor/EditorApp.cpp`）：
  - 工具栏将坐标轴切换升级为显眼的 Spine 风格三态按钮组：`坐标轴: 本地 | 父级 | 世界`（Local / Parent / World），支持在移动 (`W`) / 旋转 (`E`) / 缩放 (`R`) 时实时切换操控轴方向。
- **Spine 风格 Edit Mesh 工作流**：
  - `core/RigDocument.h` 的 `Mesh` 新增 `hullVertexCount` 显式区分外轮廓（Hull）顶点与内部（Internal）顶点，序列化升级至 `ARIG` **v4**（保持对 `ARIG` v1/v2/v3 及旧版 24 字节颜色记录的向后兼容）；
  - `core/MeshGenerator.h/.cpp` 新增 `CreateQuadMeshForImageLayer()`（对应 Spine 的「重置矩形 / Reset」）并升级 `RetriangulateMeshVertices()`，在增删/拖动顶点时严格保留闭合外轮廓约束边，避免凹形轮廓被自动填平；
  - `editor/EditorSession` 新增 `FindMeshIndexForLayer`、`ResetMeshToQuadForLayer`、`InsertHullVertex`（点击外轮廓边直接插入轮廓点）并保护外轮廓至少保留 3 个顶点；
  - 图层属性面板改为 Spine 风格：`☑ 网格 (Mesh)` 开关 + 「编辑网格」按钮直接进入编辑模式；
  - 视口在进入「编辑网格」模式后自动弹出 Spine 风格子工具栏：`修改 (拖动点)` | `创建 (点边/加点)` | `删除 (点顶点)` | `追踪轮廓 (Trace)` | `重置矩形 (Reset)` | `完成编辑`；
  - 视口线框采用 Spine 配色区分：**橙色粗线/橙点**代表外轮廓（Hull），**青绿色细线/青点**代表内部网格边与内部点；「创建」模式下悬停外轮廓边会黄色高亮，点击即在该边上插点。
- 验证：Release 完整构建与 `ctest` **5/5 通过**，独立核心测试 **1/1 通过**，`RigStandalone.exe` 实机冒烟通过。

---

## T3.3 详情（2026-12-05）

### 做了什么

- **核心权重计算与笔刷算法**（`core/WeightPaint.h/.cpp`，纯 C++20，零 UI/AE 依赖）：
  - `ComputeAutoWeights()`：按骨骼世界空间线段距离与反比幂衰减自动计算每个顶点最多 4 根骨骼的归一化平滑权重（单骨绑定自动 100%，关节处平滑过渡）；
  - `ApplyWeightBrush()`：支持 Spine 风格 4 种笔刷模式——**叠加 (`Add`)**、**减去 (`Subtract`)**、**替换 (`Replace`)**、**平滑 (`Smooth`)**，带柔和边缘衰减并实时保持每顶点权重和为 1.0；
  - `SmoothAllMeshWeights()`：基于网格三角形邻接关系对全网格权重做一键平滑；
  - `NormalizeVertexWeights()`、`CollectMeshBoundBones()`、`RemoveBoneFromMeshWeights()`。
- **编辑器会话可撤销命令**（`editor/EditorSession.h/.cpp`）：
  - 新增 `AutoWeightMesh`、`SetMeshVertexWeights`（一次笔刷拖拽合并为单步 `Ctrl+Z` 撤销）、`SmoothMeshWeights`、`UnbindBoneFromMesh`。
- **Spine 风格 Weights 界面与视口可视化**（`editor/EditorApp.cpp`）：
  - 图层属性面板在「编辑网格」旁新增 **`编辑权重`** 一键入口；网格属性面板新增 Spine 风格 **`权重 (Weights)`** 区域（12 色骨骼色块列表、添加/全部绑定/解绑骨骼、自动权重、平滑全部、衰减参数与笔刷参数）；
  - 进入权重编辑模式后视口弹出专属工具栏：`叠加 (Add)` | `减去 (Sub)` | `替换 (Rep)` | `平滑 (Smooth)` | `点选骨骼绑定 (Bind)` | 半径/强度滑块 | `视图: 饼图 / 热力图` | `自动权重` | `平滑全部` | `完成编辑 (Esc)`；
  - 视口支持 **Spine 招牌多骨彩色饼图（Vertex Pie Charts）+ 彩色半透明三角形叠加** 与 **单骨热力图** 两种视图切换，已绑定骨骼同步按权重配色高亮；支持鼠标笔刷光圈实时预览、`[` / `]` 调节笔刷半径、右键骨骼快速切换绘制骨。
- **自动化测试**：新增 `tests/core_weight_paint.cpp`（两骨手臂自动权重、四种笔刷模式、平滑与解绑校验）以及 `tests/editor_session.cpp` 权重命令与撤销/重做测试。

### 验证

- Release 完整构建通过：`ctest --test-dir build -C Release` → **5/5 通过**；独立核心构建（`AE_RIG_BUILD_PLUGIN=OFF`）→ **1/1 通过**；`RigStandalone.exe` 实机冒烟通过。

---

## T4.2 详情（2026-12-05）

### 做了什么

- **空格键播放/暂停修复**（`editor/EditorApp.cpp`）：
  - 区分「轻按空格」与「按住空格+左键平移视口」：松开空格时若未用于平移视口，立即切换播放/暂停（并自动切入 Animate 模式），与 AE / Blender 手感一致。
- **Blender 风格曲线编辑器（Graph Editor）**（`editor/EditorSession.h/.cpp`、`editor/EditorApp.cpp`）：
  - 时间线面板新增 **`摄影表` | `曲线编辑器`** 一键切换；
  - 左侧 F-Curve 通道栏采用 Blender 标准色标（红=位移 X、绿=位移 Y、蓝=旋转角度、橙=缩放 X、薄荷=缩放 Y），支持逐通道开关与「仅选中骨骼」过滤；
  - 右侧深色网格画布实时绘制贝塞尔 / 线性 / 阶梯 F-Curve，支持中键平移、滚轮横轴缩放、`Shift+滚轮` 纵轴缩放、`Ctrl+滚轮` 等比缩放与「适应曲线 (Frame)」；
  - 选中关键帧后显示 **Blender 黄色贝塞尔切线手柄**，可直接拖拽手柄实时雕刻缓动（含回弹曲线），也可 2D 拖拽关键帧同时改时间与数值（新增原子命令 `EditBoneKeyframe2D`），右键删除关键帧；
  - 顶部提供 **`贝塞尔` / `线性` / `阶梯`** 插值切换以及 **`缓入缓出` / `缓出` / `缓入` / `回弹`** 一键预设。
- **自动化测试**：`tests/editor_session.cpp` 新增 `EditBoneKeyframe2D` 与 `SetBoneKeyframeCurve` 单元测试。

### 验证

- Release 完整构建通过：`ctest --test-dir build -C Release` → **5/5 通过**；独立核心构建（`AE_RIG_BUILD_PLUGIN=OFF`）→ **1/1 通过**；`RigStandalone.exe` 实机冒烟通过。

### 已知问题

- 权重已写入顶点并支持持久化与可视化，骨骼驱动网格实时蒙皮贴图渲染（编辑器 + AE 渲染器对齐）以及 IK 约束拖拽将在下一张卡 T3.4 完成。

---

## T3.4 详情（2026-12-05）

### 做了什么

- **核心姿态求值、IK 约束模型与序列化升级**（`core/RigDocument.h`、`core/PoseEvaluator.h/.cpp`、`core/DocumentSerialization.h/.cpp`）：
  - `RigDocument` 新增 `IkConstraint`（支持骨链、画布目标点、Spine 风格 `bendPositive` 正/反向弯曲、`mix` 混合度、`enabled` 开关）与 `currentPose`（Animate 模式工作姿态覆盖），序列化升级至 `ARIG` **v5**（完整兼容 `ARIG` v1/v2/v3/v4 及第 0 阶段 24 字节记录）；
  - 新增 `EvaluateDocumentPose()` 与 `EvaluateDocumentSkinning()`：统一计算「绑定姿态 → currentPose 覆盖 → 按序求解全部启用 IK 约束并按 `mix` 插值 → 构建蒙皮矩阵调色板」，由编辑器视口与 AE 渲染器共同调用，确保两处 1:1 完全对齐。
- **AE D3D11 离屏蒙皮渲染器**（`render/OffscreenRenderer.cpp`）：
  - 新增蒙皮网格顶点着色器、输入布局与动态顶点缓冲；`RenderDocumentToRgba()` 绘制每个可见图层时，若该图层绑定了 `Mesh`，自动用 `EvaluateDocumentSkinning()` + `SkinMesh()` 按实时变形后的三角形网格绘制贴图（与编辑器画面逐像素对齐），未绑定网格的图层保持原矩形绘制。
- **编辑器实时蒙皮渲染与 Spine 风格 IK 交互**（`editor/EditorSession.h/.cpp`、`editor/EditorApp.cpp`）：
  - `EditorSession` 新增 `SetBonePose`、`ResetPose`、`CreateIkConstraint`、`SetIkTargetPosition`、`SetIkBendDirection`、`SetIkMix`、`SetIkEnabled`、`DeleteIkConstraint`（全部走撤销/重做栈，删除骨骼时自动清理关联姿态与 IK）；
  - 视口使用 ImGui 原生纹理三角形绘制（`PrimReserve`/`PrimWriteVtx`）实现 60fps 实时蒙皮贴图变形，网格线框、外轮廓与权重饼图同步跟随骨骼弯曲；
  - 骨骼属性面板新增一键 **`创建 2 骨 IK 约束`** 按钮，层级面板新增 `IK 约束` 分组，属性面板开放开关/正向弯曲翻转/混合度/目标坐标编辑；
  - 视口绘制 Spine 风格洋红/黄色菱形十字 IK 目标手柄，鼠标直接拖动即可实时弯曲骨链与蒙皮（即使在 Setup 模式拖动也会自动切到 Animate 模式），顶部工具栏新增 **`重置姿态`** 按钮。
- **自动化测试**：更新 `tests/core_serialization.cpp`（`ARIG` v5 布局 + v1/v2/v3/v4 向后兼容）、`tests/ae_host_sim.cpp`（v5 扁平化校验），并在 `tests/core_weight_paint.cpp` 与 `tests/editor_session.cpp` 新增 2 骨手臂 IK 弯曲蒙皮测试及全套 IK/姿态命令撤销测试。

### 验证

- Release 完整构建通过：`ctest --test-dir build -C Release` → **5/5 通过**；独立核心构建（`AE_RIG_BUILD_PLUGIN=OFF`）→ **1/1 通过**；`RigStandalone.exe` 实机冒烟通过。

---

## T4.2 详情（2026-12-05）

### 做了什么

- **空格键播放/暂停修复**（`editor/EditorApp.cpp`）：
  - 区分「轻按空格」与「按住空格+左键平移视口」：松开空格时若未用于平移视口，立即切换播放/暂停（并自动切入 Animate 模式），与 AE / Blender 手感一致。
- **Blender 风格曲线编辑器（Graph Editor）**（`editor/EditorSession.h/.cpp`、`editor/EditorApp.cpp`）：
  - 时间线面板新增 **`摄影表` | `曲线编辑器`** 一键切换；
  - 左侧 F-Curve 通道栏采用 Blender 标准色标（红=位移 X、绿=位移 Y、蓝=旋转角度、橙=缩放 X、薄荷=缩放 Y），支持逐通道开关与「仅选中骨骼」过滤；
  - 右侧深色网格画布实时绘制贝塞尔 / 线性 / 阶梯 F-Curve，支持中键平移、滚轮横轴缩放、`Shift+滚轮` 纵轴缩放、`Ctrl+滚轮` 等比缩放与「适应曲线 (Frame)」；
  - 选中关键帧后显示 **Blender 黄色贝塞尔切线手柄**，可直接拖拽手柄实时雕刻缓动（含回弹曲线），也可 2D 拖拽关键帧同时改时间与数值（新增原子命令 `EditBoneKeyframe2D`），右键删除关键帧；
  - 顶部提供 **`贝塞尔` / `线性` / `阶梯`** 插值切换以及 **`缓入缓出` / `缓出` / `缓入` / `回弹`** 一键预设。
- **自动化测试**：`tests/editor_session.cpp` 新增 `EditBoneKeyframe2D` 与 `SetBoneKeyframeCurve` 单元测试。

### 验证

- Release 完整构建通过：`ctest --test-dir build -C Release` → **5/5 通过**；独立核心构建（`AE_RIG_BUILD_PLUGIN=OFF`）→ **1/1 通过**；`RigStandalone.exe` 实机冒烟通过。
- 第 3 阶段（T3.1–T3.4）开发完成，待负责人更新插件并在独立程序与真机 AE 2026 中验收「绑好一只手臂，拖动骨骼/IK 目标时自然弯曲，应用并关闭后 AE 画面一致」。

---

## T4.1 详情（2026-12-05）

### 做了什么

- **核心按时间采样姿态求值**（`core/PoseEvaluator.h/.cpp`）：
  - 新增 `EvaluateDocumentPoseAtTime()` 与 `EvaluateDocumentSkinningAtTime()`：接入 `AnimationSampler` 按任意时间（循环/首尾钳制）采样选中动画段，并叠加未打帧工作姿态与 IK 约束求解，供编辑器实时播放与后续 AE 渲染共用。
- **编辑器动画与关键帧命令系统**（`editor/EditorSession.h/.cpp`）：
  - 新增全套可撤销命令：`CreateAnimationClip`、`RenameAnimationClip`、`SetAnimationDuration`、`DeleteAnimationClip`、`SetBoneKeyframe`、`SetBoneTransformKeyframes`、`SetBoneKeyframeCurve`、`MoveBoneKeyframeTime`、`DeleteBoneKeyframe`、`DeleteAllBoneKeyframesAtTime`。
- **摄影表时间线、播放、自动 K 帧与洋葱皮**（`editor/EditorApp.cpp`）：
  - 时间线面板完整实现多段动画切换/新建/删除、时长与 FPS 设置、播放/暂停/跳回首帧/循环开关、红色 **`● 自动K帧`**、**`◆ 打关键帧 (K)`** 与 **`洋葱皮`**（视口显示上一帧红橙色 / 下一帧青蓝色骨架残影）；
  - 摄影表支持帧刻度标尺点击/拖动擦洗时间线、左侧骨骼列表快捷 `◆` 打帧、右侧菱形关键帧左键拖动改时间与右键删除，全部走撤销栈。
- **自动化测试**：`tests/editor_session.cpp` 新增动画段创建/改名/改时长、骨骼打帧、移动关键帧时间、删除与撤销/重做测试。

### 验证

- Release 完整构建通过：`ctest --test-dir build -C Release` → **5/5 通过**；独立核心构建（`AE_RIG_BUILD_PLUGIN=OFF`）→ **1/1 通过**；`RigStandalone.exe` 实机冒烟通过。

---

## T4.2 详情（2026-12-05）

### 做了什么

- **空格键播放/暂停修复**（`editor/EditorApp.cpp`）：
  - 区分「轻按空格」与「按住空格+左键平移视口」：松开空格时若未用于平移视口，立即切换播放/暂停（并自动切入 Animate 模式），与 AE / Blender 手感一致。
- **Blender 风格曲线编辑器（Graph Editor）**（`editor/EditorSession.h/.cpp`、`editor/EditorApp.cpp`）：
  - 时间线面板新增 **`摄影表` | `曲线编辑器`** 一键切换；
  - 左侧 F-Curve 通道栏采用 Blender 标准色标（红=位移 X、绿=位移 Y、蓝=旋转角度、橙=缩放 X、薄荷=缩放 Y），支持逐通道开关与「仅选中骨骼」过滤；
  - 右侧深色网格画布实时绘制贝塞尔 / 线性 / 阶梯 F-Curve，支持中键平移、滚轮横轴缩放、`Shift+滚轮` 纵轴缩放、`Ctrl+滚轮` 等比缩放与「适应曲线 (Frame)」；
  - 选中关键帧后显示 **Blender 黄色贝塞尔切线手柄**，可直接拖拽手柄实时雕刻缓动（含回弹曲线），也可 2D 拖拽关键帧同时改时间与数值（新增原子命令 `EditBoneKeyframe2D`），右键删除关键帧；
  - 顶部提供 **`贝塞尔` / `线性` / `阶梯`** 插值切换以及 **`缓入缓出` / `缓出` / `缓入` / `回弹`** 一键预设。
- **自动化测试**：`tests/editor_session.cpp` 新增 `EditBoneKeyframe2D` 与 `SetBoneKeyframeCurve` 单元测试。

### 验证

- Release 完整构建通过：`ctest --test-dir build -C Release` → **5/5 通过**；独立核心构建（`AE_RIG_BUILD_PLUGIN=OFF`）→ **1/1 通过**；`RigStandalone.exe` 实机冒烟通过。


---

## T4.3 详情（2026-12-05）

### 做了什么

- **AE 时间轴逐帧驱动与动画持久化**（`core/RigDocument.h`、`core/DocumentBinary.cpp`、`ae/RigPlugin.cpp`、`ae/RigPiPL.r`）：
  - `RigDocument` 新增 `activeAnimationIndex` 与 `loopAnimation`（`ARIG` v8，空文档 56 字节，向后兼容 v1..v7 与旧版 24 字节记录）；
  - 启用 `PF_OutFlag_NON_PARAM_VARY`（`0x02000014`，经 `static_assert` 与 PiPL 锁定一致），渲染时将 `in_data->current_time / in_data->time_scale` 传入 `RenderDocumentToRgba()` 按时间采样骨骼与蒙皮。
- **AE 合成帧率、图层时长与当前时间点自动跟随**（`ae/RigPlugin.cpp`、`editor/EditorApp.h/.cpp`）：
  - 在 AE 中点击「打开编辑器」时，自动读取合成帧率（`time_scale / time_step`）、图层总时长（`total_time / time_scale`）和当前时间指示器位置（`current_time / time_scale`）；
  - 编辑器内所有动画段（含新建动画）的时间线长度自动同步为 AE 图层长度，时间指针自动定位到 AE 当前帧，并在时间线栏显示 `AE同步: XX.XXfps | XX.XXs (N帧)`；
  - 独立测试程序 `RigStandalone.exe` 仍保留手动修改时长与 FPS。
- **自动化测试**：`tests/ae_host_sim.cpp` 新增多帧 AE 动画播放校验（第 0 帧与第 15 帧蒙皮图层随骨骼关键帧同步位移）。

- **Spine 双模式严格隔离与松手回弹修复**（`editor/EditorSession.cpp`、`editor/EditorApp.cpp`、`tests/editor_session.cpp`）：
  - Animate 模式下隐藏/禁用建骨、删骨、改父级/长度、图层导入/变换/删层、网格/权重编辑及增删 IK，统一经 `SwitchMode()` 自动清理装配工具状态；
  - 打帧/编辑关键帧时自动清除 `currentPose` 旧覆盖、静止编辑改用 `Clamp` 采样、同步 AE 时长时保留关键帧边界，彻底消除移动/旋转骨骼松手回弹问题。

### 验证

- Release 完整构建通过：`ctest --test-dir build -C Release` → **5/5 通过**；`RigStandalone.exe` 实机冒烟通过（退出码 0）。

---

## T5.1 详情（2026-12-05）

- `core/SwayEvaluator` 在关键帧和当前姿态之上叠加局部旋转，再求解 IK。每次按当前时间直接计算，支持乱序取帧。骨骼链失效时整条约束跳过。
- 每条链支持频率、幅度曲线、相位延迟、种子噪声、局部风向偏移、固定根部和末端、混合度。固定端点保留该节局部转角，仍继承上游骨骼的运动。
- 开启循环对齐的约束将波形调到最接近的整数周期，同一动画段的起点和终点得到相同飘动偏移。无动画段时按原频率随 AE 时间推进。
- 工作姿态和打帧取基础值，视口预览叠加飘动。存档升级到 `ARIG` v9（空文档 60 字节），兼容 v1–v8 和 24 字节的早期存档。

### 验证

- 按 [BUILD.md](BUILD.md) 配置并编译 Release。完整 CTest **5/5 通过**，包含核心循环与存档测试、AE 模拟宿主乱序渲染、编辑器窗口冒烟。
- 手动回归时，用新版打开一份已有的 AE 骨骼动画工程，拖动时间指针检查动画，再打开 Rig 编辑器对照当前帧。

## 自动绑定范围（2026-12-05）

- 在 Setup 的层级面板点选一个图层，按住 Shift 选一根或多根骨骼，再在图层属性中点「绑定并自动分配权重」。也可先选骨骼，再按住 Shift 点图层。
- 只选图层时按钮为灰色。已有网格保留形状，重新按选中的骨骼分配权重。缺少网格时自动创建，并和分配权重一起记录为一步撤销。
- 验证时准备两个图层和两根骨骼，分别绑定不同组合，再到各图层的「编辑权重」查看骨骼列表。撤销后只恢复刚操作的图层。

## T5.2 详情（2026-12-05）

- 在 Setup 选一根骨骼，或按住 Shift 选择一条连续骨链，再从层级面板的「自动飘动」里添加约束。添加后切到 Animate，按空格播放。在属性面板更换预设或调参数时，视口实时预览。
- Setup 中可反转飘动方向或删除约束。在 Animate 点击「烘焙为关键帧」会按当前帧率为所有动画段采样，由普通旋转关键帧接管该约束。已有位移、缩放与其他约束可继续播放。没有动画段时会创建一个。
- 手动验证时，在独立编辑器中选中示例的 torso 和 head，添加飘动并选择「长发」。播放时调节幅度，再暂停并点「烘焙为关键帧」。摄影表可看到旋转关键帧。按 Ctrl+Z，确认关键帧和启用状态恢复到烘焙前。
- 测试覆盖骨链筛选与排序、反转、烘焙各动画段的帧姿势、无动画段时保存工作姿态、撤销和重做。

## 飘动传递与网格弯曲修正（2026-12-05）

- 从上游到下游逐节分配波形。父骨骼已经带来的摆角在每个关节扣除，骨链可以同时形成多个弯折。相位、时间延迟、循环和烘焙共用同一求值器。
- 图层首次自动绑定时建立带细分轮廓的矩形网格。原有四点网格保留，用户可在 Setup 选中图层及所需骨骼，再点「细分并重新绑定」。
- 建议用一条至少有三节可动骨骼的链验证。Animate 下对同一根链应用「长发」，同时观察近端和末端。增减「每节延迟」应改变波峰传递的速度，暂停在同一帧改变「起始相位」应移动弯曲位置。旧 v9 约束会保留原有首尾相位差，可重新应用预设启用逐节时间延迟。
- 自动化用例验证逐节波峰到达时间、反转、全链起始相位、循环接缝、v9 迁移，以及细分重新绑定的撤销。

## 骨节轨迹飘动（2026-12-05）

- 参考 AutoSway 的位置摆幅、圆度与各点错时，在骨骼链的绑定姿态上计算关节目标位置。首点可固定，末端在不同相位走横向和纵向皆有变化的轨迹。骨骼用相邻点配合旋转、位移与伸缩后再蒙皮。动态轨迹可由时间直接求出，继续使用 AE 并行渲染和现有蒙皮。
- ARIG v11 保存模式、末端摆幅和轨迹圆度。旧工程继续使用「骨骼摆角」，换用任一新版预设会进入「骨节轨迹」。烘焙将轨迹采样到发生变化的变换通道。
- 在 Animate 中选一条未烘焙的发束，应用「长发」，保留「固定根部」。先把「轨迹圆度」设为 0，再调到 40%，看末端折返时是否走不同路线。暂停并擦洗时间线可检查中段和末端的到达时差。

## 骨骼摆角的关节弯曲（2026-12-05）

- 摆角模式改为把弧度按骨长和根到尖的幅度曲线分配到各关节。每节局部弯曲由相位、延迟和噪声决定，逐节累积成弧线。骨骼长度、关节位移与骨节轨迹模式沿用原行为。
- 手动复测时保留「骨骼摆角」，选一条至少有三节可弯的骨链，弯曲强度约 30°，固定根部。先把每节延迟和链首尾相位差归零，检查中段和末端仍会弯成弧线。再增加延迟，检查弯曲是否从中段传到末端。
- 新增回归覆盖同步波也能让多个关节弯曲、骨链细分时整条链的弯曲量保持稳定。原有循环、反转、轨迹和烘焙用例继续执行。

## T6.1 骨骼物理与预模拟（2026-12-05）

- 物理驱动来自动画和飘动。先处理父骨骼，再用其物理姿态驱动子骨骼的惯性。固定步长阻尼弹簧生成局部位移、转角、X 缩放与 X 斜切偏移，采样顺序为动画、飘动、已缓存物理、IK。基础界面创建的约束默认使用旋转。
- 默认 60 Hz，将每段动画均匀切成步长不超过 1/60 秒的区间。循环段预热三圈后闭合首尾。ARIG v12 持久化缓存，AE 和编辑器按时间直接插值。动画编辑、骨架或飘动参数变更会清除相关缓存，撤销恢复对应版本。
- 手动验证时，在 Setup 选头发或尾巴的子骨骼，在层级面板展开「骨骼物理」，点「给所选骨骼添加物理」。在 Animate 给父骨骼打两个相隔两三帧的旋转关键帧，形成一次快速的转身。点击「预模拟当前动画」后播放，观察子骨骼是否先滞后再回弹。改动关键帧后重新点「预模拟当前动画」，再保存回 AE。
- 自动测试覆盖父子驱动、角度限制、固定步长、循环首尾、缓存迁移和撤销。AE 模拟宿主乱序渲染已预模拟的文档，验证缓存读写路径。

## 默认透明画布（2026-12-05）

- 新建 Rig 默认使用透明黑。编辑器显示棋盘格，AE 输出透明 Alpha。已有工程仍读取保存的颜色，可通过文档属性的「画布设为透明」一次清除并撤销。
- 模拟宿主检查 8/16 bpc 空画布的透明输出，以及已有彩色背景的渲染。

## 骨骼物理实时预览（2026-12-05）

- Animate 中拖动时按 60 Hz 推进物理并在松手后继续衰减。没有缓存时可直接实时播放；跳到指定时间时自动生成该段可重现的预览结果。编辑器只将预览缓存在内存中，应用工程时通过命令保存各动画段的有效缓存。
- 约束使用动画、飘动和 IK 后的姿态作为驱动，物理偏移在 IK 之后应用。修改 IK 目标同样会让旧缓存失效。ARIG v13 保留 v12 的约束和背景设置，并清除顺序变更前的派生缓存。
- 手动验证时，在 Setup 给发梢添加物理，切到 Animate，直接快速旋转或移动父骨骼并松手。子骨骼应滞后并回弹，即使没有关键帧也能在编辑器观察。在父骨骼打两个靠近的旋转关键帧后直接播放，再点「应用并关闭」，核对 AE 的时间线渲染。
- 自动测试覆盖无动画段的实时驱动、IK 后应用物理、自动准备所有动画段、保存和读取，以及旧物理缓存迁移。

## Delete 删除所选关键帧（2026-12-05）

- 分别在摄影表和曲线编辑器中用 Shift 多选或框选，按 Delete 删除，再按 Ctrl+Z 一次恢复整组。切换动画段会清理旧选择。时间线 Delete 只处理当前视图的关键帧选择。
- 会话回归覆盖整行和单通道目标、失效和重复选择、相邻关键帧、其他动画段，以及批量撤销和重做。

## 批量添加骨骼物理（2026-12-05）

- 在 Setup 用 Shift 多选或视口框选一组骨骼，点击层级面板「给所选骨骼添加物理」。只补齐缺少的约束，状态栏显示新增骨骼数。按一次 Ctrl+Z 撤销整批。
- 会话回归覆盖批量去重、跳过已有约束、拒绝失效骨骼、撤销和重做。

## T6.2 物理参数面板与骨链预设（2026-12-05）

- 选中带物理约束的骨骼时，属性面板在 Setup 与 Animate 模式下均展示「骨骼物理」调节面板：支持启用开关、作用通道（位移 X/Y、旋转、缩放 X、斜切 X）、惯性、强度、阻尼、质量、风力、重力、速度限制、角度限制与混合度滑块，拖动滑块时视口实时刷新预览，松手后提交为一步可撤销命令并使旧缓存失效。
- 新增 10 套骨链预设（长发、短发、刘海、马尾、裙摆、披风、耳饰、尾巴、胸部、绳子）。在层级面板「骨骼物理」中选中单根骨骼或一条连续骨链后可通过「一键应用骨链预设…」按根部到尖端自动渐变强度、惯性、阻尼、质量与角度限制（Setup 下自动补齐缺少的约束，整条链占一步撤销）；在单个骨骼属性面板中也可直接套用预设。
- 新增会话回归测试覆盖参数校验（Setup/Animate 修改、无效值拒绝、缓存失效与撤销/重做）及全部 10 套骨链预设的梯度分配、链校验与原子撤销；Release 构建 CTest **5/5 通过**，`RigStandalone.exe --autoclose 1500` 正常渲染退出。

## T6.3 物理参数关键帧、全局参数、重置与约束排序（2026-12-05）

- 核心模型升级至 `ARIG` v14（空文档 100 字节，向后兼容 v1–v13 与旧版 24 字节记录）：新增全局物理参数 `PhysicsGlobalSettings`、单骨骼约束 7 项 `useGlobal*` 继承开关、`AnimationClip::physicsTracks`（7 个可动画参数轨道 + `resetTimesSeconds` 重置时刻）以及 `RigDocument::constraintOrder`（IK 与物理约束交错求值顺序；未列出的物理约束默认按父→子拓扑序排列）。
- `core/PhysicsSimulator` 与 `core/PoseEvaluator` 在预模拟和按时间求值时按 `ResolveConstraintOrder()` 依次执行 IK 与物理；物理求值支持逐帧采样单骨骼或全局参数关键帧（如风力随时间渐变）、在重置关键帧时刻清零偏移与速度以消除切镜头/瞬移惯性飞出，并在实时编辑模拟 `BonePhysicsSimulation` 中应用全局参数继承。
- 编辑器增加文档与物理面板下的「全局物理设置」、单约束参数左侧的「全局」继承复选框与 `◆` 关键帧/右键删帧按钮（支持自动 K 帧）、Animate 下的「重置物理 (Reset) ◆」与「全局重置 (Reset) ◆」按钮，以及层级面板「约束顺序」的 `↑`/`↓` 排序入口（全部走命令系统可撤销并自动失效旧缓存）。
- 新增核心与会话测试覆盖全局继承、风力关键帧渐变、重置消除瞬移脉冲、IK/物理前后顺序差异、`ARIG` v14 往返及 v12/v13 迁移；Release 构建 CTest **5/5 通过**，`RigStandalone.exe --autoclose 1500` 正常渲染退出。

## T7.1 核心图钉数据模型与 2D ARAP 稀疏求解器（2026-12-05）

- 引入第三方库 [Eigen 3.4.0](https://gitlab.com/libeigen/eigen)（commit `3147391`，MPL-2.0，纯头文件）至 `external/eigen/`（版本与授权记录于 `external/eigen/VERSION.txt`），仅在 `core/` 内部用于稀疏线性求解。
- 扩展 `Pin`（`id`、`name`、`PinKind::Position/Bend/Starch`、`position`、`targetPosition`、`rotationRadians`、`scale`、`stiffness`、`radius`、`boneId`、`enabled`）及 `Mesh::vertexStiffness`、`Mesh::vertexOverlapDepth`，序列化升级至 `ARIG` v15（空文档保持 100 字节，向后兼容 v1–v14 并将旧 `Pin` 的 `targetPosition` 自动初始化为 `position`）。
- 新增 `core/ArapDeformer.h/.cpp`：实现基于余切权重与 `Eigen::SimplicialLDLT` 预分解的 2D As-Rigid-As-Possible（ARAP）局部-全局迭代求解器，支持重心坐标网格内嵌绑定、位置图钉（Position）、弯曲旋转缩放图钉（Bend）、刚性区域图钉与逐顶点刚度（Starch），以及统一管线函数 `DeformMesh()`（支持 `BonesOnly`、`PinsOnly`、`BonesThenPins` 三种模式并自动变换绑定骨骼的图钉）。
- 将 `render/OffscreenRenderer.cpp` 与 `editor/EditorApp.cpp` 的网格变形入口切换至 `DeformMesh()`；新增 `tests/core_arap.cpp` 覆盖刚体平移/旋转、重心坐标绑定、Bend 旋转缩放、Starch 局部刚化、三种模式管线与 900 顶点稠密网格求解；Release 构建 CTest **5/5 通过**，`RigStandalone.exe --autoclose 1500` 正常渲染退出。

## T7.2 编辑器图钉交互、固定/重叠刷与图钉关键帧动画（2026-12-05）

- 核心动画模型升级至 `ARIG` v16（空文档保持 100 字节，向后兼容 v1–v15）：新增 `PinChannelKind`、`AnimationClip::PinAnimationTrack`（目标 X/Y、局部旋转、局部缩放）、`EvaluateMeshPinsAtTime()` 与 `SortMeshTrianglesByOverlap()`；`render/OffscreenRenderer.cpp` 与编辑器视口共用按时间求值图钉与重叠深度画家排序。
- 新增 `editor/PinCommands.cpp` 与 `SelectionKind::Pin`：提供 `AddPin`（首次在未绑定权重网格上放钉时自动切至 `PinsOnly`，有权重时自动切至 `BonesThenPins`）、`SetPinProperties`、`DeletePin`、`ResetMeshPinTargets`、`SetMeshVertexStiffness`、`SetMeshVertexOverlapDepth`、`SetPinKeyframe` 与 `DeletePinKeyframe`（全部支持撤销/重做，删网格或图钉时自动清理轨道）。
- 编辑器界面接入完整工作流：Setup 下网格属性提供「编辑图钉 (Pin)」，视口顶部弹出专属子工具栏（位置图钉 / 弯曲图钉 / 固定图钉 / 固定刷 / 重叠刷 / 选择移动），带实时顶点着色与笔刷光圈；层级面板显示「图钉」列表，属性面板支持改名、改类型、绑定骨骼、调整弯曲角度/半径/刚度与关键帧（支持自动 K 帧、`◆` 打帧与删帧），Animate 下可直接在视口拖拽图钉实时弯曲网格并自动对齐 AE 渲染。
- 新增测试覆盖 `EvaluateMeshPinsAtTime`、`SortMeshTrianglesByOverlap`、`ARIG` v16 `PinAnimationTrack` 往返及全套图钉会话命令与撤销；Release 构建 CTest **5/5 通过**，`RigStandalone.exe --autoclose 1500` 正常渲染退出。

## T8.1 图钉飘动、图钉物理与时间线图钉关键帧行（2026-12-05）

- 核心模型与序列化升级至 `ARIG` v17（空文档 104 字节，向后兼容 v1–v16 与旧版 24 字节记录）：新增 `PinSwayParams`、`PinPhysicsParams`、`PinPhysicsCacheTrack`、`PinPhysicsClipCache` 与 `RigDocument::pinPhysicsCaches`。
- 扩展 `core/ArapDeformer`：`EvaluateMeshPinsAtTime()` 新增无状态图钉自动飘动（支持频率、像素振幅、方向角、初相、谐波噪声强度及「对齐片段循环」周期对齐）以及已缓存图钉物理偏移按时间插值；新增 `BakePinPhysicsClip()` 与 `FindPinPhysicsCache()`，在骨骼空间或画布空间以 60 Hz 固定步长隐式欧拉阻尼弹簧耦合骨骼驱动运动、风力与重力，并在循环片段预热 3 圈后闭合首尾（`render/OffscreenRenderer.cpp` 通过统一入口自动接入）。
- `EditorSession` 在编辑文档时自动清理过期 `pinPhysicsCaches`，`PreparePhysicsCachesForApply()` 在应用回 AE 前统一烘焙骨骼物理与图钉物理缓存（将烘焙后的骨骼缓存传入 `BakePinPhysicsClip` 以保持骨骼物理与图钉物理驱动同步）；`PinCommands` 校验飘动与物理参数并纳入撤销/重做历史。
- 编辑器界面完善：`DrawPinInspector()` 在勾选「位置」或「弯曲」图钉时展示「图钉自动飘动」（含参考 AE AutoSway 的根→尖端链式波浪预设、逐钉相位延迟、衰减曲线与一键清除）与「图钉物理」实时调节面板；同步修复 Animate 下提交图钉属性或关键帧时旧文档引用悬空引发的崩溃，并确保界面同步基础关键帧坐标不把瞬时飘动/物理偏移回写；Animate 模式下播放无缓存片段时自动生成内存中实时预览缓存；时间线摄影表新增 `[图钉] <名称>` 图钉轨道行，支持直接点行首 `◆` 打帧、点击菱形关键帧跳转以及右键删帧。
- 新增 `core_arap`、`core_serialization` 与 `editor_session` 单元测试覆盖图钉飘动周期对齐、图钉链 AutoSway 渐变波浪与清除/撤销、骨骼驱动图钉物理烘焙与乱序采样、`ARIG` v17 往返/旧版迁移及缓存失效与撤销；Release 构建 CTest **5/5 通过**，`RigStandalone.exe --autoclose 1500` 正常退出。

## T8.2 AE SmartFX、32bpc 浮点渲染与降分辨率/ROI 自适应（2026-12-06）

- 扩展 [OffscreenRenderer.h](file:///D:/ae-rig/render/OffscreenRenderer.h) 与 [OffscreenRenderer.cpp](file:///D:/ae-rig/render/OffscreenRenderer.cpp)：`DocumentRenderRequest` 新增完整画布尺寸（`canvasWidth`/`canvasHeight`）、降采样全幅尺寸（`fullRenderWidth`/`fullRenderHeight`）及局部区域偏移（`roiOffsetX`/`roiOffsetY`），并在 `RenderDocumentToRgba()` 的蒙皮网格、旋转矩形与轴对齐矩形三条绘制管线统一应用缩放与 ROI NDC 坐标变换（未指定时默认 `0`，完全向后兼容）。
- 升级 [RigPiPL.r](file:///D:/ae-rig/ae/RigPiPL.r) 与 [RigPlugin.cpp](file:///D:/ae-rig/ae/RigPlugin.cpp)：`kGlobalOutFlags2` 与 PiPL `OutFlags2` 同步开启 `PF_OutFlag2_SUPPORTS_SMART_RENDER | PF_OutFlag2_FLOAT_COLOR_AWARE`（`0x48801400`），实现 `SmartPreRender()` 与 `SmartRender()`、`SmartPreRenderData` 生命周期释放、`WriteRgbaToOutput()` / `WriteColorFallbackToOutput()` 原生 8bpc / 16bpc / 32bpc（`PF_PixelFloat`）像素输出，并将渲染入口统一到无锁只读、线程安全的 `RenderDocumentToWorld()`（同时支持独立启用图钉飘动/物理时的 AE 时间采样）。
- 更新 [ae_host_sim.cpp](file:///D:/ae-rig/tests/ae_host_sim.cpp)：新增 SmartFX `checkout_layer` / `checkout_output` 模拟、32bpc `PF_PixelFloat` 世界验证、8/16/32bpc 全幅 SmartRender、1/2 降分辨率缩放验证、局部 ROI 切片偏移对比及 4 线程并发 32bpc MFR SmartRender 测试；Release 构建 CTest **5/5 通过**，`RigStandalone.exe --autoclose 1500` 正常退出。

## T9.1 LZ4 预渲染磁盘帧缓存、过期检测与 AE 并发读缓存渲染（2026-12-06）

- 引入官方 [LZ4 v1.10.0](file:///D:/ae-rig/external/lz4/VERSION.txt)（`lz4.c`/`lz4.h`，BSD-2-Clause）至 `external/lz4/` 并接入 `CMakeLists.txt` 与 `render/`。
- 新增 [FrameCache.h](file:///D:/ae-rig/render/FrameCache.h) 与 [FrameCache.cpp](file:///D:/ae-rig/render/FrameCache.cpp)：
  - 基于 `SerializeDocument()` 计算 64 位 FNV-1a 内容哈希（`ComputeDocumentCacheHash()`），连同动画片段、画布尺寸、帧率与循环模式校验缓存状态（有效 / 已过期 / 未生成）；
  - `PreRenderClipToCache()` 按帧离屏渲染并通过 `LZ4_compress_default()` 写盘（`frame_%06u.lz4` + 原子更新 `manifest.bin`），支持进度回调与中途取消清理；
  - `TryReadCachedFrame()` 使用 `thread_local` 解压缓冲实现无锁 MFR 线程安全读取：命中时直接解压整帧或按双线性重采样输出降分辨率/SmartFX 局部 ROI 图块，开启运动模糊请求非整数子帧时自动返回 `false` 退回实时 D3D11 渲染。
- [RigPlugin.cpp](file:///D:/ae-rig/ae/RigPlugin.cpp) 在 `RigUnflatSequenceData` 中随文档保存预计算内容哈希，`RenderDocumentToWorld()` 在实时 D3D11 渲染前优先查询 `TryReadCachedFrame()`，兼容 8/16/32 bpc。
- [EditorApp.cpp](file:///D:/ae-rig/editor/EditorApp.cpp) 在顶部工具栏增加「**预渲染**」按钮、在文档属性面板新增「**预渲染缓存 (LZ4)**」状态块（展示有效/过期/未生成、帧数、磁盘占用、AE 启用开关、后台预渲染与清理缓存），并实现带进度条与「取消」按钮的后台预渲染弹窗（关闭窗口时安全取消并 join 线程）。
- 新增 [render_frame_cache.cpp](file:///D:/ae-rig/tests/render_frame_cache.cpp)（`rig_frame_cache`）与 [ae_host_sim.cpp](file:///D:/ae-rig/tests/ae_host_sim.cpp) 中的 LZ4 缓存命中/降分辨率/子帧回退端到端测试；Release 构建 CTest **6/6 通过**，`RigStandalone.exe --autoclose 1500` 正常退出。

## T9.2 AE 预合成图层导入（含图层效果）与一键刷新同步（2026-12-06）

- 保持工程分层规则：`ae/` 独家封装 AEGP SDK 调用，[EditorApp.h](file:///D:/ae-rig/editor/EditorApp.h) 与 [EditorSession.h](file:///D:/ae-rig/editor/EditorSession.h) 完全不引用任何 AE SDK 头文件。
- 新增 [RigPrecompImport.h](file:///D:/ae-rig/ae/RigPrecompImport.h) 与 [RigPrecompImport.cpp](file:///D:/ae-rig/ae/RigPrecompImport.cpp) 并接入 [ae/CMakeLists.txt](file:///D:/ae-rig/ae/CMakeLists.txt)：
  - `ListProjectPrecomps()`：通过 `AEGP_ProjSuite6` / `AEGP_ItemSuite9` / `AEGP_CompSuite11` 枚举当前工程中的预合成（自动排除效果当前所在的自身合成，记录宽高、帧率与可见图层数）；
  - `RenderPrecompLayers()`：按预合成内图层从底到顶顺序，通过 `AEGP_LayerRenderOptionsSuite2` + `AEGP_RenderSuite5`（`AEGP_RenderAndCheckoutLayerFrame`、`AEGP_MatteMode_STRAIGHT`）为每个激活图层逐层离屏烘焙已应用 AE 效果、遮罩与图层样式后的透明通道像素，转换为直线 Alpha RGBA 并做紧凑包围盒裁切；通过 `AEGP_GetLayerToWorldXform()` 将 2D 位置、缩放（含锚点偏移映射）与旋转角解析回文档画布坐标系（若与当前画布尺寸相同按 1:1 对齐，否则等比缩放居中对齐）并采样图层不透明度。
- 扩展 [EditorSession::ApplyHostLayers()](file:///D:/ae-rig/editor/EditorSession.cpp)：支持通用宿主导入图层落地与按图层名称原地更新（复用与 `ApplyPsdLayers` 一致的合并/更新命令与一步撤销逻辑，在刷新预合成像素与尺寸的同时完整保留已绑定的网格、权重、骨骼、图钉与全部动画关键帧，并自动清除过期物理缓存）。
- 扩展 [EditorApp.h](file:///D:/ae-rig/editor/EditorApp.h)（`HostPrecompInfo`、`listHostPrecomps`、`importHostPrecompLayers`）、[RigPlugin.cpp](file:///D:/ae-rig/ae/RigPlugin.cpp) 宿主回调桥接与 [EditorApp.cpp](file:///D:/ae-rig/editor/EditorApp.cpp) 工具栏按钮（「**导入 AE 预合成**」「**刷新预合成**」）及预合成选择弹窗（含「更新已存在的同名图层 / 保留骨骼与权重」开关；从 AE 首次导入预合成且文档尚无图层时自动对齐画布尺寸与帧率）。
- 在 [editor_session.cpp](file:///D:/ae-rig/tests/editor_session.cpp) 新增 `ApplyHostLayers` 导入、变换映射及保留权重/骨骼刷新像素单元测试；Release 构建下 `Rig.aex`、`RigStandalone.exe` 全部编过，CTest **6/6 通过**，`RigStandalone.exe --autoclose 1500` 正常退出。
- **真机排查进展（`900db6e`、`4b23937`、`ad6b3a8`）**：
  - 修复在 `GlobalSetup` 阶段调用 `AEGP_RegisterWithAEGP`（此前延迟到按钮回调注册无效），新增 `precomp_debug.log` 与弹窗诊断行；
  - 绕开 AE 2026 中 `AEGP_GetNumProjects` 返回 `0` 的异常（直接遍历工程条目 + 从当前合成图层树 BFS 兜底，并允许将当前合成内其他非 Rig 图层列在列表末尾）；
  - 新增 `HostThreadDispatcher`，将 AEGP 枚举与预合成单帧渲染投递回 AE 主线程执行，同时编辑器端保留异步进度条 + 取消弹窗，默认采样时间改为首帧 `0.00 s` 并通过 `AEGP_IsVideoActive` 跳过首帧未激活图层。
  - **原始真机复现**：`01:34:19` 真机日志显示列表枚举（`projItems=17 projComps=2 listed=2`）及 8/8 层 AE 渲染已可在 1 秒内返回 `RenderPrecompLayers: ok compId=22 layers=8`，但紧接着编辑器 UI 线程在 `EditorWindow::DrawUI()`（`ae_rig_editor.log` 报告 `WATCHDOG: UI thread stuck ... frames=264 phase=3`、`editor driver: WARP`）卡死未响应，窗口停留在 `7 / 8 层 88%`。详见 [HANDOFF.md](HANDOFF.md) 顶部排查指南。
- **卡死修复**：默认勾选「按同名更新」时，首次导入新增图层会扩大文档图层列表；下一层错误访问仅为导入前图层分配的匹配表。匹配范围现固定为导入前的图层数。宿主回调在同一把锁内发布结果、完成状态并唤醒等待关闭的编辑器。
- **验证**：旧实现以同名更新模式导入两个图层即触发 SIGSEGV。八层回归覆盖首次导入、混合新增与按名刷新、同批同名层、网格权重保留与撤销。Release CTest 6/6 通过，独立编辑器正常退出，新版 Rig.aex 已安装并校验哈希。用户确认 AE 2026 真机复测通过。

## T9.3 本机 HTTP 与 MCP 接入（2026-12-06）

- 编辑器打开后发布 `%LOCALAPPDATA%\AeRig\editor-endpoint.json`，后台线程只监听 `127.0.0.1`，请求持端点令牌并在编辑器线程按帧执行。关闭时停止监听并清理文件。
- 提供 10 个 MCP 工具，覆盖状态、PNG、批量建骨、网格自动权重、IK、骨骼和图钉飘动物理、骨骼和图钉关键帧及撤销重做。批次复用 `EditorSession` 对单一文档草稿执行命令，失败回滚，成功后只写一条撤销历史。
- Release 构建及 CTest 7/7 通过。`RigStandalone.exe` 的实际窗口已通过默认端点完成 MCP 读取、建骨、撤销、PNG 和关闭清理。新版 `Rig.aex` 已安装至 AE 2026 并校验哈希。客户端配置与 AE 验收步骤见 [AI 接入指南](AI_BRIDGE.md)。
- **AE 真机基础验收**：Codex 通过生产 MCP 脚本连接 RigAuto 合成的 Rig 编辑器，读取 1280×720、25 fps 画布，建临时骨、获取 1024×576 PNG、撤销并核对原骨骼列表。当前文档无素材图层，权重和动画已通过自动化测试，仍待带素材的 AE 工程复测。

## T10.1 PNG 序列导出（2026-12-06）

- 文件菜单支持将当前动画片段导出为原尺寸 RGBA8 PNG 序列。按时间线或 AE 精确帧率采样，从第 1 张编号，片段结束时刻不额外重复输出。
- 后台按需烘焙当前片段的骨骼与图钉物理，使用现有离屏渲染器和与 MCP 共享的 PNG 编码器。导出使用文档快照，完成后才发布新的 `Rig_PNG` 目录，取消会清理暂存帧，重复导出会编号避让。
- Release CTest 7/7 通过。回归使用实际 D3D11/WIC 导出并重新解码 PNG，验证选中片段、分数帧率、透明度、逐帧位移、重复导出和取消。菜单手测步骤见 [编译与安装](BUILD.md#手测-png-序列导出)。

## 发布前界面改版（2026-12-06）

- 深石墨底、浅色文字与青柠绿强调色。绑定与动画切换、撤销重做、导出和应用集中在顶栏。素材导入在「文件」，文档状态在底栏。
- 默认布局为左层级、中间大视口、右属性、底部全宽时间线。层级分骨骼和图层，支持按名称筛骨骼。视口工具竖排，显示选项和缩放集中为下拉项。
- 属性区优先展示选中项的变换。文档背景、物理与预渲染按需展开。时间线集中播放与曲线切换，使用青柠色播放头，并适配当前片段时长。
- Release CTest 7/7 通过。独立编辑器窗口已检查布局、切换动画模式、选中骨骼及导出菜单。新版 Rig.aex 已安装至 AE 2026 并校验哈希。

## 确认图对照校准（2026-12-06）

- 无独立系统标题栏，顶栏空白处可拖动窗口。左侧层级、中间视口、右侧属性和全宽时间线按确认图重新分配空间。
- 时间线默认显示已有关键帧和当前选中的骨骼，FPS 菜单可显示无关键帧骨骼及操作当前片段。展开选中骨骼可查看旋转、位置及其他已打关键帧的属性。
- 独立示例素材 `assets/rig-preview-explorer.png` 使用内置 ImageGen 根据确认图提取，提示词要求仅保留橙色外套探险家、移除骨骼与编辑器元素、使用透明背景。素材只编入独立编辑器。
- Release 构建和 CTest 7/7 通过，已检查独立编辑器真实窗口。验收步骤见 [编译与安装](BUILD.md#手测新版编辑器布局)。

## RainDoll 改名与保存流程（2026-12-06）

- 效果和分类改为 RainDoll，现有工程继续通过 `AERig` 匹配效果。
- 保存写回效果并建立撤销检查点，退出编辑器才由 AE 刷新合成。未保存时关闭可选择保存、放弃修改或返回编辑器。参见 [验收步骤](BUILD.md#4-验证插件真的被-ae-认出来了)。
