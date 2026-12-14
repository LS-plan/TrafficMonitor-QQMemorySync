# TrafficMonitor-QQMemorySync

基于 [TrafficMonitor](https://github.com/zhongyang219/TrafficMonitor) 插件接口（`PluginInterface.h`）开发的任务栏/主窗口快捷同步插件，用于一键触发 **QCE (`qq-chat-exporter`) -> ChatLab -> 高保真按天 Markdown 镜像** 的本地 QQ 聊天记忆同步流程，并实时显示上次同步时间与状态。

## 功能特性

- **实时状态展示**：读取 `sync_status.json`，在任务栏/悬浮窗显示 `就绪`、`同步中...`、`已同步 HH:MM` 或 `同步异常`，悬停提示完整同步摘要。
- **左键/双击一键触发**：静默调用 `sync_now.bat`（无黑框闪烁），自动调用 QCE 本地 API 触发预设会话导出并增量入库。
- **右键快捷菜单**：
  - 立即同步 QQ 记忆（触发导出 + 入库）
  - 仅入库本地最新导出（`--ingest-only`）
  - 打开 QCE WebUI
  - 打开 AI 记忆目录
- **零运行库依赖**：使用 MSVC `/MT` 静态链接 CRT，直接把 `QQMemorySync.dll` 放进 TrafficMonitor 的 `plugins` 目录即可加载。

## 安装方式

1. 从 [Releases](https://github.com/LS-plan/TrafficMonitor-QQMemorySync/releases) 下载对应架构的 `QQMemorySync-x64.zip`（推荐 64 位 TrafficMonitor）或 `QQMemorySync-x86.zip`。
2. 将 `QQMemorySync.dll` 复制到 TrafficMonitor 安装目录下的 `plugins\` 文件夹。
3. 重启 TrafficMonitor，在「插件管理」与「显示设置」中勾选 **QQ 记忆同步**。
4. 如需自定义脚本路径，在 TrafficMonitor 插件配置目录创建 `QQMemorySync.ini`（参考 `QQMemorySync.ini.example`）。

## 本地 MSVC 编译链要求

TrafficMonitor 主程序由 MSVC 编译，`ITMPlugin` 依赖 MSVC C++ 虚函数表 ABI（不能使用 MinGW `g++`）：

- Visual Studio 2022（或 Visual Studio Build Tools 2022）
- 工作负载：**使用 C++ 的桌面开发**（MSVC v143 生成工具 + Windows 10/11 SDK）
- CMake >= 3.20

```powershell
cmake -B build-x64 -G "Visual Studio 17 2022" -A x64
cmake --build build-x64 --config Release
```

## License

MIT
