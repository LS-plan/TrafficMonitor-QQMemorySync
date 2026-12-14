#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

#include <atomic>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#include "PluginInterface.h"

namespace {

HINSTANCE g_hInstance = nullptr;

std::wstring Utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) return L"";
    int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) return L"";
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), &out[0], needed);
    return out;
}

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

int ExtractJsonInt(const std::string& json, const std::string& key, int fallback = 0) {
    std::string pattern = "\"" + key + "\"";
    size_t pos = json.find(pattern);
    if (pos == std::string::npos) return fallback;
    pos = json.find(':', pos + pattern.size());
    if (pos == std::string::npos) return fallback;
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) ++pos;
    bool neg = false;
    if (pos < json.size() && json[pos] == '-') {
        neg = true;
        ++pos;
    }
    int val = 0;
    bool any = false;
    while (pos < json.size() && json[pos] >= '0' && json[pos] <= '9') {
        val = val * 10 + (json[pos] - '0');
        any = true;
        ++pos;
    }
    if (!any) return fallback;
    return neg ? -val : val;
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

bool IsAppsDarkTheme() {
    DWORD val = 1;
    DWORD sz = sizeof(val);
    if (RegGetValueW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"AppsUseLightTheme",
            RRF_RT_REG_DWORD,
            nullptr,
            &val,
            &sz) == ERROR_SUCCESS) {
        return val == 0;
    }
    return false;
}

void ApplyWin11RoundedCorners(HWND hwnd) {
    HMODULE hDwm = LoadLibraryW(L"dwmapi.dll");
    if (!hDwm) return;
    using FnDwmSetWindowAttribute = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    auto fn = reinterpret_cast<FnDwmSetWindowAttribute>(GetProcAddress(hDwm, "DwmSetWindowAttribute"));
    if (fn) {
        const DWORD DWMWA_WINDOW_CORNER_PREFERENCE_VAL = 33;
        const DWORD DWMWCP_ROUND_VAL = 2;
        fn(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE_VAL, &DWMWCP_ROUND_VAL, sizeof(DWMWCP_ROUND_VAL));
    }
    FreeLibrary(hDwm);
}

int GetWindowDpiSafe(HWND hwnd) {
    HMODULE hUser = GetModuleHandleW(L"user32.dll");
    if (hUser) {
        using FnGetDpiForWindow = UINT(WINAPI*)(HWND);
        auto fn = reinterpret_cast<FnGetDpiForWindow>(GetProcAddress(hUser, "GetDpiForWindow"));
        if (fn && hwnd) {
            UINT dpi = fn(hwnd);
            if (dpi >= 72 && dpi <= 480) return static_cast<int>(dpi);
        }
    }
    HDC hdc = GetDC(hwnd);
    int dpi = hdc ? GetDeviceCaps(hdc, LOGPIXELSX) : 96;
    if (hdc) ReleaseDC(hwnd, hdc);
    return dpi > 0 ? dpi : 96;
}

struct NextSyncInfo {
    long long remainingSeconds = 0;
    std::wstring shortCountdown;   // e.g. 10h34m
    std::wstring mediumCountdown;  // e.g. 10h 34m
    std::wstring fullCountdown;    // e.g. 10小时34分12秒后 (北京 16:00)
    std::wstring nextSlotLabel;    // e.g. 北京 16:00
};

