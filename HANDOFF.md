# AE Rig 接手入口

当前开发交接记录在 [docs/HANDOFF.md](docs/HANDOFF.md)，记录代码进度、安装状态、手测步骤与后续任务（阶段 10）。接手时先读 [AGENTS.md](AGENTS.md) 和该交接记录，再查看 [进度记录](docs/PROGRESS.md) 与 [变更日志](docs/CHANGELOG.md)。

---

# 早期交接记录（第 0 阶段归档）

> 本节保留早期构建与宿主问题的排查记录。当前版本、安装状态和开发顺序请查阅 [最新交接](docs/HANDOFF.md)。

> 写于 2026-12-05。项目负责人不会写代码，接下来的开发由 AI 完成。
> 本文件是「现状 + 踩坑记录 + 工作方法」的交接，读完再动手。
> 必读顺序：本文件 → `AGENTS.md` → `docs/PLAN.md` → `docs/PROGRESS.md` → `docs/CHANGELOG.md` → `docs/BUILD.md`。

---

## 1. 一句话现状

第 0 阶段（技术验证，任务卡 T0.1–T0.6）**全部完成并在真机 AE 2026 中验证通过**：
效果插件能加在纯色层上、点按钮打开 ImGui 编辑器、改颜色后写回并立即重渲染、数据随工程保存、
复制图层互不影响、效果内用 D3D11 离屏渲染内置 PNG、开启多帧渲染（MFR）且渲染视频不崩溃。
下一阶段是第 1 阶段「核心库」（`core/`：数据模型、骨骼、蒙皮、IK、动画采样、序列化、自动化测试）。

- 代码位置：`D:\ae-rig`（Git 仓库，当前分支 `main`，工作区干净）
- 最新提交：本交接文档的提交（最后一张代码任务卡是 `e29e948 T0.6`；用 `git log --oneline -5` 看当前 HEAD）
- 插件已安装到 AE，AE 当前未运行。

---

## 2. 本机环境（重要）

| 项 | 值 |
|---|---|
| 项目目录 | `D:\ae-rig` |
| Visual Studio | Community 2026（不是 2022），CMake 生成器 `Visual Studio 18 2026` |
| CMake 路径 | `C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe`（未加入 PATH） |
| After Effects | 2026 (26.2.1)，中文界面，x64 |
| AE 主程序 | `C:\Program Files\Adobe\Adobe After Effects 2026\Support Files\AfterFX.exe` |
| 插件安装目录 | `C:\Program Files\Adobe\Adobe After Effects 2026\Support Files\Plug-ins\Rig\Rig.aex` |
| AE SDK | `external/ae_sdk/`（**不进 Git**，机器上已有） |
| Dear ImGui | `external/imgui/`（docking 分支，已进 Git） |
| stb_image | `external/stb/stb_image.h`（v2.34，已进 Git） |
| 磁盘缓存 | AE 缓存目录 `F:\aehc`（启动会弹磁盘缓存警告，点「确定」） |

### 构建 / 测试 / 安装命令

```powershell
cd D:\ae-rig
$cmake='C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
& $cmake --preset vs2026-x64          # 首次或 CMakeLists 改动后
& $cmake --build build --config Release
& 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe' --test-dir build -C Release --output-on-failure
powershell -NoProfile -ExecutionPolicy Bypass -File D:\ae-rig\tools\install-plugin.ps1   # 需要 UAC；AE 必须关闭
```

产物：`build\bin\Rig.aex`。安装后**必须重启 AE** 才会加载新插件。

Git 提交身份（本机全局配置不完整，用命令行参数）：

```powershell
git -c user.name=laer -c user.email=laer@local commit -m "T0.x: ..."
```

---

## 3. 已完成的任务卡（T0.1–T0.6）

