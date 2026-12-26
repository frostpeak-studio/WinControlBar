#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <physicalmonitorenumerationapi.h>
#include <highlevelmonitorconfigurationapi.h>
#include <lowlevelmonitorconfigurationapi.h>
#include <unknwn.h>
#include <ocidl.h>
#include <xamlOM.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <fstream>
#include <limits>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.Input.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Controls.Primitives.h>
#include <winrt/Windows.UI.Xaml.Input.h>
#include <winrt/Windows.UI.Xaml.Markup.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Media.Imaging.h>
#include <winrt/Windows.UI.Xaml.Shapes.h>

#include "config.h"

#pragma comment(lib, "windowsapp.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "dxva2.lib")

static const CLSID CLSID_WinControlBarHook = {
    0xc4b1a920, 0x6e54, 0x4b3d, { 0x9a, 0x1f, 0x80, 0x24, 0x11, 0x26, 0x00, 0x01 }
};

namespace wux  = winrt::Windows::UI::Xaml;
namespace wuxc = winrt::Windows::UI::Xaml::Controls;
namespace wuxp = winrt::Windows::UI::Xaml::Controls::Primitives;
namespace wuxa = winrt::Windows::UI::Xaml::Automation;
namespace wuxs = winrt::Windows::UI::Xaml::Shapes;
namespace wuxm = winrt::Windows::UI::Xaml::Media;
namespace wuc  = winrt::Windows::UI::Core;
namespace wf   = winrt::Windows::Foundation;
namespace wfc  = winrt::Windows::Foundation::Collections;

static std::mutex g_logMutex;
static std::wstring g_dataDir;
static std::atomic<long> g_refCount{ 0 };
static std::atomic<bool> g_clampEnabled{ true };
static std::atomic<bool> g_rememberScrollPos{ false };
static std::mutex g_ccHiddenMutex;
static void (*g_onCcHidden)(void*) = nullptr;
static void* g_onCcHiddenCtx = nullptr;
static HWND g_subclassedCcHwnd = nullptr;
static constexpr UINT_PTR kCcSubclassId = 0x57434231;

static std::wstring GetDefaultDataDir() {
    PWSTR path = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &path)) && path) {
        std::wstring dir = std::wstring(path) + L"\\WinControlBar";
        CoTaskMemFree(path);
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir;
    }
    return L"C:\\Temp\\WinControlBar";
}

static void LogLine(const std::string& msg) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_dataDir.empty()) return;
    std::wstring path = g_dataDir + L"\\hook.log";
    std::ofstream ofs(path, std::ios::app | std::ios::binary);
    if (!ofs) return;
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char prefix[64];
    sprintf_s(prefix, "[%02d:%02d:%02d.%03d] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    ofs << prefix << msg << "\r\n";
    ofs.flush();
}

static void LogLineW(const std::wstring& msg) { LogLine(WideToUtf8(msg)); }

static std::atomic<int> g_overlayPercent{ 100 };
static std::atomic<bool> g_overlayThreadRunning{ false };
static std::atomic<bool> g_overlayStop{ false };
static HWND g_overlayHwnd = nullptr;

static LRESULT CALLBACK DimOverlayWndProc(HWND hWnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hWnd, &ps);
        HBRUSH br = CreateSolidBrush(RGB(0, 0, 0));
        FillRect(hdc, &ps.rcPaint, br);
        DeleteObject(br);
        EndPaint(hWnd, &ps);
        return 0;
    }
    if (msg == WM_APP + 1) {
        int pct = g_overlayPercent.load();
        if (pct >= 100) {
            ShowWindow(hWnd, SW_HIDE);
        } else {
            int x = GetSystemMetrics(SM_XVIRTUALSCREEN);
            int y = GetSystemMetrics(SM_YVIRTUALSCREEN);
            int w = GetSystemMetrics(SM_CXVIRTUALSCREEN);
            int h = GetSystemMetrics(SM_CYVIRTUALSCREEN);

            BYTE alpha = (BYTE)std::clamp((int)std::lround((100 - pct) * 2.2), 0, 220);
            SetLayeredWindowAttributes(hWnd, 0, alpha, LWA_ALPHA);
            SetWindowPos(hWnd, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        }
        return 0;
    }
    if (msg == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hWnd, msg, wp, lp);
}

static void SetSoftwareOverlayBrightness(int pct) {
    pct = std::clamp(pct, 10, 100);
    g_overlayPercent.store(pct);
    if (!g_overlayThreadRunning.exchange(true)) {
        g_overlayStop.store(false);
        std::thread([]() {
            WNDCLASSW wc{};
            wc.lpfnWndProc = DimOverlayWndProc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = L"WinControlBarDimOverlay";
            RegisterClassW(&wc);

            HWND hwnd = CreateWindowExW(
                WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                wc.lpszClassName, L"", WS_POPUP,
                0, 0, 100, 100, nullptr, nullptr, wc.hInstance, nullptr);
            g_overlayHwnd = hwnd;
            if (hwnd) PostMessageW(hwnd, WM_APP + 1, 0, 0);

            MSG msg{};
            while (!g_overlayStop.load() && GetMessageW(&msg, nullptr, 0, 0)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (hwnd && IsWindow(hwnd)) DestroyWindow(hwnd);
            g_overlayHwnd = nullptr;
            g_overlayThreadRunning.store(false);
        }).detach();
    } else if (g_overlayHwnd && IsWindow(g_overlayHwnd)) {
        PostMessageW(g_overlayHwnd, WM_APP + 1, 0, 0);
    }
}

static void HideSoftwareOverlay() {
    g_overlayPercent.store(100);
    if (g_overlayHwnd && IsWindow(g_overlayHwnd)) {
        PostMessageW(g_overlayHwnd, WM_APP + 1, 0, 0);
    }
}

static void SetGammaBrightness(int pct) {
    pct = std::clamp(pct, 20, 100);
    double scale = pct / 100.0;
    HDC hdc = GetDC(nullptr);
    if (!hdc) return;
    WORD ramp[3][256]{};
    for (int i = 0; i < 256; ++i) {
        double v = (i * 256.0) * scale;
        WORD wv = (WORD)std::clamp((int)std::lround(v), 0, 65535);
        ramp[0][i] = ramp[1][i] = ramp[2][i] = wv;
    }
    BOOL ok = SetDeviceGammaRamp(hdc, ramp);
    ReleaseDC(nullptr, hdc);
    if (!ok) LogLine("Brightness [gamma]: SetDeviceGammaRamp returned FALSE on this display");
}

static void SetDdcBrightness(int pct, bool rawVcp) {
    pct = std::clamp(pct, 0, 100);
    HMONITOR hMon = MonitorFromWindow(GetDesktopWindow(), MONITOR_DEFAULTTOPRIMARY);
    DWORD count = 0;
    if (!GetNumberOfPhysicalMonitorsFromHMONITOR(hMon, &count) || count == 0) {
        LogLine("Brightness [DDC]: no physical monitors");
        return;
    }
    std::vector<PHYSICAL_MONITOR> mons(count);
    if (!GetPhysicalMonitorsFromHMONITOR(hMon, count, mons.data())) return;

    for (DWORD i = 0; i < count; ++i) {
        if (rawVcp) {
            MC_VCP_CODE_TYPE vct{};
            DWORD cur = 0, mx = 100;
            if (GetVCPFeatureAndVCPFeatureReply(mons[i].hPhysicalMonitor, 0x10, &vct, &cur, &mx) && mx > 0) {
                DWORD target = (DWORD)std::lround(mx * (pct / 100.0));
                SetVCPFeature(mons[i].hPhysicalMonitor, 0x10, target);
            } else {
                SetVCPFeature(mons[i].hPhysicalMonitor, 0x10, (DWORD)pct);
            }
        } else {
            DWORD mn = 0, cur = 0, mx = 100;
            if (GetMonitorBrightness(mons[i].hPhysicalMonitor, &mn, &cur, &mx) && mx > mn) {
                DWORD target = mn + (DWORD)std::lround((mx - mn) * (pct / 100.0));
                SetMonitorBrightness(mons[i].hPhysicalMonitor, target);
            }
        }
    }
    DestroyPhysicalMonitors(count, mons.data());
}

static int ReadInitialBrightness(const std::wstring& mode) {
    if (mode == L"overlay") return g_overlayPercent.load();
    if (mode == L"gamma") return 100;
    HMONITOR hMon = MonitorFromWindow(GetDesktopWindow(), MONITOR_DEFAULTTOPRIMARY);
    DWORD count = 0;
    if (!GetNumberOfPhysicalMonitorsFromHMONITOR(hMon, &count) || count == 0) return 100;
    std::vector<PHYSICAL_MONITOR> mons(count);
    int pct = 100;
    if (GetPhysicalMonitorsFromHMONITOR(hMon, count, mons.data())) {
        if (mode == L"ddc_hl") {
            DWORD mn = 0, cur = 0, mx = 0;
            if (GetMonitorBrightness(mons[0].hPhysicalMonitor, &mn, &cur, &mx) && mx > mn) {
                pct = (int)std::lround((double)(cur - mn) * 100.0 / (mx - mn));
            }
        } else if (mode == L"ddc_vcp") {
            MC_VCP_CODE_TYPE vct{};
            DWORD cur = 0, mx = 0;
            if (GetVCPFeatureAndVCPFeatureReply(mons[0].hPhysicalMonitor, 0x10, &vct, &cur, &mx) && mx > 0) {
                pct = (int)std::lround((double)cur * 100.0 / mx);
            }
        }
        DestroyPhysicalMonitors(count, mons.data());
    }
    return std::clamp(pct, 0, 100);
}

static void ApplyBrightnessAsync(const std::wstring& mode, int pct) {
    if (mode == L"overlay") {
        SetSoftwareOverlayBrightness(pct);
        return;
    }
    static std::atomic<int> s_pending{ -1 };
    static std::atomic<bool> s_busy{ false };
    static std::mutex s_modeMtx;
    static std::wstring s_mode;
    {
        std::lock_guard<std::mutex> lk(s_modeMtx);
        s_mode = mode;
    }
    s_pending.store(pct);
    if (s_busy.exchange(true)) return;

    std::thread([]() {
        while (true) {
            int val = s_pending.exchange(-1);
            if (val < 0) break;
            std::wstring m;
            {
                std::lock_guard<std::mutex> lk(s_modeMtx);
                m = s_mode;
            }
            if (m == L"ddc_hl") SetDdcBrightness(val, false);
            else if (m == L"ddc_vcp") SetDdcBrightness(val, true);
            else if (m == L"gamma") SetGammaBrightness(val);
            Sleep(45);
        }
        s_busy.store(false);
    }).detach();
}

static LRESULT CALLBACK ControlCenterSubclassProc(
    HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam,
    UINT_PTR, DWORD_PTR)
{
    if (uMsg == WM_WINDOWPOSCHANGING && g_clampEnabled.load()) {
        auto* wp = reinterpret_cast<WINDOWPOS*>(lParam);
        if (wp) {
            HMONITOR mon = MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(mon, &mi)) {
                int topInset = mi.rcWork.top - mi.rcMonitor.top;
                int monH = mi.rcMonitor.bottom - mi.rcMonitor.top;
                RECT rcCur{};
                GetWindowRect(hWnd, &rcCur);
                int curX = (wp->flags & SWP_NOMOVE) ? rcCur.left : wp->x;
                int curY = (wp->flags & SWP_NOMOVE) ? rcCur.top : wp->y;
                int curH = (wp->flags & SWP_NOSIZE) ? (rcCur.bottom - rcCur.top) : wp->cy;

                if (!(wp->flags & SWP_NOSIZE) && monH > 0 && wp->cy > monH) {
                    wp->cy = monH;
                    curH = wp->cy;
                }

                int targetY = curY;
                if (topInset > 0) {

                    if (curY >= mi.rcWork.top && curY - topInset >= mi.rcMonitor.top) {
                        targetY = curY - topInset;
                    }
                }
                if (targetY < mi.rcMonitor.top) targetY = mi.rcMonitor.top;
                if (curH > 0 && targetY + curH > mi.rcMonitor.bottom) {
                    targetY = (std::max)((int)mi.rcMonitor.top, (int)mi.rcMonitor.bottom - curH);
                }

                if (targetY != curY) {
                    wp->flags &= ~SWP_NOMOVE;
                    wp->x = curX;
                    wp->y = targetY;
                }
            }
        }
    } else if ((uMsg == WM_SHOWWINDOW && wParam == FALSE) ||
               (uMsg == WM_ACTIVATE && LOWORD(wParam) == WA_INACTIVE)) {
        if (g_clampEnabled.load() && !g_rememberScrollPos.load()) {
            void (*cb)(void*) = nullptr;
            void* ctx = nullptr;
            {
                std::lock_guard<std::mutex> lock(g_ccHiddenMutex);
                cb = g_onCcHidden;
                ctx = g_onCcHiddenCtx;
            }
            if (cb && ctx) cb(ctx);
        }
    } else if (uMsg == WM_NCDESTROY) {
        RemoveWindowSubclass(hWnd, ControlCenterSubclassProc, kCcSubclassId);
        if (g_subclassedCcHwnd == hWnd) g_subclassedCcHwnd = nullptr;
    }
    return DefSubclassProc(hWnd, uMsg, wParam, lParam);
}

static BOOL CALLBACK FindControlCenterHwndProc(HWND hWnd, LPARAM lParam) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hWnd, &pid);
    if (pid != GetCurrentProcessId()) return TRUE;
    wchar_t cls[64]{};
    GetClassNameW(hWnd, cls, 64);
    if (wcscmp(cls, L"ControlCenterWindow") == 0) {
        *reinterpret_cast<HWND*>(lParam) = hWnd;
        return FALSE;
    }
    return TRUE;
}

static void EnsureControlCenterSubclassed() {
    if (g_subclassedCcHwnd && IsWindow(g_subclassedCcHwnd)) return;
    HWND found = nullptr;
    EnumWindows(FindControlCenterHwndProc, reinterpret_cast<LPARAM>(&found));
    if (found) {
        if (SetWindowSubclass(found, ControlCenterSubclassProc, kCcSubclassId, 0)) {
            g_subclassedCcHwnd = found;
            HMONITOR mon = MonitorFromWindow(found, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(mon, &mi)) {
                RECT r{};
                GetWindowRect(found, &r);
                int topInset = mi.rcWork.top - mi.rcMonitor.top;
                int h = r.bottom - r.top;
                int newY = r.top;
                if (topInset > 0 && r.top >= mi.rcWork.top && r.top - topInset >= mi.rcMonitor.top) {
                    newY = r.top - topInset;
                }
                if (newY != r.top) {
                    SetWindowPos(found, nullptr, r.left, newY, r.right - r.left, h,
                                 SWP_NOZORDER | SWP_NOACTIVATE);
                }
                LogLine("Subclassed ControlCenterWindow (rcMonitor mode, topInset=" +
                        std::to_string(topInset) + ", y=" + std::to_string(r.top) + "->" + std::to_string(newY) + ")");
            }
        }
    }
}

static void DismissControlCenter() {
    INPUT inputs[2]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = VK_ESCAPE;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = VK_ESCAPE;
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, inputs, sizeof(INPUT));
}

