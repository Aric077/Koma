# 让 Claude Code / Codex 控制 Koma（Windows）

工具名称、参数、错误码与原版相同，完整说明见 [`docs/Agent.md`](../docs/Agent.md)。这里只写 Windows 上不同的地方。

1. 新建两个文件夹：一个放允许 Agent 读取的照片，一个放成片。
2. 点 Koma 界面上的“菜单”按钮，选“复制 Agent 配置（MCP）…”，依次选这两个文件夹。
3. 选“复制 Claude Code 命令”或“复制 Codex 命令”，粘贴到终端运行一次；其他客户端用 JSON 配置。

也可以手写：

```powershell
claude mcp add koma -- "C:\路径\Koma.exe" --mcp "C:\照片" "C:\成片" --include-images --editor
```

- 不加 `--editor` 是 8 个后台工具；加上后是 26 个，并且 Koma 窗口要开着，菜单中“允许 Agent 控制编辑窗口”要勾选。
- `--include-images` 会把预览图交给 Agent，而 Agent 可能把它发送到云端模型。
- 窗口控制走只允许本机同一用户访问的命名管道，不开放网络端口。
- 主体选区约需 10 秒，运行时占用约 3.6 GB 内存；天空选区不到 1 秒。
- HEIC 需要系统里的 HEVC 编码器：显卡支持时写 10 位，否则写 8 位，结果里的 `bitsPerChannel` 是实际位数；没有编码器时返回 `export_failed`。HDR gain map 可用于 HEIC 和 JPEG。
- Python 客户端 `tools/koma_agent.py`：第一个参数填 `Koma.exe` 所在的文件夹。

测试：`python windows/tests/agent/run.py <Koma.exe 所在文件夹> <用例>`，用例见该文件。