| 卡 | 交付 | 验收（真机已过） | 提交 |
|---|---|---|---|
| T0.1 | 仓库 + CMake + PiPL 生成；AE 能加载效果 `Rig` | 效果菜单出现 Rig，可加到纯色层 | `f53c760` |
| T0.2 | 「打开编辑器」按钮（SUPERVISE）+ 隐藏版本号参数；渲染输出文档颜色 | 加效果后纯色层变橙色 | `4c4b2ab` |
| T0.3 | 模态 Win32 + D3D11 + ImGui 编辑器（颜色选择器、应用并关闭/取消、Esc） | 窗口能开、能选色、取消不改画面 | `8ee6b6e` + 修复 `6c7331e` `2075a70` `79d2bdc` |
| T0.4 | 应用后写回 Sequence Data、隐藏版本号 +1、请求 AE 重渲染 | 选色应用后纯色层马上变色 | `5023b0a` + 补完 `15292b0` |
| T0.5 | Sequence Data 持久化验证 + 旧版本升级入口 | 保存/重开 AE 颜色还在；复制图层互不影响 | `1637e3d` |
| T0.6 | `render/` D3D11 离屏渲染器 + 内嵌 PNG + MFR | AE 中显示图片；渲染输出视频不崩溃 | `e29e948` |

真机验证都是由 AI 用自动化脚本操作 AE 完成的（见第 6 节），负责人没有手工测。

---

## 4. 代码结构（现状）

```
D:\ae-rig
├─ CMakeLists.txt / CMakePresets.json
├─ cmake\AeSdk.cmake            # 找 VS/SDK、生成 PiPL（cl /P → PiPLtool → cl /P → .rc）
├─ ae\                          # 效果插件（唯一允许 include AE SDK 的目录）
│  ├─ RigPlugin.h / RigPlugin.cpp   # EffectMain、参数、Sequence Data、渲染、编辑器调用
│  ├─ RigPiPL.r                     # PiPL 资源（版本号、Global_OutFlags_2 必须与代码一致）
│  ├─ RigVersion.h                  # 版本号唯一来源 + static_assert 与 PiPL 对齐
│  ├─ RigDocument.h                 # 文档数据（版本号 + 颜色；以后扩展骨骼/动画）
│  ├─ RigStrings.h/.cpp             # 中文 UTF-8 字符串
│  └─ EmbeddedImage.h               # 内置测试 PNG 字节数组（由 assets/test_pattern.png 生成）
├─ editor\                      # ImGui 编辑器（Win32 + D3D11，禁止 include AE 头）
│  └─ EditorApp.h / EditorApp.cpp   # 工作线程、窗口、ImGui、颜色选择器、应用/取消
├─ render\                      # D3D11 离屏渲染器（禁止 include AE 头）
│  └─ OffscreenRenderer.h/.cpp      # 进程级 D3D11 单例（mutex）、PNG→纹理→离屏→读回
├─ external\imgui               # vendored ImGui（进 Git）
├─ external\stb                 # stb_image.h（进 Git）
├─ external\ae_sdk              # AE SDK（不进 Git）
├─ assets\test_pattern.png      # T0.6 内置测试图（128×128 黑边+左红右绿）
├─ tests\                       # 3 个测试程序（见第 7 节）
├─ tools\install-plugin.ps1等   # 安装/卸载插件（PS 5.1 需要 UTF-8 BOM）
├─ docs\PLAN.md / PROGRESS.md / CHANGELOG.md / BUILD.md
└─ build\ae-auto\               # **不进 Git** 的 AE 自动化脚本、日志、截图、测试工程
```

### 运行时架构（现状）

- **效果参数**：`[0] RIG_INPUT`（输入层）、`[1] RIG_OPEN_EDITOR`（按钮，`PF_ParamFlag_SUPERVISE`）、
  `[2] RIG_VERSION`（隐藏滑块 `PF_PUI_INVISIBLE`，磁盘 ID 1/2）。
- **GlobalSetup**：`out_flags2 = PF_OutFlag2_STRINGS_ARE_UTF8(0x40000000) | PF_OutFlag2_SUPPORTS_THREADED_RENDERING(0x08000000) = 0x48000000`；
  PiPL 的 `AE_Effect_Global_OutFlags_2` 必须写 `0x48000000`。
- **数据**：`RigDocument{version=1, reserved, color RGBA}` 存在 Sequence Data，随 AE 工程保存；
  `PF_Cmd_SEQUENCE_RESETUP` 里调用 `UpgradeDocumentIfNeeded()` 做旧版本升级（目前只有 v1）。
