# 编译、测试与安装

本文档写给两种人：

- **项目负责人（不写代码）**：照抄下面的命令即可编译；不想敲命令就直接看「安装到 After Effects」一节。
- **以后接手开发的 AI / 程序员**：了解本项目的构建约定。

当前对应任务卡 **T3.2**（第 3 阶段：透明通道自动生成网格、CDT 三角剖分与顶点编辑）。

---

## 0. 需要事先准备的东西

| 东西 | 说明 |
|---|---|
| Visual Studio 2026（Community 即可） | 安装时勾选「使用 C++ 的桌面开发」 |
| After Effects SDK | 已放在 `external/ae_sdk/`（包含 `Examples/Headers`），不需要再下载 |
| After Effects 2026 | 用于最后手动验证 |

> CMake 不用另外安装：用 Visual Studio 自带的那个。
> 路径：`C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe`
>
> Dear ImGui 也不用下载：已经 vendor 在 `external/imgui/`（docking 分支，版本记录在同目录 `VERSION.txt`）。

---

## 1. 编译

打开 PowerShell，复制执行以下命令。

```powershell
Set-Location 'D:\ae-rig'
$cmakeBin = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin'
& "$cmakeBin\cmake.exe" --preset vs2026-x64
& "$cmakeBin\cmake.exe" --build build --config Release
```

编译成功后，插件在：

```
D:\ae-rig\build\bin\RainDoll.aex
```

