# AI 开发规则（每次任务前请先阅读）

开发者背景：项目负责人不会写代码，所有操作需要你完成并给出非程序员可执行的验证步骤。
完整规划见 docs/PLAN.md，进度见 docs/PROGRESS.md。一次只做一张任务卡，做完更新 PROGRESS.md 并用 Git 提交。

**接手前先读根目录 `HANDOFF.md`**（给下一个 AI 的交接文档：现状、踩坑、自动化验证工具、工作规则）。

## 开发规则

项目：AE 效果插件。用户在纯色层上添加效果，点击按钮打开模态编辑器窗口，
在窗口内完成 Spine 式骨骼绑定与动画；关闭窗口后插件在该图层上渲染动画。
AE 侧不暴露骨骼参数，不做合成窗口交互。

- C++20，CMake + Visual Studio 2022，仅 Windows x64。
- 目录：core/、render/（D3D11）、editor/（Dear ImGui docking）、ae/（效果插件）、
  tools/standalone/（不依赖 AE 的独立编辑器测试程序）、tests/、docs/。
- core/render/editor 禁止 include AE SDK 头文件。
- 编辑器为模态窗口：在 PF_Cmd_USER_CHANGED_PARAM（按钮）中创建，运行自己的消息循环，
  保存时在宿主线程写回 Sequence Data。模态窗口关闭后，AE 根据隐藏版本号和重渲染标记更新合成。
- 效果插件支持 SmartFX 与多帧渲染（MFR）；渲染路径不得有无锁的全局可变状态；
  支持 8/16/32 bpc。
- 所有修改文档的操作走命令系统（撤销/重做）。
- 变形流水线（core/）：原始网格 → 骨骼变形（关键帧 + 飘动 + 物理 + IK，线性混合蒙皮）
  → 图钉变形（ARAP，图钉可绑定骨骼）→ 输出。每个网格可设为 仅骨骼/仅图钉/叠加。
- 飘动为无状态函数（任意时间可直接求值）；物理为固定步长确定性模拟，
  结果按帧缓存进文档（骨骼/图钉变换，不是图片），AE 渲染时只读取不模拟。
- 序列化格式带版本号，新版本必须能读旧版本。
- 第三方库：Dear ImGui(docking)、glm、Eigen（稀疏求解，用于 ARAP）、CDT、lz4、stb_image、
  nlohmann/json、psd_sdk、doctest。
  禁止使用 Esoteric Software 的 spine-runtimes 代码，禁止复制 AutoSway 脚本代码（只参考功能）。
- 每个任务交付：代码 + 编译步骤 + 自动化测试（如适用）+ 给非程序员的手动验证步骤，
  并更新 docs/CHANGELOG.md。

## 本机环境

- Visual Studio Community 2026 (C++ 工作负载已装)
- CMake：C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe（未加入 PATH）
- Git 2.54，After Effects 2026 (26.2.1)
- After Effects SDK：已放入 external/ae_sdk/（含 Examples/Headers、PiPLtool.exe；SDK 不进 Git）
- Dear ImGui：已 vendor 到 external/imgui/（docking 分支 1.93.2 WIP，commit 记在 VERSION.txt；进 Git）
- 项目目录：D:\ae-rig
- 构建：`cmake --preset vs2026-x64`，然后 `cmake --build build --config Release`；
  产物 `build/bin/RainDoll.aex`；自动化测试 `ctest --test-dir build -C Release`。
  完整步骤见 docs/BUILD.md。