- **编辑器**：在按钮的 `PF_Cmd_USER_CHANGED_PARAM` 里 `RunColorEditor()`：
  - 在**独立工作线程**创建窗口/跑消息循环，AE 主线程 `WaitForSingleObject` 阻塞等结果；
  - 消息循环只处理**自己窗口**的消息（`PeekMessageW(&msg, hwnd_, ...)`），不碰 AE 队列；
  - 编辑器用 **WARP（软件 D3D11）**（原因见第 5 节坑 1）；
  - 点「应用并关闭」后：写回文档、`params[RIG_VERSION]->u.sd.value += 1`、
    `PF_ChangeFlag_CHANGED_VALUE`、`out_flags |= PF_OutFlag_FORCE_RERENDER`。
- **渲染（Render）**：MFR 下 `in_data->sequence_data` 为 NULL，必须用 `PF_EffectSequenceDataSuite`
  读只读文档；然后核建 `PngRenderRequest`（背景色=文档颜色，内嵌 PNG 居中 50%），
  调 `render::RenderPngToRgba()`（D3D11 离屏→读回 RGBA8）→ 写 8/16bpc 输出；
  失败时退回纯色填充（不能让 AE 报错）。像素缓冲用 `thread_local`。
- **线程安全**：渲染路径唯一全局可变状态是 `render/` 里的进程级 D3D11 单例，整段操作在 `std::mutex` 下。

---

## 5. 踩过的坑（棘手问题 + 根因 + 解决办法）⚠️ 重点

### 坑 1：编辑器在 AE 进程里用硬件 D3D11 会**死锁**（表现为「未响应」）

- **现象**：编辑器窗口打开后几百毫秒~几秒卡死；诊断日志 `%TEMP%\ae_rig_editor.log` 看门狗报
  `UI thread stuck ... lastMsg=0x0084 frames=N phase=6`（phase 6 = 正在 `Present`），AE 最终被结束。
- **排查过程**：`Present(1,0)` 等 vsync 卡 → 换 `Present(0,0)` 仍卡；独立运行编辑器完全正常。
  最终确认：**在 AE 进程（主线程被模态阻塞 + AE 自己用 OpenGL 界面/显卡驱动锁）里，硬件 D3D11 的
  Present 会死锁**。根因没有 100% 定论（怀疑与 AE 的 OpenGL 上下文/驱动锁有关），但结论稳定。
- **解决**：编辑器默认改用 **WARP 软件 D3D11**（界面简单，实测 6000+ 帧流畅）。
  环境变量 `AE_RIG_EDITOR_HW=1` 可强制硬件（仅排查用，会卡）。
- **教训**：任何在 AE 进程里"呈现到窗口"的 D3D11 都要小心；**离屏渲染（无 swapchain）用硬件没问题**（T0.6 已验证）。

### 坑 2：编辑器关闭后 AE 直接退出（WM_QUIT 泄漏）

- **现象**：点「应用并关闭」后 AE 进程消失。
- **根因**：窗口 `WM_DESTROY` 里调用了 `PostQuitMessage(0)`，把 `WM_QUIT` 留在了线程/AE 的消息队列里。
- **解决**：去掉 `PostQuitMessage`；`WM_DESTROY` 直接返回 0；已加回归测试（关闭后不得有 `WM_QUIT`）。

### 坑 3：编辑器消息循环乱泵 AE 的消息导致卡死

- **根因**：`PeekMessage` 未指定窗口，把 AE 的消息也捞走/转发，AE 状态被破坏。
- **解决**：`PeekMessageW(&msg, hwnd_, 0, 0, PM_REMOVE)` 只处理自己的窗口消息；另加 `AttachThreadInput`
  抢前台正常接收键盘。

### 坑 4：AE 模态弹窗（版本/标志不匹配）会卡住一切自动化

- **现象**：应用效果时 AE 弹「效果版本不匹配（代码版本 0.2，PiPL 版本 1.1）」；
  修完后弹「全局出点标记 2 不匹配（代码 40000000，PiPL 0）」。这些模态弹窗会阻塞脚本/点击。
- **解决**：`ae/RigVersion.h` 单一版本来源 + `static_assert(RIG_PIPL_VERSION_NUMBER == PF_VERSION(...))`；
  PiPL 的 `AE_Effect_Version` 用该宏、`AE_Effect_Global_OutFlags_2` 与代码 `out_flags2` **完全一致**
  （现在 0x48000000 = UTF8 + MFR）。PiPL 生成时把 `.r` 目录加进 cl 预处理 include 路径，才能包含 RigVersion.h。