static void ExecuteCustomAction(const CustomActionConfig& act) {
    std::wstring type = act.actionType;
    std::wstring target = act.target;
    std::wstring title = act.title;
    bool closeFirst = act.closeBeforeExecute;
    bool runAsAdmin = act.runAsAdmin;
    LogLineW(L"Executing action '" + title + L"' type=" + type + L" target=" + target +
             L" closeFirst=" + (closeFirst ? L"YES" : L"NO") +
             L" runAsAdmin=" + (runAsAdmin ? L"YES" : L"NO"));

    std::thread([type, target, closeFirst, runAsAdmin]() {
        if (closeFirst) {
            DismissControlCenter();
            Sleep(260);
        }
        const wchar_t* execVerb = runAsAdmin ? L"runas" : L"open";
        if (type == L"builtin") {
            if (target == L"screenshot") {
                if (!closeFirst) Sleep(80);
                ShellExecuteW(nullptr, L"open", L"ms-screenclip:", nullptr, nullptr, SW_SHOWNORMAL);
            } else if (target == L"lock") {
                Sleep(60);
                LockWorkStation();
            } else if (target == L"screenoff") {
                Sleep(closeFirst ? 200 : 450);
                PostMessageW(HWND_BROADCAST, WM_SYSCOMMAND, SC_MONITORPOWER, (LPARAM)2);
            } else if (target == L"taskmgr") {
                ShellExecuteW(nullptr, execVerb, L"taskmgr.exe", nullptr, nullptr, SW_SHOWNORMAL);
            } else if (target == L"settings_display") {
                ShellExecuteW(nullptr, L"open", L"ms-settings:display", nullptr, nullptr, SW_SHOWNORMAL);
            } else if (target == L"settings_sound") {
                ShellExecuteW(nullptr, L"open", L"ms-settings:sound", nullptr, nullptr, SW_SHOWNORMAL);
            }
        } else if (type == L"uri") {
            ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else if (type == L"exe") {
            ShellExecuteW(nullptr, execVerb, target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else if (type == L"command") {
            std::wstring params = L"/c " + target;
            ShellExecuteW(nullptr, execVerb, L"cmd.exe", params.c_str(), nullptr, SW_HIDE);
        }
    }).detach();
}

struct DiscoveredTile {
    std::wstring id;
    std::wstring title;
    int index = 0;
};

struct ItemMeta {
    std::wstring id;
    std::wstring title;
};

class WinControlBarHook : public IObjectWithSite, public IVisualTreeServiceCallback2 {
    std::atomic<ULONG> m_refs{ 1 };
    winrt::com_ptr<IUnknown> m_site;
    winrt::com_ptr<IXamlDiagnostics> m_diag;
    winrt::com_ptr<IVisualTreeService3> m_vts;
    wuc::CoreDispatcher m_dispatcher{ nullptr };

    std::mutex m_dataMutex;
    std::unordered_map<InstanceHandle, std::wstring> m_names;
    std::atomic<bool> m_advised{ false };
    std::atomic<bool> m_stop{ false };
    std::atomic<bool> m_applyPending{ false };
    std::atomic<bool> m_isApplying{ false };

    HookConfig m_config;
    FILETIME m_lastConfigWrite{};
    std::string m_lastDiscoveredJson;
    std::atomic<uint64_t> m_configGeneration{ 1 };
    uint64_t m_builtCustomUiGen = 0;
    std::atomic<bool> m_initialCaptureDone{ false };
    std::atomic<bool> m_l2RefreshPending{ false };
    uint64_t m_myEpoch = 0;
    static inline std::atomic<uint64_t> s_activeHookEpoch{ 0 };

    wf::IInspectable m_origItemsSource{ nullptr };
    winrt::event_token m_origVecChangedToken{};
    bool m_hasOrigVecChangedToken = false;
    std::vector<wf::IInspectable> m_origItems;
    std::unordered_map<void*, ItemMeta> m_itemMetaMap;
    wfc::IObservableVector<wf::IInspectable> m_filteredSource{ nullptr };
    std::vector<void*> m_lastAppliedAbiList;

    bool m_savedGridViewHeight = false;
    double m_origGridViewHeight = std::numeric_limits<double>::quiet_NaN();

    wuxc::Grid m_origGvHost{ nullptr };
    wuxc::ScrollViewer m_outerScrollViewer{ nullptr };
    wuxc::Grid m_outerContentGrid{ nullptr };
    wuxc::GridView m_wrappedGv{ nullptr };
    wuxc::ControlTemplate m_origGvTemplate{ nullptr };
    int m_origGvRow = 0, m_origGvCol = 0, m_origGvRowSpan = 1, m_origGvColSpan = 1;
    wux::Thickness m_origGvMargin{};
    wux::HorizontalAlignment m_origGvHAlign = wux::HorizontalAlignment::Stretch;
    wux::VerticalAlignment m_origGvVAlign = wux::VerticalAlignment::Stretch;

    wuxc::Canvas m_customOverlayCanvas{ nullptr };
    wuxc::Grid m_customOverlayParent{ nullptr };
    wux::FrameworkElement m_footerHost{ nullptr };
    wuxc::Grid m_footerParent{ nullptr };

    wux::FrameworkElement m_brightnessRow{ nullptr };
    wuxc::Grid m_brightnessHost{ nullptr };
    bool m_addedBrightnessRowDef = false;
    int m_brightnessInsertedRow = -1;
    std::vector<std::pair<winrt::weak_ref<wux::FrameworkElement>, int>> m_shiftedL1Elements;
    std::vector<std::pair<winrt::weak_ref<wux::FrameworkElement>, int>> m_spannedL1Elements;
    std::vector<winrt::weak_ref<wux::UIElement>> m_hiddenNativeBrightnessRows;
    std::vector<std::pair<winrt::weak_ref<wuxc::Slider>, winrt::event_token>> m_trackedNativeBrightSliders;

    winrt::weak_ref<wuxc::ScrollViewer> m_trackedScrollViewer;
    winrt::event_token m_viewChangedToken{};
    bool m_hasViewChangedToken = false;

    double m_baseContentX = 0.0;
    double m_baseContentY = 0.0;
    double m_strideX = 108.0;
    double m_strideY = 96.0;
    int m_cols = 3;
    int m_visibleNativeCount = 0;
    std::vector<wux::FrameworkElement> m_overlayTileElements;
    std::vector<int> m_overlayTileSlots;

    std::thread m_watchThread;

public:
    WinControlBarHook() { g_refCount.fetch_add(1); }
    ~WinControlBarHook() {
        {
            std::lock_guard<std::mutex> lock(g_ccHiddenMutex);
            if (g_onCcHiddenCtx == this) {
                g_onCcHidden = nullptr;
                g_onCcHiddenCtx = nullptr;
            }
        }
        m_stop.store(true);
        g_overlayStop.store(true);
        if (m_watchThread.joinable()) m_watchThread.join();
        g_refCount.fetch_sub(1);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IObjectWithSite)) {
            *ppv = static_cast<IObjectWithSite*>(this);
        } else if (riid == __uuidof(IVisualTreeServiceCallback) || riid == __uuidof(IVisualTreeServiceCallback2)) {
            *ppv = static_cast<IVisualTreeServiceCallback2*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return m_refs.fetch_add(1) + 1; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = m_refs.fetch_sub(1) - 1;
        if (r == 0) delete this;
        return r;
    }

    HRESULT STDMETHODCALLTYPE SetSite(IUnknown* pUnkSite) override {
        try {
            if (!pUnkSite) {
                LogLine("SetSite(nullptr) - shutting down cleanly");
                {
                    std::lock_guard<std::mutex> lock(g_ccHiddenMutex);
                    if (g_onCcHiddenCtx == this) {
                        g_onCcHidden = nullptr;
                        g_onCcHiddenCtx = nullptr;
                    }
                }
                m_stop.store(true);
                HideSoftwareOverlay();
                if (m_hasOrigVecChangedToken && m_origItemsSource) {
                    if (auto obs = m_origItemsSource.try_as<wfc::IObservableVector<wf::IInspectable>>()) {
                        try { obs.VectorChanged(m_origVecChangedToken); } catch (...) {}
                    }
                    m_hasOrigVecChangedToken = false;
                }
                if (m_vts && m_advised.exchange(false)) {
                    m_vts->UnadviseVisualTreeChange(this);
                }
                m_vts = nullptr;
                m_diag = nullptr;
                m_site = nullptr;
                return S_OK;
            }

            m_site.copy_from(pUnkSite);
            m_diag = m_site.try_as<IXamlDiagnostics>();
            m_vts = m_site.try_as<IVisualTreeService3>();

            if (m_diag) {
                BSTR initData = nullptr;
                if (SUCCEEDED(m_diag->GetInitializationData(&initData)) && initData) {
                    std::wstring d(initData, SysStringLen(initData));
                    SysFreeString(initData);
                    if (!d.empty()) g_dataDir = d;
                }
            }
            if (g_dataDir.empty()) g_dataDir = GetDefaultDataDir();
            CreateDirectoryW(g_dataDir.c_str(), nullptr);

            m_myEpoch = s_activeHookEpoch.fetch_add(1) + 1;
            LogLineW(L"WinControlBar.Hook v11.22631.2612.2606 attached! PID=" + std::to_wstring(GetCurrentProcessId()) +
                     L" epoch=" + std::to_wstring(m_myEpoch));

            if (!m_vts || !m_diag) return E_FAIL;

            m_config = LoadHookConfig(g_dataDir + L"\\config.json");
            g_clampEnabled.store(m_config.enabled);
            g_rememberScrollPos.store(m_config.rememberScrollPosition);
            {
                std::lock_guard<std::mutex> lock(g_ccHiddenMutex);
                g_onCcHiddenCtx = this;
                g_onCcHidden = [](void* ctx) {
                    auto* self = static_cast<WinControlBarHook*>(ctx);
                    if (self->m_stop.load() || self->m_myEpoch != s_activeHookEpoch.load()) return;
                    if (!self->m_dispatcher) return;
                    try {
                        self->m_dispatcher.RunAsync(wuc::CoreDispatcherPriority::Normal, [self]() {
                            self->ResetScrollToTopOnUI();
                        });
                    } catch (...) {}
                };
            }

            HRESULT hr = m_vts->AdviseVisualTreeChange(this);
            if (SUCCEEDED(hr)) {
                m_advised.store(true);
                LogLine("AdviseVisualTreeChange OK");
            } else {
                LogLine("AdviseVisualTreeChange FAILED hr=" + std::to_string(hr));
                return hr;
            }

            EnsureControlCenterSubclassed();
            StartWatcherThread();
            return S_OK;
        } catch (const winrt::hresult_error& e) {
            LogLineW(L"SetSite hresult_error: " + std::wstring(e.message()));
            return e.code();
        } catch (...) {
            LogLine("SetSite unknown exception");
            return E_FAIL;
        }
    }

    HRESULT STDMETHODCALLTYPE GetSite(REFIID riid, void** ppv) override {
        if (!m_site) return E_FAIL;
        return m_site->QueryInterface(riid, ppv);
    }

    HRESULT STDMETHODCALLTYPE OnVisualTreeChange(
        ParentChildRelation,
        VisualElement element,
        VisualMutationType mutationType) override
    {
        if (m_myEpoch != s_activeHookEpoch.load()) return S_OK;
        try {
            bool interesting = false;
            bool l2Interesting = false;
            {
                std::lock_guard<std::mutex> lock(m_dataMutex);
                if (mutationType == Add) {
                    if (element.Name && element.Name[0] != L'\0') {
                        std::wstring name(element.Name);
                        m_names[element.Handle] = name;
                        if (name == L"TogglesGroup" || name == L"RootGridView" ||
                            name == L"SlidersGroup" || name == L"FooterGrid" ||
                            name == L"QuickActionsPager") {
                            interesting = true;
                            if (!m_isApplying.load() && (name == L"RootGridView" || name == L"TogglesGroup")) {
                                m_configGeneration.fetch_add(1);
                            }
                        }
                    }
                    if (element.Type && wcsstr(element.Type, L"GridViewItem") && !m_initialCaptureDone.load()) {
                        interesting = true;
                    }
                    if (element.Type && (wcsstr(element.Type, L"ToggleSwitch") || wcsstr(element.Type, L"Page"))) {
                        l2Interesting = true;
                    }
                    if (!m_dispatcher && m_diag) {
                        winrt::com_ptr<IInspectable> insp;
                        if (SUCCEEDED(m_diag->GetIInspectableFromHandle(element.Handle, insp.put())) && insp) {
                            if (auto dobj = insp.try_as<wux::DependencyObject>()) {
                                m_dispatcher = dobj.Dispatcher();
                            }
                        }
                    }
                } else if (mutationType == Remove) {
                    m_names.erase(element.Handle);
                }
            }
            if (interesting && !m_isApplying.load()) {
                ScheduleApply(32);
            }
            if (l2Interesting) {
                ScheduleL2HeaderRefresh();
            }
        } catch (...) {}
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnElementStateChanged(InstanceHandle, VisualElementState, LPCWSTR) override {
        return S_OK;
    }

private:
    wf::IInspectable GetObj(InstanceHandle h) {
        if (!m_diag || h == 0) return nullptr;
        winrt::com_ptr<IInspectable> raw;
        if (FAILED(m_diag->GetIInspectableFromHandle(h, raw.put())) || !raw) return nullptr;
        wf::IInspectable out{ nullptr };
        winrt::attach_abi(out, raw.detach());
        return out;
    }

    wux::DependencyObject FindNamedElement(const std::wstring& targetName) {
        std::unordered_map<InstanceHandle, std::wstring> names;
        {
            std::lock_guard<std::mutex> lock(m_dataMutex);
            names = m_names;
        }
        for (auto& kv : names) {
            if (kv.second == targetName) {
                if (auto obj = GetObj(kv.first)) {
                    if (auto dobj = obj.try_as<wux::DependencyObject>()) return dobj;
                }
            }
        }
        return nullptr;
    }

    wux::DependencyObject FindDescendantByName(wux::DependencyObject const& root, const std::wstring& name) {
        if (!root) return nullptr;
        if (auto fe = root.try_as<wux::FrameworkElement>()) {
            if (std::wstring(fe.Name()) == name) return root;
        }
        int cnt = wuxm::VisualTreeHelper::GetChildrenCount(root);
        for (int i = 0; i < cnt; ++i) {
            if (auto found = FindDescendantByName(wuxm::VisualTreeHelper::GetChild(root, i), name))
                return found;
        }
        return nullptr;
    }

    void CollectTileInfo(wux::DependencyObject const& node, std::wstring& bestAid,
                         std::wstring& bestTitle, int depth = 0)
    {
        if (!node || depth > 18) return;
        try {
            if (bestAid.empty()) {
                std::wstring aid(wuxa::AutomationProperties::GetAutomationId(node));
                if (!aid.empty() && aid.find(L"QuickAction") != std::wstring::npos) {
                    bestAid = aid;
                }
            }
            if (bestTitle.empty()) {
                std::wstring an(wuxa::AutomationProperties::GetName(node));
                if (!an.empty() && an.find(L"管理 ") == std::wstring::npos) {
                    bestTitle = an;
                }
            }
            if (bestTitle.empty()) {
                if (auto tb = node.try_as<wuxc::TextBlock>()) {
                    std::wstring t(tb.Text());
                    if (!t.empty() && !(t.size() == 1 && t[0] >= 0xE000 && t[0] <= 0xF8FF)) {
                        bestTitle = t;
                    }
                }
            }
            int cnt = wuxm::VisualTreeHelper::GetChildrenCount(node);
            for (int i = 0; i < cnt; ++i) {
                CollectTileInfo(wuxm::VisualTreeHelper::GetChild(node, i), bestAid, bestTitle, depth + 1);
            }
        } catch (...) {}
    }

    void SaveDiscoveredTiles(const std::vector<DiscoveredTile>& tiles) {
        if (tiles.empty()) return;
        std::ostringstream oss;
        oss << "[\r\n";
        for (size_t i = 0; i < tiles.size(); ++i) {
            oss << "  {\"id\":\"" << EscapeJsonUtf8(tiles[i].id)
                << "\",\"title\":\"" << EscapeJsonUtf8(tiles[i].title)
                << "\",\"index\":" << tiles[i].index << "}";
            if (i + 1 < tiles.size()) oss << ",";
            oss << "\r\n";
        }
        oss << "]\r\n";
        std::string json = oss.str();
        if (json == m_lastDiscoveredJson) return;
        m_lastDiscoveredJson = json;

        std::wstring path = g_dataDir + L"\\discovered_tiles.json";
        std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
        if (ofs) {
            ofs << json;
            ofs.flush();
        }
    }

    void UnhookScrollViewer() {
        if (m_hasViewChangedToken) {
            if (auto sv = m_trackedScrollViewer.get()) {
                try { sv.ViewChanged(m_viewChangedToken); } catch (...) {}
            }
            m_hasViewChangedToken = false;
            m_trackedScrollViewer = nullptr;
        }
    }

    void RemoveBrightnessUIOnUI() {
        try {
            if (m_brightnessRow && m_brightnessHost) {
                uint32_t idx = 0;
                if (m_brightnessHost.Children().IndexOf(m_brightnessRow, idx)) {
                    m_brightnessHost.Children().RemoveAt(idx);
                }
                for (auto& pair : m_shiftedL1Elements) {
                    if (auto fe = pair.first.get()) {
                        wuxc::Grid::SetRow(fe, pair.second);
                    }
                }
                for (auto& pair : m_spannedL1Elements) {
                    if (auto fe = pair.first.get()) {
                        wuxc::Grid::SetRowSpan(fe, pair.second);
                    }
                }
                if (m_addedBrightnessRowDef && m_brightnessInsertedRow >= 0 &&
                    m_brightnessInsertedRow < (int)m_brightnessHost.RowDefinitions().Size()) {
                    m_brightnessHost.RowDefinitions().RemoveAt((uint32_t)m_brightnessInsertedRow);
                }
            }
        } catch (...) {}
        m_shiftedL1Elements.clear();
        m_spannedL1Elements.clear();
        m_brightnessRow = nullptr;
        m_brightnessHost = nullptr;
        m_addedBrightnessRowDef = false;
        m_brightnessInsertedRow = -1;
    }

    void RestoreHiddenNativeBrightnessRowsOnUI() {
        for (auto& pair : m_trackedNativeBrightSliders) {
            if (auto s = pair.first.get()) {
                try { s.IsEnabledChanged(pair.second); } catch (...) {}
            }
        }
        m_trackedNativeBrightSliders.clear();
        for (auto& w : m_hiddenNativeBrightnessRows) {
            if (auto ui = w.get()) {
                try { ui.Visibility(wux::Visibility::Visible); } catch (...) {}
            }
        }
        m_hiddenNativeBrightnessRows.clear();
    }

    void RemoveCustomUIOnUI() {
        UnhookScrollViewer();
        RemoveBrightnessUIOnUI();
        RestoreHiddenNativeBrightnessRowsOnUI();
        m_overlayTileElements.clear();
        try {
            if (m_customOverlayCanvas && m_customOverlayParent) {
                uint32_t idx = 0;
                if (m_customOverlayParent.Children().IndexOf(m_customOverlayCanvas, idx)) {
                    m_customOverlayParent.Children().RemoveAt(idx);
                }
            }
        } catch (...) {}
        m_customOverlayCanvas = nullptr;
        m_customOverlayParent = nullptr;

        try {
            if (m_footerHost && m_footerParent) {
                uint32_t idx = 0;
                if (m_footerParent.Children().IndexOf(m_footerHost, idx)) {
                    m_footerParent.Children().RemoveAt(idx);
                }
            }
        } catch (...) {}
        m_footerHost = nullptr;
        m_footerParent = nullptr;
    }

    void UnwrapOuterScrollViewer() {
        try {
            if (m_outerScrollViewer && m_origGvHost && m_outerContentGrid && m_wrappedGv) {
                uint32_t svIdx = 0;
                bool hasSv = m_origGvHost.Children().IndexOf(m_outerScrollViewer, svIdx);
                uint32_t gvIdx = 0;
                if (m_outerContentGrid.Children().IndexOf(m_wrappedGv, gvIdx)) {
                    m_outerContentGrid.Children().RemoveAt(gvIdx);
                }
                m_outerScrollViewer.Content(nullptr);
                if (hasSv) {
                    m_origGvHost.Children().RemoveAt(svIdx);
                }
                if (m_origGvTemplate) {
                    m_wrappedGv.Template(m_origGvTemplate);
                    m_wrappedGv.ApplyTemplate();
                    m_origGvTemplate = nullptr;
                }
                wuxc::Grid::SetRow(m_wrappedGv, m_origGvRow);
                wuxc::Grid::SetColumn(m_wrappedGv, m_origGvCol);
                wuxc::Grid::SetRowSpan(m_wrappedGv, m_origGvRowSpan);
                wuxc::Grid::SetColumnSpan(m_wrappedGv, m_origGvColSpan);
                m_wrappedGv.Margin(m_origGvMargin);
                m_wrappedGv.HorizontalAlignment(m_origGvHAlign);
                m_wrappedGv.VerticalAlignment(m_origGvVAlign);
                if (hasSv && svIdx <= m_origGvHost.Children().Size()) {
                    m_origGvHost.Children().InsertAt(svIdx, m_wrappedGv);
                } else {
                    m_origGvHost.Children().Append(m_wrappedGv);
                }
            }
        } catch (...) {}
        m_outerScrollViewer = nullptr;
        m_outerContentGrid = nullptr;
        m_origGvHost = nullptr;
        m_wrappedGv = nullptr;
    }

    void RemoveNamedChildrenFromGrid(wuxc::Grid const& grid, const wchar_t* targetName) {
        if (!grid) return;
        try {
            auto children = grid.Children();
            for (int i = (int)children.Size() - 1; i >= 0; --i) {
                if (auto fe = children.GetAt((uint32_t)i).try_as<wux::FrameworkElement>()) {
                    if (std::wstring(fe.Name()) == targetName) {
                        children.RemoveAt((uint32_t)i);
                    }
                }
            }
        } catch (...) {}
    }

    bool EnsureOuterScrollWrapper(wuxc::GridView const& gv) {
        try {
            if (m_outerScrollViewer && m_outerContentGrid && m_wrappedGv == gv &&
                wuxm::VisualTreeHelper::GetParent(gv) == m_outerContentGrid &&
                wuxm::VisualTreeHelper::GetParent(m_outerScrollViewer) == m_origGvHost) {
                return true;
            }
            if (m_outerScrollViewer) {
                UnwrapOuterScrollViewer();
            }

            auto parentObj = wuxm::VisualTreeHelper::GetParent(gv);
            auto hostGrid = parentObj ? parentObj.try_as<wuxc::Grid>() : nullptr;
            if (!hostGrid) return false;

            if (std::wstring(hostGrid.Name()) == L"WinControlBar_OuterContentGrid") {
                wux::DependencyObject cur = hostGrid;
                wuxc::ScrollViewer existingSv{ nullptr };
                for (int up = 0; up < 8 && cur; ++up) {
                    cur = wuxm::VisualTreeHelper::GetParent(cur);
                    if (!cur) break;
                    if (auto svCand = cur.try_as<wuxc::ScrollViewer>()) {
                        if (std::wstring(svCand.Name()) == L"WinControlBar_OuterScrollViewer") {
                            existingSv = svCand;
                            break;
                        }
                    }
                }
                if (existingSv) {
                    auto svParent = wuxm::VisualTreeHelper::GetParent(existingSv);
                    m_origGvHost = svParent ? svParent.try_as<wuxc::Grid>() : nullptr;
                    m_outerScrollViewer = existingSv;
                    m_outerContentGrid = hostGrid;
                    m_wrappedGv = gv;

                    RemoveNamedChildrenFromGrid(hostGrid, L"WinControlBar_CustomTilesInPager");
                    if (m_origGvHost) {
                        RemoveNamedChildrenFromGrid(m_origGvHost, L"WinControlBar_CustomTilesInPager");
                    }
                    LogLine("Adopted existing WinControlBar_OuterScrollViewer (prevented double-wrap)");
                    return true;
                }
            }

            uint32_t gvIdx = 0;
            if (!hostGrid.Children().IndexOf(gv, gvIdx)) return false;

            m_origGvHost = hostGrid;
            m_wrappedGv = gv;
            if (!m_origGvTemplate) {
                m_origGvTemplate = gv.Template();
            }

            try {
                auto bareTmpl = wux::Markup::XamlReader::Load(
                    L"<ControlTemplate xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation' "
                    L"TargetType='GridView'><ItemsPresenter/></ControlTemplate>")
                    .try_as<wuxc::ControlTemplate>();
                if (bareTmpl) {
                    gv.Template(bareTmpl);
                    gv.ApplyTemplate();
                    LogLine("Stripped inner ScrollViewer from RootGridView via bare ItemsPresenter template");
                }
            } catch (...) {
                LogLine("Failed to apply bare GridView template");
            }

            m_origGvRow = wuxc::Grid::GetRow(gv);
            m_origGvCol = wuxc::Grid::GetColumn(gv);
            m_origGvRowSpan = wuxc::Grid::GetRowSpan(gv);
            m_origGvColSpan = wuxc::Grid::GetColumnSpan(gv);
            m_origGvMargin = gv.Margin();
            m_origGvHAlign = gv.HorizontalAlignment();
            m_origGvVAlign = gv.VerticalAlignment();

            wuxc::ScrollViewer outerSv;
            outerSv.Name(L"WinControlBar_OuterScrollViewer");
            wuxc::Grid::SetRow(outerSv, m_origGvRow);
            wuxc::Grid::SetColumn(outerSv, m_origGvCol);
            wuxc::Grid::SetRowSpan(outerSv, m_origGvRowSpan);
            wuxc::Grid::SetColumnSpan(outerSv, m_origGvColSpan);
            outerSv.Margin(m_origGvMargin);
            outerSv.HorizontalAlignment(m_origGvHAlign);
            outerSv.VerticalAlignment(m_origGvVAlign);
            outerSv.Background(wuxm::SolidColorBrush(winrt::Windows::UI::Colors::Transparent()));
            outerSv.HorizontalScrollMode(wuxc::ScrollMode::Disabled);
            outerSv.HorizontalScrollBarVisibility(wuxc::ScrollBarVisibility::Disabled);
            outerSv.VerticalSnapPointsType(wuxc::SnapPointsType::None);
            outerSv.IsVerticalRailEnabled(true);
            outerSv.ZoomMode(wuxc::ZoomMode::Disabled);

            wuxc::Grid contentGrid;
            contentGrid.Name(L"WinControlBar_OuterContentGrid");
            contentGrid.HorizontalAlignment(wux::HorizontalAlignment::Stretch);
            contentGrid.VerticalAlignment(wux::VerticalAlignment::Top);

            hostGrid.Children().RemoveAt(gvIdx);
            wuxc::Grid::SetRow(gv, 0);
            wuxc::Grid::SetColumn(gv, 0);
            wuxc::Grid::SetRowSpan(gv, 1);
            wuxc::Grid::SetColumnSpan(gv, 1);
            gv.Margin(wux::ThicknessHelper::FromUniformLength(0));
            gv.HorizontalAlignment(wux::HorizontalAlignment::Stretch);
            gv.VerticalAlignment(wux::VerticalAlignment::Top);

            contentGrid.Children().Append(gv);
            outerSv.Content(contentGrid);
            hostGrid.Children().InsertAt(gvIdx, outerSv);

            m_outerScrollViewer = outerSv;
            m_outerContentGrid = contentGrid;
            LogLine("Wrapped RootGridView in clean outer ScrollViewer");
            return true;
        } catch (...) {
            LogLine("EnsureOuterScrollWrapper exception");
            return false;
        }
    }

    void RestoreAllOnUI() {
        m_isApplying.store(true);
        try {
            HideSoftwareOverlay();
            RemoveCustomUIOnUI();
            UnwrapOuterScrollViewer();
            auto toggles = FindNamedElement(L"TogglesGroup");
            if (toggles) {
                if (auto gvNode = FindDescendantByName(toggles, L"RootGridView")) {
                    if (auto gv = gvNode.try_as<wuxc::GridView>()) {

                        gv.CanReorderItems(true);
                        gv.CanDragItems(true);
                        gv.AllowDrop(true);
                        if (m_origItemsSource) {
                            gv.ItemsSource(m_origItemsSource);
                            m_lastAppliedAbiList.clear();
                        }
                        uint32_t cnt = gv.Items().Size();
                        for (uint32_t i = 0; i < cnt; ++i) {
                            if (auto c = gv.ContainerFromIndex(i).try_as<wuxc::GridViewItem>()) {
                                c.RenderTransform(nullptr);
                            }
                        }
                        if (auto panel = gv.ItemsPanelRoot().try_as<wuxc::ItemsWrapGrid>()) {
                            panel.Height(std::numeric_limits<double>::quiet_NaN());
                            panel.MaxHeight(std::numeric_limits<double>::infinity());
                        }
                        if (m_savedGridViewHeight) {
                            gv.Height(m_origGridViewHeight);
                            m_savedGridViewHeight = false;
                        }
                        if (auto svNode = FindDescendantByName(gv, L"ScrollViewer")) {
                            if (auto sv = svNode.try_as<wuxc::ScrollViewer>()) {
                                sv.VerticalScrollMode(wuxc::ScrollMode::Enabled);
                                sv.VerticalScrollBarVisibility(wuxc::ScrollBarVisibility::Hidden);
                                sv.VerticalSnapPointsType(wuxc::SnapPointsType::MandatorySingle);
                            }
                        }
                        gv.UpdateLayout();
                    }
                }
                for (auto name : { L"QuickActionsPager", L"PreviousPageSensor", L"NextPageSensor" }) {
                    if (auto el = FindDescendantByName(toggles, name)) {
                        if (auto ui = el.try_as<wux::UIElement>()) {
                            ui.Visibility(wux::Visibility::Visible);
                        }
                    }
                }
            }
            m_builtCustomUiGen = 0;
            LogLine("RestoreAllOnUI restored native drag + original ItemsSource");
        } catch (const winrt::hresult_error& e) {
            LogLineW(L"RestoreAllOnUI error: " + std::wstring(e.message()));
        } catch (...) {}
        m_isApplying.store(false);
    }

    std::unordered_map<int, ItemMeta> LoadCachedDiscoveredTiles() {
        std::unordered_map<int, ItemMeta> out;
        try {
            std::wstring path = g_dataDir + L"\\discovered_tiles.json";
            std::ifstream ifs(path, std::ios::binary);
            if (!ifs) return out;
            std::string raw((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
            size_t pos = 0;
            auto extractStr = [&](const std::string& obj, const char* key) -> std::wstring {
                std::string k = std::string("\"") + key + "\":\"";
                size_t p = obj.find(k);
                if (p == std::string::npos) return L"";
                p += k.size();
                size_t e = p;
                std::string val;
                while (e < obj.size() && obj[e] != '"') {
                    if (obj[e] == '\\' && e + 1 < obj.size()) { val.push_back(obj[e + 1]); e += 2; }
                    else { val.push_back(obj[e]); ++e; }
                }
                int wlen = MultiByteToWideChar(CP_UTF8, 0, val.data(), (int)val.size(), nullptr, 0);
                std::wstring w(wlen, L'\0');
                if (wlen > 0) MultiByteToWideChar(CP_UTF8, 0, val.data(), (int)val.size(), w.data(), wlen);
                return w;
            };
            while ((pos = raw.find('{', pos)) != std::string::npos) {
                size_t end = raw.find('}', pos);
                if (end == std::string::npos) break;
                std::string obj = raw.substr(pos, end - pos + 1);
                pos = end + 1;
                std::wstring id = extractStr(obj, "id");
                std::wstring title = extractStr(obj, "title");
                size_t ip = obj.find("\"index\":");
                if (!id.empty() && ip != std::string::npos) {
                    int idx = std::atoi(obj.c_str() + ip + 8);
                    out[idx] = ItemMeta{ id, title.empty() ? id : title };
                }
            }
        } catch (...) {}
        return out;
    }

    void CaptureOriginalItemsAndMeta(wuxc::GridView const& gv) {
        if (!m_origItemsSource) {
            auto src = gv.ItemsSource();
            if (src) {
                if (auto vec = src.try_as<wfc::IVector<wf::IInspectable>>()) {
                    m_origItemsSource = src;

                    if (!m_hasOrigVecChangedToken) {
                        if (auto obs = src.try_as<wfc::IObservableVector<wf::IInspectable>>()) {
                            m_origVecChangedToken = obs.VectorChanged(
                                [this](wfc::IObservableVector<wf::IInspectable> const&, wfc::IVectorChangedEventArgs const&) {
                                    m_initialCaptureDone.store(false);
                                    ScheduleApply(60);
                                });
                            m_hasOrigVecChangedToken = true;
                        }
                    }
                    LogLine("Captured original ItemsSource (" + std::to_string(vec.Size()) + " items)");
                }
            }
        }

        if (m_origItemsSource) {
            if (auto vec = m_origItemsSource.try_as<wfc::IVector<wf::IInspectable>>()) {
                uint32_t sz = vec.Size();
                m_origItems.clear();
                m_origItems.reserve(sz);
                for (uint32_t i = 0; i < sz; ++i) {
                    m_origItems.push_back(vec.GetAt(i));
                }
            }
        }

        uint32_t n = gv.Items().Size();
        for (uint32_t i = 0; i < n; ++i) {
            auto item = gv.Items().GetAt(i);
            if (!item) continue;
            void* key = winrt::get_abi(item);
            if (m_itemMetaMap.count(key)) continue;

            auto cont = gv.ContainerFromIndex(i).try_as<wuxc::GridViewItem>();
            if (!cont) continue;
            std::wstring aid, title;
            CollectTileInfo(cont, aid, title);
            if (!aid.empty() || !title.empty()) {
                m_itemMetaMap[key] = ItemMeta{ aid.empty() ? title : aid, title.empty() ? aid : title };
            }
        }

        if (!m_origItems.empty() && m_itemMetaMap.size() < m_origItems.size()) {
            auto cached = LoadCachedDiscoveredTiles();
            if (cached.size() == m_origItems.size()) {
                int filled = 0;
                for (size_t i = 0; i < m_origItems.size(); ++i) {
                    void* key = winrt::get_abi(m_origItems[i]);
                    if (!m_itemMetaMap.count(key)) {
                        auto cit = cached.find((int)i);
                        if (cit != cached.end()) {
                            m_itemMetaMap[key] = cit->second;
                            ++filled;
                        }
                    }
                }
                if (filled > 0) {
                    LogLine("Filled " + std::to_string(filled) + " virtualized tile(s) from discovered_tiles.json cache");
                }
            }
        }
    }

    void MeasureGridMetrics(wuxc::GridView const& gv, wuxc::ScrollViewer const& sv,
                            double& baseX, double& baseY,
                            double& strideX, double& strideY, int& cols)
    {
        baseX = 0.0;
        baseY = 0.0;
        strideX = 108.0;
        strideY = 96.0;
        cols = 3;
        try {
            auto panel = gv.ItemsPanelRoot().try_as<wuxc::ItemsWrapGrid>();
            if (!panel) return;
            panel.CacheLength(2.0);

            auto c0 = gv.ContainerFromIndex(0).try_as<wuxc::GridViewItem>();
            if (!c0) return;

            auto oldT0 = c0.RenderTransform();
            c0.RenderTransform(nullptr);
            auto p0Gv = c0.TransformToVisual(gv).TransformPoint({ 0, 0 });
            double sx = sv ? sv.HorizontalOffset() : 0.0;
            double sy = sv ? sv.VerticalOffset() : 0.0;
            baseX = p0Gv.X + sx;
            baseY = p0Gv.Y + sy;

            if (gv.Items().Size() > 1) {
                if (auto c1 = gv.ContainerFromIndex(1).try_as<wuxc::GridViewItem>()) {
                    auto oldT1 = c1.RenderTransform();
                    c1.RenderTransform(nullptr);
                    auto p1Gv = c1.TransformToVisual(gv).TransformPoint({ 0, 0 });
                    if (p1Gv.X - p0Gv.X > 40.0) {
                        strideX = p1Gv.X - p0Gv.X;
                        double pw = panel.ActualWidth();
                        if (pw > strideX) {
                            int detectedCols = (int)std::round(pw / strideX);
                            if (detectedCols >= 2 && detectedCols <= 6) cols = detectedCols;
                        }
                    }
                    c1.RenderTransform(oldT1);
                }
            }

            if (gv.Items().Size() > (uint32_t)cols) {
                if (auto cRow = gv.ContainerFromIndex((uint32_t)cols).try_as<wuxc::GridViewItem>()) {
                    auto oldTR = cRow.RenderTransform();
                    cRow.RenderTransform(nullptr);
                    auto pRGv = cRow.TransformToVisual(gv).TransformPoint({ 0, 0 });
                    if (pRGv.Y - p0Gv.Y > 40.0) {
                        strideY = pRGv.Y - p0Gv.Y;
                    }
                    cRow.RenderTransform(oldTR);
                }
            }
            c0.RenderTransform(oldT0);
        } catch (...) {}
    }

    void SyncOverlayTilePositions() {
        try {
            if (!m_customOverlayCanvas || m_overlayTileElements.empty()) return;

            double sx = 0.0, sy = 0.0;
            if (!m_outerContentGrid || m_customOverlayParent != m_outerContentGrid) {
                auto sv = m_trackedScrollViewer.get();
                sx = sv ? sv.HorizontalOffset() : 0.0;
                sy = sv ? sv.VerticalOffset() : 0.0;
            }

            for (size_t k = 0; k < m_overlayTileElements.size(); ++k) {
                int slot = (k < m_overlayTileSlots.size()) ? m_overlayTileSlots[k] : (m_visibleNativeCount + (int)k);
                int col = slot % m_cols;
                int row = slot / m_cols;
                double x = m_baseContentX + col * m_strideX - sx;
                double y = m_baseContentY + row * m_strideY - sy;
                wuxc::Canvas::SetLeft(m_overlayTileElements[k], x);
                wuxc::Canvas::SetTop(m_overlayTileElements[k], y);
            }
        } catch (...) {}
    }

    struct NativeTileStyle {
        bool valid = false;
        wuxm::Brush bg{ nullptr };
        wuxm::Brush borderBrush{ nullptr };
        wuxm::Brush fg{ nullptr };
        wux::Thickness borderThickness{};
        wux::CornerRadius cornerRadius{};
    };

    wuxp::ToggleButton FindUncheckedToggleButton(wux::DependencyObject const& node, int depth = 0) {
        if (!node || depth > 14) return nullptr;
        if (auto tb = node.try_as<wuxp::ToggleButton>()) {
            auto chk = tb.IsChecked();
            if (!chk || !chk.Value()) return tb;
        }
        int cnt = wuxm::VisualTreeHelper::GetChildrenCount(node);
        for (int i = 0; i < cnt; ++i) {
            if (auto found = FindUncheckedToggleButton(wuxm::VisualTreeHelper::GetChild(node, i), depth + 1))
                return found;
        }
        return nullptr;
    }

    wuxc::Button FindAnyNativeButton(wux::DependencyObject const& node, int depth = 0) {
        if (!node || depth > 14) return nullptr;
        if (auto b = node.try_as<wuxc::Button>()) {
            if (b.ActualWidth() >= 60) return b;
        }
        int cnt = wuxm::VisualTreeHelper::GetChildrenCount(node);
        for (int i = 0; i < cnt; ++i) {
            if (auto found = FindAnyNativeButton(wuxm::VisualTreeHelper::GetChild(node, i), depth + 1))
                return found;
        }
        return nullptr;
    }

    NativeTileStyle SampleNativeUncheckedStyle(wuxc::GridView const& gv) {
        NativeTileStyle st;
        try {
            uint32_t n = gv.Items().Size();
            for (uint32_t i = 0; i < n; ++i) {
                auto cont = gv.ContainerFromIndex(i).try_as<wuxc::GridViewItem>();
                if (!cont) continue;
                wuxp::ButtonBase btn{ nullptr };
                if (auto tb = FindUncheckedToggleButton(cont)) btn = tb;
                else if (auto b = FindAnyNativeButton(cont)) btn = b;
                if (!btn) continue;

                wuxm::Brush bg = btn.Background();
                wuxm::Brush bb = btn.BorderBrush();
                wux::Thickness bt = btn.BorderThickness();
                wux::CornerRadius cr = btn.CornerRadius();
                wuxm::Brush fg = btn.Foreground();

                if (auto cp = FindDescendantByName(btn, L"ContentPresenter")) {
                    if (auto cpCtrl = cp.try_as<wuxc::ContentPresenter>()) {
                        if (cpCtrl.Background()) bg = cpCtrl.Background();
                        if (cpCtrl.BorderBrush()) bb = cpCtrl.BorderBrush();
                        cr = cpCtrl.CornerRadius();
                    }
                }
                if (auto scb = bg.try_as<wuxm::SolidColorBrush>()) {
                    auto c = scb.Color();
                    char logBuf[128];
                    sprintf_s(logBuf, "Sampled native unchecked tile[%u]: bg=ARGB(%u,%u,%u,%u)",
                              i, c.A, c.R, c.G, c.B);
                    LogLine(logBuf);
                    if (c.A == 0) continue;
                }
                st.valid = true;
                st.bg = bg;
                st.borderBrush = bb;
                st.borderThickness = bt;
                st.cornerRadius = cr;
                st.fg = fg;
                return st;
            }
        } catch (...) {}

        st.valid = true;
        st.bg = wuxm::SolidColorBrush(winrt::Windows::UI::ColorHelper::FromArgb(0x0F, 0xFF, 0xFF, 0xFF));
        wuxm::Brush elevBorder{ nullptr };
        try {
            auto res = wux::Application::Current().Resources();
            if (res.HasKey(winrt::box_value(L"ControlElevationBorderBrush"))) {
                elevBorder = res.Lookup(winrt::box_value(L"ControlElevationBorderBrush")).try_as<wuxm::Brush>();
            }
        } catch (...) {}
        st.borderBrush = elevBorder
            ? elevBorder
            : wuxm::SolidColorBrush(winrt::Windows::UI::ColorHelper::FromArgb(0x2A, 0xFF, 0xFF, 0xFF));
        st.borderThickness = wux::ThicknessHelper::FromUniformLength(1);
        st.cornerRadius = wux::CornerRadiusHelper::FromUniformRadius(4);
        st.fg = wuxm::SolidColorBrush(winrt::Windows::UI::Colors::White());
        LogLine(elevBorder
            ? "Applied native surface + ControlElevationBorderBrush"
            : "Applied native surface + fallback crisp border ARGB(42,255,255,255)");
        return st;
    }

    void SetPagerNumberOfPages(wux::DependencyObject const& pagerObj, int realPages) {
        if (!pagerObj || !m_vts || !m_diag) return;
        if (realPages < 1) realPages = 1;
        try {
            InstanceHandle pagerHandle = 0;
            wf::IInspectable pagerInsp = pagerObj;
            HRESULT hr = m_diag->RegisterInstance(reinterpret_cast<IInspectable*>(winrt::get_abi(pagerInsp)), &pagerHandle);
            if (FAILED(hr) || !pagerHandle) return;

            unsigned int srcCount = 0;
            PropertyChainSource* sources = nullptr;
            unsigned int propCount = 0;
            PropertyChainValue* props = nullptr;
            hr = m_vts->GetPropertyValuesChain(pagerHandle, &srcCount, &sources, &propCount, &props);
            if (FAILED(hr)) return;

            unsigned int numPagesIdx = 0;
            bool found = false;
            std::wstring curVal;
            for (unsigned int i = 0; i < propCount; ++i) {
                if (props[i].PropertyName && wcscmp(props[i].PropertyName, L"NumberOfPages") == 0) {
                    numPagesIdx = props[i].Index;
                    if (props[i].Value) curVal = props[i].Value;
                    found = true;
                    break;
                }
            }
            if (sources) {
                for (unsigned int i = 0; i < srcCount; ++i) {
                    if (sources[i].TargetType) SysFreeString(sources[i].TargetType);
                    if (sources[i].Name) SysFreeString(sources[i].Name);
                }
                CoTaskMemFree(sources);
            }
            if (props) {
                for (unsigned int i = 0; i < propCount; ++i) {
                    if (props[i].Type) SysFreeString(props[i].Type);
                    if (props[i].DeclaringType) SysFreeString(props[i].DeclaringType);
                    if (props[i].ValueType) SysFreeString(props[i].ValueType);
                    if (props[i].ItemType) SysFreeString(props[i].ItemType);
                    if (props[i].Value) SysFreeString(props[i].Value);
                    if (props[i].PropertyName) SysFreeString(props[i].PropertyName);
                }
                CoTaskMemFree(props);
            }

            if (!found) {
                LogLine("SetPagerNumberOfPages: NumberOfPages property not found in chain");
                return;
            }
            std::wstring targetStr = std::to_wstring(realPages);
            if (curVal == targetStr) return;

            wf::IInspectable boxedVal = winrt::box_value(static_cast<int32_t>(realPages));
            InstanceHandle valHandle = 0;
            hr = m_diag->RegisterInstance(reinterpret_cast<IInspectable*>(winrt::get_abi(boxedVal)), &valHandle);
            if (SUCCEEDED(hr) && valHandle) {
                hr = m_vts->SetProperty(pagerHandle, valHandle, numPagesIdx);
                LogLineW(L"SetPagerNumberOfPages: " + curVal + L" -> " + targetStr +
                         L" (hr=" + std::to_wstring((int)hr) + L")");
            }
        } catch (...) {
            LogLine("SetPagerNumberOfPages: exception");
        }
    }

    static bool FileExistsW(const std::wstring& path) {
        if (path.empty()) return false;
        DWORD attr = GetFileAttributesW(path.c_str());
        return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
    }

    static std::wstring ResolveCustomIconPath(const CustomActionConfig& act, wux::ElementTheme theme) {
        bool isLight = (theme == wux::ElementTheme::Light);
        const std::wstring& preferred = isLight ? act.iconLightPath : act.iconDarkPath;
        const std::wstring& fallback  = isLight ? act.iconDarkPath  : act.iconLightPath;
        if (FileExistsW(preferred)) return preferred;
        if (FileExistsW(fallback)) return fallback;
        return L"";
    }

    static std::wstring PathToFileUri(const std::wstring& path) {
        std::wstring norm = path;
        for (auto& ch : norm) {
            if (ch == L'\\') ch = L'/';
        }
        return L"file:///" + norm;
    }

    static wux::UIElement CreateCustomIconVisual(
        const CustomActionConfig& act,
        wux::FrameworkElement const& themeAnchor,
        double size,
        wuxm::Brush const& fallbackFg)
    {
        std::wstring initPath = ResolveCustomIconPath(act, themeAnchor.ActualTheme());
        if (!initPath.empty()) {
            try {
                wuxc::Image img;
                img.Width(size);
                img.Height(size);
                img.Stretch(wuxm::Stretch::Uniform);
                img.HorizontalAlignment(wux::HorizontalAlignment::Center);
                img.VerticalAlignment(wux::VerticalAlignment::Center);
                img.Source(wuxm::Imaging::BitmapImage(wf::Uri(PathToFileUri(initPath))));

                auto weakImg = winrt::make_weak(img);
                CustomActionConfig actCopy = act;
                themeAnchor.ActualThemeChanged([weakImg, actCopy](wux::FrameworkElement const& sender, wf::IInspectable const&) {
                    auto imgObj = weakImg.get();
                    if (!imgObj) return;
                    std::wstring p = ResolveCustomIconPath(actCopy, sender.ActualTheme());
                    if (!p.empty()) {
                        try {
                            imgObj.Source(wuxm::Imaging::BitmapImage(wf::Uri(PathToFileUri(p))));
                        } catch (...) {}
                    }
                });
                return img;
            } catch (...) {}
        }

        wuxc::FontIcon icon;
        icon.FontFamily(wuxm::FontFamily(L"Segoe Fluent Icons"));
        icon.Glyph(act.glyph.empty() ? L"\uE722" : act.glyph);
        icon.FontSize(size);
        if (fallbackFg) icon.Foreground(fallbackFg);
        icon.HorizontalAlignment(wux::HorizontalAlignment::Center);
        icon.VerticalAlignment(wux::VerticalAlignment::Center);
        return icon;
    }

    void BuildCustomTilesInPagerUI(wuxc::GridView const& gv,
                                   wuxc::ScrollViewer const& sv,
                                   const std::vector<CustomActionConfig>& tileActions)
    {
        if (tileActions.empty()) return;
        auto parentObj = wuxm::VisualTreeHelper::GetParent(gv);
        auto hostGrid = parentObj ? parentObj.try_as<wuxc::Grid>() : nullptr;
        if (!hostGrid) return;

        RemoveNamedChildrenFromGrid(hostGrid, L"WinControlBar_CustomTilesInPager");
        if (m_origGvHost && m_origGvHost != hostGrid) {
            RemoveNamedChildrenFromGrid(m_origGvHost, L"WinControlBar_CustomTilesInPager");
        }

        wuxc::Canvas overlay;
        overlay.Name(L"WinControlBar_CustomTilesInPager");
        overlay.HorizontalAlignment(gv.HorizontalAlignment());
        overlay.VerticalAlignment(gv.VerticalAlignment());
        overlay.Margin(gv.Margin());
        double gvW = gv.ActualWidth();
        double gvH = std::isnan(gv.Height()) ? gv.ActualHeight() : gv.Height();
        if (gvW > 0) overlay.Width(gvW);
        if (gvH > 0) overlay.Height(gvH);
        wuxc::Grid::SetRow(overlay, wuxc::Grid::GetRow(gv));
        wuxc::Grid::SetColumn(overlay, wuxc::Grid::GetColumn(gv));
        wuxc::Grid::SetRowSpan(overlay, wuxc::Grid::GetRowSpan(gv));
        wuxc::Grid::SetColumnSpan(overlay, wuxc::Grid::GetColumnSpan(gv));
        overlay.Background(nullptr);

        if (hostGrid != m_outerContentGrid && gvW > 0 && gvH > 0) {
            wuxm::RectangleGeometry clip;
            clip.Rect({ 0.0f, 0.0f, (float)gvW, (float)gvH });
            overlay.Clip(clip);
        }

        double tileW = 96.0;
        double tileH = 88.0;
        if (auto c0 = gv.ContainerFromIndex(0).try_as<wuxc::GridViewItem>()) {
            if (c0.ActualWidth() > 40) tileW = c0.ActualWidth();
            if (c0.ActualHeight() > 40) tileH = c0.ActualHeight();
        }

        wuxm::FontFamily uiFont(L"Segoe UI Variable Text, Microsoft YaHei UI, Segoe UI");

        wuxm::SolidColorBrush bgNormal(winrt::Windows::UI::ColorHelper::FromArgb(0x10, 0xFF, 0xFF, 0xFF));
        wuxm::SolidColorBrush bgHover(winrt::Windows::UI::ColorHelper::FromArgb(0x19, 0xFF, 0xFF, 0xFF));
        wuxm::SolidColorBrush bgPress(winrt::Windows::UI::ColorHelper::FromArgb(0x0B, 0xFF, 0xFF, 0xFF));

        wuxm::LinearGradientBrush borderGrad;
        borderGrad.StartPoint({ 0.0f, 0.0f });
        borderGrad.EndPoint({ 0.0f, 1.0f });
        wuxm::GradientStop gsTop;
        gsTop.Offset(0.0);
        gsTop.Color(winrt::Windows::UI::ColorHelper::FromArgb(0x26, 0xFF, 0xFF, 0xFF));
        wuxm::GradientStop gsBot;
        gsBot.Offset(1.0);
        gsBot.Color(winrt::Windows::UI::ColorHelper::FromArgb(0x1D, 0xFF, 0xFF, 0xFF));
        borderGrad.GradientStops().Append(gsTop);
        borderGrad.GradientStops().Append(gsBot);

        wuxm::SolidColorBrush transparentBrush(winrt::Windows::UI::Colors::Transparent());
        wuxm::SolidColorBrush fgWhite(winrt::Windows::UI::Colors::White());
        m_overlayTileElements.clear();

        for (size_t i = 0; i < tileActions.size(); ++i) {
            const auto act = tileActions[i];

            wuxc::StackPanel tileRoot;
            tileRoot.Width(tileW);
            tileRoot.Height(tileH);
            tileRoot.Spacing(6);
            tileRoot.HorizontalAlignment(wux::HorizontalAlignment::Center);
            tileRoot.VerticalAlignment(wux::VerticalAlignment::Top);

            wuxc::Border surface;
            surface.Width(tileW);
            surface.Height(48);
            surface.CornerRadius(wux::CornerRadiusHelper::FromUniformRadius(4));
            surface.Background(bgNormal);
            surface.BorderBrush(borderGrad);
            surface.BorderThickness(wux::ThicknessHelper::FromUniformLength(1));

            surface.Child(CreateCustomIconVisual(act, surface, 16.0, fgWhite));

            wuxc::Grid hit;
            hit.Width(tileW);
            hit.Height(48);
            hit.Background(transparentBrush);
            hit.ManipulationMode(wux::Input::ManipulationModes::System);
            surface.ManipulationMode(wux::Input::ManipulationModes::System);
            tileRoot.ManipulationMode(wux::Input::ManipulationModes::System);
            hit.Children().Append(surface);
            wuxa::AutomationProperties::SetName(hit, act.title);
            wuxa::AutomationProperties::SetAutomationId(hit, L"WinControlBar.Custom." + act.id);

            struct PressState {
                bool active = false;
                double x = 0.0;
                double y = 0.0;
            };
            auto st = std::make_shared<PressState>();

            hit.PointerEntered([surface, bgHover](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
                surface.Background(bgHover);
            });
            hit.PointerExited([surface, bgNormal, st](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
                st->active = false;
                surface.Background(bgNormal);
            });
            hit.PointerCanceled([surface, bgNormal, st](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
                st->active = false;
                surface.Background(bgNormal);
            });
            hit.PointerCaptureLost([surface, bgNormal, st](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
                st->active = false;
                surface.Background(bgNormal);
            });
            hit.PointerPressed([surface, bgPress, st](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const& e) {
                auto pt = e.GetCurrentPoint(nullptr).Position();
                st->active = true;
                st->x = pt.X;
                st->y = pt.Y;
                surface.Background(bgPress);
            });
            hit.PointerReleased([surface, bgNormal, act, st](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const& e) {
                bool wasActive = st->active;
                st->active = false;
                surface.Background(bgNormal);
                if (!wasActive) return;
                auto pt = e.GetCurrentPoint(nullptr).Position();
                double dist = std::hypot(pt.X - st->x, pt.Y - st->y);
                if (dist <= 12.0) {
                    ExecuteCustomAction(act);
                }
            });

            wuxc::TextBlock label;
            label.FontFamily(uiFont);
            label.Text(act.title);
            label.FontSize(12);
            label.TextAlignment(wux::TextAlignment::Center);
            label.HorizontalAlignment(wux::HorizontalAlignment::Center);
            label.TextTrimming(wux::TextTrimming::CharacterEllipsis);
            label.MaxLines(1);

            tileRoot.Children().Append(hit);
            tileRoot.Children().Append(label);

            overlay.Children().Append(tileRoot);
            m_overlayTileElements.push_back(tileRoot);
        }

        uint32_t gvIdx = 0;
        if (hostGrid.Children().IndexOf(gv, gvIdx)) {
            hostGrid.Children().InsertAt(gvIdx + 1, overlay);
        } else {
            hostGrid.Children().Append(overlay);
        }

        m_customOverlayCanvas = overlay;
        m_customOverlayParent = hostGrid;

        if (sv) {
            m_trackedScrollViewer = winrt::make_weak(sv);
            m_viewChangedToken = sv.ViewChanged([this](wf::IInspectable const&,
                                                        wuxc::ScrollViewerViewChangedEventArgs const&) {
                SyncOverlayTilePositions();
            });
            m_hasViewChangedToken = true;
        }

        SyncOverlayTilePositions();
    }

    wuxc::Slider FindNativeSlider(wux::DependencyObject const& node, int depth = 0) {
        if (!node || depth > 20) return nullptr;
        if (auto s = node.try_as<wuxc::Slider>()) return s;
        int cnt = wuxm::VisualTreeHelper::GetChildrenCount(node);
        for (int i = 0; i < cnt; ++i) {
            if (auto found = FindNativeSlider(wuxm::VisualTreeHelper::GetChild(node, i), depth + 1))
                return found;
        }
        return nullptr;
    }

    static double EaseCubicBezier(double t, double x1, double y1, double x2, double y2) {
        if (t <= 0.0) return 0.0;
        if (t >= 1.0) return 1.0;
        double u = t;
        for (int i = 0; i < 6; ++i) {
            double mt = 1.0 - u;
            double x = 3.0 * mt * mt * u * x1 + 3.0 * mt * u * u * x2 + u * u * u;
            double dx = 3.0 * mt * mt * x1 + 6.0 * mt * u * (x2 - x1) + 3.0 * u * u * (1.0 - x2);
            if (std::abs(dx) < 1e-6) break;
            u = (std::max)(0.0, (std::min)(1.0, u - (x - t) / dx));
        }
        double m = 1.0 - u;
        return 3.0 * m * m * u * y1 + 3.0 * m * u * u * y2 + u * u * u;
    }

    static wux::Style CreateFallbackSliderStyle() {
        try {
            const wchar_t* xaml =
                LR"(<Style xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation"
                           xmlns:x="http://schemas.microsoft.com/winfx/2006/xaml"
                           TargetType="Slider">
                      <Setter Property="MinWidth" Value="40" />
                      <Setter Property="MinHeight" Value="32" />
                      <Setter Property="Background" Value="{ThemeResource SystemControlForegroundBaseMediumLowBrush}" />
                      <Setter Property="Foreground" Value="{ThemeResource SystemControlForegroundAccentBrush}" />
                      <Setter Property="Template">
                        <Setter.Value>
                          <ControlTemplate TargetType="Slider">
                            <Grid x:Name="SliderContainer" Background="Transparent" Control.IsTemplateFocusTarget="True">
                              <Grid x:Name="HorizontalTemplate" MinHeight="32">
                                <Grid.RowDefinitions>
                                  <RowDefinition Height="*" />
                                  <RowDefinition Height="Auto" />
                                  <RowDefinition Height="*" />
                                </Grid.RowDefinitions>
                                <Grid.ColumnDefinitions>
                                  <ColumnDefinition Width="Auto" />
                                  <ColumnDefinition Width="Auto" />
                                  <ColumnDefinition Width="*" />
                                </Grid.ColumnDefinitions>
                                <Rectangle x:Name="HorizontalTrackRect" Grid.Row="1" Grid.ColumnSpan="3"
                                           Height="4" RadiusX="2" RadiusY="2"
                                           Fill="{TemplateBinding Background}" />
                                <Rectangle x:Name="HorizontalDecreaseRect" Grid.Row="1" Grid.Column="0"
                                           Height="4" RadiusX="2" RadiusY="2"
                                           Fill="{TemplateBinding Foreground}" />
                                <Thumb x:Name="HorizontalThumb" Grid.Row="0" Grid.RowSpan="3" Grid.Column="1"
                                       Width="8" Height="24"
                                       Background="{TemplateBinding Foreground}"
                                       BorderBrush="#00FFFFFF" BorderThickness="0">
                                  <Thumb.Template>
                                    <ControlTemplate TargetType="Thumb">
                                      <Border Width="8" Height="24" CornerRadius="4"
                                              Background="{TemplateBinding Background}"
                                              BorderBrush="#00FFFFFF" BorderThickness="0" />
                                    </ControlTemplate>
                                  </Thumb.Template>
                                </Thumb>
                              </Grid>
                            </Grid>
                          </ControlTemplate>
                        </Setter.Value>
                      </Setter>
                    </Style>)";
            return wux::Markup::XamlReader::Load(xaml).try_as<wux::Style>();
        } catch (...) {
            return nullptr;
        }
    }

    void BuildBrightnessSliderUI() {
        const std::wstring& mode = m_config.brightnessMode;
        if (mode.empty() || mode == L"off") {
            HideSoftwareOverlay();
            return;
        }
        if (mode != L"overlay") {
            HideSoftwareOverlay();
        }

        auto sg = FindNamedElement(L"SlidersGroup");
        auto l1Node = FindNamedElement(L"L1Grid");
        auto l1 = l1Node ? l1Node.try_as<wuxc::Grid>() : nullptr;
        if (!sg || !l1) return;

        RemoveNamedChildrenFromGrid(l1, L"WinControlBar_BrightnessSlider");

        auto sgFe = sg.try_as<wux::FrameworkElement>();
        if (!sgFe) return;

        wuxc::Slider nativeSlider = FindNativeSlider(sg);
        wux::Style nativeSliderStyle = nativeSlider ? nativeSlider.Style() : nullptr;
        wux::Style fallbackStyle = nativeSliderStyle ? nullptr : CreateFallbackSliderStyle();

        int initialPct = ReadInitialBrightness(mode);

        double volSliderX = 56.0;
        double volSliderW = (l1.ActualWidth() > 200.0) ? (std::max)(180.0, l1.ActualWidth() - 114.0) : 246.0;
        double volIconX   = 24.0;
        try {
            if (nativeSlider && nativeSlider.ActualWidth() > 50.0) {
                auto ptS = nativeSlider.TransformToVisual(l1).TransformPoint({ 0, 0 });
                volSliderX = ptS.X;
                volSliderW = nativeSlider.ActualWidth();
                volIconX   = (std::max)(8.0, volSliderX - 32.0);

                auto sgFeGrid = wuxm::VisualTreeHelper::GetParent(nativeSlider);
                for (int up = 0; up < 3 && sgFeGrid; ++up) {
                    int cnt = wuxm::VisualTreeHelper::GetChildrenCount(sgFeGrid);
                    bool foundIcon = false;
                    for (int i = 0; i < cnt; ++i) {
                        auto ch = wuxm::VisualTreeHelper::GetChild(sgFeGrid, i);
                        if (auto fi = ch.try_as<wuxc::FontIcon>()) {
                            auto ptI = fi.TransformToVisual(l1).TransformPoint({ 0, 0 });
                            if (ptI.X < volSliderX - 4.0) {
                                volIconX = ptI.X;
                                foundIcon = true;
                                break;
                            }
                        }
                    }
                    if (foundIcon) break;
                    sgFeGrid = wuxm::VisualTreeHelper::GetParent(sgFeGrid);
                }
            }
        } catch (...) {}

        wuxc::Grid row;
        row.Name(L"WinControlBar_BrightnessSlider");
        row.Height(42);
        row.Margin(wux::ThicknessHelper::FromLengths(0, 12, 0, -14));
        row.HorizontalAlignment(wux::HorizontalAlignment::Stretch);

        wuxc::Viewbox sunBox;
        sunBox.Width(18.0);
        sunBox.Height(18.0);
        sunBox.Stretch(wuxm::Stretch::Uniform);
        sunBox.HorizontalAlignment(wux::HorizontalAlignment::Left);
        sunBox.VerticalAlignment(wux::VerticalAlignment::Center);
        sunBox.Margin(wux::ThicknessHelper::FromLengths((std::max)(4.0, volIconX - 1.0), 0, 0, 0));

        wuxc::Canvas sunCanvas;
        sunCanvas.Width(32.0);
        sunCanvas.Height(32.0);
        sunCanvas.RenderTransformOrigin({ 0.5f, 0.5f });
        wuxm::CompositeTransform sunXform;
        sunCanvas.RenderTransform(sunXform);
        sunBox.Child(sunCanvas);

        auto resolveSunBrush = [](wux::ElementTheme theme) -> wuxm::Brush {
            try {
                if (auto res = wux::Application::Current().Resources().TryLookup(winrt::box_value(L"TextFillColorPrimaryBrush"))) {
                    if (auto b = res.try_as<wuxm::Brush>()) return b;
                }
            } catch (...) {}
            bool isLight = (theme == wux::ElementTheme::Light);
            return wuxm::SolidColorBrush(isLight
                ? winrt::Windows::UI::ColorHelper::FromArgb(255, 24, 24, 24)
                : winrt::Windows::UI::ColorHelper::FromArgb(255, 255, 255, 255));
        };

        wuxm::Brush initialBrush = resolveSunBrush(l1.ActualTheme());

        wuxs::Ellipse sunCore;
        sunCore.Width(14.25);
        sunCore.Height(14.25);
        sunCore.StrokeThickness(2.5);
        sunCore.Stroke(initialBrush);
        sunCore.Fill(wuxm::SolidColorBrush(winrt::Windows::UI::Colors::Transparent()));
        wuxc::Canvas::SetLeft(sunCore, 16.0 - 7.125);
        wuxc::Canvas::SetTop(sunCore, 15.875 - 7.125);
        sunCanvas.Children().Append(sunCore);

        auto rays = std::make_shared<std::vector<wuxs::Line>>();
        rays->reserve(8);
        for (int k = 0; k < 8; ++k) {
            wuxs::Line ray;
            ray.StrokeThickness(2.2);
            ray.Stroke(initialBrush);
            ray.StrokeStartLineCap(wuxm::PenLineCap::Round);
            ray.StrokeEndLineCap(wuxm::PenLineCap::Round);
            sunCanvas.Children().Append(ray);
            rays->push_back(ray);
        }

        auto updateSunVisual = [sunXform, sunCore, rays](double pct) {
            constexpr double kPi = 3.14159265358979323846;
            constexpr double kTrimStartP = 0.333333 / 0.966667;
            double p = (std::max)(0.0, (std::min)(1.0, pct / 100.0));

            sunXform.Rotation(90.0 + 90.0 * p);
            double sc = 0.8 + 0.2 * p;
            sunXform.ScaleX(sc);
            sunXform.ScaleY(sc);

            double circleT = EaseCubicBezier(p, 0.35, 0.0, 0.65, 1.0);
            sunCore.StrokeThickness(2.5 + (2.0 - 2.5) * circleT);

            double rayStroke = 2.2 + (2.0 - 2.2) * p;
            double r0 = 13.125 + 0.781 * p;
            double trimEnd = (p <= kTrimStartP)
                ? 0.05
                : (0.05 + 0.95 * EaseCubicBezier((p - kTrimStartP) / (1.0 - kTrimStartP), 0.35, 0.0, 0.45, 1.0));
            double r1 = r0 + 1.937 * trimEnd;

            for (int k = 0; k < 8; ++k) {
                double rad = (k * 45.0) * (kPi / 180.0);
                double cs = std::cos(rad);
                double sn = std::sin(rad);
                auto& line = (*rays)[(size_t)k];
                line.StrokeThickness(rayStroke);
                line.X1(16.0 + r0 * cs);
                line.Y1(16.0 + r0 * sn);
                line.X2(16.0 + r1 * cs);
                line.Y2(16.0 + r1 * sn);
            }
        };
        updateSunVisual((double)initialPct);

        row.ActualThemeChanged([sunCore, rays, resolveSunBrush](wux::FrameworkElement const& sender, wf::IInspectable const&) {
            try {
                auto b = resolveSunBrush(sender.ActualTheme());
                sunCore.Stroke(b);
                for (auto& line : *rays) line.Stroke(b);
            } catch (...) {}
        });

        wuxc::Slider slider;
        if (nativeSliderStyle) {
            slider.Style(nativeSliderStyle);
        } else if (fallbackStyle) {
            slider.Style(fallbackStyle);
        }
        if (nativeSlider) {
            slider.Padding(nativeSlider.Padding());
            slider.Foreground(nativeSlider.Foreground());
        }
        slider.Minimum(mode == L"overlay" ? 10 : (mode == L"gamma" ? 20 : 0));
        slider.Maximum(100);
        slider.Value((double)initialPct);
        slider.Width(volSliderW);
        slider.HorizontalAlignment(wux::HorizontalAlignment::Left);
        slider.VerticalAlignment(wux::VerticalAlignment::Center);
        slider.Margin(wux::ThicknessHelper::FromLengths(volSliderX, 0, 0, 0));
        wuxa::AutomationProperties::SetName(slider, L"亮度");
        std::wstring modeCopy = mode;
        slider.ValueChanged([modeCopy, updateSunVisual](wf::IInspectable const&, wuxp::RangeBaseValueChangedEventArgs const& e) {
            updateSunVisual(e.NewValue());
            ApplyBrightnessAsync(modeCopy, (int)std::lround(e.NewValue()));
        });

        row.Children().Append(sunBox);
        row.Children().Append(slider);

        char bBuf[180];
        sprintf_s(bBuf, "Brightness geometry matched: iconX=%.1f sliderX=%.1f sliderW=%.1f",
                  volIconX, volSliderX, volSliderW);
        LogLine(bBuf);

        int sgRow = wuxc::Grid::GetRow(sgFe);
        if (sgRow < 0) sgRow = 0;

        wuxc::RowDefinition rd;
        rd.Height(wux::GridLengthHelper::Auto());
        if (sgRow <= (int)l1.RowDefinitions().Size()) {
            l1.RowDefinitions().InsertAt((uint32_t)sgRow, rd);
        } else {
            l1.RowDefinitions().Append(rd);
        }
        m_addedBrightnessRowDef = true;
        m_brightnessInsertedRow = sgRow;

        m_shiftedL1Elements.clear();
        m_spannedL1Elements.clear();
        uint32_t childCount = l1.Children().Size();
        for (uint32_t i = 0; i < childCount; ++i) {
            if (auto fe = l1.Children().GetAt(i).try_as<wux::FrameworkElement>()) {
                int r = wuxc::Grid::GetRow(fe);
                int rs = wuxc::Grid::GetRowSpan(fe);
                if (r >= sgRow) {
                    m_shiftedL1Elements.push_back({ winrt::make_weak(fe), r });
                    wuxc::Grid::SetRow(fe, r + 1);
                } else if (rs > 1 && r + rs > sgRow) {
                    m_spannedL1Elements.push_back({ winrt::make_weak(fe), rs });
                    wuxc::Grid::SetRowSpan(fe, rs + 1);
                }
            }
        }

        int colCount = (int)l1.ColumnDefinitions().Size();
        if (colCount > 1) wuxc::Grid::SetColumnSpan(row, colCount);
        wuxc::Grid::SetRow(row, sgRow);
        l1.Children().Append(row);

        m_brightnessRow = row;
        m_brightnessHost = l1;
        LogLineW(L"Brightness slider placed ABOVE Volume (nativeStyle=" +
                 std::wstring(nativeSliderStyle ? L"YES" : L"NO") +
                 L", mode='" + mode + L"', initial=" + std::to_wstring(initialPct) + L")");
    }

    static std::wstring ToLowerW(std::wstring s) {
        for (auto& ch : s) ch = (wchar_t)towlower(ch);
        return s;
    }

    static void CollectSliders(const wux::DependencyObject& node, std::vector<wuxc::Slider>& out, int depth = 0) {
        if (!node || depth > 24) return;
        if (auto s = node.try_as<wuxc::Slider>()) {
            out.push_back(s);
            return;
        }
        int cnt = wuxm::VisualTreeHelper::GetChildrenCount(node);
        for (int i = 0; i < cnt; ++i) {
            CollectSliders(wuxm::VisualTreeHelper::GetChild(node, i), out, depth + 1);
        }
    }

    static int CountSlidersInSubtree(const wux::DependencyObject& node, int depth = 0) {
        if (!node || depth > 20) return 0;
        if (node.try_as<wuxc::Slider>()) return 1;
        int total = 0;
        int cnt = wuxm::VisualTreeHelper::GetChildrenCount(node);
        for (int i = 0; i < cnt; ++i) {
            total += CountSlidersInSubtree(wuxm::VisualTreeHelper::GetChild(node, i), depth + 1);
            if (total > 1) return total;
        }
        return total;
    }

    static bool HasVolumeMarker(const wux::DependencyObject& node, int depth = 0) {
        if (!node || depth > 14) return false;
        if (auto fi = node.try_as<wuxc::FontIcon>()) {
            std::wstring g = fi.Glyph().c_str();
            if (g == L"\uE767" || g == L"\uE74F" || g == L"\uE992" ||
                g == L"\uE993" || g == L"\uE994" || g == L"\uE995" || g == L"\uE9E9") {
                return true;
            }
        }
        if (auto fe = node.try_as<wux::FrameworkElement>()) {
            std::wstring nm = ToLowerW(fe.Name().c_str());
            std::wstring aid = ToLowerW(wuxa::AutomationProperties::GetAutomationId(fe).c_str());
            std::wstring anm = ToLowerW(wuxa::AutomationProperties::GetName(fe).c_str());
            for (const auto& s : { nm, aid, anm }) {
                if (s.find(L"volume") != std::wstring::npos ||
                    s.find(L"audio") != std::wstring::npos ||
                    s.find(L"sound") != std::wstring::npos ||
                    s.find(L"mixer") != std::wstring::npos ||
                    s.find(L"音量") != std::wstring::npos) {
                    return true;
                }
            }
        }
        int cnt = wuxm::VisualTreeHelper::GetChildrenCount(node);
        for (int i = 0; i < cnt; ++i) {
            if (HasVolumeMarker(wuxm::VisualTreeHelper::GetChild(node, i), depth + 1)) return true;
        }
        return false;
    }

    static bool IsSliderRowDisabled(const wuxc::Slider& slider, const wux::DependencyObject& rowStop) {
        if (!slider.IsEnabled()) return true;
        auto cur = wuxm::VisualTreeHelper::GetParent(slider);
        for (int up = 0; up < 10 && cur; ++up) {
            if (auto ctrl = cur.try_as<wuxc::Control>()) {
                if (!ctrl.IsEnabled()) return true;
            }
            if (cur == rowStop) break;
            cur = wuxm::VisualTreeHelper::GetParent(cur);
        }
        return false;
    }

    void ApplyDisabledBrightnessHidingOnUI() {
        if (!m_config.enabled || !m_config.hideDisabledBrightnessSliders) {
            RestoreHiddenNativeBrightnessRowsOnUI();
            return;
        }

        auto sg = FindNamedElement(L"SlidersGroup");
        if (!sg) return;

        std::vector<wuxc::Slider> sliders;
        CollectSliders(sg, sliders);

        for (auto& slider : sliders) {
            wux::DependencyObject rowNode = slider;
            auto parent = wuxm::VisualTreeHelper::GetParent(rowNode);
            while (parent && parent != sg) {
                if (CountSlidersInSubtree(parent) > 1) break;
                rowNode = parent;
                parent = wuxm::VisualTreeHelper::GetParent(rowNode);
            }
            auto rowUi = rowNode.try_as<wux::UIElement>();
            if (!rowUi) continue;

            if (HasVolumeMarker(rowNode)) continue;

            bool disabled = IsSliderRowDisabled(slider, rowNode);
            try {
                rowUi.Visibility(disabled ? wux::Visibility::Collapsed : wux::Visibility::Visible);
            } catch (...) {}

            if (disabled) {
                bool exists = false;
                for (auto& w : m_hiddenNativeBrightnessRows) {
                    if (auto existing = w.get(); existing == rowUi) { exists = true; break; }
                }
                if (!exists) m_hiddenNativeBrightnessRows.push_back(winrt::make_weak(rowUi));
            }

            bool tracked = false;
            for (auto& p : m_trackedNativeBrightSliders) {
                if (auto existing = p.first.get(); existing == slider) { tracked = true; break; }
            }
            if (!tracked) {
                auto weakSlider = winrt::make_weak(slider);
                auto weakRow = winrt::make_weak(rowUi);
                auto weakRowNode = winrt::make_weak(rowNode);
                auto tok = slider.IsEnabledChanged([this, weakSlider, weakRow, weakRowNode](wf::IInspectable const&, wux::DependencyPropertyChangedEventArgs const&) {
                    if (!m_config.enabled || !m_config.hideDisabledBrightnessSliders) return;
                    auto s = weakSlider.get();
                    auto rUi = weakRow.get();
                    auto rNode = weakRowNode.get();
                    if (!s || !rUi || !rNode) return;
                    try {
                        bool isDis = IsSliderRowDisabled(s, rNode);
                        rUi.Visibility(isDis ? wux::Visibility::Collapsed : wux::Visibility::Visible);
                        if (isDis) {
                            bool exists = false;
                            for (auto& w : m_hiddenNativeBrightnessRows) {
                                if (auto existing = w.get(); existing == rUi) { exists = true; break; }
                            }
                            if (!exists) m_hiddenNativeBrightnessRows.push_back(winrt::make_weak(rUi));
                        }
                    } catch (...) {}
                });
                m_trackedNativeBrightSliders.push_back({ winrt::make_weak(slider), tok });
            }
        }
    }

    void BuildFooterButtonsUI(const std::vector<CustomActionConfig>& footerActions) {
        if (footerActions.empty()) return;

        auto fgNode = FindNamedElement(L"FooterGrid");
        auto footerGrid = fgNode ? fgNode.try_as<wuxc::Grid>() : nullptr;
        if (!footerGrid) return;

        RemoveNamedChildrenFromGrid(footerGrid, L"WinControlBar_FooterHost");

        wuxm::FontFamily uiFont(L"Segoe UI Variable Text, Microsoft YaHei UI, Segoe UI");
        wuxm::SolidColorBrush transparentBrush(winrt::Windows::UI::Colors::Transparent());

        double leftOffset = 8.0;
        try {
            double fgW = footerGrid.ActualWidth();
            if (fgW > 40.0) {
                double maxRight = 0.0;
                uint32_t cnt = footerGrid.Children().Size();
                for (uint32_t i = 0; i < cnt; ++i) {
                    auto fe = footerGrid.Children().GetAt(i).try_as<wux::FrameworkElement>();
                    if (!fe || fe.Visibility() != wux::Visibility::Visible) continue;
                    if (std::wstring(fe.Name()) == L"WinControlBar_FooterHost") continue;
                    double w = fe.ActualWidth();
                    if (w < 4.0) continue;
                    auto pt = fe.TransformToVisual(footerGrid).TransformPoint({ 0, 0 });

                    if (pt.X < fgW * 0.50 && (pt.X + w) < fgW * 0.65) {
                        if (pt.X + w > maxRight) maxRight = pt.X + w;
                    }
                }
                if (maxRight > 4.0) {
                    leftOffset = maxRight + 6.0;
                }
            }
        } catch (...) {}

        wuxc::StackPanel sp;
        sp.Name(L"WinControlBar_FooterHost");
        sp.Orientation(wuxc::Orientation::Horizontal);
        sp.Spacing(4);
        sp.Margin(wux::ThicknessHelper::FromLengths(leftOffset, 0, 0, 0));
        sp.VerticalAlignment(wux::VerticalAlignment::Center);
        sp.HorizontalAlignment(wux::HorizontalAlignment::Left);

        char fBuf[120];
        sprintf_s(fBuf, "FooterButtons placed at leftOffset=%.1f (count=%zu)", leftOffset, footerActions.size());
        LogLine(fBuf);

        for (const auto& act : footerActions) {
            wuxc::Button btn;
            btn.Height(36);
            btn.Padding(wux::ThicknessHelper::FromLengths(10, 0, 10, 0));
            btn.CornerRadius(wux::CornerRadiusHelper::FromUniformRadius(4));
            btn.Background(transparentBrush);
            btn.BorderThickness(wux::ThicknessHelper::FromUniformLength(0));
            btn.FontFamily(uiFont);
            wuxa::AutomationProperties::SetName(btn, act.title);
            wuxa::AutomationProperties::SetAutomationId(btn, L"WinControlBar.Footer." + act.id);

            wuxc::StackPanel inner;
            inner.Orientation(wuxc::Orientation::Horizontal);
            inner.Spacing(6);
            inner.VerticalAlignment(wux::VerticalAlignment::Center);

            inner.Children().Append(CreateCustomIconVisual(act, btn, 15.0, nullptr));

            if (!act.title.empty()) {
                wuxc::TextBlock tb;
                tb.FontFamily(uiFont);
                tb.Text(act.title);
                tb.FontSize(12);
                tb.VerticalAlignment(wux::VerticalAlignment::Center);
                inner.Children().Append(tb);
            }

            btn.Content(inner);
            btn.Click([act](wf::IInspectable const&, wux::RoutedEventArgs const&) {
                ExecuteCustomAction(act);
            });
            sp.Children().Append(btn);
        }

        wuxc::Grid::SetColumn(sp, 0);
        int fgCols = (int)footerGrid.ColumnDefinitions().Size();
        if (fgCols > 2) wuxc::Grid::SetColumnSpan(sp, fgCols - 1);
        footerGrid.Children().Append(sp);
        m_footerHost = sp;
        m_footerParent = footerGrid;
    }

    wuxc::ToggleSwitch FindDescendantToggleSwitch(wux::DependencyObject const& node, int depth = 0) {
        if (!node || depth > 16) return nullptr;
        if (auto ts = node.try_as<wuxc::ToggleSwitch>()) return ts;
        int cnt = wuxm::VisualTreeHelper::GetChildrenCount(node);
        for (int i = 0; i < cnt; ++i) {
            if (auto found = FindDescendantToggleSwitch(wuxm::VisualTreeHelper::GetChild(node, i), depth + 1))
                return found;
        }
        return nullptr;
    }

    void ClearToggleSwitchTemplateMinWidth(wux::DependencyObject const& node, int depth = 0) {
        if (!node || depth > 7) return;
        try {
            if (auto fe = node.try_as<wux::FrameworkElement>()) {
                if (fe.MinWidth() > 50.0) fe.MinWidth(0.0);
                std::wstring nm(fe.Name());
                if (nm == L"OffContentPresenter" || nm == L"OnContentPresenter") {
                    fe.Visibility(wux::Visibility::Collapsed);
                }
            }
            if (auto g = node.try_as<wuxc::Grid>()) {
                auto cols = g.ColumnDefinitions();
                for (uint32_t i = 0; i < cols.Size(); ++i) {
                    auto cd = cols.GetAt(i);
                    if (cd.MinWidth() > 50.0) cd.MinWidth(0.0);
                }
            }
            int cnt = wuxm::VisualTreeHelper::GetChildrenCount(node);
            for (int i = 0; i < cnt; ++i) {
                ClearToggleSwitchTemplateMinWidth(wuxm::VisualTreeHelper::GetChild(node, i), depth + 1);
            }
        } catch (...) {}
    }

    void RefreshL2HeaderOnUI() {
        if (m_myEpoch != s_activeHookEpoch.load() || !m_config.enabled) return;
        try {
            auto l2Obj = FindNamedElement(L"L2Frame");
            auto l2Fe = l2Obj ? l2Obj.try_as<wux::FrameworkElement>() : nullptr;
            if (!l2Fe || l2Fe.Visibility() != wux::Visibility::Visible) return;
            double frameW = l2Fe.ActualWidth();
            if (frameW < 50.0) return;

            auto ts = FindDescendantToggleSwitch(l2Obj, 0);
            if (!ts) return;

            ts.MinWidth(0.0);
            ts.Padding(wux::ThicknessHelper::FromUniformLength(0));
            ts.OnContent(winrt::box_value(L""));
            ts.OffContent(winrt::box_value(L""));
            ts.HorizontalAlignment(wux::HorizontalAlignment::Right);
            ClearToggleSwitchTemplateMinWidth(ts, 0);
            ts.InvalidateMeasure();
            ts.InvalidateArrange();
            l2Fe.InvalidateMeasure();
            l2Fe.InvalidateArrange();
            l2Fe.UpdateLayout();

            double tsX = 0.0;
            try {
                auto pt = ts.TransformToVisual(l2Fe).TransformPoint({ 0, 0 });
                tsX = pt.X;
            } catch (...) {}

            char buf[160];
            sprintf_s(buf, "L2HeaderRefresh: frameW=%.1f tsX=%.1f tsW=%.1f",
                      frameW, tsX, ts.ActualWidth());
            LogLine(buf);
        } catch (...) {}
    }

    void ScheduleL2HeaderRefresh() {
        if (!m_dispatcher) return;
        if (m_l2RefreshPending.exchange(true)) return;
        std::thread([this]() {
            Sleep(35);
            if (!m_stop.load() && m_dispatcher) {
                try {
                    m_dispatcher.RunAsync(wuc::CoreDispatcherPriority::Normal, [this]() {
                        RefreshL2HeaderOnUI();
                    });
                } catch (...) {}
            }
            Sleep(110);
            m_l2RefreshPending.store(false);
            if (!m_stop.load() && m_dispatcher) {
                try {
                    m_dispatcher.RunAsync(wuc::CoreDispatcherPriority::Normal, [this]() {
                        RefreshL2HeaderOnUI();
                    });
                } catch (...) {}
            }
        }).detach();
    }

    void EnsureSystemManipulation(wux::DependencyObject const& node, int depth = 0) {
        if (!node || depth > 8) return;
        try {
            if (auto ui = node.try_as<wux::UIElement>()) {
                if (ui.ManipulationMode() != wux::Input::ManipulationModes::System) {
                    ui.ManipulationMode(wux::Input::ManipulationModes::System);
                }
            }
            int cnt = wuxm::VisualTreeHelper::GetChildrenCount(node);
            for (int i = 0; i < cnt; ++i) {
                EnsureSystemManipulation(wuxm::VisualTreeHelper::GetChild(node, i), depth + 1);
            }
        } catch (...) {}
    }

    void ResetScrollToTopOnUI() {
        if (m_myEpoch != s_activeHookEpoch.load()) return;
        if (!m_config.enabled || m_config.rememberScrollPosition) return;
        try {
            if (m_outerScrollViewer && m_outerScrollViewer.VerticalOffset() > 0.5) {
                m_outerScrollViewer.ChangeView(nullptr, 0.0, nullptr, true);
            }
        } catch (...) {}
    }

    void ApplyConfigOnUI() {
        if (m_myEpoch != s_activeHookEpoch.load()) return;
        if (m_isApplying.exchange(true)) return;

        try {
            EnsureControlCenterSubclassed();
            g_clampEnabled.store(m_config.enabled);

            if (!m_config.enabled) {
                m_isApplying.store(false);
                RestoreAllOnUI();
                return;
            }

            auto toggles = FindNamedElement(L"TogglesGroup");
            if (!toggles) { m_isApplying.store(false); return; }

            auto gvNode = FindDescendantByName(toggles, L"RootGridView");
            auto gv = gvNode ? gvNode.try_as<wuxc::GridView>() : nullptr;
            if (!gv) { m_isApplying.store(false); return; }

            gv.CanReorderItems(false);
            gv.CanDragItems(false);
            gv.AllowDrop(false);

            CaptureOriginalItemsAndMeta(gv);
            if (!m_origItems.empty() && m_itemMetaMap.size() >= m_origItems.size()) {
                m_initialCaptureDone.store(true);
            }

            std::vector<DiscoveredTile> discovered;
            for (size_t i = 0; i < m_origItems.size(); ++i) {
                auto it = m_itemMetaMap.find(winrt::get_abi(m_origItems[i]));
                if (it != m_itemMetaMap.end()) {
                    discovered.push_back(DiscoveredTile{ it->second.id, it->second.title, (int)i });
                }
            }
            SaveDiscoveredTiles(discovered);

            std::unordered_set<std::wstring> hiddenSet(
                m_config.hiddenTileIds.begin(), m_config.hiddenTileIds.end());

            std::vector<CustomActionConfig> tileActions;
            std::vector<CustomActionConfig> footerActions;
            for (const auto& act : m_config.customActions) {
                if (!act.enabled) continue;
                if (act.placement == L"footer") {
                    if (footerActions.size() < 3) footerActions.push_back(act);
                } else {
                    tileActions.push_back(act);
                }
            }

            std::unordered_map<std::wstring, wf::IInspectable> nativeById;
            for (const auto& vm : m_origItems) {
                auto it = m_itemMetaMap.find(winrt::get_abi(vm));
                if (it != m_itemMetaMap.end()) {
                    nativeById[it->second.id] = vm;
                }
            }
            std::unordered_map<std::wstring, CustomActionConfig> customById;
            for (const auto& act : tileActions) customById[act.id] = act;

            struct UnifiedSlot {
                bool isCustom = false;
                wf::IInspectable nativeVm{ nullptr };
                CustomActionConfig customAct;
            };
            std::vector<UnifiedSlot> unified;
            std::unordered_set<void*> addedNativeAbi;
            std::unordered_set<std::wstring> addedCustomIds;

            auto tryAddNativeVm = [&](wf::IInspectable const& vm) {
                if (!vm) return;
                void* abi = winrt::get_abi(vm);
                if (addedNativeAbi.count(abi)) return;
                auto it = m_itemMetaMap.find(abi);
                if (it != m_itemMetaMap.end()) {
                    if (hiddenSet.count(it->second.id) || hiddenSet.count(it->second.title)) return;
                }
                addedNativeAbi.insert(abi);
                unified.push_back(UnifiedSlot{ false, vm, {} });
            };

            auto tryAddCustomId = [&](const std::wstring& cid) {
                if (addedCustomIds.count(cid)) return;
                auto cit = customById.find(cid);
                if (cit == customById.end()) return;
                addedCustomIds.insert(cid);
                unified.push_back(UnifiedSlot{ true, nullptr, cit->second });
            };

            for (const auto& entry : m_config.tileOrder) {
                if (entry.size() > 7 && entry.compare(0, 7, L"custom:") == 0) {
                    tryAddCustomId(entry.substr(7));
                } else {
                    auto nit = nativeById.find(entry);
                    if (nit != nativeById.end()) tryAddNativeVm(nit->second);
                }
            }

            for (const auto& vm : m_origItems) tryAddNativeVm(vm);
            for (const auto& act : tileActions) tryAddCustomId(act.id);

            std::vector<wf::IInspectable> orderedNative;
            std::vector<void*> wantAbi;
            std::vector<int> nativeUnifiedSlots;
            std::vector<CustomActionConfig> orderedCustomActions;
            std::vector<int> customUnifiedSlots;

            for (int slot = 0; slot < (int)unified.size(); ++slot) {
                if (unified[slot].isCustom) {
                    orderedCustomActions.push_back(unified[slot].customAct);
                    customUnifiedSlots.push_back(slot);
                } else {
                    orderedNative.push_back(unified[slot].nativeVm);
                    wantAbi.push_back(winrt::get_abi(unified[slot].nativeVm));
                    nativeUnifiedSlots.push_back(slot);
                }
            }

            if (!m_origItems.empty() && wantAbi != m_lastAppliedAbiList) {
                auto filtered = winrt::single_threaded_observable_vector<wf::IInspectable>();
                for (const auto& vm : orderedNative) filtered.Append(vm);
                m_filteredSource = filtered;
                gv.ItemsSource(m_filteredSource);
                m_lastAppliedAbiList = std::move(wantAbi);
                LogLine("Applied unified slot order: native=" + std::to_string(orderedNative.size()) +
                        " custom=" + std::to_string(orderedCustomActions.size()) +
                        " knownMeta=" + std::to_string(m_itemMetaMap.size()));
            }

            if (!m_savedGridViewHeight) {
                m_origGridViewHeight = gv.Height();
                m_savedGridViewHeight = true;
            }

            bool wrapped = EnsureOuterScrollWrapper(gv);
            gv.UpdateLayout();

            auto svNode = FindDescendantByName(gv, L"ScrollViewer");
            auto sv = svNode ? svNode.try_as<wuxc::ScrollViewer>() : nullptr;

            double baseX = 0.0, baseY = 0.0, strideX = 108.0, strideY = 96.0;
            int cols = 3;
            MeasureGridMetrics(gv, sv, baseX, baseY, strideX, strideY, cols);
            m_baseContentX = baseX;
            m_baseContentY = baseY;
            m_strideX = strideX;
            m_strideY = strideY;
            m_cols = cols;
            m_visibleNativeCount = (int)gv.Items().Size();
            m_overlayTileSlots = customUnifiedSlots;

            uint32_t realisedN = gv.Items().Size();
            for (uint32_t nIdx = 0; nIdx < realisedN && nIdx < nativeUnifiedSlots.size(); ++nIdx) {
                auto cont = gv.ContainerFromIndex(nIdx).try_as<wuxc::GridViewItem>();
                if (!cont) continue;
                int targetSlot = nativeUnifiedSlots[nIdx];
                int origCol = (int)(nIdx % (uint32_t)cols);
                int origRow = (int)(nIdx / (uint32_t)cols);
                int newCol  = targetSlot % cols;
                int newRow  = targetSlot / cols;
                double dx = (newCol - origCol) * strideX;
                double dy = (newRow - origRow) * strideY;
                if (std::fabs(dx) > 0.5 || std::fabs(dy) > 0.5) {
                    wuxm::TranslateTransform tt;
                    tt.X(dx);
                    tt.Y(dy);
                    cont.RenderTransform(tt);
                } else {
                    cont.RenderTransform(nullptr);
                }
            }

            int maxRows = std::clamp(m_config.maxVisibleRows, 1, 5);
            int totalCombined = (int)unified.size();
            int actualRows = (totalCombined == 0) ? 0 : (totalCombined + cols - 1) / cols;
            int shownRows = (actualRows > maxRows) ? maxRows : actualRows;
            bool fitsOnOnePage = (actualRows <= shownRows);
            double viewportH = (shownRows > 0) ? (shownRows * strideY) : 0.0;
            double exactContentH = (actualRows > 0) ? (actualRows * strideY) : 0.0;

            double panelActualH = 0.0;
            try {
                if (auto panel = gv.ItemsPanelRoot().try_as<wuxc::ItemsWrapGrid>()) {
                    panelActualH = panel.ActualHeight();
                    panel.MinHeight(0.0);
                    panel.Height(exactContentH);
                    panel.MaxHeight(exactContentH);
                    panel.InvalidateMeasure();
                    panel.InvalidateArrange();
                }
                if (wuxm::VisualTreeHelper::GetChildrenCount(gv) > 0) {
                    if (auto ip = wuxm::VisualTreeHelper::GetChild(gv, 0).try_as<wuxc::ItemsPresenter>()) {
                        ip.Padding(wux::ThicknessHelper::FromUniformLength(0));
                        ip.Margin(wux::ThicknessHelper::FromUniformLength(0));
                        ip.MinHeight(0.0);
                        ip.Height(exactContentH);
                        ip.MaxHeight(exactContentH);
                    }
                }
            } catch (...) {}

            if (wrapped && m_outerScrollViewer && m_outerContentGrid) {
                gv.Height(exactContentH);
                m_outerContentGrid.Height(exactContentH);
                m_outerContentGrid.ManipulationMode(wux::Input::ManipulationModes::System);
                gv.ManipulationMode(wux::Input::ManipulationModes::System);

                for (uint32_t i = 0; i < realisedN; ++i) {
                    if (auto cont = gv.ContainerFromIndex(i).try_as<wuxc::GridViewItem>()) {
                        EnsureSystemManipulation(cont, 0);
                    }
                }

                m_outerScrollViewer.Height((totalCombined == 0) ? 0.0 : viewportH);
                m_outerScrollViewer.VerticalSnapPointsType(wuxc::SnapPointsType::None);
                if (fitsOnOnePage) {
                    m_outerScrollViewer.VerticalScrollMode(wuxc::ScrollMode::Disabled);
                    m_outerScrollViewer.VerticalScrollBarVisibility(wuxc::ScrollBarVisibility::Disabled);
                    if (m_outerScrollViewer.VerticalOffset() > 0.5) {
                        m_outerScrollViewer.ChangeView(nullptr, 0.0, nullptr, true);
                    }
                } else {

                    m_outerScrollViewer.VerticalScrollMode(wuxc::ScrollMode::Enabled);
                    m_outerScrollViewer.VerticalScrollBarVisibility(wuxc::ScrollBarVisibility::Hidden);
                }
                gv.UpdateLayout();

                char diagBuf[240];
                sprintf_s(diagBuf, "OuterScrollMetrics: tiles=%d rows=%d/%d extH=%.1f vpH=%.1f contentH=%.1f innerSv=%d fits1=%d",
                          totalCombined, actualRows, shownRows,
                          m_outerScrollViewer.ExtentHeight(), m_outerScrollViewer.ViewportHeight(),
                          exactContentH, sv ? 1 : 0, fitsOnOnePage ? 1 : 0);
                LogLine(diagBuf);
            } else {
                if (totalCombined == 0) {
                    gv.Height(0);
                } else {
                    gv.Height(viewportH);
                }
                gv.UpdateLayout();

                if (sv) {
                    double extH = sv.ExtentHeight();
                    double vpH  = sv.ViewportHeight();

                    sv.VerticalSnapPointsType(wuxc::SnapPointsType::None);
                    if (fitsOnOnePage) {
                        sv.VerticalScrollMode(wuxc::ScrollMode::Disabled);
                        sv.VerticalScrollBarVisibility(wuxc::ScrollBarVisibility::Disabled);
                        if (sv.VerticalOffset() > 0.5) {
                            sv.ChangeView(nullptr, 0.0, nullptr, true);
                        }
                    } else {
                        sv.VerticalScrollMode(wuxc::ScrollMode::Enabled);
                        sv.VerticalScrollBarVisibility(wuxc::ScrollBarVisibility::Hidden);
                    }

                    char diagBuf[240];
                    sprintf_s(diagBuf, "ScrollMetrics: tiles=%d rows=%d/%d extH=%.1f vpH=%.1f pAct=%.1f fits1=%d",
                              totalCombined, actualRows, shownRows, extH, vpH, panelActualH,
                              fitsOnOnePage ? 1 : 0);
                    LogLine(diagBuf);
                }
            }

            if (auto pagerObj = FindDescendantByName(toggles, L"QuickActionsPager")) {
                SetPagerNumberOfPages(pagerObj, 1);
            }
            for (auto name : { L"QuickActionsPager", L"PreviousPageSensor", L"NextPageSensor" }) {
                if (auto el = FindDescendantByName(toggles, name)) {
                    if (auto ui = el.try_as<wux::UIElement>()) {
                        ui.Visibility(wux::Visibility::Collapsed);
                        ui.Opacity(0.0);
                        ui.IsHitTestVisible(false);
                    }
                }
            }

            uint64_t curGen = m_configGeneration.load();
            bool needCustomOverlay = !orderedCustomActions.empty();
            bool needBrightness = !m_config.brightnessMode.empty() && m_config.brightnessMode != L"off";
            bool needFooter = !footerActions.empty();
            bool customUiDetached =
                (needCustomOverlay && (!m_customOverlayCanvas || !wuxm::VisualTreeHelper::GetParent(m_customOverlayCanvas))) ||
                (needBrightness && (!m_brightnessRow || !wuxm::VisualTreeHelper::GetParent(m_brightnessRow))) ||
                (needFooter && (!m_footerHost || !wuxm::VisualTreeHelper::GetParent(m_footerHost)));

            if (m_builtCustomUiGen != curGen || customUiDetached) {
                RemoveCustomUIOnUI();
                gv.UpdateLayout();

                BuildCustomTilesInPagerUI(gv, sv, orderedCustomActions);
                BuildBrightnessSliderUI();
                BuildFooterButtonsUI(footerActions);
                ApplyDisabledBrightnessHidingOnUI();
                gv.UpdateLayout();
                m_builtCustomUiGen = curGen;
            } else {
                ApplyDisabledBrightnessHidingOnUI();

                if (m_customOverlayCanvas) {
                    double gvW = gv.ActualWidth();
                    double gvH = std::isnan(gv.Height()) ? gv.ActualHeight() : gv.Height();
                    if (gvW > 0) m_customOverlayCanvas.Width(gvW);
                    if (gvH > 0) m_customOverlayCanvas.Height(gvH);
                    if (m_customOverlayParent != m_outerContentGrid && gvW > 0 && gvH > 0) {
                        wuxm::RectangleGeometry clip;
                        clip.Rect({ 0.0f, 0.0f, (float)gvW, (float)gvH });
                        m_customOverlayCanvas.Clip(clip);
                    } else {
                        m_customOverlayCanvas.Clip(nullptr);
                    }
                }
                SyncOverlayTilePositions();
            }

            if (m_itemMetaMap.size() < m_origItems.size()) {
                CaptureOriginalItemsAndMeta(gv);
                std::vector<DiscoveredTile> updatedDiscovered;
                for (size_t i = 0; i < m_origItems.size(); ++i) {
                    auto it = m_itemMetaMap.find(winrt::get_abi(m_origItems[i]));
                    if (it != m_itemMetaMap.end()) {
                        updatedDiscovered.push_back(DiscoveredTile{ it->second.id, it->second.title, (int)i });
                    }
                }
                SaveDiscoveredTiles(updatedDiscovered);
                if (!m_origItems.empty() && m_itemMetaMap.size() >= m_origItems.size()) {
                    m_initialCaptureDone.store(true);
                }
            }

            for (auto name : { L"QuickActionsPager", L"PreviousPageSensor", L"NextPageSensor" }) {
                if (auto el = FindDescendantByName(toggles, name)) {
                    if (auto ui = el.try_as<wux::UIElement>()) {
                        ui.Visibility(wux::Visibility::Collapsed);
                        ui.Opacity(0.0);
                        ui.IsHitTestVisible(false);
                    }
                }
            }
        } catch (const winrt::hresult_error& e) {
            LogLineW(L"ApplyConfigOnUI hresult_error: " + std::wstring(e.message()));
        } catch (...) {
            LogLine("ApplyConfigOnUI unknown exception");
        }
        m_isApplying.store(false);
    }

    void ScheduleApply(DWORD delayMs = 32) {
        if (!m_dispatcher) return;
        if (m_applyPending.exchange(true)) return;
        std::thread([this, delayMs]() {
            Sleep(delayMs);
            m_applyPending.store(false);
            if (m_stop.load() || !m_dispatcher) return;
            try {
                m_dispatcher.RunAsync(wuc::CoreDispatcherPriority::Normal, [this]() {
                    ApplyConfigOnUI();
                });
            } catch (...) {}
        }).detach();
    }

    bool CheckConfigModified() {
        std::wstring path = g_dataDir + L"\\config.json";
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) return false;
        if (CompareFileTime(&fad.ftLastWriteTime, &m_lastConfigWrite) != 0) {
            m_lastConfigWrite = fad.ftLastWriteTime;
            return true;
        }
        return false;
    }

    void StartWatcherThread() {
        CheckConfigModified();
        m_watchThread = std::thread([this]() {
            HANDLE hEvent = CreateEventW(nullptr, FALSE, FALSE, L"Local\\WinControlBar_ReloadEvent");
            while (!m_stop.load() && m_myEpoch == s_activeHookEpoch.load()) {
                DWORD w = hEvent ? WaitForSingleObject(hEvent, 1000) : (Sleep(1000), WAIT_TIMEOUT);
                if (m_stop.load() || m_myEpoch != s_activeHookEpoch.load()) break;
                EnsureControlCenterSubclassed();
                bool signaled = (w == WAIT_OBJECT_0);
                if (signaled || CheckConfigModified()) {
                    m_config = LoadHookConfig(g_dataDir + L"\\config.json");
                    m_configGeneration.fetch_add(1);
                    if (signaled) {
                        m_initialCaptureDone.store(false);
                        m_lastDiscoveredJson.clear();
                    }
                    g_clampEnabled.store(m_config.enabled);
                    g_rememberScrollPos.store(m_config.rememberScrollPosition);
                    LogLineW(L"Reloaded config.json (brightnessMode=" + m_config.brightnessMode +
                             L", orderCount=" + std::to_wstring(m_config.tileOrder.size()) + L")");
                    if (m_dispatcher) {
                        try {
                            m_dispatcher.RunAsync(wuc::CoreDispatcherPriority::Normal, [this]() {
                                ApplyConfigOnUI();
                            });
                        } catch (...) {}
                    }
                }
            }
            if (hEvent) CloseHandle(hEvent);
        });
    }
};

class HookClassFactory : public IClassFactory {
    std::atomic<ULONG> m_refs{ 1 };
public:
    HookClassFactory() { g_refCount.fetch_add(1); }
    ~HookClassFactory() { g_refCount.fetch_sub(1); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IClassFactory)) {
            *ppv = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return m_refs.fetch_add(1) + 1; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = m_refs.fetch_sub(1) - 1;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* pUnkOuter, REFIID riid, void** ppv) override {
        if (pUnkOuter) return CLASS_E_NOAGGREGATION;
        auto* hook = new (std::nothrow) WinControlBarHook();
        if (!hook) return E_OUTOFMEMORY;
        HRESULT hr = hook->QueryInterface(riid, ppv);
        hook->Release();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL fLock) override {
        if (fLock) g_refCount.fetch_add(1);
        else g_refCount.fetch_sub(1);
        return S_OK;
    }
};

extern "C" HRESULT __stdcall DllGetClassObject(REFCLSID rclsid, REFIID riid, void** ppv) {
    if (rclsid == CLSID_WinControlBarHook) {
        auto* cf = new (std::nothrow) HookClassFactory();
        if (!cf) return E_OUTOFMEMORY;
        HRESULT hr = cf->QueryInterface(riid, ppv);
        cf->Release();
        return hr;
    }
    return CLASS_E_CLASSNOTAVAILABLE;
}

extern "C" HRESULT __stdcall DllCanUnloadNow() {
    return (g_refCount.load() == 0) ? S_OK : S_FALSE;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(hModule);
    return TRUE;
}
