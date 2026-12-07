# RainDoll v0.2.0 发布验收报告

日期：2026-12-06 | 平台：Windows x64 | 兼容宿主：Adobe After Effects 2024–2026（已实机验证 AE 26.2.1）

---

## 一、发布包产物清单

发布压缩包：`build/release/RainDoll-v0.2.0-win64.zip`（约 2.63 MB）

| 文件 | 大小 | 说明 |
|---|---|---|
| `RainDollSetup.exe` | ~2.99 MB | 单文件图形化安装程序（内置 `RainDoll.aex`，自动识别 Adobe MediaCore 与全部 AE 版本、自动提权、自动清理旧版 `Rig.aex`、注册 Windows 卸载项） |
| `RainDoll.aex` | ~2.69 MB | 备用手动安装插件文件（匹配名 `AERig`，效果名 `RainDoll`） |
| `使用说明.txt` | ~1.1 KB | 中文安装、使用、卸载与报错反馈说明 |

---

## 二、二进制与依赖体检（已通过）

- **零外部运行库依赖（静态 CRT `/MT`）**：`dumpbin /DEPENDENTS` 验证 `RainDoll.aex` 与 `RainDollSetup.exe` 均只依赖 Windows 系统自带 DLL，**不需要用户额外安装 Visual C++ Redistributable**。
- **单份安装与零冲突**：已核对本机 `MediaCore\RainDoll\RainDoll.aex` 的 SHA-256 与构建产物一致，无残留旧版 `Rig.aex`。
- **AE 2026 加载日志**：`%APPDATA%\Adobe\After Effects\26.2\Plugin Loading.log` 确认正常识别并加载 `RainDoll.aex`，无 PiPL 或版本号警告。
- **飞书崩溃上报**：已通过本地未入库配置内置飞书机器人与 HMAC-SHA256 签名校验（真机 HTTP 200 验证通过），且不泄露密钥至 Git 仓库。

---

## 三、自动化测试回归（CTest 9/9 全部通过）

| # | 测试套件 | 覆盖范围 | 结果 |
|---|---|---|---|
| 1 | `rig_core_document` | 数据模型、骨骼/蒙皮/IK、动画采样、ARAP 5 类图钉、飘动、物理、PSD、多孤岛网格追踪、`ARIG` v18 与 v1–v17 迁移 | PASS |
| 2 | `rig_plugin_smoke` | `RainDoll.aex` 导出入口、PiPL 资源、名称/分类/匹配名/版本 | PASS |
| 3 | `rig_host_sim` | 假 AE 宿主全生命周期、SmartFX 8/16/32bpc、1/2 降分辨率、ROI、4 线程 MFR、LZ4 缓存、持久化往返 | PASS |
| 4 | `rig_editor_smoke` | 编辑器真实 Win32 + D3D11 + ImGui 渲染与干净关闭 | PASS |
| 5 | `rig_editor_session` | 会话撤销/重做、图层变换关键帧、图钉命令、预合成刷新保权重、视口相机 | PASS |
| 6 | `rig_frame_cache` | LZ4 预渲染磁盘帧缓存、64 位哈希过期检测、PNG 序列导出 | PASS |
| 7 | `rig_ai_bridge` | 本机回环 HTTP + Python MCP stdio 端到端集成 | PASS |
| 8 | `rig_crash_reporter` | 操作轨迹、SEH 崩溃 + `MDMP` 转储、`.arig` 紧急备份与恢复、`.zip` 导出、WinHTTP 飞书卡片/签名、深色原生弹窗无 `WM_QUIT` | PASS |
| 9 | `rig_installer_logic` | AE/MediaCore 目录扫描、沙箱安装逐字节校验、旧版 `Rig.aex` 清理、卸载与内嵌资源逐字节一致性 | PASS |

---

## 四、发版前最终人工抽测清单（供发给外部用户前快速过一遍）

1. **安装与加载**：双击 `RainDollSetup.exe` → 确认安装到 `MediaCore` → 打开 AE 2026 → 新建合成与纯色层 → 添加 **效果 → RainDoll → RainDoll**。
2. **导入与图层**：导入 PSD / PNG / AE 预合成（超画布时验证自适应提示）→ 测试左侧图层「眼睛」与「独奏圆点」。
3. **骨骼与图钉**：自动生成网格（含带悬浮碎片的图层）→ 绑骨 + 自动权重 + 飘动/物理 → 测试 5 类图钉（位置/旋转/缩放/旋缩/固定）、先选中再拖拽、`Delete` 删钉与 `K` 键打帧。
4. **图层动画与渲染**：动画模式拖拽图层移动/旋转/缩放自动打帧 → 保存关闭回到 AE → 预览与渲染队列导出 MP4，确认画面与编辑器一致、无闪烁/崩溃。
5. **崩溃弹窗与反馈**：点击「帮助 → 测试崩溃弹窗」→ 点击「发送报告」确认飞书群收到红色卡片；重启编辑器确认弹出「发现上次崩溃备份」并可一键恢复。