- **教训**：**改代码里的 out_flags/版本号时，必须同步改 RigPiPL.r**，否则 AE 会在真机弹窗。

### 坑 5：PiPL 生成被 PowerShell 重定向搞坏（UTF-16 / 编码）

- **现象**：`cl /P` 输出重定向到文件再读，中文/编码被 PS 5.1 写成 UTF-16，PiPLtool 解析失败。
- **解决**：CMake 里直接用 `cl /P /Fi<file>` 输出文件，再读文件并去掉 `#line` 行；不要用管道重定向。

### 坑 6：SDK 头文件缺 typedef 导致编译不过

- **现象**：`AEFX_ChannelDepthTpl.h` 用到 `u_char/u_short/PF_TABLE_BITS` 未定义。
- **解决**：在 `ae/RigPlugin.h` 里补 legacy typedef（见文件内注释）。

### 坑 7：静态 CRT（/MT）导致环境变量在插件里读不到

- **现象**：测试进程 `_putenv_s` 设置的环境变量，插件里 `getenv` 读不到（两套 CRT 的 env 不共享）。
- **解决**：插件用 `GetEnvironmentVariableA` 读、测试用 `SetEnvironmentVariableA` 设置。以后跨模块传参注意这点。

### 坑 8：AE 自动化脚本（ExtendScript `-r`）很不稳定

- **现象**：向已运行的 AE 发 `AfterFX.exe -r script.jsx` 时好时坏；启动期发脚本会卡在 Home 界面/弹窗。
- **解决/经验**：
  1. 先正常启动 AE（带工程路径或空），等 `Wait-AeReady`；
  2. 有 `#32770` 弹窗（崩溃恢复/磁盘缓存警告/版本警告）就 `SetForegroundWindow` + 发两次 **Enter**（`SendKey 0x0D`）消掉；
  3. 再发 `-r` 脚本；
  4. 结束用脚本 `app.project.close(DO_NOT_SAVE_CHANGES); app.quit();` **干净退出**；
     **不要随意 `Stop-Process` 杀 AE**，否则下次启动弹「崩溃修复选项」（虽然也能用 Enter 过掉）。
- **辅助**：`build\ae-auto\helpers.ps1` 里有 P/Invoke 封装（见第 6 节）。

### 坑 9：AE 没有工程时，脚本 `newProject()` 后 UI 停在 Home/项目面板空白

- **现象**：脚本创建了工程和合成，但 UI 项目面板空白、合成打不开。
- **解决**：脚本里用 `app.open(new File(path))` 打开已有工程（可靠）；或保存工程后用命令行参数重启 AE。
  `comp.openInViewer()` 在工程完全打开后调用是安全的（启动期 Home 状态调用可能挂）。

### 坑 10：磁盘缓存导致「渲染没调用插件」的假象

- **现象**：改完代码重新渲染，插件日志里没有渲染调用，视频却生成了；以为是代码没生效。
- **根因**：AE 的磁盘缓存（全局 `F:\aehc`，可跨 AE 进程读）命中了旧帧，渲染队列直接复用。
- **解决**：验证渲染路径时**新建合成/纯色层**（改变内容指纹），或复制合成后改参数；
  也可以 `app.purge(PurgeTarget.ALL_CACHES)`（内存缓存）。判断是否真渲染：看 `%TEMP%\ae_rig_render.log`
  （需 `AE_RIG_RENDER_LOG=1`）里有没有 1280×720 的调用。

### 坑 11：AE 自带「带有 Alpha 的 TIFF 序列」输出模板在本机会卡/报错

- **现象**：渲染 TIFF 序列时输出 0 字节、状态 ERR_STOPPED 或卡住。
- **关键**：**用不带本插件的普通合成做对照实验，同样失败** → 是 AE 环境/模板问题，与插件无关。
- **解决**：视频验证改用默认 H.264 MP4；验证画面内容时把 MP4 重新导入 AE 打开（不用 ffmpeg）。

### 坑 12：MFR 下 `in_data->sequence_data` 是 NULL

- **现象**：开启 MFR 标志后，Render 里读文档全是默认值（或崩溃）。
- **解决**：渲染时改用 `PF_EffectSequenceDataSuite1::PF_GetConstSequenceData(in_data->effect_ref, &constHandle)`
  （只读句柄），UI/命令处理路径仍用 `in_data->sequence_data`。见 `RigPlugin.cpp::GetDocumentHandleForRender`。