第一次编译会生成 `D:\ae-rig\build\` 目录；这个目录不用管，也不要提交到 Git（已在 .gitignore 里忽略）。

### Release 和 Debug 有什么区别？

- `--config Release`：平时用这个，AE 里加载的就是它。
- `--config Debug`：排查崩溃时用，速度慢，不要长期装在 AE 里。
- 两个配置输出到同一个位置 `build\bin\RainDoll.aex`，所以后编译的会覆盖先编译的。

---

## 2. 自动测试（不用启动 AE）

```powershell
& 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe' --test-dir 'D:\ae-rig\build' -C Release --output-on-failure
```

看到 `100% tests passed`（完整构建包含 6 个 C++ 测试。检测到 Python 3.9 或更新版本时，还会运行 MCP 集成测试）就说明：

- **rig_core_document**：验证核心文档、骨骼求解、蒙皮、IK、动画采样、文档读写与迁移，以及撤销重做。
- **rig_plugin_smoke**：插件 DLL 能被 Windows 正常加载；导出了 AE 需要的 `EffectMain` 和
  `PluginDataEntryFunction2`；DLL 里正确嵌入了 PiPL 资源；上报的名称/分类是 `Rig`、匹配名是 `AERig`。
- **rig_host_sim**（假宿主测试，T0.2 起）：不启动 AE，自己伪造 AE 的调用环境，验证
  - 参数表：总数 3（输入层 + 「打开编辑器」按钮 + 隐藏版本号），按钮带点击回调；
  - 文档数据（Sequence Data）：创建、接管、释放都正常，默认颜色正确，版本号不认识时安全回退；
  - 渲染：8bpc / 16bpc 都输出文档里的颜色；改文档颜色后渲染跟着变；
  - 按钮点击路径：模拟点「打开编辑器」→ 编辑器窗口打开（自动关闭）→ 关闭后宿主线程没有残留 `WM_QUIT`
    （防止 AE 被插件“带走”直接退出）；
  - 应用路径（T0.4）：模拟保存后关闭→ 颜色写回文档、隐藏版本号 +1、参数被标记为已改变、
    返回 `PF_OutFlag_FORCE_RERENDER`、之后渲染输出新颜色。
- **rig_editor_smoke**（T0.3 起）：真的打开一次编辑器窗口（Win32 + D3D11 + ImGui），
  自动关闭，检查窗口/显卡设备创建成功并至少渲染一帧。运行时会短暂闪一个窗口，属正常现象。
- **rig_editor_session**（T2.1 起）：纯 C++ 单元测试，验证编辑器会话的模式切换、背景色命令撤销/重做、未应用修改追踪与选中项安全清理。

- **rig_frame_cache**：验证 LZ4 帧缓存、降分辨率及 ROI，并解码导出的 PNG 帧核对画布、直通透明度、动画采样、重复导出与取消清理。
- **rig_ai_bridge**：验证真实回环 HTTP、编辑器命令撤销、PNG 与 MCP stdio。客户端配置和 AE 手测步骤见 [AI 接入指南](AI_BRIDGE.md)。

### 手测新版编辑器布局

1. 双击 `build/bin/RainDollStandalone.exe`。首屏应显示完整的探险家示例、「左前臂」以青柠色高亮、时间线停在第 20 帧，下面显示「旋转」和「位置」。在 AE 内可打开应用了 RainDoll 效果的图层检查同一布局。
2. 点击左侧「骨骼」搜索并选中一根骨骼。检查视口高亮、右侧属性、底部选中行。切到「图层」可浏览素材和网格。
3. 在顶栏切换「绑定」和「动画」。通过视口右上角缩放菜单切换覆盖层或适应画布。在时间线试用播放、曲线及「25 fps」菜单中的「适应时间线」。
4. 从顶部命令栏空白处拖动窗口。拖动面板标题可停靠面板，用「视图 → 重置默认布局」恢复。检查「文件」导入与「导出」菜单仍可使用。

### 手测 PNG 序列导出

1. 在 Rig 编辑器切到 **Animate** 并选中要导出的动画。可先用 `build/bin/RainDollStandalone.exe` 的示例文档试用。
2. 点击「文件 → 导出 PNG 序列…」，选择一个输出位置。完成后点击「打开文件夹」。第一帧名为 `frame_000001.png`，分辨率和帧率沿用画布和时间线。
3. 打开第一帧和最后一帧，确认动作不同。在 AE 重新导入时选择第一张 PNG 并勾选「PNG 序列」。按导出时的帧率解释素材，例如两秒的 25 fps 动画会导出 50 帧。
4. 再导出一次，确认新序列在 `Rig_PNG_2`，原序列仍可打开。测试取消时可选较长片段，点击进度弹窗的「取消」，确认没有新增完成目录。

序列按 0 秒、1/帧率、2/帧率等时刻采样，片段尾点等于片段时长时不另存一帧。透明画布会保留直通 Alpha。没有片段时，AE 内按图层时长导出，独立编辑器导出一帧。

### 没有 AE SDK 时单独测试核心库

在仓库根目录打开 PowerShell，复制执行以下命令。测试完成后查看是否显示 `100% tests passed`，且 `rig_core_document` 为 `Passed`。这一步无需打开 After Effects。

```powershell
$cmakeBin = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin'
& "$cmakeBin\cmake.exe" --preset vs2026-x64 -B build/core-only -DAE_RIG_BUILD_PLUGIN=OFF
& "$cmakeBin\cmake.exe" --build build/core-only --config Release
& "$cmakeBin\ctest.exe" --test-dir build/core-only -C Release --output-on-failure
```

---

## 3. 安装到 After Effects 里

### 方法 A（推荐）：双击安装脚本

1. 先确认 After Effects 已经关闭。
2. 双击 `D:\ae-rig\tools\install-plugin.cmd`。
3. 会弹出一个 Windows 的「用户账户控制」窗口，点 **「是」**（因为要往 Program Files 里写文件）。
4. 看到「安装完成」后按回车关闭窗口。
5. 重新启动 After Effects。

安装位置：

```
C:\Program Files\Adobe\Adobe After Effects 2026\Support Files\Plug-ins\Rig\RainDoll.aex
```

卸载：双击 `D:\ae-rig\tools\uninstall-plugin.cmd`，同样点「是」。

### 方法 B：手动复制（不想用脚本时）

1. 关闭 After Effects。
2. 打开 `D:\ae-rig\build\bin\`，复制 `RainDoll.aex`。
3. 打开 `C:\Program Files\Adobe\Adobe After Effects 2026\Support Files\Plug-ins\`，
   将 `RainDoll.aex` 放进 `Rig` 文件夹。升级时把旧 `Rig.aex` 移出插件目录，避免加载两份相同匹配名的插件。
4. 如果 Windows 提示需要管理员权限，点「继续」。
5. 重新启动 After Effects。

---

## 4. 验证插件真的被 AE 认出来了

1. 重启 After Effects，在纯色层上添加「效果 → RainDoll → RainDoll」，再点效果控件中的「打开编辑器」。旧版工程可直接打开原效果，内部匹配名仍为 `AERig`。
2. 点左侧「文档设置」，展开右侧「画布背景」，拖动颜色后按 Ctrl+S。确认窗口保持打开，状态栏显示「已保存」。
3. 换成另一种颜色再点「关闭」。先试「取消」，确认回到编辑器；再次关闭时选「不保存」。主合成和重新打开的编辑器应使用第 2 步保存的颜色。
4. 再改一次，直接关闭并选「保存并关闭」。在 AE 按 Ctrl+S 保存 `.aep`，重新打开工程后应看到最后保存的颜色。

### 可选：验证保存 / 重开 / 复制图层（T0.5）

（AI 已在真机上自动验证过，这里给你自己复查用）

1. 给纯色层加 RainDoll 效果，打开编辑器选个颜色，点「保存」再点「关闭」；
2. 选中这一层按 **Ctrl+D** 复制图层，给复制出来的层应用另一个颜色；
3. **文件 → 保存**，关闭 AE，再重新打开这个工程；
4. 应该看到：
   - 两层的颜色都**还在**（保存/重开成功）；
   - 点掉上面那层的「眼睛」（隐藏），下面那层的颜色**不变**（复制出来的图层数据互不影响）。
> 说明：插件的自动端到端验证已经由 AI 在本机 AE 里做过（点按钮→选色→应用→确认变色/AE 不退出）。
> 你自己再走一遍上面的步骤即可确认。

### 验证 T0.6：D3D11 离屏渲染 + 多帧渲染（MFR）

1. 给纯色层加 Rig 效果，合成画面应该显示：**纯色层文档颜色做背景 + 画面中央一个红/绿测试图案**（四周黑边）。
2. 合成 → **添加到渲染队列**；输出模块保持默认（H.264 / MP4 即可），选一个输出路径；
   点「渲染」。渲染项状态应该是「完成」，能生成 3 秒左右的 MP4 视频（AE 不崩溃、不弹错误）。
3. （可选）把渲染出的 MP4 拖回 AE 打开，画面应该同样是「背景色 + 红/绿图案」。

> 说明：AE 自带的「带有 Alpha 的 TIFF 序列」输出模板在本机会卡住/报错（用没有插件的普通合成对照也一样），
> 这是 AE 环境问题，与插件无关，所以视频验证用 H.264 MP4。

#### 相关环境变量（排查用，普通使用不需要设置）

- `AE_RIG_RENDER_WARP=1`：强制渲染走软件 D3D11（WARP）。个别显卡上如果渲染异常/卡住可以试它。
- `AE_RIG_RENDER_LOG=1`：在 `%TEMP%\ae_rig_render.log` 输出渲染诊断日志（默认关闭，避免渲染开销）。
如果「效果」菜单里找不到 RainDoll，看下一节的排错。

---

## 5. 排错

### 编译时报「找不到 After Effects SDK」

确认 `D:\ae-rig\external\ae_sdk\Examples\Headers\AE_Effect.h` 存在。
如果 SDK 放在别处，可以加参数指定：

```
cmake --preset vs2026-x64 -DAE_RIG_SDK_DIR=你的SDK路径
```

### 编译时报「找不到用于生成 PiPL 的 cl.exe」

用 Visual Studio 自带的 CMake（本文档第 1 节的完整路径），它知道去哪里找编译器。
如果还是不行，手动指定：

```
cmake --preset vs2026-x64 -DAE_RIG_MSVC_CL="C:\...\VC\Tools\MSVC\...\bin\Hostx64\x64\cl.exe"
```

### 编辑器使用软件渲染（WARP）的说明

编辑器默认用 **WARP（软件 D3D11）** 渲染。原因：在 AE 进程里用硬件 D3D11 的 `Present` 会死锁
（实测卡住，日志 `phase=6`），而编辑器界面很简单，WARP 完全够用（实测 6000+ 帧流畅）。
想实验硬件渲染可设置环境变量 `AE_RIG_EDITOR_HW=1`（可能仍会卡，仅用于排查，不建议日常使用）。

另外：AE 的色彩管理会让「画面显示的颜色」和选择器里的数值略有差异，这是正常的，不影响使用。

### 编辑器窗口「未响应」

先按 **Esc** 退出当前工具或请求关闭窗口。如果有未保存修改，会出现关闭确认。
如果仍然卡住，请把 `C:\Users\laer2\AppData\Local\Temp\ae_rig_editor.log` 发给 AI，
里面有最后一次处理的消息号、卡住时长和 `phase=`（卡在哪一步），能帮助定位。

> 编辑器窗口打开期间，**AE 主窗口显示「未响应」是正常的**（模态窗口，AE 在等编辑器关闭）。
> 只要编辑器窗口本身能正常点，就不用管；关掉编辑器后 AE 恢复正常。

### 点「应用并关闭」后 AE 退出（已修复）

T0.3 早期版本有这个 bug（编辑器窗口销毁时把 `WM_QUIT` 留给了 AE）。修复后 `ctest` 里加了专门的回归测试。
如果复测还出现 AE 退出，请立刻告诉 AI（附上 `C:\Users\laer2\AppData\Roaming\Adobe\After Effects\26.2\Plugin Loading.log` 和操作步骤）。

### 点「打开编辑器」没有弹窗 / 弹窗报错

- 编辑器用的是 D3D11 硬件渲染，如果显卡驱动异常或处于远程桌面环境，可能创建失败；
  这时 AE 会弹出一个错误提示（例如「创建 D3D11 设备失败」），把提示内容发给 AI。
- 如果 AE 直接卡住且没有窗口出现，请强制结束 AE 后把情况告诉 AI。

### AE 里看不到 Rig 分类

1. 确认 `C:\Program Files\Adobe\Adobe After Effects 2026\Support Files\Plug-ins\Rig\RainDoll.aex` 真的存在。
2. 完全退出 AE（不是最小化），再重新启动。
3. 打开 AE 的插件加载日志：

   ```
   C:\Users\<用户名>\AppData\Roaming\Adobe\After Effects\26.2\Plugin Loading.log
   ```

   搜索 `RainDoll.aex`：
   - 有 `Loading ...\RainDoll.aex` 且后面没有报错 → 插件加载了；
   - 有 `Plugin ... could not be loaded` 之类的报错 → 把日志发给 AI 排查。
4. 确认 AE 是 2026 版、64 位（本项目只有 x64 插件）。
5. 启动 AE 时如果弹出「磁盘缓存文件夹空间不足」警告，点「确定」继续即可；
   那是 AE 自己的磁盘缓存设置问题，和插件无关。
6. 如果弹出「崩溃修复选项」，说明上次 AE 没有正常关闭：
   点「继续」正常启动即可（不要选「以安全模式启动」，安全模式会禁用第三方插件）。

### 安装脚本打不开 / 一闪而过

`tools\install-plugin.ps1` 必须保存为 **UTF-8 带 BOM** 编码，Windows PowerShell 才能正确读取中文；
如果以后用别的编辑器改过这个文件，请用记事本「另存为」时选择「UTF-8 带 BOM」。

### 冒烟测试失败

把 `ctest` 的输出整段发给 AI。常见原因：改坏了 `ae/RigPiPL.r`（名称、匹配名没有成对修改）。

---

## 6. 给开发者的说明（构建结构）

```
CMakeLists.txt          顶层：C++20、仅 Windows x64、引入 cmake/AeSdk.cmake
CMakePresets.json       VS 2026 x64 预设
cmake/AeSdk.cmake       找 SDK / 找 cl / 生成 PiPL 资源 / 插件目标公共设置
ae/CMakeLists.txt       效果插件目标 RigAex -> build/bin/RainDoll.aex
ae/RigPlugin.h/.cpp     插件入口（参数表、Sequence Data、渲染）
core/RigDocument.h      内存文档（骨骼、网格、顶点权重、图钉和动画段）
core/DocumentHistory.*   执行文档命令并管理撤销和重做
core/DocumentSerialization.*  核心文档 v1 读写与旧版颜色记录迁移
core/RigAnimation.h     动画段、骨骼通道及关键帧曲线
core/AnimationSampler.* 校验动画段并按任意时间生成骨骼局部姿态
core/BoneTransforms.*  求解骨骼世界变换（AE SDK 无关）
core/InverseKinematics.*  将 IK 目标转换为骨骼姿态
core/IkGeometry.*       两骨解析求解与多骨位置求解
core/Skinning.*         根据骨骼姿态计算蒙皮后的顶点坐标
ae/RigSequenceData.h    AE Sequence Data v1（版本号 + 颜色）
ae/RigVersion.h         插件版本号唯一来源（代码 my_version 与 PiPL 版本号必须一致）
ae/EmbeddedImage.h      内置测试 PNG（由 assets/test_pattern.png 自动生成；T0.6）
ae/RigPiPL.r            插件在 AE 效果菜单里的注册信息（名称、分类、匹配名）
ae/RigStrings.cpp       效果显示文字（UTF-8 中文）
editor/EditorApp.h/.cpp 编辑器窗口（Win32 + D3D11 + Dear ImGui；不含 AE 头文件）
external/imgui/         vendored Dear ImGui（docking，版本见 VERSION.txt）
render/OffscreenRenderer.cpp/.h  D3D11 离屏渲染（mutex 保护的进程级单例，MFR 线程安全）
assets/test_pattern.png   内置测试图片源文件（生成 ae/EmbeddedImage.h）
external/stb/stb_image.h  PNG 解码（单头文件，公共领域）