// Schedule: every 12h starting 04:00 Beijing Time (04:00 and 16:00 UTC+8)
NextSyncInfo ComputeNextSyncCountdown() {
    NextSyncInfo info;
    std::time_t nowUtc = std::time(nullptr);
    long long bjSec = static_cast<long long>(nowUtc) + 8LL * 3600LL;
    long long secOfDay = ((bjSec % 86400LL) + 86400LL) % 86400LL;

    constexpr long long kSlot1 = 4LL * 3600LL;   // 04:00 +08:00
    constexpr long long kSlot2 = 16LL * 3600LL;  // 16:00 +08:00

    long long rem = 0;
    if (secOfDay < kSlot1) {
        rem = kSlot1 - secOfDay;
        info.nextSlotLabel = L"北京 04:00";
    } else if (secOfDay < kSlot2) {
        rem = kSlot2 - secOfDay;
        info.nextSlotLabel = L"北京 16:00";
    } else {
        rem = (86400LL - secOfDay) + kSlot1;
        info.nextSlotLabel = L"明日 04:00";
    }
    info.remainingSeconds = rem;

    long long h = rem / 3600;
    long long m = (rem % 3600) / 60;
    long long s = rem % 60;

    wchar_t bufShort[64]{};
    wchar_t bufMed[64]{};
    wchar_t bufFull[128]{};
    if (h > 0) {
        std::swprintf(bufShort, 64, L"%lldh%02lldm", h, m);
        std::swprintf(bufMed, 64, L"%lldh %02lldm", h, m);
        std::swprintf(bufFull, 128, L"%lld小时%02lld分%02lld秒后 (%ls)", h, m, s, info.nextSlotLabel.c_str());
    } else if (m > 0) {
        std::swprintf(bufShort, 64, L"%lldm%02llds", m, s);
        std::swprintf(bufMed, 64, L"%lldm %02llds", m, s);
        std::swprintf(bufFull, 128, L"%lld分%02lld秒后 (%ls)", m, s, info.nextSlotLabel.c_str());
    } else {
        std::swprintf(bufShort, 64, L"%llds", s);
        std::swprintf(bufMed, 64, L"%llds", s);
        std::swprintf(bufFull, 128, L"%lld秒后 (%ls)", s, info.nextSlotLabel.c_str());
    }
    info.shortCountdown = bufShort;
    info.mediumCountdown = bufMed;
    info.fullCountdown = bufFull;
    return info;
}

}  // namespace

struct PluginConfig {
    std::wstring syncBatPath = L"D:\\Documents\\QQChatExporter\\scripts\\sync_now.bat";
    std::wstring statusJsonPath = L"D:\\Documents\\QQChatExporter\\scripts\\sync_status.json";
    std::wstring qceUrl = L"http://127.0.0.1:40653/qce";
    std::wstring memoryDir = L"D:\\Documents\\QQChatExporter\\ai-memory";
    std::wstring logFilePath = L"D:\\Documents\\QQChatExporter\\scripts\\sync.log";
};

struct SyncSnapshot {
    std::wstring state = L"idle";        // idle | syncing | ok | error
    std::wstring lastTimeShort = L"--:--";  // HH:MM
    std::wstring lastSyncBeijing;        // YYYY-MM-DD HH:MM:SS
    int newMessages = 0;
    std::wstring summary;
    std::wstring error;
    bool initialized = false;
};

class QQMemorySyncPlugin;

// Item 0: Combined status & countdown ("05:09 余10h34m"); left-click opens Flyout
class QQStatusItem : public IPluginItem {
public:
    explicit QQStatusItem(QQMemorySyncPlugin* owner) : m_owner(owner) {}

    const wchar_t* GetItemName() const override { return L"QQ 同步状态"; }
    const wchar_t* GetItemId() const override { return L"qq_memory_sync_btn"; }
    const wchar_t* GetItemLableText() const override { return L"QQ记忆: "; }

    const wchar_t* GetItemValueText() const override {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_valueText.c_str();
    }

    const wchar_t* GetItemValueSampleText() const override { return L"00:00 余12h00m"; }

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

// Item 1: Custom-drawn rounded button on taskbar ("[同步]" / "[同步中]"); left-click syncs directly
class QQQuickButtonItem : public IPluginItem {
public:
    explicit QQQuickButtonItem(QQMemorySyncPlugin* owner) : m_owner(owner) {}

    const wchar_t* GetItemName() const override { return L"QQ 一键同步按钮"; }
    const wchar_t* GetItemId() const override { return L"qq_memory_quick_btn"; }
    const wchar_t* GetItemLableText() const override { return L""; }
    const wchar_t* GetItemValueText() const override { return L""; }
    const wchar_t* GetItemValueSampleText() const override { return L""; }

    bool IsCustomDraw() const override { return true; }
    int GetItemWidth() const override { return 48; }

    void DrawItem(void* hDC, int x, int y, int w, int h, bool dark_mode) override;
    int OnMouseEvent(MouseEventType type, int x, int y, void* hWnd, int flag) override;

    void SetSyncing(bool syncing) { m_syncing.store(syncing); }
    void SetError(bool hasError) { m_hasError.store(hasError); }

private:
    QQMemorySyncPlugin* m_owner;
    std::atomic<bool> m_syncing{false};
    std::atomic<bool> m_hasError{false};
};

// Item 2: Optional standalone countdown item ("下次同步: 10h 34m") for 2-row taskbar layouts
class QQNextSyncItem : public IPluginItem {
public:
    explicit QQNextSyncItem(QQMemorySyncPlugin* owner) : m_owner(owner) {}