### 坑 13：16bpc 输出有量化误差

- D3D11 中间是 8bit RGBA，再转 16bpc → 与直接 `0.95*32768` 有 ±1 个 8bit 级的差；
  写测试时对 16bpc 用容差（见 `tests/ae_host_sim.cpp`）。

### 坑 14：AE 色彩管理 → 显示颜色 ≠ 选择器数值

- 编辑器选 `R=0.24,G=0.92,B=0.15`，AE 合成里显示约 `(136,234,123)`。
- 这是 AE 色彩管理把插件写入值按工作空间解释后的显示结果；T0.4 只要求「马上变色」，已接受。
- **后续**：真正渲染/贴图阶段要统一处理色彩空间（记住这个坑，别当成 bug 又"修"一遍）。

### 坑 15：工具链/环境类

- 本会话最初 DSH 沙箱限制只能写 workspace → 需要 **danger-full-access** 才能写 `D:\ae-rig` 和安装插件。
- Git 全局配置了 `http.proxy=127.0.0.1:7890` 但代理没开：联网命令要加 `-c http.proxy= -c https.proxy=`（直连）。
- PowerShell 5.1 脚本 **带中文/UTF-8 内容必须存成 UTF-8 with BOM**（`tools/install-plugin.ps1` 就是）；
  否则中文乱码/脚本报错。
- PowerShell 5.1 不支持三元 `?:` / `??=`，写脚本注意。

---

## 6. AE 真机自动化工具（`build\ae-auto\`，不进 Git）

> 这些是 AI 用来自己操作 AE 的脚本，机器上还在；新 AI 可以直接复用/改造。
> 目录 `D:\ae-rig\build\ae-auto\`。

- `helpers.ps1`：C# P/Invoke 封装，dot-source 后可用：
  - 窗口：`Get-AeWindow`、`Wait-AeReady`、`[AeAuto]::FindWindow`、`ListWindows`、`Dialogs`（`#32770`）、`Title`
  - 操作：`ClickScreen`、`ClickWindow`、`ClickClient`、`DoubleClickScreen`、`DragScreen`、`SendKey`（虚拟键码）
  - 截图/取色：`CaptureScreen`、`CaptureWindow`、`Pixel`、`Save-Screen`
- ExtendScript 脚本（用 `AfterFX.exe -r <脚本>` 调用）：
  - `add_effect.jsx`：新建工程/合成/纯色层并加 Rig 效果
  - `open_compose.jsx`：打开测试工程、打开合成、选中图层
  - `t05_prep.jsx` / `t05_toggle_top.jsx`：复制图层 / 开关顶层眼睛（持久化验证用）
  - `save_and_quit.jsx` / `quit_ae.jsx`：保存工程 / 干净退出 AE
  - `t06_*.jsx`：新建合成渲染、导入 MP4 验证、控制组 TIFF 测试等
- 测试工程：`build\ae-auto\RigAuto.aep`（2 个纯色层各带 Rig 效果：顶层蓝、底层橙）
- 截图证据：`build\ae-auto\*.png`（如 `t06-final-viewer2.png`、`t06-verified-video.png`）

### 日志位置与用途

| 日志 | 位置 | 用途 |
|---|---|---|
| 编辑器 | `%TEMP%\ae_rig_editor.log` | 阶段 `phase=`（0 idle、1 分发消息、2 NewFrame、3 DrawUI、4 Render、5 RenderDrawData、6 Present）+ 看门狗；卡死先看它 |
| 渲染 | `%TEMP%\ae_rig_render.log` | 需设 `AE_RIG_RENDER_LOG=1`；记录 D3D11 初始化/每帧/采样点 |
| AE 插件加载 | `%APPDATA%\Adobe\After Effects\26.2\Plugin Loading.log` | 确认 Rig.aex 是否加载、是否报 PiPL 错误 |
| AE 崩溃 | 事件查看器 Application / `%APPDATA%\Adobe\After Effects\26.2` | 崩溃排查 |

### 环境变量（排查用）

