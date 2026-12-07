# 用 AI 操作 Rig 编辑器

T9.3 提供两个接口。Rig 编辑器启动后在本机回环地址开启 HTTP 服务。MCP 客户端通过 Python 脚本启动 stdio 连接，脚本把工具调用转发给当前打开的编辑器。

## 在 AE 中验证

1. 按 [编译与安装](BUILD.md) 安装新版插件。重启 AE，在测试工程的纯色层上打开 Rig 编辑器，导入一个有透明通道的素材，保持在 **Setup** 模式。
2. 在下方为任意一个本机 MCP 客户端添加 `ae-rig`，然后让它执行：“调用 `rig_state`，告诉我画布尺寸和图层名称。”
3. 让 AI 调用 `rig_edit_bones` 创建一根骨骼，再调用 `rig_auto_mesh_weight` 绑定素材。每次调用后，检查层级或视口。按一次 Ctrl+Z 应撤销整次绑定，再按一次应撤销建骨。
4. 重做后，让 AI 调用 `rig_keyframes`，新建两秒动画并设置两个旋转关键帧，再用 `rig_viewport` 预览其中一帧。也可以到编辑器的 **Animate** 模式查看时间线。
5. 点击「应用并关闭」，确认更改写回 AE。关闭时端点文件会被清理，MCP 工具会提示先打开编辑器。再次打开编辑器后，同一个客户端会自动发现新的端口和令牌。

可以先用 `D:\ae-rig\build\bin\RigStandalone.exe` 练习。它带有示例文档，不需要启动 AE。

## 配置 MCP 客户端

在同一台 Windows 电脑上安装 Python 3.9 或更新版本。PowerShell 里的 `(Get-Command python).Source` 可以查到 Python 的完整路径。下面的示例使用本机的 `C:\Python314\python.exe`，安装位置不同时替换该路径。脚本使用 Python 标准库。

### Antigravity 与 Cursor

Antigravity IDE 可通过智能体面板的 **MCP Servers → Manage MCP Servers → View raw config** 编辑配置。Cursor 支持在工程中编辑 `.cursor/mcp.json`。如果文件中已有 `mcpServers`，只把 `ae-rig` 条目加到现有对象里。保存后刷新客户端的 MCP 工具列表。配置格式见 [Antigravity MCP 文档](https://antigravity.google/docs/mcp) 和 [Cursor MCP 文档](https://cursor.com/docs/context/mcp)。

```json
{
  "mcpServers": {
    "ae-rig": {
      "command": "C:/Python314/python.exe",
      "args": ["D:/ae-rig/tools/mcp/ae_rig_mcp.py"]
    }
  }
}
```

### Claude Code

在 PowerShell 执行以下命令，然后在 Claude Code 输入 `/mcp` 查看状态。命令格式见 [Claude Code MCP 文档](https://code.claude.com/docs/en/mcp)。

```powershell
claude mcp add --transport stdio --scope user ae-rig -- 'C:/Python314/python.exe' 'D:/ae-rig/tools/mcp/ae_rig_mcp.py'
```

## HTTP 与工具对照

编辑器打开后，`%LOCALAPPDATA%\AeRig\editor-endpoint.json` 提供 `url`、`port`、`token`、`pid` 和 `docTitle`。每次打开会生成新的令牌并选择可用端口。服务只监听 `127.0.0.1`，而且每个 Windows 用户同时只有一个编辑器占用此端点文件。HTTP 请求需要 `Authorization: Bearer <token>`，POST 使用 `Content-Type: application/json`。

| HTTP | MCP 工具 | 用途 |
|---|---|---|
| GET `/v1/state` | `rig_state` | 读取画布、图层包围盒、骨骼、网格权重概况、图钉、动画和预设索引 |
| GET `/v1/viewport.png?clip=0&time=0.5` | `rig_viewport` | 读取当前或指定动画姿态的透明 PNG，最长边限制为 1024 像素 |
| POST `/v1/bones/batch` | `rig_edit_bones` | 批量创建、更新或删除骨骼 |
| POST `/v1/rig/auto_mesh_weight` | `rig_auto_mesh_weight` | 为指定图层生成网格并绑定骨骼，有现成网格时直接计算权重 |
| POST `/v1/ik` | `rig_ik` | 创建或修改一至两根相连骨骼的 IK |
| POST `/v1/sway` | `rig_sway` | 配置骨骼链或图钉自动飘动，也可以应用 `rig_state` 中的对应预设 |
| POST `/v1/physics` | `rig_physics` | 覆盖单根骨骼或图钉的参数，或应用物理预设 |
| POST `/v1/keyframes/batch` | `rig_keyframes` | 在同一片段中写入骨骼或图钉关键帧，可在批次内新建片段 |
| POST `/v1/history/undo`、`/v1/history/redo` | `rig_undo`、`rig_redo` | 撤销、重做 |

ID 和索引取自 `rig_state`。动画与网格索引从 0 开始，图层、图钉和骨骼 ID 从 1 开始，父骨骼 ID 为 0 表示根骨。画布原点在左上，X 向右、Y 向下。骨骼的平移坐标相对于父骨，根骨使用画布坐标。图钉目标使用画布像素，角度使用顺时针弧度，时间使用秒。

骨骼、网格、IK、飘动和物理编辑在 **Setup** 模式执行。关键帧和预览可在两个模式使用。建骨和关键帧批次在同一份草稿中执行，整批成功后才加入撤销历史。

### 直接调用示例

在 Rig 窗口打开时，用 PowerShell 读取画布和图层。令牌由脚本从端点文件读取。

```powershell
$rigEndpoint = Get-Content "$env:LOCALAPPDATA\AeRig\editor-endpoint.json" -Raw | ConvertFrom-Json
$rigHeaders = @{ Authorization = "Bearer $($rigEndpoint.token)" }
$rigState = Invoke-RestMethod -Uri "$($rigEndpoint.url)/v1/state" -Headers $rigHeaders
$rigState.canvas
$rigState.layers
```

批量建骨时，`ref` 用来引用同批次前面创建的骨骼。返回值中的 `createdIds` 与创建操作顺序一致。

```json
{
  "operations": [
    {"op":"create","name":"Body","ref":"body","translation":[120,150],"length":40},
    {"op":"create","name":"Arm","parent":"body","translation":[40,0],"length":30}
  ]
}
```

关键帧可以省略 `clip` 以使用当前片段，或传 `newClip` 创建片段。插值可用 `hold`、`linear` 和 `bezier`。

```json
{
  "newClip":{"name":"Wave","duration":2},
  "keys":[
    {"boneId":2,"channel":"rotation","time":0,"value":0,"interpolation":"linear"},
    {"boneId":2,"channel":"rotation","time":1,"value":0.5,"interpolation":"bezier"}
  ]
}
```

常见响应中的 `changed` 表示是否产生变更，`generation` 可用来判断两次读取之间文档是否变化。收到 409 时切换到 Setup，收到 422 时用 `rig_state` 检查 ID 和当前绑定关系。编辑器忙时，尚未执行的请求可能收到 503，可以松开正在操作的控件后重试。客户端连接超时后应先读取状态，确认上次操作是否生效。

## 自动化验证

安装 Python 后执行 [构建命令](BUILD.md)，再运行 `ctest --test-dir build -C Release -R rig_ai_bridge --output-on-failure`。测试通过真实回环连接启动一份独立 EditorSession，验证 HTTP 鉴权、原子建骨、权重、IK、飘动和物理预设、骨骼和图钉 K 帧、PNG、撤销重做以及 MCP 子进程协议。