    const wchar_t* GetItemName() const override { return L"QQ 下次同步"; }
    const wchar_t* GetItemId() const override { return L"qq_memory_next_sync"; }
    const wchar_t* GetItemLableText() const override { return L"下次同步: "; }

    const wchar_t* GetItemValueText() const override {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_valueText.c_str();
    }

    const wchar_t* GetItemValueSampleText() const override { return L"12h 00m"; }

    int OnMouseEvent(MouseEventType type, int x, int y, void* hWnd, int flag) override;

    void SetValueText(const std::wstring& text) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_valueText = text;
    }

private:
    QQMemorySyncPlugin* m_owner;
    mutable std::mutex m_mutex;
    std::wstring m_valueText = L"--";
};

// Borderless Win11-style Flyout popup window
class FlyoutPanel {
public:
    explicit FlyoutPanel(QQMemorySyncPlugin* owner) : m_owner(owner) {}

    ~FlyoutPanel() {
        if (m_hwnd && IsWindow(m_hwnd)) {
            DestroyWindow(m_hwnd);
            m_hwnd = nullptr;
        }
    }

    void ToggleAtCursor();
    void Hide();
    bool IsVisible() const { return m_hwnd && IsWindowVisible(m_hwnd); }

private:
    enum ButtonId {
        BTN_NONE = -1,
        BTN_SYNC_ALL = 0,
        BTN_INGEST_ONLY = 1,
        BTN_OPEN_QCE = 2,
        BTN_OPEN_DIR = 3,
        BTN_OPEN_LOG = 4,
    };

    struct PanelButton {
        ButtonId id;
        RECT rc;
        std::wstring label;
        bool primary;
    };

    bool EnsureCreated();
    void RecalcLayout();
    void Paint(HDC hdc);
    void ExecuteButton(ButtonId id);
    ButtonId HitTest(int x, int y) const;
    int S(int px) const { return MulDiv(px, m_dpi, 96); }

    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    QQMemorySyncPlugin* m_owner;
    HWND m_hwnd = nullptr;
    int m_dpi = 96;
    int m_width = 304;
    int m_height = 256;
    ButtonId m_hoverBtn = BTN_NONE;
    bool m_trackingMouse = false;
    ULONGLONG m_lastHideTick = 0;
    std::vector<PanelButton> m_buttons;
    static bool s_classRegistered;
};

bool FlyoutPanel::s_classRegistered = false;

class QQMemorySyncPlugin : public ITMPlugin {
public:
    QQMemorySyncPlugin()
        : m_statusItem(this),
          m_quickBtnItem(this),
          m_nextSyncItem(this),
          m_flyout(this) {}

    IPluginItem* GetItem(int index) override {
        switch (index) {
            case 0: return &m_statusItem;
            case 1: return &m_quickBtnItem;
            case 2: return &m_nextSyncItem;
            default: return nullptr;
        }
    }

    void DataRequired() override {
        RefreshSnapshot();
    }

    SyncSnapshot GetSnapshotCopy() const {
        std::lock_guard<std::mutex> lock(m_snapshotMutex);
        return m_snapshot;
    }

    void RefreshSnapshot() {
        SyncSnapshot snap;
        std::ifstream ifs(m_config.statusJsonPath, std::ios::binary);
        if (ifs.is_open()) {
            std::ostringstream ss;
            ss << ifs.rdbuf();
            std::string content = ss.str();

            std::string state = ExtractJsonString(content, "state");
            std::string lastSync = ExtractJsonString(content, "lastSyncBeijing");
            std::string summary = ExtractJsonString(content, "summary");
            std::string err = ExtractJsonString(content, "error");
            int newMsg = ExtractJsonInt(content, "newMessages", 0);

            snap.initialized = true;
            snap.state = state.empty() ? L"idle" : Utf8ToWide(state);
            snap.lastSyncBeijing = Utf8ToWide(lastSync);
            snap.summary = Utf8ToWide(summary);
            snap.error = Utf8ToWide(err);
            snap.newMessages = newMsg;

            // Extract HH:MM from "YYYY-MM-DD HH:MM:SS"
            if (lastSync.size() >= 16) {
                snap.lastTimeShort = Utf8ToWide(lastSync.substr(11, 5));
            }
        }

        NextSyncInfo next = ComputeNextSyncCountdown();
        bool syncing = (snap.state == L"syncing");
        bool hasError = (snap.state == L"error");
        m_isSyncing.store(syncing);
        m_quickBtnItem.SetSyncing(syncing);
        m_quickBtnItem.SetError(hasError);

        if (syncing) {
            m_statusItem.SetValueText(L"同步中...");
        } else if (!snap.initialized) {
            m_statusItem.SetValueText(L"待同步 余" + next.shortCountdown);
        } else if (hasError) {
            m_statusItem.SetValueText(L"异常 余" + next.shortCountdown);
        } else {
            m_statusItem.SetValueText(snap.lastTimeShort + L" 余" + next.shortCountdown);
        }

        m_nextSyncItem.SetValueText(next.mediumCountdown);

        std::wstring tip = L"QQ 聊天记忆同步（左键弹出功能面板）";
        if (snap.initialized && !snap.lastSyncBeijing.empty()) {
            tip += L"\n上次同步: " + snap.lastSyncBeijing + L" (北京)";
        } else {
            tip += L"\n上次同步: 尚未运行";
        }
        tip += L"\n下次自动同步: " + next.fullCountdown;
        if (!snap.summary.empty()) {
            tip += L"\n结果: " + snap.summary;
        }
        if (!snap.error.empty()) {
            tip += L"\n异常: " + snap.error;
        }

        {
            std::lock_guard<std::mutex> lock(m_snapshotMutex);
            m_snapshot = snap;
        }
        {
            std::lock_guard<std::mutex> lock(m_tooltipMutex);
            m_tooltip = tip;
        }
    }