| 变量 | 作用 |
|---|---|
| `AE_RIG_EDITOR_HW=1` | 编辑器改用硬件 D3D11（默认为 WARP，硬件在 AE 里会死锁） |
| `AE_RIG_RENDER_WARP=1` | 插件渲染走 WARP 软件 D3D11（个别显卡异常时用） |
| `AE_RIG_RENDER_LOG=1` | 输出渲染诊断日志（默认关闭，避免渲染 I/O 开销） |
| `AE_RIG_EDITOR_AUTOCLOSE_MS/APPLY/COLOR` | **仅测试用**：编辑器自动关闭、是否模拟应用、颜色 |

---

## 7. 自动化测试现状

`ctest --test-dir build -C Release` → **3/3 通过**：

| 测试 | 内容 |
|---|---|
| `ae_plugin_smoke.cpp` | 冒烟：Rig.aex 能加载、导出入口（EffectMain / PluginDataEntryFunction2）、PiPL 资源存在、插件信息（名称/分类/匹配名/版本）正确 |
| `ae_host_sim.cpp` | 假 AE 宿主：参数表、Sequence Data 生命周期、8/16bpc 渲染、按钮路径无 `WM_QUIT`、T0.4 应用写回、T0.5 保存/重开往返与旧版本升级、MFR 标志；共 **59 项检查全 PASS** |
| `editor_smoke.cpp` | 真实创建编辑器窗口、渲染几帧、自动关闭（用 AUTOCLOSE 钩子） |

注意：假宿主测试里渲染检查是「背景色 + 中央图案采样」，不是整屏纯色（T0.6 起渲染=背景+PNG）。

---

## 8. 已知问题 / 风险（按重要程度）

1. **SmartFX / 32bpc 没做**：目前是经典效果，只支持 8/16bpc。AGENTS.md 要求长期支持 32bpc，
   第 2 阶段做 PSD/图层面板前要评估是否先转 SmartFX（否则 32bpc 合成里 AE 会自动降 16bit）。
2. **编辑器 WARP 是权宜方案**：如果以后编辑器需要复杂 GPU 画面（骨骼网格/PSD 大图），
   研究替代方案（离屏 D3D11 + GDI 呈现，或 DXGI flip 模型），不要在 AE 进程里等 vsync Present。
3. **编辑器是模态**：打开期间 AE 主窗口会显示「未响应」（关闭即恢复），这是设计（E3D 同样），不是 bug。
4. **色彩空间差异**（见坑 14）：后续贴图/渲染统一处理。
5. **`render/` 的单例串行化**：MFR 多线程会排队进同一 D3D11 设备（mutex），功能正确但非并行；
   第 9 阶段性能优化时再考虑每线程设备或共享设备多上下文。
6. **只验证了「复制图层」**：整合成复制、跨工程粘贴未单独验证（机制相同，后续回归时补）。
7. **`core/`、`tools/standalone/` 还不存在**：第 1/2 阶段创建；建好后把现有 `ae/RigDocument.h` 的
   数据模型下沉到 `core/`（注意 `ae/` 可以依赖 core，core 不能 include AE 头）。
8. AE 安装/渲染模板等环境问题（TIFF 模板）与本插件无关，别浪费时间修。

---

## 9. 给下一个 AI 的工作规则（和负责人约定）

1. **一次只做一张任务卡**，不要提前做后面的卡；卡做完：更新 `docs/PROGRESS.md`（勾选+详情）、
   更新 `docs/CHANGELOG.md`、`git commit`（消息以 `T0.x: ` 或阶段号开头）。
2. 交付必须包含**给非程序员的验证步骤**（逐条点击/检查），负责人不会写代码。
3. 遇到构建/网络/权限问题**自己解决**，不要绕过——网络走直连（见坑 15），需要装软件/写 Program Files 前先告知负责人。
4. **UI/渲染相关改动必须自己操作 AE 真机验证**（负责人已明确让 AI 自己操控电脑），用第 6 节的自动化工具；
   验证完截图存档并写进 PROGRESS/CHANGELOG。
5. 不写代码时的探索性步骤（找 SDK API、查文档）可以大胆做；**改代码前先读 AGENTS.md 的目录/依赖规则**。
6. 禁止使用 spine-runtimes 代码、禁止复制 AutoSway 脚本；第三方库只能按 AGENTS.md 清单引入。
7. 序列化格式改布局必须升版本号并在 `UpgradeDocumentIfNeeded()` 里写迁移（新版本要能读旧工程）。
8. 渲染路径禁止无锁全局可变状态（MFR 多线程）；UI 线程不要做重活。

