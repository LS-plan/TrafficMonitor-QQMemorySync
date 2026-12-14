#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

#include <atomic>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>

#include "PluginInterface.h"

namespace {

std::wstring Utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) return L"";
    int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) return L"";
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), &out[0], needed);
    return out;
}

// Lightweight JSON string field extractor (avoids third-party JSON dependencies)
std::string ExtractJsonString(const std::string& json, const std::string& key) {
    std::string pattern = "\"" + key + "\"";
    size_t pos = json.find(pattern);
    if (pos == std::string::npos) return "";
    pos = json.find(':', pos + pattern.size());
    if (pos == std::string::npos) return "";
    pos = json.find('"', pos + 1);
    if (pos == std::string::npos) return "";
    ++pos;
    std::string result;
    while (pos < json.size()) {
        char c = json[pos++];
        if (c == '\\' && pos < json.size()) {
            char next = json[pos++];
            switch (next) {
                case '"': result.push_back('"'); break;
                case '\\': result.push_back('\\'); break;
                case 'n': result.push_back('\n'); break;
                case 'r': result.push_back('\r'); break;
                case 't': result.push_back('\t'); break;
                default: result.push_back(next); break;
            }
        } else if (c == '"') {
            break;
        } else {
            result.push_back(c);
        }
    }
    return result;
}

bool LaunchHiddenBat(const std::wstring& batPath, const std::wstring& extraArgs) {
    std::wstring cmd = L"cmd.exe /c \"\"" + batPath + L"\"";
    if (!extraArgs.empty()) {
        cmd += L" " + extraArgs;
    }
    cmd += L"\"";

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi{};
    std::wstring mutableCmd = cmd;
    BOOL ok = CreateProcessW(
        nullptr,
        &mutableCmd[0],
        nullptr,
        nullptr,
        FALSE,
        CREATE_NO_WINDOW,
        nullptr,
        nullptr,
        &si,
        &pi);
    if (ok) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return true;
    }
    return false;
}

}  // namespace

struct PluginConfig {
    std::wstring syncBatPath = L"D:\\Documents\\QQChatExporter\\scripts\\sync_now.bat";
    std::wstring statusJsonPath = L"D:\\Documents\\QQChatExporter\\scripts\\sync_status.json";
    std::wstring qceUrl = L"http://127.0.0.1:40653/qce";
    std::wstring memoryDir = L"D:\\Documents\\QQChatExporter\\ai-memory";
};

class QQMemorySyncPlugin;

class QQMemorySyncItem : public IPluginItem {
public:
    explicit QQMemorySyncItem(QQMemorySyncPlugin* owner) : m_owner(owner) {}

    const wchar_t* GetItemName() const override { return L"QQ 记忆同步"; }
    const wchar_t* GetItemId() const override { return L"qq_memory_sync_btn"; }
    const wchar_t* GetItemLableText() const override { return L"QQ记忆: "; }

    const wchar_t* GetItemValueText() const override {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_valueText.c_str();
    }

    const wchar_t* GetItemValueSampleText() const override { return L"已同步 00:00"; }

    int OnMouseEvent(MouseEventType type, int x, int y, void* hWnd, int flag) override;

    void SetValueText(const std::wstring& text) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_valueText = text;
    }

private:
    QQMemorySyncPlugin* m_owner;
    mutable std::mutex m_mutex;
    std::wstring m_valueText = L"就绪";
};

class QQMemorySyncPlugin : public ITMPlugin {
public:
    QQMemorySyncPlugin() : m_item(this) {}

    IPluginItem* GetItem(int index) override {
        return index == 0 ? &m_item : nullptr;
    }

    void DataRequired() override {
        std::ifstream ifs(m_config.statusJsonPath, std::ios::binary);
        if (!ifs.is_open()) {
            m_item.SetValueText(L"待初始化");
            std::lock_guard<std::mutex> lock(m_tooltipMutex);
            m_tooltip = L"QQ 记忆同步\n左键点击: 立即同步 4 个核心会话\n状态文件尚未生成";
            return;
        }
        std::ostringstream ss;
        ss << ifs.rdbuf();
        std::string content = ss.str();

        std::string state = ExtractJsonString(content, "state");
        std::string shortText = ExtractJsonString(content, "shortText");
        std::string lastSync = ExtractJsonString(content, "lastSyncBeijing");
        std::string summary = ExtractJsonString(content, "summary");
        std::string err = ExtractJsonString(content, "error");

        m_isSyncing.store(state == "syncing");

        std::wstring display = shortText.empty() ? L"就绪" : Utf8ToWide(shortText);
        m_item.SetValueText(display);

        std::wstring tip = L"QQ 记忆同步（左键点击立即触发）";
        if (!lastSync.empty()) {
            tip += L"\n上次同步: " + Utf8ToWide(lastSync) + L" (北京时间)";
        }
        if (!summary.empty()) {
            tip += L"\n结果: " + Utf8ToWide(summary);
        }
        if (!err.empty()) {
            tip += L"\n异常: " + Utf8ToWide(err);
        }
        std::lock_guard<std::mutex> lock(m_tooltipMutex);
        m_tooltip = tip;
    }