tests/core_document.cpp   核心文档模型测试（doctest）
tests/core_commands.cpp   文档命令、撤销和重做测试（doctest）
tests/core_animation.cpp  动画插值、随机跳帧与循环测试（doctest）
tests/core_ik.cpp         IK 目标、可达范围与姿态验证（doctest）
tests/core_serialization.cpp  字节布局、文档往返与迁移测试（doctest）
tests/core_skinning.cpp   世界变换与蒙皮数值测试（doctest）
tests/ae_plugin_smoke.cpp  冒烟测试：DLL/PiPL/入口
tests/ae_host_sim.cpp      假宿主测试：参数表 / 文档数据 / 8、16bpc 渲染
tests/editor_smoke.cpp     编辑器窗口测试：真实打开窗口、渲染一帧、自动关闭
tools/                  安装 / 卸载到 AE 的脚本
```

几个必须遵守的约定：

- `ae/RigPiPL.r` 和 `ae/RigPlugin.cpp` 里的 **名称 / 分类 / 匹配名必须一致**；
- **匹配名（AERig）一旦发布就不能改**，否则旧工程里用过的效果会变成「丢失的效果」；
- 插件使用静态 CRT（`/MT`），保证换电脑后不依赖额外运行库；
- 生成的 `.rc` 在 `build/ae/generated/` 里，不要手动改；
- AE 持久化格式（`ae/RigSequenceData.h`）和核心内存模型（`core/RigDocument.h`）各有版本号。修改 AE 持久化格式时，
  在 `ae/RigPlugin.cpp` 的 `UpgradeDocumentIfNeeded()` 处理旧工程迁移。
- 插件版本号只改 `ae/RigVersion.h`：代码的 `my_version` 和 PiPL 的 `AE_Effect_Version` 必须一致，
  否则 AE 应用效果时会弹「版本不匹配」；`RigPlugin.cpp` 里有 static_assert 兜底；
- PiPL 的 `AE_Effect_Global_OutFlags_2` 必须包含 `0x40000000`（UTF-8 标志），要和 GlobalSetup 一致；
- 中文参数名依赖 `PF_OutFlag2_STRINGS_ARE_UTF8`（在 `GlobalSetup` 设置），不要删掉；
- `editor/` 不允许包含 AE SDK 头文件：AE 相关逻辑放 `ae/`，编辑器只接收/返回普通数据结构；
- 第三方依赖都放在 `external/`：AE SDK 不进 Git，Dear ImGui 是 vendored（进 Git，保证离线可编译）。

## 7. 核心文档字节格式

核心库的 v1 文档以四字节 `ARIG` 和一个小端 `uint32` 版本号起始。整数、IEEE 754 单精度和双精度数值均按小端写入。字符串由 `uint32` 字节数和原始字节组成，列表由 `uint32` 元素数和依次排列的记录组成。

| 记录 | 字段顺序 |
|---|---|
| 文档 | RGBA、骨骼列表、网格列表、动画段列表 |
| 骨骼 | ID、名称、父级 ID、平移 XY、旋转、缩放 XY、斜切 XY、长度 |
| 网格 | 名称、变形模式、顶点列表、三角形索引列表、图钉列表 |
| 顶点 | 位置 XY、UV、四组骨骼 ID 和权重 |
| 图钉 | 位置 XY、骨骼 ID |
| 动画段 | 名称、时长、骨骼轨道列表 |
| 骨骼轨道 | 骨骼 ID、平移 X/Y、旋转、缩放 X/Y、斜切 X/Y 的关键帧列表 |
| 关键帧 | 时间、值、插值类型、曲线控制点 X1/Y1/X2/Y2 |

时长和关键帧时间使用双精度，其余连续数值使用单精度。变形模式和插值类型各用一个 `uint32`，依次编码为 0、1、2，具体含义见 `RigDocument.h` 和 `RigAnimation.h`。读取器检查长度、枚举和数值能否解码。骨骼关系、网格引用和动画关键帧顺序由使用这些数据的模块验证。

核心读取器也接受第 0 阶段的 24 字节颜色记录。旧版 v1 保留 RGBA，v0 回退到默认颜色。读取后可用 `SerializeDocument` 写成完整的 `ARIG` 文档。T1.5 的验证直接调用核心库，AE 的工程保存路径仍使用原有颜色记录。

## 8. 核心文档命令

`DocumentHistory` 由单个编辑会话持有。编辑操作通过 `Execute` 接收文档草稿，在同一命令中可同时修改骨骼、网格和动画。回调返回 `Applied` 时提交草稿，返回 `NoChange` 或 `Rejected` 时丢弃。回调抛出异常时，文档与历史均保留原样，异常交给调用者。

撤销和重做直接恢复已提交的快照。撤销后成功提交新命令会清除原有重做记录。历史默认保留 64 步，构造时可指定限制。设为 0 时仍可执行编辑，历史不保留撤销记录。`Document()` 返回当前文档的只读视图。历史更新后请重新获取视图及命令标签。

## 9. 当前进度

- [x] T0.1 仓库与 CMake，插件可被 AE 加载
- [x] T0.2 打开编辑器按钮 + 隐藏版本号 + 输出文档颜色
- [x] T0.3 模态 ImGui 窗口（Win32 + D3D11 + 颜色选择器）
- [x] T0.4 应用并关闭后写回数据、版本号 +1、立即重渲染
- [x] T0.5 Sequence Data 持久化（保存/重开、复制图层互不影响）
- [x] T0.6 D3D11 离屏渲染 + 多帧渲染（AE 显示内置图片、渲染视频正常）

详细见 `docs/PROGRESS.md`。