---

## 10. 下一步（第 1 阶段：核心库 `core/`）

PLAN 第 7 节第 1 阶段验收：「AI 运行测试全部通过并提交报告」。

建议拆卡顺序（供负责人确认后再逐张做）：

1. **T1.1 建 `core/` 骨架 + 测试框架（doctest）+ 数据模型 v1**：
   节点（骨骼/网格/顶点/权重/图钉占位）、文档版本、`core` 不依赖 AE；把 `ae/RigDocument.h` 的
   数据模型迁移/扩展到 core（AE 侧只做序列化桥接）。
2. **T1.2 骨骼求解 + 线性混合蒙皮**：骨骼层级世界变换、每顶点蒙皮；单测数值正确性。
3. **T1.3 IK**：两骨/多骨链 IK 求解 + 单测。
4. **T1.4 动画采样**：关键帧/曲线/多段动画、任意时间求值（无状态）；单测。
5. **T1.5 序列化 v1 完整读/写 + 旧版本迁移框架**：字节流 roundtrip、版本升级、单测。
6. **T1.6 命令系统**（撤销/重做）骨架：可先做数据层，编辑器接入在第 2 阶段。

技术选型（AGENTS.md 已定）：glm（数学）、Eigen（ARAP 稀疏求解，第 7 阶段用）、CDT、lz4、
nlohmann/json、psd_sdk、doctest；首次引入这些库时用 CMake FetchContent 或 vendor（注意网络/体积），
在 `docs/CHANGELOG.md` 记录来源与版本。

---

## 11. 关键提交记录

```
e29e948 T0.6: D3D11 离屏渲染内嵌 PNG + 多帧渲染（MFR）：AE 中显示图片、渲染输出视频正常
1637e3d T0.5: Sequence Data 持久化验证（保存/重开颜色保留、复制图层互不影响）+ 旧版本升级入口与回归测试
15292b0 T0.4 补完: 真机 AE 端到端验证通过；修 PiPL 版本/标志不一致、AE 内硬件 D3D11 Present 死锁（编辑器改 WARP）
79d2bdc T0.3 修复: 编辑器改到独立线程运行（解决 AE 里点几下后卡死），加阶段日志与前台焦点
5023b0a T0.4: 应用并关闭后写回颜色、隐藏版本号+1、请求 AE 立即重渲染
2075a70 T0.3 修复: 编辑器消息循环只处理自身窗口消息（修点色板未响应），加 Esc 退出与诊断日志
6c7331e T0.3 修复: 编辑器窗口关闭后不再让 AE 退出（去掉残留的 WM_QUIT），并加回归测试
8ee6b6e T0.3: 按钮打开模态 Win32+D3D11+ImGui 编辑器窗口（颜色选择器 + 应用并关闭/取消）
4c4b2ab T0.2: 添加打开编辑器按钮、隐藏版本号参数，渲染输出文档里的默认颜色
f53c760 T0.1: 搭建仓库与 CMake，编译出可在 AE 中加载的 Rig 效果插件
7e34afc Initial project scaffold
```

---

## 12. 调试速查

- **AE 里效果没变化 / 插件好像没更新**：确认 `tools\install-plugin.ps1` 成功（AE 已关）、重启 AE；
  对比 `build\bin\Rig.aex` 与安装目录文件哈希应一致；看 `Plugin Loading.log` 最后一段 Rig 记录。
- **编辑器卡死**：看 `%TEMP%\ae_rig_editor.log` 的 `phase=`（6=Present）和看门狗；临时用 `AE_RIG_EDITOR_HW` 反证。
- **AE 弹窗挡住自动化**：`SetForegroundWindow(dialog)` 后发两次 Enter。
- **渲染验证看着"没渲染"**：看 `AE_RIG_RENDER_LOG=1` 的日志；换新合成避开磁盘缓存。
- **渲染测试想快速确认输出内容**：渲染成默认 H.264 MP4，再把 MP4 拖进 AE 打开看画面（不需要 ffmpeg）。
- **改 PiPL 后 AE 应用效果弹错**：检查 `AE_Effect_Version` 与 `out_data->my_version`、`AE_Effect_Global_OutFlags_2` 与
  `out_data->out_flags2` 是否完全一致。