    const wchar_t* GetInfo(PluginInfoIndex index) override {
        switch (index) {
            case TMI_NAME: return L"QQ Memory Sync";
            case TMI_DESCRIPTION: return L"一键触发 QCE 聊天记录导出、ChatLab 增量入库与 AI 记忆 Markdown 同步";
            case TMI_AUTHOR: return L"LS-plan";
            case TMI_COPYRIGHT: return L"Copyright (C) 2026 LS-plan (MIT)";
            case TMI_VERSION: return L"1.0.0";
            case TMI_URL: return L"https://github.com/LS-plan/TrafficMonitor-QQMemorySync";
            default: return L"";
        }
    }

    const wchar_t* GetTooltipInfo() override {
        std::lock_guard<std::mutex> lock(m_tooltipMutex);
        return m_tooltip.c_str();
    }

    void OnExtenedInfo(ExtendedInfoIndex index, const wchar_t* data) override {
        if (index == EI_CONFIG_DIR && data != nullptr && data[0] != L'\0') {
            LoadConfigFromDir(data);
        }
    }

    void OnInitialize(ITrafficMonitor* pApp) override {
        m_pApp = pApp;
        if (m_pApp != nullptr) {
            const wchar_t* cfgDir = m_pApp->GetPluginConfigDir();
            if (cfgDir != nullptr && cfgDir[0] != L'\0') {
                LoadConfigFromDir(cfgDir);
            }
        }
    }

    int GetCommandCount() override { return 4; }

    const wchar_t* GetCommandName(int command_index) override {
        switch (command_index) {
            case 0: return L"立即同步 QQ 记忆（触发导出+入库）";
            case 1: return L"仅入库本地最新导出";
            case 2: return L"打开 QCE WebUI";
            case 3: return L"打开 AI 记忆目录";
            default: return nullptr;
        }
    }

    void OnPluginCommand(int command_index, void* hWnd, void* para) override {
        switch (command_index) {
            case 0: TriggerSync(false); break;
            case 1: TriggerSync(true); break;
            case 2:
                ShellExecuteW(nullptr, L"open", m_config.qceUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                break;
            case 3:
                ShellExecuteW(nullptr, L"open", m_config.memoryDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                break;
            default:
                break;
        }
    }

    void TriggerSync(bool ingestOnly) {
        if (m_isSyncing.load()) {
            if (m_pApp) {
                m_pApp->ShowNotifyMessage(L"QQ 记忆同步正在运行中，请稍候。");
            }
            return;
        }
        m_item.SetValueText(L"触发中...");
        bool ok = LaunchHiddenBat(m_config.syncBatPath, ingestOnly ? L"--ingest-only" : L"");
        if (m_pApp) {
            if (ok) {
                m_pApp->ShowNotifyMessage(
                    ingestOnly ? L"已启动本地导出入库..." : L"已触发 QCE 批量导出与 AI 记忆同步...");
            } else {
                m_pApp->ShowNotifyMessage(L"启动同步脚本失败，请检查 QQMemorySync.ini 路径配置。");
            }
        }
    }

private:
    void LoadConfigFromDir(const std::wstring& dir) {
        std::wstring iniPath = dir;
        if (!iniPath.empty() && iniPath.back() != L'\\' && iniPath.back() != L'/') {
            iniPath.push_back(L'\\');
        }
        iniPath += L"QQMemorySync.ini";

        wchar_t buf[1024]{};
        auto readKey = [&](const wchar_t* key, std::wstring& target) {
            DWORD len = GetPrivateProfileStringW(L"QQMemorySync", key, L"", buf, 1024, iniPath.c_str());
            if (len > 0) {
                target.assign(buf, len);
            }
        };

        readKey(L"SyncBatPath", m_config.syncBatPath);
        readKey(L"StatusJsonPath", m_config.statusJsonPath);
        readKey(L"QceUrl", m_config.qceUrl);
        readKey(L"MemoryDir", m_config.memoryDir);
    }

    QQMemorySyncItem m_item;
    PluginConfig m_config;
    ITrafficMonitor* m_pApp = nullptr;
    std::atomic<bool> m_isSyncing{false};
    mutable std::mutex m_tooltipMutex;
    std::wstring m_tooltip = L"QQ 记忆同步";
};

int QQMemorySyncItem::OnMouseEvent(MouseEventType type, int /*x*/, int /*y*/, void* /*hWnd*/, int /*flag*/) {
    if (type == MT_LCLICKED || type == MT_DBCLICKED) {
        if (m_owner) {
            m_owner->TriggerSync(false);
        }
        return 1;
    }
    return 0;
}

static QQMemorySyncPlugin g_pluginInstance;

extern "C" __declspec(dllexport) ITMPlugin* TMPluginGetInstance() {
    return &g_pluginInstance;
}
