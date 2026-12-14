# TrafficMonitor-QQMemorySync

基于 [TrafficMonitor](https://github.com/zhongyang219/TrafficMonitor) V1.86 插件接口（`PluginInterface.h`, API v7）开发的任务栏/主窗口快捷同步插件，用于一键触发 **QCE (`qq-chat-exporter`) -> ChatLab -> 高保真按天 Markdown 镜像** 的本地 QQ 聊天记忆同步流程，并实时显示上次同步时间与下次定时同步倒计时。

## v1.1.0 功能特性

提供 **3 个独立显示项**，可在 TrafficMonitor 的「显示设置」里按任务栏宽度自由勾选：

1. **QQ 同步状态**：显示上次同步时间与下次自动同步剩余时间（如 `QQ记忆: 05:09 余10h34m`，按北京时间 `04:00` / `16:00` 实时倒计时）；左键单击弹出 **Win11 圆角无边框功能浮窗**，双击直接触发同步。
2. **QQ 一键同步按钮**：任务栏 GDI 自绘圆角按钮 **`[同步]`**（随深浅色任务栏自适应，运行中切换为 **`[同步中]`**）；左键单击零弹窗直接触发手动同步。
3. **QQ 下次同步**（可选独立项）：单独显示 `下次同步: 10h 34m`，适合双行任务栏上下对齐布局；左键单击同样弹出功能浮窗。

**功能浮窗内容（点空白处或 `Esc` 自动收起）**：
- 顶部状态徽章 + 上次同步时间与新增条数 + 精确到秒的下次同步倒计时
- **立即手动同步（全部 4 个会话）**
- **仅入库本地最新导出**（`--ingest-only`）
- **打开 QCE WebUI** / **打开 AI 记忆目录**
- **查看同步日志（`sync.log`）**

## 安装方式

1. 从 [Releases](https://github.com/LS-plan/TrafficMonitor-QQMemorySync/releases) 下载对应架构的 `QQMemorySync-x64.zip`（推荐 64 位 TrafficMonitor）或 `QQMemorySync-x86.zip`。
2. 退出 TrafficMonitor，将 `QQMemorySync.dll` 复制到 TrafficMonitor 安装目录下的 `plugins\` 文件夹。
3. 重新启动 TrafficMonitor，在「插件管理」与「任务栏/主窗口显示设置」中勾选所需显示项（如 **QQ 同步状态** 与 **QQ 一键同步按钮**）。
4. 如需自定义脚本路径，在 TrafficMonitor 插件配置目录创建 `QQMemorySync.ini`（参考 `QQMemorySync.ini.example`）。

## 本地 MSVC 编译

```powershell
cmake -B build-x64 -G "Visual Studio 17 2022" -A x64
cmake --build build-x64 --config Release
```

## License

MIT