    const wchar_t* GetInfo(PluginInfoIndex index) override {
        switch (index) {
            case TMI_NAME: return L"QQ Memory Sync";
            case TMI_DESCRIPTION: return L"任务栏实时倒计时、一键同步按钮与功能浮窗（QCE -> ChatLab + Markdown）";
            case TMI_AUTHOR: return L"LS-plan";
            case TMI_COPYRIGHT: return L"Copyright (C) 2026 LS-plan (MIT)";
            case TMI_VERSION: return L"1.1.0";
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

    int GetCommandCount() override { return 5; }

    const wchar_t* GetCommandName(int command_index) override {
        switch (command_index) {
            case 0: return L"立即同步 QQ 记忆（触发导出+入库）";
            case 1: return L"仅入库本地最新导出";
            case 2: return L"打开 QCE WebUI";
            case 3: return L"打开 AI 记忆目录";
            case 4: return L"查看同步日志";
            default: return nullptr;
        }
    }

    void OnPluginCommand(int command_index, void* /*hWnd*/, void* /*para*/) override {
        switch (command_index) {
            case 0: TriggerSync(false); break;
            case 1: TriggerSync(true); break;
            case 2: OpenQceWeb(); break;
            case 3: OpenMemoryDir(); break;
            case 4: OpenLogFile(); break;
            default: break;
        }
    }

    void ToggleFlyout() {
        RefreshSnapshot();
        m_flyout.ToggleAtCursor();
    }

    void TriggerSync(bool ingestOnly) {
        if (m_isSyncing.load()) {
            if (m_pApp) {
                m_pApp->ShowNotifyMessage(L"QQ 记忆同步正在运行中，请稍候。");
            }
            return;
        }
        m_statusItem.SetValueText(L"同步中...");
        m_quickBtnItem.SetSyncing(true);
        bool ok = LaunchHiddenBat(m_config.syncBatPath, ingestOnly ? L"--ingest-only" : L"");
        if (m_pApp) {
            if (ok) {
                m_pApp->ShowNotifyMessage(
                    ingestOnly ? L"已启动本地导出入库..." : L"已触发 QCE 批量导出与 AI 记忆同步...");
            } else {
                m_quickBtnItem.SetSyncing(false);
                m_pApp->ShowNotifyMessage(L"启动同步脚本失败，请检查 QQMemorySync.ini 路径配置。");
            }
        }
    }

    void OpenQceWeb() {
        ShellExecuteW(nullptr, L"open", m_config.qceUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    void OpenMemoryDir() {
        ShellExecuteW(nullptr, L"open", m_config.memoryDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    void OpenLogFile() {
        ShellExecuteW(nullptr, L"open", m_config.logFilePath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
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
        readKey(L"LogFilePath", m_config.logFilePath);
    }

    QQStatusItem m_statusItem;
    QQQuickButtonItem m_quickBtnItem;
    QQNextSyncItem m_nextSyncItem;
    FlyoutPanel m_flyout;
    PluginConfig m_config;
    ITrafficMonitor* m_pApp = nullptr;
    std::atomic<bool> m_isSyncing{false};
    mutable std::mutex m_snapshotMutex;
    SyncSnapshot m_snapshot;
    mutable std::mutex m_tooltipMutex;
    std::wstring m_tooltip = L"QQ 聊天记忆同步";
};

// ---------------- Item Implementations ----------------

int QQStatusItem::OnMouseEvent(MouseEventType type, int /*x*/, int /*y*/, void* /*hWnd*/, int /*flag*/) {
    if (type == MT_LCLICKED) {
        if (m_owner) m_owner->ToggleFlyout();
        return 1;
    }
    if (type == MT_DBCLICKED) {
        if (m_owner) m_owner->TriggerSync(false);
        return 1;
    }
    return 0;
}

void QQQuickButtonItem::DrawItem(void* hDC, int x, int y, int w, int h, bool dark_mode) {
    HDC hdc = static_cast<HDC>(hDC);
    if (!hdc || w <= 4 || h <= 4) return;

    bool syncing = m_syncing.load();
    bool hasError = m_hasError.load();

    COLORREF fillColor, borderColor, textColor;
    if (syncing) {
        fillColor = dark_mode ? RGB(82, 60, 22) : RGB(255, 244, 224);
        borderColor = dark_mode ? RGB(235, 175, 65) : RGB(205, 125, 0);
        textColor = dark_mode ? RGB(255, 226, 150) : RGB(150, 86, 0);
    } else if (hasError) {
        fillColor = dark_mode ? RGB(84, 34, 34) : RGB(253, 236, 234);
        borderColor = dark_mode ? RGB(230, 105, 105) : RGB(196, 43, 28);
        textColor = dark_mode ? RGB(255, 200, 200) : RGB(165, 28, 18);
    } else {
        fillColor = dark_mode ? RGB(34, 58, 86) : RGB(235, 244, 255);
        borderColor = dark_mode ? RGB(96, 178, 255) : RGB(0, 103, 192);
        textColor = dark_mode ? RGB(230, 244, 255) : RGB(0, 82, 155);
    }

    int padX = 2;
    int padY = (h > 18) ? 2 : 1;
    int radius = (h > 20) ? 6 : 4;

    HPEN pen = CreatePen(PS_SOLID, 1, borderColor);
    HBRUSH brush = CreateSolidBrush(fillColor);
    HGDIOBJ oldPen = SelectObject(hdc, pen);
    HGDIOBJ oldBrush = SelectObject(hdc, brush);

    RoundRect(hdc, x + padX, y + padY, x + w - padX, y + h - padY, radius, radius);

    int fontH = (h >= 24) ? -(h - 10) : -(h - 6);
    if (fontH > -11) fontH = -11;
    if (fontH < -16) fontH = -16;
    HFONT font = CreateFontW(
        fontH, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
    HGDIOBJ oldFont = SelectObject(hdc, font);

    int oldBkMode = SetBkMode(hdc, TRANSPARENT);
    COLORREF oldTextColor = SetTextColor(hdc, textColor);

    RECT rc{x + padX, y + padY, x + w - padX, y + h - padY};
    const wchar_t* label = syncing ? L"同步中" : L"同步";
    DrawTextW(hdc, label, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    SetTextColor(hdc, oldTextColor);
    SetBkMode(hdc, oldBkMode);
    SelectObject(hdc, oldFont);
    SelectObject(hdc, oldBrush);
    SelectObject(hdc, oldPen);
    DeleteObject(font);
    DeleteObject(brush);
    DeleteObject(pen);
}

int QQQuickButtonItem::OnMouseEvent(MouseEventType type, int /*x*/, int /*y*/, void* /*hWnd*/, int /*flag*/) {
    if (type == MT_LCLICKED || type == MT_DBCLICKED) {
        if (m_owner) m_owner->TriggerSync(false);
        return 1;
    }
    return 0;
}

int QQNextSyncItem::OnMouseEvent(MouseEventType type, int /*x*/, int /*y*/, void* /*hWnd*/, int /*flag*/) {
    if (type == MT_LCLICKED) {
        if (m_owner) m_owner->ToggleFlyout();
        return 1;
    }
    if (type == MT_DBCLICKED) {
        if (m_owner) m_owner->TriggerSync(false);
        return 1;
    }
    return 0;
}

// ---------------- FlyoutPanel Implementation ----------------

bool FlyoutPanel::EnsureCreated() {
    if (m_hwnd && IsWindow(m_hwnd)) return true;

    const wchar_t* kClassName = L"QQMemorySyncFlyoutWnd";
    if (!s_classRegistered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW | CS_DROPSHADOW;
        wc.lpfnWndProc = &FlyoutPanel::StaticWndProc;
        wc.hInstance = g_hInstance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kClassName;
        if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
            s_classRegistered = true;
        }
    }

    m_hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        kClassName,
        L"QQ Memory Sync",
        WS_POPUP | WS_CLIPSIBLINGS,
        0, 0, 304, 256,
        nullptr,
        nullptr,
        g_hInstance,
        this);

    if (m_hwnd) {
        ApplyWin11RoundedCorners(m_hwnd);
    }
    return m_hwnd != nullptr;
}

void FlyoutPanel::RecalcLayout() {
    m_dpi = GetWindowDpiSafe(m_hwnd);
    m_width = S(308);
    m_height = S(264);

    int pad = S(14);
    int fullW = m_width - pad * 2;
    int btnH = S(34);
    int gap = S(8);

    int y = S(104);
    m_buttons.clear();
    m_buttons.push_back({BTN_SYNC_ALL, {pad, y, pad + fullW, y + btnH}, L"立即手动同步（全部 4 个会话）", true});
    y += btnH + gap;
    m_buttons.push_back({BTN_INGEST_ONLY, {pad, y, pad + fullW, y + btnH}, L"仅入库本地最新导出", false});
    y += btnH + gap;
    int halfW = (fullW - gap) / 2;
    m_buttons.push_back({BTN_OPEN_QCE, {pad, y, pad + halfW, y + btnH}, L"打开 QCE WebUI", false});
    m_buttons.push_back({BTN_OPEN_DIR, {pad + halfW + gap, y, pad + fullW, y + btnH}, L"打开 AI 记忆目录", false});
    y += btnH + gap;
    m_buttons.push_back({BTN_OPEN_LOG, {pad, y, pad + fullW, y + S(28)}, L"查看同步日志（sync.log）", false});
}

void FlyoutPanel::ToggleAtCursor() {
    if (IsVisible()) {
        Hide();
        return;
    }
    // Debounce: avoid immediate reopen when user clicked taskbar item to dismiss
    if (GetTickCount64() - m_lastHideTick < 220) {
        return;
    }
    if (!EnsureCreated()) return;

    RecalcLayout();

    POINT pt{};
    GetCursorPos(&pt);

    HMONITOR hMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    RECT work{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    if (GetMonitorInfoW(hMon, &mi)) {
        work = mi.rcWork;
    }

    int margin = S(8);
    int x = pt.x - m_width / 2;
    if (x < work.left + margin) x = work.left + margin;
    if (x + m_width > work.right - margin) x = work.right - margin - m_width;

    // Anchor just above the taskbar (or below if taskbar is at top)
    int y = work.bottom - m_height - margin;
    if (pt.y < work.top + S(60)) {
        y = work.top + margin;
    }

    m_hoverBtn = BTN_NONE;
    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, m_width, m_height, SWP_SHOWWINDOW);
    SetForegroundWindow(m_hwnd);
    SetTimer(m_hwnd, 1, 1000, nullptr);
    InvalidateRect(m_hwnd, nullptr, TRUE);
}

void FlyoutPanel::Hide() {
    if (m_hwnd && IsWindowVisible(m_hwnd)) {
        KillTimer(m_hwnd, 1);
        ShowWindow(m_hwnd, SW_HIDE);
        m_lastHideTick = GetTickCount64();
        m_hoverBtn = BTN_NONE;
    }
}

FlyoutPanel::ButtonId FlyoutPanel::HitTest(int x, int y) const {
    POINT pt{x, y};
    for (const auto& b : m_buttons) {
        if (PtInRect(&b.rc, pt)) return b.id;
    }
    return BTN_NONE;
}

void FlyoutPanel::ExecuteButton(ButtonId id) {
    Hide();
    if (!m_owner) return;
    switch (id) {
        case BTN_SYNC_ALL: m_owner->TriggerSync(false); break;
        case BTN_INGEST_ONLY: m_owner->TriggerSync(true); break;
        case BTN_OPEN_QCE: m_owner->OpenQceWeb(); break;
        case BTN_OPEN_DIR: m_owner->OpenMemoryDir(); break;
        case BTN_OPEN_LOG: m_owner->OpenLogFile(); break;
        default: break;
    }
}

void FlyoutPanel::Paint(HDC hdc) {
    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP memBmp = CreateCompatibleBitmap(hdc, m_width, m_height);
    HGDIOBJ oldBmp = SelectObject(memDC, memBmp);

    bool dark = IsAppsDarkTheme();
    COLORREF bgColor = dark ? RGB(32, 32, 32) : RGB(249, 249, 249);
    COLORREF borderColor = dark ? RGB(68, 68, 68) : RGB(214, 214, 214);
    COLORREF titleColor = dark ? RGB(245, 245, 245) : RGB(24, 24, 24);
    COLORREF subColor = dark ? RGB(180, 180, 180) : RGB(96, 96, 96);
    COLORREF dividerColor = dark ? RGB(56, 56, 56) : RGB(228, 228, 228);

    // Background + outer border
    HBRUSH bgBrush = CreateSolidBrush(bgColor);
    RECT fullRc{0, 0, m_width, m_height};
    FillRect(memDC, &fullRc, bgBrush);
    DeleteObject(bgBrush);

    HPEN framePen = CreatePen(PS_SOLID, 1, borderColor);
    HGDIOBJ oldPen = SelectObject(memDC, framePen);
    HGDIOBJ oldBrush = SelectObject(memDC, GetStockObject(NULL_BRUSH));
    Rectangle(memDC, 0, 0, m_width, m_height);
    SelectObject(memDC, oldBrush);
    SelectObject(memDC, oldPen);
    DeleteObject(framePen);

    auto makeFont = [&](int pt, int weight) -> HFONT {
        return CreateFontW(
            -S(pt), 0, 0, 0, weight, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
    };

    HFONT fTitle = makeFont(14, FW_SEMIBOLD);
    HFONT fInfo = makeFont(12, FW_NORMAL);
    HFONT fBtn = makeFont(13, FW_MEDIUM);
    HFONT fBadge = makeFont(11, FW_SEMIBOLD);

    SetBkMode(memDC, TRANSPARENT);

    SyncSnapshot snap = m_owner ? m_owner->GetSnapshotCopy() : SyncSnapshot{};
    NextSyncInfo next = ComputeNextSyncCountdown();

    int pad = S(14);
    // Title
    HGDIOBJ oldFont = SelectObject(memDC, fTitle);
    SetTextColor(memDC, titleColor);
    RECT rcTitle{pad, S(12), m_width - S(90), S(34)};
    DrawTextW(memDC, L"QQ 聊天记忆同步", -1, &rcTitle, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    // Status pill badge
    std::wstring badgeText = L"就绪";
    COLORREF badgeBg = dark ? RGB(36, 72, 46) : RGB(223, 246, 221);
    COLORREF badgeFg = dark ? RGB(130, 230, 150) : RGB(16, 124, 16);
    if (snap.state == L"syncing") {
        badgeText = L"同步中";
        badgeBg = dark ? RGB(82, 60, 22) : RGB(255, 244, 206);
        badgeFg = dark ? RGB(255, 215, 110) : RGB(157, 93, 0);
    } else if (snap.state == L"error") {
        badgeText = L"同步异常";
        badgeBg = dark ? RGB(88, 34, 34) : RGB(253, 231, 233);
        badgeFg = dark ? RGB(255, 160, 160) : RGB(196, 43, 28);
    } else if (snap.state == L"ok") {
        badgeText = L"已同步";
    }

    RECT rcBadge{m_width - pad - S(66), S(14), m_width - pad, S(34)};
    HPEN bPen = CreatePen(PS_SOLID, 1, badgeBg);
    HBRUSH bBrush = CreateSolidBrush(badgeBg);
    oldPen = SelectObject(memDC, bPen);
    oldBrush = SelectObject(memDC, bBrush);
    RoundRect(memDC, rcBadge.left, rcBadge.top, rcBadge.right, rcBadge.bottom, S(10), S(10));
    SelectObject(memDC, oldBrush);
    SelectObject(memDC, oldPen);
    DeleteObject(bBrush);
    DeleteObject(bPen);

    SelectObject(memDC, fBadge);
    SetTextColor(memDC, badgeFg);
    DrawTextW(memDC, badgeText.c_str(), -1, &rcBadge, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    // Status details (2 lines)
    SelectObject(memDC, fInfo);
    SetTextColor(memDC, subColor);

    std::wstring line1 = L"上次同步：";
    if (snap.initialized && !snap.lastSyncBeijing.empty()) {
        line1 += snap.lastTimeShort + L" (北京)";
        if (snap.newMessages > 0) {
            line1 += L" · 新增 " + std::to_wstring(snap.newMessages) + L" 条";
        } else if (snap.state == L"ok") {
            line1 += L" · 已是最新";
        }
    } else {
        line1 += L"尚未运行";
    }
    RECT rcLine1{pad, S(42), m_width - pad, S(62)};
    DrawTextW(memDC, line1.c_str(), -1, &rcLine1, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    std::wstring line2 = L"下次同步：" + next.fullCountdown;
    RECT rcLine2{pad, S(64), m_width - pad, S(84)};
    DrawTextW(memDC, line2.c_str(), -1, &rcLine2, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    // Divider
    HPEN divPen = CreatePen(PS_SOLID, 1, dividerColor);
    oldPen = SelectObject(memDC, divPen);
    MoveToEx(memDC, pad, S(93), nullptr);
    LineTo(memDC, m_width - pad, S(93));
    SelectObject(memDC, oldPen);
    DeleteObject(divPen);

    // Buttons
    SelectObject(memDC, fBtn);
    for (const auto& btn : m_buttons) {
        bool hovered = (btn.id == m_hoverBtn);
        COLORREF fill, brd, fg;
        if (btn.primary) {
            fill = hovered ? (dark ? RGB(72, 165, 240) : RGB(0, 90, 170))
                           : (dark ? RGB(54, 148, 224) : RGB(0, 103, 192));
            brd = fill;
            fg = RGB(255, 255, 255);
        } else {
            fill = hovered ? (dark ? RGB(56, 56, 56) : RGB(236, 236, 236))
                           : (dark ? RGB(44, 44, 44) : RGB(255, 255, 255));
            brd = dark ? RGB(72, 72, 72) : RGB(214, 214, 214);
            fg = dark ? RGB(238, 238, 238) : RGB(32, 32, 32);
        }

        HPEN p = CreatePen(PS_SOLID, 1, brd);
        HBRUSH b = CreateSolidBrush(fill);
        oldPen = SelectObject(memDC, p);
        oldBrush = SelectObject(memDC, b);
        RoundRect(memDC, btn.rc.left, btn.rc.top, btn.rc.right, btn.rc.bottom, S(8), S(8));
        SelectObject(memDC, oldBrush);
        SelectObject(memDC, oldPen);
        DeleteObject(b);
        DeleteObject(p);

        SetTextColor(memDC, fg);
        RECT rcTxt = btn.rc;
        DrawTextW(memDC, btn.label.c_str(), -1, &rcTxt, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    SelectObject(memDC, oldFont);
    DeleteObject(fTitle);
    DeleteObject(fInfo);
    DeleteObject(fBtn);
    DeleteObject(fBadge);

    BitBlt(hdc, 0, 0, m_width, m_height, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, oldBmp);
    DeleteObject(memBmp);
    DeleteDC(memDC);
}

LRESULT CALLBACK FlyoutPanel::StaticWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    FlyoutPanel* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<FlyoutPanel*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<FlyoutPanel*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->WndProc(hwnd, msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT FlyoutPanel::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            Paint(hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_TIMER:
            if (wp == 1 && m_owner) {
                m_owner->RefreshSnapshot();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_MOUSEMOVE: {
            if (!m_trackingMouse) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                m_trackingMouse = true;
            }
            int x = static_cast<short>(LOWORD(lp));
            int y = static_cast<short>(HIWORD(lp));
            ButtonId hit = HitTest(x, y);
            if (hit != m_hoverBtn) {
                m_hoverBtn = hit;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            SetCursor(LoadCursorW(nullptr, hit != BTN_NONE ? IDC_HAND : IDC_ARROW));
            return 0;
        }
        case WM_MOUSELEAVE:
            m_trackingMouse = false;
            if (m_hoverBtn != BTN_NONE) {
                m_hoverBtn = BTN_NONE;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONUP: {
            int x = static_cast<short>(LOWORD(lp));
            int y = static_cast<short>(HIWORD(lp));
            ButtonId hit = HitTest(x, y);
            if (hit != BTN_NONE) {
                ExecuteButton(hit);
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) {
                Hide();
                return 0;
            }
            break;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) {
                Hide();
                return 0;
            }
            break;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static QQMemorySyncPlugin g_pluginInstance;

extern "C" __declspec(dllexport) ITMPlugin* TMPluginGetInstance() {
    return &g_pluginInstance;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID /*lpReserved*/) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        g_hInstance = hModule;
        DisableThreadLibraryCalls(hModule);
    }
    return TRUE;
}
