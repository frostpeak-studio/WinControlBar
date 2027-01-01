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
#include <winhttp.h>
#include <powrprof.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <pdh.h>
#include <pdhmsg.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <fstream>
#include <functional>
#include <limits>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#undef GetCurrentTime
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.Numerics.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.Input.h>
#include <winrt/Windows.UI.Text.h>
#include <winrt/Windows.UI.ViewManagement.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Controls.Primitives.h>
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <winrt/Windows.UI.Xaml.Input.h>
#include <winrt/Windows.UI.Xaml.Markup.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Media.Animation.h>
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
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "powrprof.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "pdh.lib")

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
static std::atomic<bool> g_ccVisible{ true };
static std::atomic<bool> g_dismissingCc{ false };
static std::mutex g_ccHiddenMutex;
static void (*g_onCcHidden)(void*) = nullptr;
static void (*g_onCcShown)(void*) = nullptr;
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
    auto openMode = std::ios::app | std::ios::binary;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) {
        ULONGLONG sz = ((ULONGLONG)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
        if (sz > 512 * 1024) openMode = std::ios::trunc | std::ios::binary;
    }
    std::ofstream ofs(path, openMode);
    if (!ofs) return;
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char prefix[64];
    sprintf_s(prefix, "[%02d:%02d:%02d.%03d] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    ofs << prefix << msg << "\r\n";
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
    } else if ((uMsg == WM_SHOWWINDOW && wParam != FALSE) ||
               (uMsg == WM_ACTIVATE && LOWORD(wParam) != WA_INACTIVE)) {
        bool wasVis = g_ccVisible.exchange(true, std::memory_order_relaxed);
        if (!wasVis && g_clampEnabled.load()) {
            void (*cb)(void*) = nullptr;
            void* ctx = nullptr;
            {
                std::lock_guard<std::mutex> lock(g_ccHiddenMutex);
                cb = g_onCcShown;
                ctx = g_onCcHiddenCtx;
            }
            if (cb && ctx) cb(ctx);
        }
    } else if ((uMsg == WM_SHOWWINDOW && wParam == FALSE) ||
               (uMsg == WM_ACTIVATE && LOWORD(wParam) == WA_INACTIVE)) {
        g_ccVisible.store(false, std::memory_order_relaxed);
        if (g_clampEnabled.load()) {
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
            g_ccVisible.store(IsWindowVisible(found) != FALSE, std::memory_order_relaxed);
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
    g_dismissingCc.store(true, std::memory_order_release);
    INPUT inputs[2]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = VK_ESCAPE;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = VK_ESCAPE;
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, inputs, sizeof(INPUT));
}

static std::atomic<bool> g_keepAwakeActive{ false };
static std::mutex g_keepAwakeMutex;
static HANDLE g_keepAwakeEvent = nullptr;
static bool g_keepAwakeThreadStarted = false;

static void EnsureKeepAwakeThread() {
    std::lock_guard<std::mutex> lock(g_keepAwakeMutex);
    if (g_keepAwakeThreadStarted) return;
    g_keepAwakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_keepAwakeThreadStarted = true;
    std::thread([]() {
        while (true) {
            if (g_keepAwakeActive.load()) {
                SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
            } else {
                SetThreadExecutionState(ES_CONTINUOUS);
            }
            if (g_keepAwakeEvent) {
                WaitForSingleObject(g_keepAwakeEvent, 30000);
            } else {
                Sleep(30000);
            }
        }
    }).detach();
}

static bool ToggleKeepAwake() {
    EnsureKeepAwakeThread();
    bool next = !g_keepAwakeActive.load();
    g_keepAwakeActive.store(next);
    if (g_keepAwakeEvent) SetEvent(g_keepAwakeEvent);
    LogLine(std::string("KeepAwake toggled -> ") + (next ? "ON" : "OFF"));
    return next;
}

static bool GetMicMutedState() {
    bool muted = false;
    HRESULT hrInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool shouldUninit = SUCCEEDED(hrInit);
    IMMDeviceEnumerator* pEnum = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                   __uuidof(IMMDeviceEnumerator), (void**)&pEnum)) && pEnum) {
        IMMDevice* pDev = nullptr;
        if (SUCCEEDED(pEnum->GetDefaultAudioEndpoint(eCapture, eCommunications, &pDev)) && pDev) {
            IAudioEndpointVolume* pVol = nullptr;
            if (SUCCEEDED(pDev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, (void**)&pVol)) && pVol) {
                BOOL bMuted = FALSE;
                if (SUCCEEDED(pVol->GetMute(&bMuted))) muted = (bMuted != FALSE);
                pVol->Release();
            }
            pDev->Release();
        }
        pEnum->Release();
    }
    if (shouldUninit) CoUninitialize();
    return muted;
}

static bool ToggleMicMute() {
    bool next = false;
    HRESULT hrInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool shouldUninit = SUCCEEDED(hrInit);
    IMMDeviceEnumerator* pEnum = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                   __uuidof(IMMDeviceEnumerator), (void**)&pEnum)) && pEnum) {
        IMMDevice* pDev = nullptr;
        if (SUCCEEDED(pEnum->GetDefaultAudioEndpoint(eCapture, eCommunications, &pDev)) && pDev) {
            IAudioEndpointVolume* pVol = nullptr;
            if (SUCCEEDED(pDev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, (void**)&pVol)) && pVol) {
                BOOL bMuted = FALSE;
                pVol->GetMute(&bMuted);
                BOOL bNext = !bMuted;
                if (SUCCEEDED(pVol->SetMute(bNext, nullptr))) {
                    next = (bNext != FALSE);
                }
                pVol->Release();
            }
            pDev->Release();
        }
        pEnum->Release();
    }
    if (shouldUninit) CoUninitialize();
    LogLine(std::string("MicMute toggled -> ") + (next ? "MUTED" : "UNMUTED"));
    return next;
}

static bool GetSystemProxyEnabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings",
                      0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD val = 0, cb = sizeof(val);
    RegQueryValueExW(hKey, L"ProxyEnable", nullptr, nullptr, (LPBYTE)&val, &cb);
    RegCloseKey(hKey);
    return val != 0;
}

static bool ToggleSystemProxy() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings",
                      0, KEY_READ | KEY_WRITE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD val = 0, cb = sizeof(val);
    RegQueryValueExW(hKey, L"ProxyEnable", nullptr, nullptr, (LPBYTE)&val, &cb);
    DWORD next = (val == 0) ? 1 : 0;
    RegSetValueExW(hKey, L"ProxyEnable", 0, REG_DWORD, (const BYTE*)&next, sizeof(next));
    RegCloseKey(hKey);

    HMODULE hWinInet = LoadLibraryW(L"wininet.dll");
    if (hWinInet) {
        using PfnInternetSetOptionW = BOOL(WINAPI*)(LPVOID, DWORD, LPVOID, DWORD);
        auto pfn = (PfnInternetSetOptionW)GetProcAddress(hWinInet, "InternetSetOptionW");
        if (pfn) {
            constexpr DWORD kInternetOptionSettingsChanged = 39;
            constexpr DWORD kInternetOptionRefresh = 37;
            pfn(nullptr, kInternetOptionSettingsChanged, nullptr, 0);
            pfn(nullptr, kInternetOptionRefresh, nullptr, 0);
        }
        FreeLibrary(hWinInet);
    }
    LogLine(std::string("SystemProxy toggled -> ") + (next ? "ON" : "OFF"));
    return next != 0;
}

enum class HookLang { En, Es, De, Fr, Ru, ZhCn, ZhTw, Ja, Ko };

static HookLang ResolveHookLang(const std::wstring& cfgLang) {
    if (!cfgLang.empty()) {
        std::wstring lo = cfgLang;
        for (auto& ch : lo) ch = (wchar_t)towlower(ch);
        if (lo.rfind(L"zh-tw", 0) == 0 || lo.rfind(L"zh-hk", 0) == 0 ||
            lo.rfind(L"zh-mo", 0) == 0 || lo.rfind(L"zh-hant", 0) == 0)
            return HookLang::ZhTw;
        if (lo.rfind(L"zh", 0) == 0) return HookLang::ZhCn;
        if (lo.rfind(L"es", 0) == 0) return HookLang::Es;
        if (lo.rfind(L"de", 0) == 0) return HookLang::De;
        if (lo.rfind(L"fr", 0) == 0) return HookLang::Fr;
        if (lo.rfind(L"ru", 0) == 0) return HookLang::Ru;
        if (lo.rfind(L"ja", 0) == 0) return HookLang::Ja;
        if (lo.rfind(L"ko", 0) == 0) return HookLang::Ko;
        return HookLang::En;
    }
    LANGID lid = GetUserDefaultUILanguage();
    WORD prim = PRIMARYLANGID(lid);
    WORD sub = SUBLANGID(lid);
    if (prim == LANG_CHINESE) {
        if (sub == SUBLANG_CHINESE_TRADITIONAL || sub == SUBLANG_CHINESE_HONGKONG || sub == SUBLANG_CHINESE_MACAU)
            return HookLang::ZhTw;
        return HookLang::ZhCn;
    }
    if (prim == LANG_SPANISH) return HookLang::Es;
    if (prim == LANG_GERMAN) return HookLang::De;
    if (prim == LANG_FRENCH) return HookLang::Fr;
    if (prim == LANG_RUSSIAN) return HookLang::Ru;
    if (prim == LANG_JAPANESE) return HookLang::Ja;
    if (prim == LANG_KOREAN) return HookLang::Ko;
    return HookLang::En;
}

static const wchar_t* GetHookEmptyFolderText(HookLang lang) {
    switch (lang) {
        case HookLang::Es:   return L"Carpeta vacía";
        case HookLang::De:   return L"Leerer Ordner";
        case HookLang::Fr:   return L"Dossier vide";
        case HookLang::Ru:   return L"Пустая папка";
        case HookLang::ZhCn: return L"空文件夹";
        case HookLang::ZhTw: return L"空資料夾";
        case HookLang::Ja:   return L"空のフォルダー";
        case HookLang::Ko:   return L"빈 폴더";
        default:             return L"Empty folder";
    }
}

static const wchar_t* GetHookOnOffText(HookLang lang, bool isOn) {
    switch (lang) {
        case HookLang::Es:   return isOn ? L"Activado" : L"Desactivado";
        case HookLang::De:   return isOn ? L"Ein" : L"Aus";
        case HookLang::Fr:   return isOn ? L"Activé" : L"Désactivé";
        case HookLang::Ru:   return isOn ? L"Вкл." : L"Выкл.";
        case HookLang::ZhCn: return isOn ? L"开" : L"关";
        case HookLang::ZhTw: return isOn ? L"開" : L"關";
        case HookLang::Ja:   return isOn ? L"オン" : L"オフ";
        case HookLang::Ko:   return isOn ? L"켬" : L"끔";
        default:             return isOn ? L"On" : L"Off";
    }
}

static bool IsStatefulBuiltinKey(const std::wstring& key) {
    return key == L"keep_awake" || key == L"mute_mic" || key == L"system_proxy";
}

static bool QueryStatefulBuiltinActive(const std::wstring& key) {
    if (key == L"keep_awake") return g_keepAwakeActive.load();
    if (key == L"mute_mic") return !GetMicMutedState();
    if (key == L"system_proxy") return GetSystemProxyEnabled();
    return false;
}

static bool ToggleStatefulBuiltin(const std::wstring& key) {
    if (key == L"keep_awake") return ToggleKeepAwake();
    if (key == L"mute_mic") return !ToggleMicMute();
    if (key == L"system_proxy") return ToggleSystemProxy();
    return false;
}

static std::wstring GetStatefulBuiltinGlyph(const std::wstring& key, bool isOn) {
    if (key == L"mute_mic") return isOn ? L"\uE720" : L"\uEC54";
    if (key == L"keep_awake") return isOn ? L"\uEA80" : L"\uE708";
    if (key == L"system_proxy") return isOn ? L"\uE774" : L"\uF384";
    return L"\uE735";
}

static std::wstring GetStatefulBuiltinLabel(const std::wstring& key, bool isOn, HookLang lang) {
    if (key == L"mute_mic") {
        switch (lang) {
            case HookLang::Es:   return isOn ? L"Micrófono permitido" : L"Micrófono bloqueado";
            case HookLang::De:   return isOn ? L"Mikrofon erlaubt" : L"Mikrofon blockiert";
            case HookLang::Fr:   return isOn ? L"Micro autorisé" : L"Micro bloqué";
            case HookLang::Ru:   return isOn ? L"Микрофон разрешён" : L"Микрофон запрещён";
            case HookLang::ZhCn: return isOn ? L"允许使用麦克风" : L"不允许使用麦克风";
            case HookLang::ZhTw: return isOn ? L"允許使用麥克風" : L"不允許使用麥克風";
            case HookLang::Ja:   return isOn ? L"マイク許可" : L"マイク禁止";
            case HookLang::Ko:   return isOn ? L"마이크 허용" : L"마이크 차단";
            default:             return isOn ? L"Microphone Allowed" : L"Microphone Blocked";
        }
    }
    if (key == L"keep_awake") {
        switch (lang) {
            case HookLang::Es:   return isOn ? L"Mantener activo: Sí" : L"Mantener activo: No";
            case HookLang::De:   return isOn ? L"Wach halten: Ein" : L"Wach halten: Aus";
            case HookLang::Fr:   return isOn ? L"Rester actif : Oui" : L"Rester actif : Non";
            case HookLang::Ru:   return isOn ? L"Не спать: Вкл." : L"Не спать: Выкл.";
            case HookLang::ZhCn: return isOn ? L"已开启保持亮屏" : L"未开启保持亮屏";
            case HookLang::ZhTw: return isOn ? L"已開啟保持亮屏" : L"未開啟保持亮屏";
            case HookLang::Ja:   return isOn ? L"スリープ防止オン" : L"スリープ防止オフ";
            case HookLang::Ko:   return isOn ? L"화면 유지 켬" : L"화면 유지 끔";
            default:             return isOn ? L"Keep Awake On" : L"Keep Awake Off";
        }
    }
    if (key == L"system_proxy") {
        switch (lang) {
            case HookLang::Es:   return isOn ? L"Proxy del sistema: Sí" : L"Proxy del sistema: No";
            case HookLang::De:   return isOn ? L"Systemproxy: Ein" : L"Systemproxy: Aus";
            case HookLang::Fr:   return isOn ? L"Proxy système : Oui" : L"Proxy système : Non";
            case HookLang::Ru:   return isOn ? L"Прокси: Вкл." : L"Прокси: Выкл.";
            case HookLang::ZhCn: return isOn ? L"已开启系统代理" : L"未开启系统代理";
            case HookLang::ZhTw: return isOn ? L"已開啟系統代理" : L"未開啟系統代理";
            case HookLang::Ja:   return isOn ? L"プロキシオン" : L"プロキシオフ";
            case HookLang::Ko:   return isOn ? L"시스템 프록시 켬" : L"시스템 프록시 끔";
            default:             return isOn ? L"System Proxy On" : L"System Proxy Off";
        }
    }
    return L"";
}

static bool IsMonitorBuiltinKey(const std::wstring& key) {
    return key == L"monitor_cpu" || key == L"monitor_gpu" || key == L"monitor_ram";
}

static std::mutex g_cpuMutex;
static std::mutex g_gpuMutex;
static ULONGLONG g_prevCpuIdle = 0, g_prevCpuKernel = 0, g_prevCpuUser = 0;
static int g_lastCpuPct = 0;
static PDH_HQUERY g_gpuQuery = nullptr;
static PDH_HCOUNTER g_gpuCounter = nullptr;
static bool g_gpuInitTried = false;
static int g_lastGpuPct = 0;
static std::vector<BYTE> g_gpuPdhBuf;

static ULONGLONG FileTimeToU64(const FILETIME& ft) {
    return ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
}

static int SampleCpuUsagePercent() {
    std::lock_guard<std::mutex> lock(g_cpuMutex);
    FILETIME idle{}, kernel{}, user{};
    if (!GetSystemTimes(&idle, &kernel, &user)) return g_lastCpuPct;
    ULONGLONG i = FileTimeToU64(idle), k = FileTimeToU64(kernel), u = FileTimeToU64(user);
    if (g_prevCpuKernel != 0 || g_prevCpuUser != 0) {
        ULONGLONG di = i - g_prevCpuIdle;
        ULONGLONG dk = k - g_prevCpuKernel;
        ULONGLONG du = u - g_prevCpuUser;
        ULONGLONG total = dk + du;
        if (total > 0) {
            int pct = (int)((total - di) * 100ULL / total);
            g_lastCpuPct = std::clamp(pct, 0, 100);
        }
    }
    g_prevCpuIdle = i; g_prevCpuKernel = k; g_prevCpuUser = u;
    return g_lastCpuPct;
}

static int SampleRamUsagePercent() {
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) return (int)ms.dwMemoryLoad;
    return 0;
}

static int SampleGpuUsagePercent() {
    std::lock_guard<std::mutex> lock(g_gpuMutex);
    if (!g_gpuInitTried) {
        g_gpuInitTried = true;
        if (PdhOpenQueryW(nullptr, 0, &g_gpuQuery) == ERROR_SUCCESS) {
            if (PdhAddEnglishCounterW(g_gpuQuery, L"\\GPU Engine(*)\\Utilization Percentage", 0, &g_gpuCounter) == ERROR_SUCCESS) {
                PdhCollectQueryData(g_gpuQuery);
            } else {
                PdhCloseQuery(g_gpuQuery);
                g_gpuQuery = nullptr;
                g_gpuCounter = nullptr;
            }
        }
    }
    if (!g_gpuQuery || !g_gpuCounter) return g_lastGpuPct;
    if (PdhCollectQueryData(g_gpuQuery) != ERROR_SUCCESS) return g_lastGpuPct;

    DWORD bufSize = (DWORD)g_gpuPdhBuf.size();
    DWORD itemCount = 0;
    PDH_STATUS st = (bufSize > 0)
        ? PdhGetFormattedCounterArrayW(g_gpuCounter, PDH_FMT_DOUBLE, &bufSize, &itemCount,
            reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(g_gpuPdhBuf.data()))
        : (PDH_STATUS)PDH_MORE_DATA;
    if (st == (PDH_STATUS)PDH_MORE_DATA) {
        if (bufSize == 0) {
            PdhGetFormattedCounterArrayW(g_gpuCounter, PDH_FMT_DOUBLE, &bufSize, &itemCount, nullptr);
        }
        if (bufSize > 0) {
            g_gpuPdhBuf.resize(bufSize);
            st = PdhGetFormattedCounterArrayW(g_gpuCounter, PDH_FMT_DOUBLE, &bufSize, &itemCount,
                reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(g_gpuPdhBuf.data()));
        }
    }
    if (st == ERROR_SUCCESS && itemCount > 0) {
        auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(g_gpuPdhBuf.data());
        double maxEngine = 0.0;
        for (DWORD k = 0; k < itemCount; ++k) {
            if (items[k].FmtValue.CStatus == ERROR_SUCCESS) {
                if (items[k].FmtValue.doubleValue > maxEngine)
                    maxEngine = items[k].FmtValue.doubleValue;
            }
        }
        g_lastGpuPct = std::clamp((int)std::lround(maxEngine), 0, 100);
    }
    return g_lastGpuPct;
}

static std::atomic<int> g_cachedCpuPct{ 0 };
static std::atomic<int> g_cachedGpuPct{ 0 };
static std::atomic<int> g_cachedRamPct{ 0 };
static std::atomic<bool> g_gpuSampling{ false };
static std::atomic<ULONGLONG> g_lastCpuRamSampleTick{ 0 };
static std::atomic<ULONGLONG> g_lastGpuSampleTick{ 0 };

static ULONGLONG MonitorSpeedToMs(const std::wstring& speed) {
    if (speed == L"slow") return 2000;
    if (speed == L"fast") return 500;
    return 1000;
}

static void TriggerAsyncCpuRamSample(ULONGLONG intervalMs) {
    ULONGLONG now = GetTickCount64();
    ULONGLONG minGap = (intervalMs > 150) ? (intervalMs - 100) : 200;
    ULONGLONG prev = g_lastCpuRamSampleTick.load(std::memory_order_relaxed);
    if (now - prev < minGap) return;
    if (!g_lastCpuRamSampleTick.compare_exchange_strong(prev, now)) return;

    g_cachedCpuPct.store(SampleCpuUsagePercent(), std::memory_order_relaxed);
    g_cachedRamPct.store(SampleRamUsagePercent(), std::memory_order_relaxed);
}

static DWORD WINAPI GpuSampleWorkItem(LPVOID) {
    try {
        g_cachedGpuPct.store(SampleGpuUsagePercent(), std::memory_order_relaxed);
    } catch (...) {}
    g_gpuSampling.store(false, std::memory_order_release);
    return 0;
}

static void TriggerAsyncGpuSample(ULONGLONG intervalMs) {
    ULONGLONG now = GetTickCount64();
    ULONGLONG minGap = (intervalMs > 150) ? (intervalMs - 100) : 200;
    if (now - g_lastGpuSampleTick.load(std::memory_order_relaxed) < minGap) return;
    if (g_gpuSampling.exchange(true, std::memory_order_acq_rel)) return;
    g_lastGpuSampleTick.store(now, std::memory_order_relaxed);
    if (!QueueUserWorkItem(GpuSampleWorkItem, nullptr, WT_EXECUTEDEFAULT)) {
        g_gpuSampling.store(false, std::memory_order_release);
    }
}

static std::wstring FormatMonitorLabel(const std::wstring& key, HookLang , ULONGLONG intervalMs = 1000) {
    if (key == L"monitor_gpu") {
        TriggerAsyncGpuSample(intervalMs);
        return L"GPU " + std::to_wstring(g_cachedGpuPct.load(std::memory_order_relaxed)) + L"%";
    }
    TriggerAsyncCpuRamSample(intervalMs);
    if (key == L"monitor_cpu") return L"CPU " + std::to_wstring(g_cachedCpuPct.load(std::memory_order_relaxed)) + L"%";
    if (key == L"monitor_ram") return L"RAM " + std::to_wstring(g_cachedRamPct.load(std::memory_order_relaxed)) + L"%";
    return L"";
}

struct MonitorLabelEntry {
    wuxc::TextBlock tb{ nullptr };
    std::wstring key;
    ULONGLONG intervalMs = 1000;
    ULONGLONG lastTick = 0;
    std::wstring lastText;
};

struct WebhookHttpResult {
    bool ok = false;
    DWORD statusCode = 0;
    std::string body;
};

static bool IsLocalOrLanHost(const std::wstring& hostIn) {
    std::wstring h = hostIn;
    for (auto& c : h) c = (wchar_t)towlower(c);
    if (h == L"localhost" || h == L"::1" || h == L"[::1]") return true;
    if (h.rfind(L"127.", 0) == 0 || h.rfind(L"10.", 0) == 0 || h.rfind(L"192.168.", 0) == 0) return true;
    if (h.rfind(L"172.", 0) == 0) {
        size_t dot = h.find(L'.', 4);
        if (dot != std::wstring::npos) {
            int oct = _wtoi(h.substr(4, dot - 4).c_str());
            if (oct >= 16 && oct <= 31) return true;
        }
    }
    if (h.size() > 6 && h.compare(h.size() - 6, 6, L".local") == 0) return true;
    return false;
}

static WebhookHttpResult ExecuteWebhookWithResponse(const std::wstring& urlStr, const std::wstring& methodIn,
                                                    const std::wstring& headersIn, const std::wstring& bodyIn,
                                                    bool readBody) {
    WebhookHttpResult res{};
    if (urlStr.empty()) {
        LogLine("Webhook skipped: empty URL");
        return res;
    }
    std::wstring method = methodIn.empty() ? L"POST" : methodIn;
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[256]{};
    wchar_t pathBuf[2048]{};
    wchar_t extraBuf[1024]{};
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = _countof(hostBuf);
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = _countof(pathBuf);
    uc.lpszExtraInfo = extraBuf;
    uc.dwExtraInfoLength = _countof(extraBuf);

    if (!WinHttpCrackUrl(urlStr.c_str(), (DWORD)urlStr.size(), 0, &uc)) {
        LogLineW(L"Webhook invalid URL: " + urlStr);
        return res;
    }
    if (uc.nScheme != INTERNET_SCHEME_HTTP && uc.nScheme != INTERNET_SCHEME_HTTPS) {
        LogLineW(L"Webhook unsupported scheme (HTTP/HTTPS only): " + urlStr);
        return res;
    }

    std::wstring fullPath = std::wstring(uc.lpszUrlPath, uc.dwUrlPathLength) +
                            std::wstring(uc.lpszExtraInfo, uc.dwExtraInfoLength);
    if (fullPath.empty()) fullPath = L"/";
    std::wstring host(uc.lpszHostName, uc.dwHostNameLength);
    bool isHttps = (uc.nScheme == INTERNET_SCHEME_HTTPS);

    DWORD accessType = IsLocalOrLanHost(host) ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY;
    HINTERNET hSession = WinHttpOpen(L"WinControlBar/1.0", accessType,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        LogLine("Webhook WinHttpOpen failed");
        return res;
    }
    WinHttpSetTimeouts(hSession, 5000, 5000, 8000, 8000);

    HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), uc.nPort, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        LogLineW(L"Webhook WinHttpConnect failed: " + host);
        return res;
    }

    DWORD reqFlags = isHttps ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, method.c_str(), fullPath.c_str(),
                                            nullptr, WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES, reqFlags);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        LogLine("Webhook WinHttpOpenRequest failed");
        return res;
    }

    bool hasContentType = false;
    std::wstringstream hs(headersIn);
    std::wstring line;
    std::wstring combinedHeaders;
    while (std::getline(hs, line)) {
        while (!line.empty() && (line.back() == L'\r' || line.back() == L' ' || line.back() == L'\t')) line.pop_back();
        size_t start = 0;
        while (start < line.size() && (line[start] == L' ' || line[start] == L'\t')) start++;
        if (start >= line.size()) continue;
        std::wstring clean = line.substr(start);
        std::wstring lower = clean;
        for (auto& ch : lower) ch = (wchar_t)towlower(ch);
        if (lower.rfind(L"content-type:", 0) == 0) hasContentType = true;
        combinedHeaders += clean + L"\r\n";
    }

    std::string bodyUtf8 = WideToUtf8(bodyIn);
    if (!bodyUtf8.empty() && !hasContentType) {
        combinedHeaders += L"Content-Type: application/json; charset=utf-8\r\n";
    }
    if (!combinedHeaders.empty()) {
        WinHttpAddRequestHeaders(hRequest, combinedHeaders.c_str(), (DWORD)combinedHeaders.size(),
                                 WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }

    LPVOID bodyPtr = bodyUtf8.empty() ? WINHTTP_NO_REQUEST_DATA : (LPVOID)bodyUtf8.data();
    DWORD bodyLen = (DWORD)bodyUtf8.size();
    BOOL ok = WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                 bodyPtr, bodyLen, bodyLen, 0);
    if (ok && WinHttpReceiveResponse(hRequest, nullptr)) {
        DWORD statusCode = 0, cbStatus = sizeof(statusCode);
        WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &cbStatus, WINHTTP_NO_HEADER_INDEX);
        res.ok = true;
        res.statusCode = statusCode;
        if (readBody) {
            constexpr size_t kMaxBody = 65536;
            DWORD avail = 0;
            while (res.body.size() < kMaxBody && WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
                DWORD toRead = (DWORD)(std::min)((size_t)avail, kMaxBody - res.body.size());
                std::string chunk(toRead, '\0');
                DWORD readBytes = 0;
                if (!WinHttpReadData(hRequest, chunk.data(), toRead, &readBytes) || readBytes == 0) break;
                res.body.append(chunk.data(), readBytes);
            }
        }
        LogLine("Webhook " + WideToUtf8(method) + " " + WideToUtf8(urlStr) + " -> HTTP " + std::to_string(statusCode));
    } else {
        LogLine("Webhook failed err=" + std::to_string(GetLastError()) + " url=" + WideToUtf8(urlStr));
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return res;
}

static void ExecuteWebhook(const std::wstring& urlStr, const std::wstring& methodIn,
                           const std::wstring& headersIn, const std::wstring& bodyIn) {
    (void)ExecuteWebhookWithResponse(urlStr, methodIn, headersIn, bodyIn, false);
}

static std::string TrimAsciiStr(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) b--;
    return s.substr(a, b - a);
}

static std::string ToLowerAsciiStr(std::string s) {
    for (auto& c : s) {
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    }
    return s;
}

static bool ExtractJsonFieldValue(const std::string& json, const std::string& dottedKey, std::string& outVal) {
    std::vector<std::string> parts;
    {
        std::stringstream ss(dottedKey);
        std::string seg;
        while (std::getline(ss, seg, '.')) {
            seg = TrimAsciiStr(seg);
            if (!seg.empty()) parts.push_back(seg);
        }
    }
    if (parts.empty()) return false;

    size_t pos = 0;
    auto skipWs = [&]() {
        while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n')) pos++;
    };
    auto readStr = [&](std::string& out) -> bool {
        skipWs();
        if (pos >= json.size() || json[pos] != '"') return false;
        pos++;
        out.clear();
        while (pos < json.size()) {
            char c = json[pos++];
            if (c == '"') return true;
            if (c == '\\' && pos < json.size()) {
                char e = json[pos++];
                if (e == '"' || e == '\\' || e == '/') out.push_back(e);
                else if (e == 'n') out.push_back('\n');
                else if (e == 'r') out.push_back('\r');
                else if (e == 't') out.push_back('\t');
                else out.push_back(e);
            } else {
                out.push_back(c);
            }
        }
        return false;
    };
    std::function<void()> skipVal = [&]() {
        skipWs();
        if (pos >= json.size()) return;
        char c = json[pos];
        if (c == '"') {
            std::string d;
            readStr(d);
        } else if (c == '{') {
            pos++;
            int depth = 1;
            while (pos < json.size() && depth > 0) {
                if (json[pos] == '"') { std::string d; readStr(d); }
                else if (json[pos] == '{') { depth++; pos++; }
                else if (json[pos] == '}') { depth--; pos++; }
                else pos++;
            }
        } else if (c == '[') {
            pos++;
            int depth = 1;
            while (pos < json.size() && depth > 0) {
                if (json[pos] == '"') { std::string d; readStr(d); }
                else if (json[pos] == '[') { depth++; pos++; }
                else if (json[pos] == ']') { depth--; pos++; }
                else pos++;
            }
        } else {
            while (pos < json.size() && json[pos] != ',' && json[pos] != '}' && json[pos] != ']' &&
                   json[pos] != ' ' && json[pos] != '\t' && json[pos] != '\r' && json[pos] != '\n') {
                pos++;
            }
        }
    };

    for (size_t depthIdx = 0; depthIdx < parts.size(); ++depthIdx) {
        skipWs();
        if (pos >= json.size() || json[pos] != '{') return false;
        pos++;
        bool found = false;
        while (pos < json.size()) {
            skipWs();
            if (pos < json.size() && json[pos] == '}') { pos++; break; }
            std::string k;
            if (!readStr(k)) return false;
            skipWs();
            if (pos >= json.size() || json[pos] != ':') return false;
            pos++;
            skipWs();
            if (k == parts[depthIdx]) {
                found = true;
                if (depthIdx + 1 == parts.size()) {
                    if (pos < json.size() && json[pos] == '"') {
                        return readStr(outVal);
                    }
                    size_t start = pos;
                    while (pos < json.size() && json[pos] != ',' && json[pos] != '}' && json[pos] != ']' &&
                           json[pos] != ' ' && json[pos] != '\t' && json[pos] != '\r' && json[pos] != '\n') {
                        pos++;
                    }
                    outVal = json.substr(start, pos - start);
                    return !outVal.empty();
                }
                break;
            } else {
                skipVal();
                skipWs();
                if (pos < json.size() && json[pos] == ',') pos++;
            }
        }
        if (!found) return false;
    }
    return false;
}

static bool EvaluateWebhookMatch(const WebhookHttpResult& res, const std::wstring& matchTypeW, const std::wstring& matchValW) {
    if (!res.ok) return false;
    std::string mtype = ToLowerAsciiStr(TrimAsciiStr(WideToUtf8(matchTypeW)));
    std::string mval = WideToUtf8(matchValW);
    std::string mvalTrim = TrimAsciiStr(mval);

    if (mtype == "status_code") {
        std::string codeStr = std::to_string(res.statusCode);
        if (mvalTrim.empty()) return res.statusCode >= 200 && res.statusCode < 300;
        return codeStr == mvalTrim;
    }
    if (mtype == "equals") {
        return TrimAsciiStr(res.body) == mvalTrim;
    }
    if (mtype == "not_contains") {
        if (mval.empty()) return false;
        return res.body.find(mval) == std::string::npos;
    }
    if (mtype == "json_field") {
        size_t eq = mval.find('=');
        std::string keyPath = TrimAsciiStr(eq == std::string::npos ? mval : mval.substr(0, eq));
        std::string actual;
        if (!ExtractJsonFieldValue(res.body, keyPath, actual)) return false;
        if (eq == std::string::npos) {
            std::string lo = ToLowerAsciiStr(TrimAsciiStr(actual));
            return lo == "true" || lo == "1" || lo == "on" || lo == "yes";
        }
        std::string expected = TrimAsciiStr(mval.substr(eq + 1));
        if (expected.size() >= 2 && expected.front() == '"' && expected.back() == '"') {
            expected = expected.substr(1, expected.size() - 2);
        }
        std::string actLo = ToLowerAsciiStr(TrimAsciiStr(actual));
        std::string expLo = ToLowerAsciiStr(expected);
        if (expLo == "true" || expLo == "false") return actLo == expLo;
        return TrimAsciiStr(actual) == expected;
    }

    if (mval.empty()) return res.statusCode >= 200 && res.statusCode < 300;
    return res.body.find(mval) != std::string::npos;
}

static std::mutex g_whStateMutex;
static std::unordered_map<std::wstring, bool> g_whToggleStates;
static std::unordered_map<std::wstring, ULONGLONG> g_whLastPollMs;
static std::unordered_set<std::wstring> g_whPollingInFlight;

static bool IsWebhookToggleAction(const CustomActionConfig& act) {
    return act.actionType == L"webhook" && !act.webhookOffUrl.empty();
}

static bool IsFolderPrimaryWebhookToggle(const CustomActionConfig& act) {
    return act.actionType == L"folder" && act.folderActionType == L"webhook" && !act.webhookOffUrl.empty();
}

static bool IsPollableWebhookSwitch(const CustomActionConfig& act) {
    return act.enabled &&
           (IsWebhookToggleAction(act) || IsFolderPrimaryWebhookToggle(act)) &&
           !act.webhookStatusUrl.empty();
}

static bool QueryWebhookToggleActive(const std::wstring& id) {
    std::lock_guard<std::mutex> lock(g_whStateMutex);
    auto it = g_whToggleStates.find(id);
    return it != g_whToggleStates.end() ? it->second : false;
}

static void SetWebhookToggleActive(const std::wstring& id, bool active) {
    std::lock_guard<std::mutex> lock(g_whStateMutex);
    g_whToggleStates[id] = active;
}

static WORD ParseKeyTokenToVk(const std::wstring& tokIn) {
    std::wstring t;
    for (wchar_t c : tokIn) {
        if (c != L' ' && c != L'\t') t.push_back((wchar_t)towupper(c));
    }
    if (t.empty()) return 0;
    if (t == L"CTRL" || t == L"CONTROL" || t == L"LCTRL") return VK_LCONTROL;
    if (t == L"RCTRL") return VK_RCONTROL;
    if (t == L"SHIFT" || t == L"LSHIFT") return VK_LSHIFT;
    if (t == L"RSHIFT") return VK_RSHIFT;
    if (t == L"ALT" || t == L"MENU" || t == L"LALT") return VK_LMENU;
    if (t == L"RALT") return VK_RMENU;
    if (t == L"WIN" || t == L"LWIN") return VK_LWIN;
    if (t == L"RWIN") return VK_RWIN;
    if (t == L"ESC" || t == L"ESCAPE") return VK_ESCAPE;
    if (t == L"TAB") return VK_TAB;
    if (t == L"ENTER" || t == L"RETURN") return VK_RETURN;
    if (t == L"SPACE") return VK_SPACE;
    if (t == L"BACKSPACE" || t == L"BACK") return VK_BACK;
    if (t == L"DELETE" || t == L"DEL") return VK_DELETE;
    if (t == L"INSERT" || t == L"INS") return VK_INSERT;
    if (t == L"HOME") return VK_HOME;
    if (t == L"END") return VK_END;
    if (t == L"PAGEUP" || t == L"PGUP") return VK_PRIOR;
    if (t == L"PAGEDOWN" || t == L"PGDN") return VK_NEXT;
    if (t == L"UP") return VK_UP;
    if (t == L"DOWN") return VK_DOWN;
    if (t == L"LEFT") return VK_LEFT;
    if (t == L"RIGHT") return VK_RIGHT;
    if (t == L"PRTSC" || t == L"PRINTSCREEN" || t == L"SNAPSHOT") return VK_SNAPSHOT;
    if (t == L"CAPSLOCK") return VK_CAPITAL;
    if (t == L"PAUSE") return VK_PAUSE;
    if (t == L"NUMLOCK") return VK_NUMLOCK;
    if (t == L"SCROLLLOCK") return VK_SCROLL;
    if (t == L"MEDIAPLAYPAUSE") return VK_MEDIA_PLAY_PAUSE;
    if (t == L"MEDIANEXT") return VK_MEDIA_NEXT_TRACK;
    if (t == L"MEDIAPREV") return VK_MEDIA_PREV_TRACK;
    if (t == L"MEDIASTOP") return VK_MEDIA_STOP;
    if (t == L"VOLUP") return VK_VOLUME_UP;
    if (t == L"VOLDOWN") return VK_VOLUME_DOWN;
    if (t == L"VOLMUTE") return VK_VOLUME_MUTE;
    if (t == L"MINUS" || t == L"-") return VK_OEM_MINUS;
    if (t == L"EQUAL" || t == L"=") return VK_OEM_PLUS;
    if (t == L"LBRACKET" || t == L"[") return VK_OEM_4;
    if (t == L"RBRACKET" || t == L"]") return VK_OEM_6;
    if (t == L"BACKSLASH" || t == L"\\") return VK_OEM_5;
    if (t == L"SEMICOLON" || t == L";") return VK_OEM_1;
    if (t == L"QUOTE" || t == L"'") return VK_OEM_7;
    if (t == L"COMMA" || t == L",") return VK_OEM_COMMA;
    if (t == L"PERIOD" || t == L".") return VK_OEM_PERIOD;
    if (t == L"SLASH" || t == L"/") return VK_OEM_2;
    if (t == L"TILDE" || t == L"`") return VK_OEM_3;
    if (t.size() == 1 && ((t[0] >= L'A' && t[0] <= L'Z') || (t[0] >= L'0' && t[0] <= L'9'))) {
        return (WORD)t[0];
    }
    if (t.size() >= 2 && t[0] == L'F') {
        int fn = _wtoi(t.c_str() + 1);
        if (fn >= 1 && fn <= 24) return (WORD)(VK_F1 + fn - 1);
    }
    if (t.rfind(L"NUM", 0) == 0 && t.size() == 4 && t[3] >= L'0' && t[3] <= L'9') {
        return (WORD)(VK_NUMPAD0 + (t[3] - L'0'));
    }
    if (t.rfind(L"VK_", 0) == 0) {
        return (WORD)wcstoul(t.c_str() + 3, nullptr, 16);
    }
    return 0;
}

static bool IsExtendedVk(WORD vk) {
    switch (vk) {
        case VK_LWIN: case VK_RWIN: case VK_RCONTROL: case VK_RMENU:
        case VK_INSERT: case VK_DELETE: case VK_HOME: case VK_END:
        case VK_PRIOR: case VK_NEXT: case VK_LEFT: case VK_RIGHT:
        case VK_UP: case VK_DOWN: case VK_SNAPSHOT: case VK_DIVIDE:
        case VK_NUMLOCK:
            return true;
        default:
            return false;
    }
}

static void ExecuteHotkeySequence(const std::wstring& combo) {
    std::vector<WORD> vks;
    std::wstringstream ss(combo);
    std::wstring tok;
    while (std::getline(ss, tok, L'+')) {
        WORD vk = ParseKeyTokenToVk(tok);
        if (vk != 0 && vks.size() < 4) vks.push_back(vk);
    }
    if (vks.empty()) {
        LogLineW(L"Hotkey skipped: empty or invalid combo '" + combo + L"'");
        return;
    }
    std::vector<INPUT> downs;
    downs.reserve(vks.size());
    for (WORD vk : vks) {
        INPUT in{};
        in.type = INPUT_KEYBOARD;
        in.ki.wVk = vk;
        in.ki.wScan = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
        if (IsExtendedVk(vk)) in.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
        downs.push_back(in);
    }
    SendInput((UINT)downs.size(), downs.data(), sizeof(INPUT));
    Sleep(35);

    std::vector<INPUT> ups;
    ups.reserve(vks.size());
    for (auto it = vks.rbegin(); it != vks.rend(); ++it) {
        WORD vk = *it;
        INPUT in{};
        in.type = INPUT_KEYBOARD;
        in.ki.wVk = vk;
        in.ki.wScan = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
        in.ki.dwFlags = KEYEVENTF_KEYUP | (IsExtendedVk(vk) ? KEYEVENTF_EXTENDEDKEY : 0);
        ups.push_back(in);
    }
    SendInput((UINT)ups.size(), ups.data(), sizeof(INPUT));
    LogLineW(L"Hotkey sent: " + combo);
}

static void SplitExecutableAndArgs(const std::wstring& input, std::wstring& outFile, std::wstring& outParams) {
    size_t start = 0;
    while (start < input.size() && (input[start] == L' ' || input[start] == L'\t')) start++;
    size_t end = input.size();
    while (end > start && (input[end - 1] == L' ' || input[end - 1] == L'\t')) end--;
    std::wstring trimmed = input.substr(start, end - start);
    if (trimmed.empty()) { outFile.clear(); outParams.clear(); return; }

    if (trimmed.front() == L'\"') {
        size_t closeQ = trimmed.find(L'\"', 1);
        if (closeQ != std::wstring::npos) {
            outFile = trimmed.substr(1, closeQ - 1);
            size_t pStart = closeQ + 1;
            while (pStart < trimmed.size() && (trimmed[pStart] == L' ' || trimmed[pStart] == L'\t')) pStart++;
            outParams = trimmed.substr(pStart);
            return;
        }
    }
    if (GetFileAttributesW(trimmed.c_str()) != INVALID_FILE_ATTRIBUTES) {
        outFile = trimmed;
        outParams.clear();
        return;
    }
    size_t sp = trimmed.find_first_of(L" \t");
    if (sp != std::wstring::npos) {
        outFile = trimmed.substr(0, sp);
        size_t pStart = sp + 1;
        while (pStart < trimmed.size() && (trimmed[pStart] == L' ' || trimmed[pStart] == L'\t')) pStart++;
        outParams = trimmed.substr(pStart);
    } else {
        outFile = trimmed;
        outParams.clear();
    }
}

static void ExecuteCustomAction(const CustomActionConfig& act) {
    std::wstring type = act.actionType;
    std::wstring target = act.target;
    std::wstring title = act.title;
    std::wstring whMethod = act.webhookMethod;
    std::wstring whHeaders = act.webhookHeaders;
    std::wstring whBody = act.webhookBody;
    bool closeFirst = act.closeBeforeExecute;
    bool runAsAdmin = act.runAsAdmin;
    LogLineW(L"Executing action '" + title + L"' type=" + type + L" target=" + target +
             L" closeFirst=" + (closeFirst ? L"YES" : L"NO") +
             L" runAsAdmin=" + (runAsAdmin ? L"YES" : L"NO"));

    std::thread([type, target, whMethod, whHeaders, whBody, closeFirst, runAsAdmin]() {
        if (closeFirst) {
            DismissControlCenter();
            Sleep(260);
        }
        const wchar_t* execVerb = runAsAdmin ? L"runas" : L"open";
        if (type == L"builtin") {
            if (target == L"screenshot") {
                if (!closeFirst) Sleep(80);
                ShellExecuteW(nullptr, L"open", L"ms-screenclip:", nullptr, nullptr, SW_SHOWNORMAL);
            } else if (target == L"screen_record") {
                if (!closeFirst) {
                    DismissControlCenter();
                    Sleep(260);
                }
                ExecuteHotkeySequence(L"Win+Shift+R");
            } else if (target == L"lock") {
                Sleep(60);
                LockWorkStation();
            } else if (target == L"screenoff") {
                Sleep(closeFirst ? 200 : 450);
                PostMessageW(HWND_BROADCAST, WM_SYSCOMMAND, SC_MONITORPOWER, (LPARAM)2);
            } else if (target == L"taskmgr" || target == L"monitor_cpu" || target == L"monitor_gpu" || target == L"monitor_ram") {
                ShellExecuteW(nullptr, execVerb, L"taskmgr.exe", nullptr, nullptr, SW_SHOWNORMAL);
            } else if (target == L"settings_display") {
                ShellExecuteW(nullptr, L"open", L"ms-settings:display", nullptr, nullptr, SW_SHOWNORMAL);
            } else if (target == L"settings_sound") {
                ShellExecuteW(nullptr, L"open", L"ms-settings:sound", nullptr, nullptr, SW_SHOWNORMAL);
            } else if (target == L"keep_awake") {
                ToggleKeepAwake();
            } else if (target == L"mute_mic") {
                ToggleMicMute();
            } else if (target == L"system_proxy") {
                ToggleSystemProxy();
            } else if (target == L"sleep") {
                Sleep(150);
                SetSuspendState(FALSE, FALSE, FALSE);
            } else if (target == L"hibernate") {
                Sleep(150);
                SetSuspendState(TRUE, FALSE, FALSE);
            } else if (target == L"restart_explorer") {
                ShellExecuteW(nullptr, L"open", L"cmd.exe", L"/c taskkill /f /im explorer.exe & start explorer.exe", nullptr, SW_HIDE);
            } else if (target == L"empty_recycle_bin") {
                SHEmptyRecycleBinW(nullptr, nullptr, SHERB_NOCONFIRMATION | SHERB_NOPROGRESSUI | SHERB_NOSOUND);
            } else if (target == L"clipboard_history") {
                if (!closeFirst) {
                    DismissControlCenter();
                    Sleep(220);
                }
                INPUT keys[4]{};
                keys[0].type = INPUT_KEYBOARD; keys[0].ki.wVk = VK_LWIN;
                keys[1].type = INPUT_KEYBOARD; keys[1].ki.wVk = 'V';
                keys[2].type = INPUT_KEYBOARD; keys[2].ki.wVk = 'V';     keys[2].ki.dwFlags = KEYEVENTF_KEYUP;
                keys[3].type = INPUT_KEYBOARD; keys[3].ki.wVk = VK_LWIN; keys[3].ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(4, keys, sizeof(INPUT));
            }
        } else if (type == L"hotkey") {
            ExecuteHotkeySequence(target);
        } else if (type == L"webhook") {
            ExecuteWebhook(target, whMethod, whHeaders, whBody);
        } else if (type == L"uri") {
            if (!target.empty()) {
                if (_wcsicmp(target.c_str(), L"ms-screenclip:?clippingMode=Fullscreen") == 0) {
                    ExecuteHotkeySequence(L"Win+PrtSc");
                } else {
                    ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                }
            }
        } else if (type == L"exe") {
            std::wstring file, params;
            SplitExecutableAndArgs(target, file, params);
            if (!file.empty()) {
                ShellExecuteW(nullptr, execVerb, file.c_str(), params.empty() ? nullptr : params.c_str(), nullptr, SW_SHOWNORMAL);
            }
        } else if (type == L"command") {
            if (!target.empty()) {
                std::wstring params = L"/c " + target;
                ShellExecuteW(nullptr, execVerb, L"cmd.exe", params.c_str(), nullptr, SW_HIDE);
            }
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
    wuxc::ControlTemplate m_cachedBareBtnTemplate{ nullptr };
    int m_origGvRow = 0, m_origGvCol = 0, m_origGvRowSpan = 1, m_origGvColSpan = 1;
    wux::Thickness m_origGvMargin{};
    wux::HorizontalAlignment m_origGvHAlign = wux::HorizontalAlignment::Stretch;
    wux::VerticalAlignment m_origGvVAlign = wux::VerticalAlignment::Stretch;

    wuxc::Canvas m_customOverlayCanvas{ nullptr };
    wuxc::Grid m_customOverlayParent{ nullptr };
    wux::FrameworkElement m_footerHost{ nullptr };
    wuxc::Grid m_footerParent{ nullptr };
    wux::FrameworkElement m_customL2Panel{ nullptr };
    wuxc::Grid m_customL2Host{ nullptr };
    std::vector<std::pair<winrt::weak_ref<wux::UIElement>, wux::Visibility>> m_hiddenL1Children;
    uint64_t m_l2AnimSeq = 0;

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
    std::vector<std::pair<wuxc::Control, int>> m_overlayTileFocusTargets;
    std::vector<int> m_overlayTileSlots;
    std::vector<int> m_nativeTileSlots;
    std::vector<std::function<void()>> m_l1StatefulRefreshers;
    std::vector<std::function<void()>> m_l2StatefulRefreshers;
    std::vector<std::function<void()>> m_footerStatefulRefreshers;
    wux::DispatcherTimer m_whPollTimer{ nullptr };
    winrt::weak_ref<wuxc::GridView> m_trackedGvKeyTarget;
    winrt::event_token m_gvKeyToken{};
    bool m_hasGvKeyToken = false;

    std::thread m_watchThread;

public:
    WinControlBarHook() { g_refCount.fetch_add(1); }
    ~WinControlBarHook() {
        {
            std::lock_guard<std::mutex> lock(g_ccHiddenMutex);
            if (g_onCcHiddenCtx == this) {
                g_onCcHidden = nullptr;
                g_onCcShown = nullptr;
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
                if (m_whPollTimer) {
                    try { m_whPollTimer.Stop(); } catch (...) {}
                    m_whPollTimer = nullptr;
                }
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
            LogLineW(L"WinControlBar.Hook v11.26300.2701.0200 attached! PID=" + std::to_wstring(GetCurrentProcessId()) +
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

                    std::thread([self]() {
                        Sleep(220);
                        if (self->m_stop.load() || self->m_myEpoch != s_activeHookEpoch.load()) return;
                        if (g_ccVisible.load(std::memory_order_relaxed)) return;
                        auto disp = self->m_dispatcher;
                        if (!disp) return;
                        try {
                            disp.RunAsync(wuc::CoreDispatcherPriority::Normal, [self]() {
                                if (g_ccVisible.load(std::memory_order_relaxed)) return;
                                self->CloseCustomFolderL2OnUI();
                                if (!g_rememberScrollPos.load()) {
                                    self->ResetScrollToTopOnUI();
                                }
                            });
                        } catch (...) {}
                    }).detach();
                };
                g_onCcShown = [](void* ctx) {
                    auto* self = static_cast<WinControlBarHook*>(ctx);
                    if (self->m_stop.load() || self->m_myEpoch != s_activeHookEpoch.load()) return;
                    auto disp = self->m_dispatcher;
                    if (!disp) return;
                    try {
                        disp.RunAsync(wuc::CoreDispatcherPriority::Normal, [self]() {
                            if (self->m_stop.load() || self->m_myEpoch != s_activeHookEpoch.load()) return;
                            self->PollAllWebhookToggles(true);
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
            if (l2Interesting && !m_customL2Panel) {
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

    void RefreshAllStatefulVisuals() {
        for (auto& fn : m_l1StatefulRefreshers) {
            try { fn(); } catch (...) {}
        }
        for (auto& fn : m_l2StatefulRefreshers) {
            try { fn(); } catch (...) {}
        }
        for (auto& fn : m_footerStatefulRefreshers) {
            try { fn(); } catch (...) {}
        }
    }

    void CheckAndApplyWebhookStatus(const CustomActionConfig& copy, wuc::CoreDispatcher const& disp, uint64_t epoch) {
        WebhookHttpResult res = ExecuteWebhookWithResponse(
            copy.webhookStatusUrl,
            copy.webhookStatusMethod.empty() ? L"GET" : copy.webhookStatusMethod,
            copy.webhookStatusHeaders,
            copy.webhookStatusBody,
            true);
        if (!res.ok) return;
        bool nextOn = EvaluateWebhookMatch(res, copy.webhookMatchType, copy.webhookMatchValue);
        bool changed = false;
        {
            std::lock_guard<std::mutex> lock(g_whStateMutex);
            g_whLastPollMs[copy.id] = GetTickCount64();
            auto it = g_whToggleStates.find(copy.id);
            if (it == g_whToggleStates.end() || it->second != nextOn) {
                g_whToggleStates[copy.id] = nextOn;
                changed = true;
            }
        }
        if (changed && disp && !m_stop.load() && epoch == s_activeHookEpoch.load()) {
            try {
                disp.RunAsync(wuc::CoreDispatcherPriority::Normal, [this, epoch]() {
                    if (m_stop.load() || epoch != s_activeHookEpoch.load()) return;
                    RefreshAllStatefulVisuals();
                });
            } catch (...) {}
        }
    }

    void PollSingleWebhookStatusAsync(const CustomActionConfig& act) {
        if (act.webhookStatusUrl.empty() || act.id.empty()) return;
        {
            std::lock_guard<std::mutex> lock(g_whStateMutex);
            if (g_whPollingInFlight.count(act.id)) return;
            g_whPollingInFlight.insert(act.id);
            g_whLastPollMs[act.id] = GetTickCount64();
        }
        auto disp = m_dispatcher;
        uint64_t epoch = m_myEpoch;
        CustomActionConfig copy = act;
        std::thread([this, copy, disp, epoch]() {
            CheckAndApplyWebhookStatus(copy, disp, epoch);
            std::lock_guard<std::mutex> lock(g_whStateMutex);
            g_whPollingInFlight.erase(copy.id);
        }).detach();
    }

    void PollAllWebhookToggles(bool forceOnOpen) {
        if (m_stop.load() || !g_ccVisible.load(std::memory_order_relaxed)) return;
        ULONGLONG now = GetTickCount64();
        for (const auto& act : m_config.customActions) {
            if (!IsPollableWebhookSwitch(act)) continue;

            ULONGLONG last = 0;
            {
                std::lock_guard<std::mutex> lock(g_whStateMutex);
                auto it = g_whLastPollMs.find(act.id);
                if (it != g_whLastPollMs.end()) last = it->second;
            }
            if (forceOnOpen) {
                if (last != 0 && (now - last) < 500ULL) continue;
                PollSingleWebhookStatusAsync(act);
            } else if (act.webhookPollIntervalSec > 0) {
                ULONGLONG intervalMs = (ULONGLONG)act.webhookPollIntervalSec * 1000ULL;
                if (last == 0 || (now - last) >= intervalMs) {
                    PollSingleWebhookStatusAsync(act);
                }
            }
        }
    }

    void EnsureWebhookPollTimerOnUI() {
        bool hasAnyStatus = false;
        bool hasPeriodic = false;
        for (const auto& act : m_config.customActions) {
            if (!IsPollableWebhookSwitch(act)) continue;
            hasAnyStatus = true;
            if (act.webhookPollIntervalSec > 0) hasPeriodic = true;
        }
        if (!hasPeriodic && m_whPollTimer) {
            try { m_whPollTimer.Stop(); } catch (...) {}
            m_whPollTimer = nullptr;
        }
        if (hasPeriodic && !m_whPollTimer) {
            m_whPollTimer = wux::DispatcherTimer();
            m_whPollTimer.Interval(std::chrono::milliseconds(1000));
            m_whPollTimer.Tick([this](wf::IInspectable const&, wf::IInspectable const&) {
                if (m_stop.load() || !g_ccVisible.load(std::memory_order_relaxed)) return;
                PollAllWebhookToggles(false);
            });
            m_whPollTimer.Start();
        }
        if (hasAnyStatus && g_ccVisible.load(std::memory_order_relaxed)) {
            PollAllWebhookToggles(true);
        }
    }

    bool ToggleWebhookAction(const CustomActionConfig& act) {
        bool nextOn = !QueryWebhookToggleActive(act.id);
        SetWebhookToggleActive(act.id, nextOn);

        std::wstring url = nextOn ? act.target : act.webhookOffUrl;
        std::wstring method = nextOn ? act.webhookMethod : act.webhookOffMethod;
        std::wstring headers = nextOn ? act.webhookHeaders : act.webhookOffHeaders;
        std::wstring body = nextOn ? act.webhookBody : act.webhookOffBody;
        CustomActionConfig copy = act;
        auto disp = m_dispatcher;
        uint64_t epoch = m_myEpoch;

        std::thread([this, url, method, headers, body, copy, disp, epoch]() {
            (void)ExecuteWebhookWithResponse(url, method, headers, body, false);
            if (!copy.webhookStatusUrl.empty() && !m_stop.load() && epoch == s_activeHookEpoch.load()) {
                Sleep(300);
                if (!m_stop.load() && epoch == s_activeHookEpoch.load()) {
                    CheckAndApplyWebhookStatus(copy, disp, epoch);
                }
            }
        }).detach();
        return nextOn;
    }

    static bool IsSystemAnimationsEnabled() {
        try {
            thread_local winrt::Windows::UI::ViewManagement::UISettings uiSettings{ nullptr };
            if (!uiSettings) uiSettings = winrt::Windows::UI::ViewManagement::UISettings();
            return uiSettings.AnimationsEnabled();
        } catch (...) {
            return false;
        }
    }

    static void ResetCompositionVisual(wux::UIElement const& ui) {
        try {
            auto vis = winrt::Windows::UI::Xaml::Hosting::ElementCompositionPreview::GetElementVisual(ui);
            vis.StopAnimation(L"Translation");
            vis.StopAnimation(L"Opacity");
            vis.Properties().InsertVector3(L"Translation", { 0.0f, 0.0f, 0.0f });
            vis.Opacity(1.0f);
        } catch (...) {}
    }

    static winrt::Windows::UI::Composition::CompositionAnimationGroup MakeNativeL2TransitionGroup(
        winrt::Windows::UI::Composition::Compositor const& compositor,
        float fromX, float toX, float fromOpacity, float toOpacity)
    {
        using namespace winrt::Windows::UI::Composition;
        using namespace winrt::Windows::Foundation::Numerics;

        auto group = compositor.CreateAnimationGroup();

        auto easing = compositor.CreateCubicBezierEasingFunction(float2(0.0f, 0.0f), float2(0.0f, 1.0f));
        auto transAnim = compositor.CreateVector3KeyFrameAnimation();
        transAnim.InsertKeyFrame(0.0f, float3(fromX, 0.0f, 0.0f));
        transAnim.InsertKeyFrame(1.0f, float3(toX, 0.0f, 0.0f), easing);
        transAnim.Duration(std::chrono::milliseconds(333));
        transAnim.Target(L"Translation");
        group.Add(transAnim);

        auto opAnim = compositor.CreateScalarKeyFrameAnimation();
        opAnim.InsertKeyFrame(0.0f, fromOpacity);
        opAnim.InsertKeyFrame(1.0f, toOpacity);
        opAnim.Duration(std::chrono::milliseconds(83));
        opAnim.Target(L"Opacity");
        group.Add(opAnim);

        return group;
    }

    void CloseCustomFolderL2OnUI(bool animate = false) {
        uint64_t seq = ++m_l2AnimSeq;
        auto oldL2 = m_customL2Panel;
        auto host = m_customL2Host;
        auto hiddenCopy = m_hiddenL1Children;

        m_hiddenL1Children.clear();
        m_l2StatefulRefreshers.clear();
        m_customL2Panel = nullptr;
        m_customL2Host = nullptr;

        bool doAnim = animate && oldL2 && host && IsSystemAnimationsEnabled();
        if (!doAnim) {
            try {
                if (oldL2 && host) {
                    uint32_t idx = 0;
                    if (host.Children().IndexOf(oldL2, idx)) {
                        host.Children().RemoveAt(idx);
                    }
                }
                for (auto& pair : hiddenCopy) {
                    if (auto ui = pair.first.get()) {
                        ResetCompositionVisual(ui);
                        ui.Opacity(1.0);
                        ui.Visibility(pair.second);
                    }
                }
            } catch (...) {}
            RefreshAllStatefulVisuals();
            return;
        }

        try {
            using namespace winrt::Windows::UI::Composition;
            using namespace winrt::Windows::UI::Xaml::Hosting;

            oldL2.IsHitTestVisible(false);
            auto hostVis = ElementCompositionPreview::GetElementVisual(host);
            auto compositor = hostVis.Compositor();
            hostVis.Clip(compositor.CreateInsetClip());

            auto outGroup = MakeNativeL2TransitionGroup(compositor, 0.0f, -20.0f, 1.0f, 0.0f);
            auto inGroup = MakeNativeL2TransitionGroup(compositor, 20.0f, 0.0f, 0.0f, 1.0f);

            auto batch = compositor.CreateScopedBatch(CompositionBatchTypes::Animation);

            ElementCompositionPreview::SetIsTranslationEnabled(oldL2, true);
            auto l2Vis = ElementCompositionPreview::GetElementVisual(oldL2);
            l2Vis.StartAnimationGroup(outGroup);

            for (auto& pair : hiddenCopy) {
                if (auto ui = pair.first.get()) {
                    ui.Visibility(pair.second);
                    if (pair.second == wux::Visibility::Visible) {
                        ElementCompositionPreview::SetIsTranslationEnabled(ui, true);
                        auto uiVis = ElementCompositionPreview::GetElementVisual(ui);
                        uiVis.Properties().InsertVector3(L"Translation", { 20.0f, 0.0f, 0.0f });
                        uiVis.Opacity(0.0f);
                        uiVis.StartAnimationGroup(inGroup);
                    } else {
                        ResetCompositionVisual(ui);
                    }
                }
            }

            batch.End();
            batch.Completed([this, seq, oldL2, host, hiddenCopy](wf::IInspectable const&, CompositionBatchCompletedEventArgs const&) {
                try {
                    if (oldL2 && host) {
                        uint32_t idx = 0;
                        if (host.Children().IndexOf(oldL2, idx)) {
                            host.Children().RemoveAt(idx);
                        }
                    }
                    if (m_l2AnimSeq != seq) return;
                    for (auto& pair : hiddenCopy) {
                        if (auto ui = pair.first.get()) {
                            ResetCompositionVisual(ui);
                        }
                    }
                    RefreshAllStatefulVisuals();
                } catch (...) {}
            });
            return;
        } catch (...) {
            try {
                if (oldL2 && host) {
                    uint32_t idx = 0;
                    if (host.Children().IndexOf(oldL2, idx)) host.Children().RemoveAt(idx);
                }
                for (auto& pair : hiddenCopy) {
                    if (auto ui = pair.first.get()) {
                        ResetCompositionVisual(ui);
                        ui.Opacity(1.0);
                        ui.Visibility(pair.second);
                    }
                }
            } catch (...) {}
        }
        RefreshAllStatefulVisuals();
        (void)seq;
    }

    void OpenCustomFolderL2OnUI(const CustomActionConfig& folder) {
        CloseCustomFolderL2OnUI();

        auto l1Node = FindNamedElement(L"L1Grid");
        auto l1 = l1Node ? l1Node.try_as<wuxc::Grid>() : nullptr;
        if (!l1) {
            LogLine("OpenCustomFolderL2OnUI: L1Grid not found");
            return;
        }
        RemoveNamedChildrenFromGrid(l1, L"WinControlBar_CustomL2Panel");

        wuxm::FontFamily uiFont(L"Segoe UI Variable Text, Microsoft YaHei UI, Segoe UI");
        wuxm::SolidColorBrush transparentBrush(winrt::Windows::UI::Colors::Transparent());

        auto rootBorderNode = FindNamedElement(L"RootGridBorder");
        auto rootBorderWeak = rootBorderNode ? winrt::make_weak(rootBorderNode.try_as<wuxc::Border>()) : winrt::weak_ref<wuxc::Border>{ nullptr };
        auto tryLookupBrush = [](const wchar_t* key) -> wuxm::Brush {
            try {
                auto res = wux::Application::Current().Resources();
                auto k = winrt::box_value(key);
                if (res.HasKey(k)) {
                    if (auto b = res.Lookup(k).try_as<wuxm::Brush>()) return b;
                }
            } catch (...) {}
            return nullptr;
        };

        auto makeL2Colors = [rootBorderWeak, tryLookupBrush, transparentBrush](wux::ElementTheme theme) {
            bool isLight = (theme == wux::ElementTheme::Light);
            struct C {
                wuxm::Brush fg{ nullptr };
                wuxm::Brush subFg{ nullptr };
                wuxm::Brush div{ nullptr };
                wuxm::Brush bodyBg{ nullptr };
                wuxm::Brush footBg{ nullptr };
            } c;

            c.fg = tryLookupBrush(L"TextFillColorPrimaryBrush");
            if (!c.fg) {
                c.fg = wuxm::SolidColorBrush(isLight
                    ? winrt::Windows::UI::ColorHelper::FromArgb(0xE4, 0x00, 0x00, 0x00)
                    : winrt::Windows::UI::ColorHelper::FromArgb(0xFF, 0xFF, 0xFF, 0xFF));
            }
            c.subFg = tryLookupBrush(L"TextFillColorSecondaryBrush");
            if (!c.subFg) {
                c.subFg = wuxm::SolidColorBrush(isLight
                    ? winrt::Windows::UI::ColorHelper::FromArgb(0x9E, 0x00, 0x00, 0x00)
                    : winrt::Windows::UI::ColorHelper::FromArgb(0xC5, 0xFF, 0xFF, 0xFF));
            }
            if (auto rb = rootBorderWeak.get()) {
                try { c.bodyBg = rb.Background(); } catch (...) {}
            }
            if (!c.bodyBg) c.bodyBg = tryLookupBrush(L"ControlCenterOverlayBrush");
            if (!c.bodyBg) c.bodyBg = tryLookupBrush(L"LayerOnAcrylicFillColorDefaultBrush");
            if (!c.bodyBg) {
                c.bodyBg = wuxm::SolidColorBrush(isLight
                    ? winrt::Windows::UI::ColorHelper::FromArgb(0x40, 0xFF, 0xFF, 0xFF)
                    : winrt::Windows::UI::ColorHelper::FromArgb(0x0A, 0xFF, 0xFF, 0xFF));
            }
            c.div = tryLookupBrush(L"HorizontalRuleBrush");
            if (!c.div) c.div = tryLookupBrush(L"CardStrokeColorDefaultBrush");
            if (!c.div) {
                c.div = wuxm::SolidColorBrush(isLight
                    ? winrt::Windows::UI::ColorHelper::FromArgb(0x0F, 0x00, 0x00, 0x00)
                    : winrt::Windows::UI::ColorHelper::FromArgb(0x19, 0x00, 0x00, 0x00));
            }
            c.footBg = tryLookupBrush(L"L2FooterBackground");
            if (!c.footBg) c.footBg = transparentBrush;
            return c;
        };

        auto cols = makeL2Colors(l1.ActualTheme());
        double targetL2Height = (std::max)(360.0, l1.ActualHeight());

        wuxc::Grid panel;
        panel.Name(L"WinControlBar_CustomL2Panel");
        panel.HorizontalAlignment(wux::HorizontalAlignment::Stretch);
        panel.VerticalAlignment(wux::VerticalAlignment::Stretch);
        panel.Height(targetL2Height);

        wuxc::RowDefinition rHead, rBody, rFoot;
        rHead.Height(wux::GridLengthHelper::Auto());
        rBody.Height(wux::GridLengthHelper::FromValueAndType(1.0, wux::GridUnitType::Star));
        rFoot.Height(wux::GridLengthHelper::Auto());
        panel.RowDefinitions().Append(rHead);
        panel.RowDefinitions().Append(rBody);
        panel.RowDefinitions().Append(rFoot);

        wuxc::Grid header;
        header.Padding(wux::ThicknessHelper::FromLengths(4, 4, 16, 4));
        header.ColumnSpacing(4);
        wuxc::ColumnDefinition cBack, cTitle;
        cBack.Width(wux::GridLengthHelper::Auto());
        cTitle.Width(wux::GridLengthHelper::FromValueAndType(1.0, wux::GridUnitType::Star));
        header.ColumnDefinitions().Append(cBack);
        header.ColumnDefinitions().Append(cTitle);

        wuxc::Button backBtn;
        backBtn.Width(40);
        backBtn.Height(40);
        backBtn.Padding(wux::ThicknessHelper::FromUniformLength(0));
        backBtn.Background(transparentBrush);
        backBtn.BorderThickness(wux::ThicknessHelper::FromUniformLength(0));
        backBtn.CornerRadius(wux::CornerRadiusHelper::FromUniformRadius(4));
        backBtn.UseSystemFocusVisuals(true);
        wuxc::FontIcon backIcon;
        backIcon.FontFamily(wuxm::FontFamily(L"Segoe Fluent Icons"));
        backIcon.Glyph(L"\uE72B");
        backIcon.FontSize(14);
        backIcon.Foreground(cols.fg);
        backBtn.Content(backIcon);
        backBtn.Click([this](wf::IInspectable const&, wux::RoutedEventArgs const&) {
            CloseCustomFolderL2OnUI(true);
        });
        wuxc::Grid::SetColumn(backBtn, 0);

        wuxc::TextBlock titleTb;
        titleTb.FontFamily(uiFont);
        titleTb.Text(folder.title);
        titleTb.FontSize(14);
        titleTb.FontWeight(winrt::Windows::UI::Text::FontWeights::Normal());
        titleTb.Foreground(cols.fg);
        titleTb.VerticalAlignment(wux::VerticalAlignment::Center);
        titleTb.TextTrimming(wux::TextTrimming::CharacterEllipsis);
        wuxc::Grid::SetColumn(titleTb, 1);

        header.Children().Append(backBtn);
        header.Children().Append(titleTb);
        wuxc::Grid::SetRow(header, 0);

        wuxc::ScrollViewer sv;
        sv.VerticalScrollBarVisibility(wuxc::ScrollBarVisibility::Auto);
        sv.HorizontalScrollBarVisibility(wuxc::ScrollBarVisibility::Disabled);

        wuxc::StackPanel itemsPanel;
        itemsPanel.Spacing(2);
        itemsPanel.Padding(wux::ThicknessHelper::FromLengths(4, 0, 4, 12));

        std::vector<CustomActionConfig> children;
        for (const auto& act : m_config.customActions) {
            if (!act.enabled) continue;
            if (act.actionType == L"folder") continue;
            if (act.folderId == folder.id) children.push_back(act);
        }

        HookLang lang = ResolveHookLang(m_config.language);
        auto l2MonitorLabels = std::make_shared<std::vector<MonitorLabelEntry>>();

        struct L2RowBrushes {
            wuxm::SolidColorBrush hover{ nullptr };
            wuxm::SolidColorBrush press{ nullptr };
        };
        auto makeL2RowBrushes = [](wux::ElementTheme theme) -> L2RowBrushes {
            L2RowBrushes b;
            bool isLight = (theme == wux::ElementTheme::Light);
            b.hover = wuxm::SolidColorBrush(isLight
                ? winrt::Windows::UI::ColorHelper::FromArgb(0x0A, 0x00, 0x00, 0x00)
                : winrt::Windows::UI::ColorHelper::FromArgb(0x0F, 0xFF, 0xFF, 0xFF));
            b.press = wuxm::SolidColorBrush(isLight
                ? winrt::Windows::UI::ColorHelper::FromArgb(0x06, 0x00, 0x00, 0x00)
                : winrt::Windows::UI::ColorHelper::FromArgb(0x09, 0xFF, 0xFF, 0xFF));
            return b;
        };
        auto rowBrushes = std::make_shared<L2RowBrushes>(makeL2RowBrushes(l1.ActualTheme()));
        if (!m_cachedBareBtnTemplate) {
            try {
                m_cachedBareBtnTemplate = wux::Markup::XamlReader::Load(
                    LR"(<ControlTemplate xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation" TargetType="Button"><ContentPresenter /></ControlTemplate>)")
                    .try_as<wuxc::ControlTemplate>();
            } catch (...) {}
        }
        auto bareRowBtnTemplate = m_cachedBareBtnTemplate;

        if (children.empty()) {
            wuxc::TextBlock emptyTb;
            emptyTb.FontFamily(uiFont);
            emptyTb.Text(GetHookEmptyFolderText(lang));
            emptyTb.FontSize(13);
            emptyTb.Foreground(cols.subFg);
            emptyTb.Margin(wux::ThicknessHelper::FromLengths(12, 12, 12, 12));
            itemsPanel.Children().Append(emptyTb);
        } else {
            for (const auto& child : children) {
                bool isBuiltinStateful = (child.actionType == L"builtin" && IsStatefulBuiltinKey(child.target));
                bool isWhToggle = IsWebhookToggleAction(child);
                bool isStateful = isBuiltinStateful || isWhToggle;
                bool isMonitor = (child.actionType == L"builtin" && IsMonitorBuiltinKey(child.target));

                if (isStateful) {

                    bool isOn = isBuiltinStateful ? QueryStatefulBuiltinActive(child.target)
                                                  : QueryWebhookToggleActive(child.id);
                    wuxc::Grid rowGrid;
                    rowGrid.Height(46);
                    rowGrid.Padding(wux::ThicknessHelper::FromLengths(16, 0, 16, 0));
                    rowGrid.HorizontalAlignment(wux::HorizontalAlignment::Stretch);
                    rowGrid.VerticalAlignment(wux::VerticalAlignment::Center);
                    wuxc::ColumnDefinition cIcon, cText, cRight;
                    cIcon.Width(wux::GridLengthHelper::Auto());
                    cText.Width(wux::GridLengthHelper::FromValueAndType(1.0, wux::GridUnitType::Star));
                    cRight.Width(wux::GridLengthHelper::Auto());
                    rowGrid.ColumnDefinitions().Append(cIcon);
                    rowGrid.ColumnDefinitions().Append(cText);
                    rowGrid.ColumnDefinitions().Append(cRight);

                    wux::UIElement iconEl{ nullptr };
                    wuxc::FontIcon builtinIconFi{ nullptr };
                    if (isBuiltinStateful) {
                        builtinIconFi = wuxc::FontIcon();
                        builtinIconFi.FontFamily(wuxm::FontFamily(L"Segoe Fluent Icons"));
                        builtinIconFi.Glyph(GetStatefulBuiltinGlyph(child.target, isOn));
                        builtinIconFi.FontSize(16);
                        builtinIconFi.VerticalAlignment(wux::VerticalAlignment::Center);
                        builtinIconFi.Margin(wux::ThicknessHelper::FromLengths(0, 0, 16, 0));
                        wuxc::Grid::SetColumn(builtinIconFi, 0);
                        iconEl = builtinIconFi;
                    } else {
                        iconEl = CreateCustomIconVisual(child, rowGrid, 16.0, nullptr);
                        if (auto fe = iconEl.try_as<wux::FrameworkElement>()) {
                            fe.VerticalAlignment(wux::VerticalAlignment::Center);
                            fe.Margin(wux::ThicknessHelper::FromLengths(0, 0, 16, 0));
                            wuxc::Grid::SetColumn(fe, 0);
                        }
                    }

                    wuxc::TextBlock nameTb;
                    nameTb.FontFamily(uiFont);
                    nameTb.Text(isBuiltinStateful ? GetStatefulBuiltinLabel(child.target, isOn, lang) : child.title);
                    nameTb.FontSize(14);
                    nameTb.VerticalAlignment(wux::VerticalAlignment::Center);
                    nameTb.TextTrimming(wux::TextTrimming::CharacterEllipsis);
                    wuxc::Grid::SetColumn(nameTb, 1);

                    wuxc::StackPanel rightBox;
                    rightBox.Orientation(wuxc::Orientation::Horizontal);
                    rightBox.Spacing(10);
                    rightBox.VerticalAlignment(wux::VerticalAlignment::Center);
                    wuxc::Grid::SetColumn(rightBox, 2);

                    wuxc::TextBlock stateTb;
                    stateTb.FontFamily(uiFont);
                    stateTb.Text(GetHookOnOffText(lang, isOn));
                    stateTb.FontSize(14);
                    stateTb.VerticalAlignment(wux::VerticalAlignment::Center);

                    wuxc::ToggleSwitch sw;
                    sw.IsOn(isOn);
                    sw.OnContent(winrt::box_value(L""));
                    sw.OffContent(winrt::box_value(L""));
                    sw.MinWidth(0);
                    sw.Margin(wux::ThicknessHelper::FromLengths(0, 0, -8, 0));
                    sw.VerticalAlignment(wux::VerticalAlignment::Center);
                    wuxa::AutomationProperties::SetName(sw, nameTb.Text());

                    auto syncing = std::make_shared<bool>(false);
                    if (isBuiltinStateful) {
                        sw.Toggled([this, child, builtinIconFi, nameTb, stateTb, sw, syncing, lang](wf::IInspectable const&, wux::RoutedEventArgs const&) {
                            if (*syncing) return;
                            *syncing = true;
                            bool nextOn = ToggleStatefulBuiltin(child.target);
                            builtinIconFi.Glyph(GetStatefulBuiltinGlyph(child.target, nextOn));
                            nameTb.Text(GetStatefulBuiltinLabel(child.target, nextOn, lang));
                            stateTb.Text(GetHookOnOffText(lang, nextOn));
                            sw.IsOn(nextOn);
                            *syncing = false;
                            RefreshAllStatefulVisuals();
                        });
                        std::wstring key = child.target;
                        m_l2StatefulRefreshers.push_back([key, builtinIconFi, nameTb, stateTb, sw, syncing, lang]() {
                            if (*syncing) return;
                            *syncing = true;
                            bool cur = QueryStatefulBuiltinActive(key);
                            builtinIconFi.Glyph(GetStatefulBuiltinGlyph(key, cur));
                            nameTb.Text(GetStatefulBuiltinLabel(key, cur, lang));
                            stateTb.Text(GetHookOnOffText(lang, cur));
                            sw.IsOn(cur);
                            *syncing = false;
                        });
                    } else {
                        sw.Toggled([this, child, stateTb, sw, syncing, lang](wf::IInspectable const&, wux::RoutedEventArgs const&) {
                            if (*syncing) return;
                            *syncing = true;
                            bool nextOn = ToggleWebhookAction(child);
                            stateTb.Text(GetHookOnOffText(lang, nextOn));
                            sw.IsOn(nextOn);
                            *syncing = false;
                            RefreshAllStatefulVisuals();
                        });
                        std::wstring id = child.id;
                        m_l2StatefulRefreshers.push_back([id, stateTb, sw, syncing, lang]() {
                            if (*syncing) return;
                            *syncing = true;
                            bool cur = QueryWebhookToggleActive(id);
                            stateTb.Text(GetHookOnOffText(lang, cur));
                            sw.IsOn(cur);
                            *syncing = false;
                        });
                    }

                    rightBox.Children().Append(stateTb);
                    rightBox.Children().Append(sw);

                    rowGrid.Children().Append(iconEl);
                    rowGrid.Children().Append(nameTb);
                    rowGrid.Children().Append(rightBox);
                    itemsPanel.Children().Append(rowGrid);
                } else {
                    wuxc::Border rowSurface;
                    rowSurface.Height(46);
                    rowSurface.Padding(wux::ThicknessHelper::FromLengths(16, 0, 16, 0));
                    rowSurface.CornerRadius(wux::CornerRadiusHelper::FromUniformRadius(4));
                    rowSurface.Background(transparentBrush);

                    wuxc::Grid rowGrid;
                    rowGrid.HorizontalAlignment(wux::HorizontalAlignment::Stretch);
                    rowGrid.VerticalAlignment(wux::VerticalAlignment::Center);
                    wuxc::ColumnDefinition cIcon, cText;
                    cIcon.Width(wux::GridLengthHelper::Auto());
                    cText.Width(wux::GridLengthHelper::FromValueAndType(1.0, wux::GridUnitType::Star));
                    rowGrid.ColumnDefinitions().Append(cIcon);
                    rowGrid.ColumnDefinitions().Append(cText);

                    auto iconEl = CreateCustomIconVisual(child, rowSurface, 16.0, nullptr);
                    if (auto fe = iconEl.try_as<wux::FrameworkElement>()) {
                        fe.VerticalAlignment(wux::VerticalAlignment::Center);
                        fe.Margin(wux::ThicknessHelper::FromLengths(0, 0, 16, 0));
                        wuxc::Grid::SetColumn(fe, 0);
                    }

                    wuxc::TextBlock nameTb;
                    nameTb.FontFamily(uiFont);
                    ULONGLONG monMs = MonitorSpeedToMs(child.monitorSpeed);
                    nameTb.Text(isMonitor ? FormatMonitorLabel(child.target, lang, monMs) : child.title);
                    nameTb.FontSize(14);
                    nameTb.VerticalAlignment(wux::VerticalAlignment::Center);
                    nameTb.TextTrimming(wux::TextTrimming::CharacterEllipsis);
                    wuxc::Grid::SetColumn(nameTb, 1);

                    if (isMonitor) l2MonitorLabels->push_back({ nameTb, child.target, monMs, GetTickCount64() });

                    rowGrid.Children().Append(iconEl);
                    rowGrid.Children().Append(nameTb);
                    rowSurface.Child(rowGrid);

                    wuxc::Button rowBtn;
                    if (bareRowBtnTemplate) rowBtn.Template(bareRowBtnTemplate);
                    rowBtn.HorizontalAlignment(wux::HorizontalAlignment::Stretch);
                    rowBtn.HorizontalContentAlignment(wux::HorizontalAlignment::Stretch);
                    rowBtn.Padding(wux::ThicknessHelper::FromUniformLength(0));
                    rowBtn.Background(transparentBrush);
                    rowBtn.BorderThickness(wux::ThicknessHelper::FromUniformLength(0));
                    rowBtn.CornerRadius(wux::CornerRadiusHelper::FromUniformRadius(4));
                    rowBtn.UseSystemFocusVisuals(true);
                    wuxa::AutomationProperties::SetName(rowBtn, nameTb.Text());

                    rowBtn.PointerEntered([rowSurface, rowBrushes](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
                        rowSurface.Background(rowBrushes->hover);
                    });
                    rowBtn.PointerExited([rowSurface, transparentBrush](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
                        rowSurface.Background(transparentBrush);
                    });
                    rowBtn.PointerCanceled([rowSurface, transparentBrush](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
                        rowSurface.Background(transparentBrush);
                    });
                    rowBtn.PointerCaptureLost([rowSurface, transparentBrush](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
                        rowSurface.Background(transparentBrush);
                    });
                    rowBtn.AddHandler(wux::UIElement::PointerPressedEvent(),
                        winrt::box_value(wux::Input::PointerEventHandler(
                            [rowSurface, rowBrushes](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
                                rowSurface.Background(rowBrushes->press);
                            })),
                        true);
                    rowBtn.AddHandler(wux::UIElement::PointerReleasedEvent(),
                        winrt::box_value(wux::Input::PointerEventHandler(
                            [rowSurface, transparentBrush](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
                                rowSurface.Background(transparentBrush);
                            })),
                        true);

                    rowBtn.Click([this, child](wf::IInspectable const&, wux::RoutedEventArgs const&) {
                        ExecuteCustomAction(child);
                    });

                    rowBtn.Content(rowSurface);
                    itemsPanel.Children().Append(rowBtn);
                }
            }
        }

        wuxc::Border l2FooterBorder;
        l2FooterBorder.Height(48);
        l2FooterBorder.Background(cols.footBg);
        l2FooterBorder.BorderBrush(cols.div);
        l2FooterBorder.BorderThickness(wux::ThicknessHelper::FromLengths(0, 1, 0, 0));

        wuxc::Grid l2FooterGrid;
        l2FooterGrid.Padding(wux::ThicknessHelper::FromLengths(8, 0, 8, 0));
        wuxc::ColumnDefinition fcLeft, fcRight;
        fcLeft.Width(wux::GridLengthHelper::FromValueAndType(1.0, wux::GridUnitType::Star));
        fcRight.Width(wux::GridLengthHelper::Auto());
        l2FooterGrid.ColumnDefinitions().Append(fcLeft);
        l2FooterGrid.ColumnDefinitions().Append(fcRight);

        wuxc::TextBlock l2FooterActionTb{ nullptr };
        if (!folder.folderActionType.empty()) {
            bool footStateful = (folder.folderActionType == L"builtin" && IsStatefulBuiltinKey(folder.target));
            bool footWhToggle = IsFolderPrimaryWebhookToggle(folder);
            bool footMonitor = (folder.folderActionType == L"builtin" && IsMonitorBuiltinKey(folder.target));

            wuxc::Border footActSurf;
            footActSurf.Height(36);
            footActSurf.Padding(wux::ThicknessHelper::FromLengths(10, 0, 10, 0));
            footActSurf.CornerRadius(wux::CornerRadiusHelper::FromUniformRadius(4));
            footActSurf.Background(transparentBrush);

            l2FooterActionTb = wuxc::TextBlock();
            l2FooterActionTb.FontFamily(uiFont);
            l2FooterActionTb.FontSize(12);
            l2FooterActionTb.Foreground(cols.subFg);
            l2FooterActionTb.VerticalAlignment(wux::VerticalAlignment::Center);
            l2FooterActionTb.TextTrimming(wux::TextTrimming::CharacterEllipsis);

            std::wstring footBaseTitle = !folder.folderActionTitle.empty() ? folder.folderActionTitle : folder.title;
            if (footStateful) {
                bool curOn = QueryStatefulBuiltinActive(folder.target);
                l2FooterActionTb.Text(GetStatefulBuiltinLabel(folder.target, curOn, lang));
            } else if (footWhToggle) {
                bool curOn = QueryWebhookToggleActive(folder.id);
                l2FooterActionTb.Text(footBaseTitle + L" · " + GetHookOnOffText(lang, curOn));
                std::wstring fid = folder.id;
                m_l2StatefulRefreshers.push_back([fid, footBaseTitle, l2FooterActionTb, lang]() {
                    bool cur = QueryWebhookToggleActive(fid);
                    l2FooterActionTb.Text(footBaseTitle + L" · " + GetHookOnOffText(lang, cur));
                });
            } else if (footMonitor) {
                ULONGLONG monMs = MonitorSpeedToMs(folder.monitorSpeed);
                l2FooterActionTb.Text(FormatMonitorLabel(folder.target, lang, monMs));
                l2MonitorLabels->push_back({ l2FooterActionTb, folder.target, monMs, GetTickCount64() });
            } else {
                l2FooterActionTb.Text(footBaseTitle);
            }
            footActSurf.Child(l2FooterActionTb);

            wuxc::Button footActBtn;
            if (bareRowBtnTemplate) footActBtn.Template(bareRowBtnTemplate);
            footActBtn.HorizontalAlignment(wux::HorizontalAlignment::Left);
            footActBtn.VerticalAlignment(wux::VerticalAlignment::Center);
            footActBtn.Padding(wux::ThicknessHelper::FromUniformLength(0));
            footActBtn.Background(transparentBrush);
            footActBtn.BorderThickness(wux::ThicknessHelper::FromUniformLength(0));
            footActBtn.CornerRadius(wux::CornerRadiusHelper::FromUniformRadius(4));
            footActBtn.UseSystemFocusVisuals(true);
            wuxa::AutomationProperties::SetName(footActBtn, l2FooterActionTb.Text());

            footActBtn.PointerEntered([footActSurf, rowBrushes](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
                footActSurf.Background(rowBrushes->hover);
            });
            footActBtn.PointerExited([footActSurf, transparentBrush](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
                footActSurf.Background(transparentBrush);
            });
            footActBtn.PointerCanceled([footActSurf, transparentBrush](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
                footActSurf.Background(transparentBrush);
            });
            footActBtn.AddHandler(wux::UIElement::PointerPressedEvent(),
                winrt::box_value(wux::Input::PointerEventHandler(
                    [footActSurf, rowBrushes](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
                        footActSurf.Background(rowBrushes->press);
                    })),
                true);
            footActBtn.AddHandler(wux::UIElement::PointerReleasedEvent(),
                winrt::box_value(wux::Input::PointerEventHandler(
                    [footActSurf, transparentBrush](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
                        footActSurf.Background(transparentBrush);
                    })),
                true);

            CustomActionConfig primaryAct = folder;
            primaryAct.actionType = folder.folderActionType;
            if (footStateful) {
                footActBtn.Click([this, primaryAct, l2FooterActionTb, lang](wf::IInspectable const&, wux::RoutedEventArgs const&) {
                    bool nextOn = ToggleStatefulBuiltin(primaryAct.target);
                    l2FooterActionTb.Text(GetStatefulBuiltinLabel(primaryAct.target, nextOn, lang));
                    RefreshAllStatefulVisuals();
                    if (primaryAct.closeBeforeExecute) {
                        std::thread([]() { DismissControlCenter(); }).detach();
                    }
                });
            } else if (footWhToggle) {
                footActBtn.Click([this, primaryAct, footBaseTitle, l2FooterActionTb, lang](wf::IInspectable const&, wux::RoutedEventArgs const&) {
                    bool nextOn = ToggleWebhookAction(primaryAct);
                    l2FooterActionTb.Text(footBaseTitle + L" · " + GetHookOnOffText(lang, nextOn));
                    RefreshAllStatefulVisuals();
                });
            } else {
                footActBtn.Click([this, primaryAct](wf::IInspectable const&, wux::RoutedEventArgs const&) {
                    ExecuteCustomAction(primaryAct);
                });
            }

            footActBtn.Content(footActSurf);
            wuxc::Grid::SetColumn(footActBtn, 0);
            l2FooterGrid.Children().Append(footActBtn);
        }

        wuxc::Border gearSurf;
        gearSurf.Width(36);
        gearSurf.Height(36);
        gearSurf.CornerRadius(wux::CornerRadiusHelper::FromUniformRadius(4));
        gearSurf.Background(transparentBrush);

        wuxc::FontIcon gearIcon;
        gearIcon.FontFamily(wuxm::FontFamily(L"Segoe Fluent Icons"));
        gearIcon.Glyph(L"\uE713");
        gearIcon.FontSize(15);
        gearIcon.Foreground(cols.fg);
        gearIcon.HorizontalAlignment(wux::HorizontalAlignment::Center);
        gearIcon.VerticalAlignment(wux::VerticalAlignment::Center);
        gearSurf.Child(gearIcon);

        wuxc::Button gearBtn;
        if (bareRowBtnTemplate) gearBtn.Template(bareRowBtnTemplate);
        gearBtn.HorizontalAlignment(wux::HorizontalAlignment::Right);
        gearBtn.VerticalAlignment(wux::VerticalAlignment::Center);
        gearBtn.Padding(wux::ThicknessHelper::FromUniformLength(0));
        gearBtn.Background(transparentBrush);
        gearBtn.BorderThickness(wux::ThicknessHelper::FromUniformLength(0));
        gearBtn.CornerRadius(wux::CornerRadiusHelper::FromUniformRadius(4));
        gearBtn.UseSystemFocusVisuals(true);
        wuxa::AutomationProperties::SetName(gearBtn, L"Settings");

        gearBtn.PointerEntered([gearSurf, rowBrushes](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
            gearSurf.Background(rowBrushes->hover);
        });
        gearBtn.PointerExited([gearSurf, transparentBrush](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
            gearSurf.Background(transparentBrush);
        });
        gearBtn.PointerCanceled([gearSurf, transparentBrush](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
            gearSurf.Background(transparentBrush);
        });
        gearBtn.AddHandler(wux::UIElement::PointerPressedEvent(),
            winrt::box_value(wux::Input::PointerEventHandler(
                [gearSurf, rowBrushes](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
                    gearSurf.Background(rowBrushes->press);
                })),
            true);
        gearBtn.AddHandler(wux::UIElement::PointerReleasedEvent(),
            winrt::box_value(wux::Input::PointerEventHandler(
                [gearSurf, transparentBrush](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
                    gearSurf.Background(transparentBrush);
                })),
            true);

        std::wstring openFolderId = folder.id;
        gearBtn.Click([this, openFolderId](wf::IInspectable const&, wux::RoutedEventArgs const&) {
            std::thread([openFolderId]() {
                DismissControlCenter();
                std::wstring dir = g_dataDir.empty() ? GetDefaultDataDir() : g_dataDir;
                std::wstring path = dir + L"\\open_folder.txt";
                std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
                if (ofs.is_open()) {
                    ofs << WideToUtf8(openFolderId);
                    ofs.close();
                }
                HANDLE ev = OpenEventW(EVENT_MODIFY_STATE, FALSE, L"Local\\WinControlBar_OpenFolder");
                if (ev) {
                    SetEvent(ev);
                    CloseHandle(ev);
                }
            }).detach();
        });
        gearBtn.Content(gearSurf);
        wuxc::Grid::SetColumn(gearBtn, 1);
        l2FooterGrid.Children().Append(gearBtn);

        l2FooterBorder.Child(l2FooterGrid);
        wuxc::Grid::SetRow(l2FooterBorder, 2);

        if (!l2MonitorLabels->empty()) {
            ULONGLONG minMs = 2000;
            for (const auto& m : *l2MonitorLabels) if (m.intervalMs < minMs) minMs = m.intervalMs;
            wux::DispatcherTimer l2Timer;
            l2Timer.Interval(std::chrono::milliseconds(minMs));
            l2Timer.Tick([l2MonitorLabels, lang](wf::IInspectable const&, wf::IInspectable const&) {
                if (!g_ccVisible.load(std::memory_order_relaxed)) return;
                try {
                    ULONGLONG now = GetTickCount64();
                    for (auto& m : *l2MonitorLabels) {
                        if (now - m.lastTick + 50 >= m.intervalMs) {
                            m.lastTick = now;
                            auto nextText = FormatMonitorLabel(m.key, lang, m.intervalMs);
                            if (nextText != m.lastText) {
                                m.lastText = nextText;
                                m.tb.Text(nextText);
                            }
                        }
                    }
                } catch (...) {}
            });
            panel.Unloaded([l2Timer](wf::IInspectable const&, wux::RoutedEventArgs const&) {
                try { l2Timer.Stop(); } catch (...) {}
            });
            l2Timer.Start();
        }

        sv.Content(itemsPanel);
        wuxc::Grid::SetRow(sv, 1);

        wuxc::Border l2BodyBgBorder;
        l2BodyBgBorder.Background(cols.bodyBg);
        l2BodyBgBorder.IsHitTestVisible(false);
        wuxc::Grid::SetRow(l2BodyBgBorder, 0);
        wuxc::Grid::SetRowSpan(l2BodyBgBorder, 2);

        panel.Children().Append(l2BodyBgBorder);
        panel.Children().Append(header);
        panel.Children().Append(sv);
        panel.Children().Append(l2FooterBorder);

        panel.PreviewKeyDown([this](wf::IInspectable const&, wux::Input::KeyRoutedEventArgs const& e) {
            if (e.Key() == winrt::Windows::System::VirtualKey::Escape) {
                if (g_dismissingCc.exchange(false, std::memory_order_acq_rel)) {
                    return;
                }
                e.Handled(true);
                CloseCustomFolderL2OnUI(true);
            }
        });

        panel.ActualThemeChanged([l2BodyBgBorder, backIcon, titleTb, l2FooterBorder, l2FooterActionTb, gearIcon, makeL2Colors, rowBrushes, makeL2RowBrushes](wux::FrameworkElement const& sender, wf::IInspectable const&) {
            try {
                auto c = makeL2Colors(sender.ActualTheme());
                l2BodyBgBorder.Background(c.bodyBg);
                backIcon.Foreground(c.fg);
                titleTb.Foreground(c.fg);
                l2FooterBorder.Background(c.footBg);
                l2FooterBorder.BorderBrush(c.div);
                if (l2FooterActionTb) l2FooterActionTb.Foreground(c.subFg);
                gearIcon.Foreground(c.fg);
                *rowBrushes = makeL2RowBrushes(sender.ActualTheme());
            } catch (...) {}
        });

        uint64_t animSeq = ++m_l2AnimSeq;
        bool animOn = IsSystemAnimationsEnabled();

        auto l1ParentObj = wuxm::VisualTreeHelper::GetParent(l1);
        auto rootHost = l1ParentObj ? l1ParentObj.try_as<wuxc::Grid>() : nullptr;
        wuxc::Grid mountHost = rootHost ? rootHost : l1;
        RemoveNamedChildrenFromGrid(mountHost, L"WinControlBar_CustomL2Panel");

        m_hiddenL1Children.clear();
        if (rootHost) {
            m_hiddenL1Children.push_back({ winrt::make_weak(l1.as<wux::UIElement>()), l1.Visibility() });
            if (!animOn) {
                l1.Visibility(wux::Visibility::Collapsed);
            }
            wuxc::Grid::SetRow(panel, wuxc::Grid::GetRow(l1));
            wuxc::Grid::SetColumn(panel, wuxc::Grid::GetColumn(l1));
            wuxc::Grid::SetRowSpan(panel, wuxc::Grid::GetRowSpan(l1));
            wuxc::Grid::SetColumnSpan(panel, wuxc::Grid::GetColumnSpan(l1));
        } else {
            uint32_t cnt = l1.Children().Size();
            for (uint32_t i = 0; i < cnt; ++i) {
                if (auto ui = l1.Children().GetAt(i).try_as<wux::UIElement>()) {
                    m_hiddenL1Children.push_back({ winrt::make_weak(ui), ui.Visibility() });
                    if (!animOn) {
                        ui.Visibility(wux::Visibility::Collapsed);
                    }
                }
            }
            int rowSpan = (std::max)(1, (int)l1.RowDefinitions().Size());
            int colSpan = (std::max)(1, (int)l1.ColumnDefinitions().Size());
            wuxc::Grid::SetRow(panel, 0);
            wuxc::Grid::SetColumn(panel, 0);
            wuxc::Grid::SetRowSpan(panel, rowSpan);
            wuxc::Grid::SetColumnSpan(panel, colSpan);
        }

        if (animOn) {
            using namespace winrt::Windows::UI::Composition;
            using namespace winrt::Windows::UI::Xaml::Hosting;

            try {
                ElementCompositionPreview::SetIsTranslationEnabled(panel, true);
                auto preVis = ElementCompositionPreview::GetElementVisual(panel);
                preVis.Properties().InsertVector3(L"Translation", { -20.0f, 0.0f, 0.0f });
                preVis.Opacity(0.0f);
            } catch (...) {}

            auto l1List = m_hiddenL1Children;
            auto animStarted = std::make_shared<bool>(false);
            panel.Loaded([this, animSeq, mountHost, panel, l1List, backBtn, animStarted](wf::IInspectable const&, wux::RoutedEventArgs const&) {
                if (*animStarted) return;
                *animStarted = true;
                if (m_l2AnimSeq != animSeq) return;
                try {
                    auto hostVis = ElementCompositionPreview::GetElementVisual(mountHost);
                    auto compositor = hostVis.Compositor();
                    hostVis.Clip(compositor.CreateInsetClip());

                    auto outGroup = MakeNativeL2TransitionGroup(compositor, 0.0f, 20.0f, 1.0f, 0.0f);
                    auto inGroup = MakeNativeL2TransitionGroup(compositor, -20.0f, 0.0f, 0.0f, 1.0f);

                    auto batch = compositor.CreateScopedBatch(CompositionBatchTypes::Animation);

                    for (auto& pair : l1List) {
                        if (auto ui = pair.first.get()) {
                            if (pair.second == wux::Visibility::Visible) {
                                ElementCompositionPreview::SetIsTranslationEnabled(ui, true);
                                auto uiVis = ElementCompositionPreview::GetElementVisual(ui);
                                uiVis.StartAnimationGroup(outGroup);
                            }
                        }
                    }

                    auto l2Vis = ElementCompositionPreview::GetElementVisual(panel);
                    l2Vis.StartAnimationGroup(inGroup);

                    batch.End();
                    batch.Completed([this, animSeq, l1List, panel](wf::IInspectable const&, CompositionBatchCompletedEventArgs const&) {
                        try {
                            if (m_l2AnimSeq != animSeq) return;
                            ResetCompositionVisual(panel);
                            for (auto& pair : l1List) {
                                if (auto ui = pair.first.get()) {
                                    ui.Visibility(wux::Visibility::Collapsed);
                                    ResetCompositionVisual(ui);
                                }
                            }
                        } catch (...) {}
                    });
                } catch (...) {
                    ResetCompositionVisual(panel);
                    for (auto& pair : l1List) {
                        if (auto ui = pair.first.get()) {
                            ui.Visibility(wux::Visibility::Collapsed);
                            ResetCompositionVisual(ui);
                        }
                    }
                }
                try { backBtn.Focus(wux::FocusState::Programmatic); } catch (...) {}
            });

            mountHost.Children().Append(panel);
        } else {
            mountHost.Children().Append(panel);
            try { backBtn.Focus(wux::FocusState::Programmatic); } catch (...) {}
        }

        m_customL2Panel = panel;
        m_customL2Host = mountHost;
        LogLineW(L"Opened custom folder L2: '" + folder.title + L"' children=" + std::to_wstring(children.size()));
    }

    void RemoveCustomUIOnUI() {
        CloseCustomFolderL2OnUI();
        UnhookScrollViewer();
        if (m_hasGvKeyToken) {
            if (auto gv = m_trackedGvKeyTarget.get()) {
                try { gv.PreviewKeyDown(m_gvKeyToken); } catch (...) {}
            }
            m_hasGvKeyToken = false;
            m_trackedGvKeyTarget = nullptr;
        }
        RemoveBrightnessUIOnUI();
        RestoreHiddenNativeBrightnessRowsOnUI();
        m_overlayTileElements.clear();
        m_overlayTileFocusTargets.clear();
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

        struct TileThemePalette {
            wuxm::Brush bgNormal{ nullptr };
            wuxm::Brush bgHover{ nullptr };
            wuxm::Brush bgPress{ nullptr };
            wuxm::Brush bgActiveNormal{ nullptr };
            wuxm::Brush bgActiveHover{ nullptr };
            wuxm::Brush bgActivePress{ nullptr };
            wuxm::Brush borderGrad{ nullptr };
            wuxm::Brush iconFg{ nullptr };
            wuxm::Brush iconActiveFg{ nullptr };
            wuxm::Brush splitDiv{ nullptr };
        };

        auto isVisibleBrush = [](wuxm::Brush const& br) -> bool {
            if (!br) return false;
            if (auto scb = br.try_as<wuxm::SolidColorBrush>()) {
                return scb.Color().A > 0;
            }
            return true;
        };

        auto sampleNativeBrushesFromGrid = [isVisibleBrush](wuxc::GridView const& grid, TileThemePalette& p) {
            try {
                uint32_t itemCount = grid.Items().Size();
                bool gotNormal = false, gotActive = false;

                auto walkNode = [&](auto&& self, wux::DependencyObject const& node, int depth) -> void {
                    if (!node || depth > 10 || (gotNormal && gotActive)) return;
                    if (auto tb = node.try_as<wuxp::ToggleButton>()) {
                        auto isChk = tb.IsChecked();
                        bool checked = isChk && isChk.GetBoolean();
                        if (!checked && !gotNormal) {
                            auto bg = tb.Background();
                            auto bd = tb.BorderBrush();
                            auto fg = tb.Foreground();
                            if (isVisibleBrush(bg)) p.bgNormal = bg;
                            if (isVisibleBrush(bd)) p.borderGrad = bd;
                            if (isVisibleBrush(fg)) p.iconFg = fg;
                            if (p.bgNormal && p.borderGrad) gotNormal = true;
                        } else if (checked && !gotActive) {
                            auto bg = tb.Background();
                            auto fg = tb.Foreground();
                            if (isVisibleBrush(bg)) p.bgActiveNormal = bg;
                            if (isVisibleBrush(fg)) p.iconActiveFg = fg;
                            if (p.bgActiveNormal) gotActive = true;
                        }
                    } else if (!gotNormal) {
                        if (auto btn = node.try_as<wuxc::Button>()) {
                            auto bg = btn.Background();
                            auto bd = btn.BorderBrush();
                            auto fg = btn.Foreground();
                            if (isVisibleBrush(bg) && isVisibleBrush(bd)) {
                                p.bgNormal = bg;
                                p.borderGrad = bd;
                                if (isVisibleBrush(fg)) p.iconFg = fg;
                                gotNormal = true;
                            }
                        }
                    }
                    int cnt = wuxm::VisualTreeHelper::GetChildrenCount(node);
                    for (int k = 0; k < cnt; ++k) {
                        self(self, wuxm::VisualTreeHelper::GetChild(node, k), depth + 1);
                    }
                };

                for (uint32_t idx = 0; idx < itemCount && (!gotNormal || !gotActive); ++idx) {
                    auto container = grid.ContainerFromIndex((int32_t)idx);
                    if (auto gvi = container.try_as<wuxc::GridViewItem>()) {
                        if (gvi.Visibility() == wux::Visibility::Visible && gvi.ActualWidth() > 20) {
                            walkNode(walkNode, gvi, 0);
                        }
                    }
                }
            } catch (...) {}
        };

        auto makeTilePalette = [sampleNativeBrushesFromGrid, weakGv = winrt::make_weak(gv)](wux::ElementTheme theme, bool sampleLiveNative) -> TileThemePalette {
            TileThemePalette p;
            bool isLight = (theme == wux::ElementTheme::Light);

            if (sampleLiveNative) {
                if (auto g = weakGv.get()) {
                    sampleNativeBrushesFromGrid(g, p);
                }
            }

            winrt::Windows::UI::Color accNorm = isLight
                ? winrt::Windows::UI::ColorHelper::FromArgb(0xFF, 0x00, 0x67, 0xC0)
                : winrt::Windows::UI::ColorHelper::FromArgb(0xFF, 0x76, 0xB9, 0xED);
            winrt::Windows::UI::Color accHov = accNorm;
            winrt::Windows::UI::Color accPrs = accNorm;
            try {
                winrt::Windows::UI::ViewManagement::UISettings ui;
                using UCT = winrt::Windows::UI::ViewManagement::UIColorType;
                if (isLight) {
                    accNorm = ui.GetColorValue(UCT::AccentDark1);
                    accHov  = ui.GetColorValue(UCT::Accent);
                    accPrs  = ui.GetColorValue(UCT::AccentDark2);
                } else {
                    accNorm = ui.GetColorValue(UCT::AccentLight2);
                    accHov  = ui.GetColorValue(UCT::AccentLight3);
                    accPrs  = ui.GetColorValue(UCT::AccentLight1);
                }
            } catch (...) {}

            if (!p.bgActiveNormal) p.bgActiveNormal = wuxm::SolidColorBrush(accNorm);
            if (!p.bgActiveHover)  p.bgActiveHover  = wuxm::SolidColorBrush(accHov);
            if (!p.bgActivePress)  p.bgActivePress  = wuxm::SolidColorBrush(accPrs);
            if (!p.iconActiveFg) {
                p.iconActiveFg = wuxm::SolidColorBrush(isLight
                    ? winrt::Windows::UI::Colors::White()
                    : winrt::Windows::UI::ColorHelper::FromArgb(0xFF, 0x00, 0x00, 0x00));
            }

            if (isLight) {
                if (!p.bgNormal) p.bgNormal = wuxm::SolidColorBrush(winrt::Windows::UI::ColorHelper::FromArgb(0xBF, 0xFF, 0xFF, 0xFF));
                if (!p.bgHover)  p.bgHover  = wuxm::SolidColorBrush(winrt::Windows::UI::ColorHelper::FromArgb(0xE6, 0xFF, 0xFF, 0xFF));
                if (!p.bgPress)  p.bgPress  = wuxm::SolidColorBrush(winrt::Windows::UI::ColorHelper::FromArgb(0x80, 0xFF, 0xFF, 0xFF));
                if (!p.iconFg)   p.iconFg   = wuxm::SolidColorBrush(winrt::Windows::UI::ColorHelper::FromArgb(0xE4, 0x00, 0x00, 0x00));
                p.splitDiv = wuxm::SolidColorBrush(winrt::Windows::UI::ColorHelper::FromArgb(0x0B, 0x00, 0x00, 0x00));

                if (!p.borderGrad) {
                    wuxm::LinearGradientBrush grad;
                    grad.StartPoint({ 0.0f, 0.0f });
                    grad.EndPoint({ 0.0f, 1.0f });
                    wuxm::GradientStop gsTop; gsTop.Offset(0.0);
                    gsTop.Color(winrt::Windows::UI::ColorHelper::FromArgb(0x0A, 0x00, 0x00, 0x00));
                    wuxm::GradientStop gsBot; gsBot.Offset(1.0);
                    gsBot.Color(winrt::Windows::UI::ColorHelper::FromArgb(0x25, 0x00, 0x00, 0x00));
                    grad.GradientStops().Append(gsTop);
                    grad.GradientStops().Append(gsBot);
                    p.borderGrad = grad;
                }
            } else {
                if (!p.bgNormal) p.bgNormal = wuxm::SolidColorBrush(winrt::Windows::UI::ColorHelper::FromArgb(0x10, 0xFF, 0xFF, 0xFF));
                if (!p.bgHover)  p.bgHover  = wuxm::SolidColorBrush(winrt::Windows::UI::ColorHelper::FromArgb(0x19, 0xFF, 0xFF, 0xFF));
                if (!p.bgPress)  p.bgPress  = wuxm::SolidColorBrush(winrt::Windows::UI::ColorHelper::FromArgb(0x0B, 0xFF, 0xFF, 0xFF));
                if (!p.iconFg)   p.iconFg   = wuxm::SolidColorBrush(winrt::Windows::UI::Colors::White());
                p.splitDiv = wuxm::SolidColorBrush(winrt::Windows::UI::ColorHelper::FromArgb(0x3B, 0xFF, 0xFF, 0xFF));

                if (!p.borderGrad) {
                    wuxm::LinearGradientBrush grad;
                    grad.StartPoint({ 0.0f, 0.0f });
                    grad.EndPoint({ 0.0f, 1.0f });
                    wuxm::GradientStop gsTop; gsTop.Offset(0.0);
                    gsTop.Color(winrt::Windows::UI::ColorHelper::FromArgb(0x26, 0xFF, 0xFF, 0xFF));
                    wuxm::GradientStop gsBot; gsBot.Offset(1.0);
                    gsBot.Color(winrt::Windows::UI::ColorHelper::FromArgb(0x1D, 0xFF, 0xFF, 0xFF));
                    grad.GradientStops().Append(gsTop);
                    grad.GradientStops().Append(gsBot);
                    p.borderGrad = grad;
                }
            }
            return p;
        };

        struct TileSurfaceState {
            wuxc::Border bg{ nullptr };
            std::vector<wuxc::FontIcon> icons;
            wuxc::FontIcon primaryIcon{ nullptr };
            wuxc::TextBlock labelTb{ nullptr };
            std::wstring statefulKey;
            bool isActive = false;
        };

        HookLang lang = ResolveHookLang(m_config.language);
        auto palette = std::make_shared<TileThemePalette>(makeTilePalette(hostGrid.ActualTheme(), true));
        auto tileStates = std::make_shared<std::vector<std::shared_ptr<TileSurfaceState>>>();
        auto tileBorderOnly = std::make_shared<std::vector<wuxc::Border>>();
        auto tileSplitDividers = std::make_shared<std::vector<wuxc::Border>>();
        auto monitorLabels = std::make_shared<std::vector<MonitorLabelEntry>>();

        auto applySurfaceState = [palette, lang](const std::shared_ptr<TileSurfaceState>& st) {
            st->bg.Background(st->isActive ? palette->bgActiveNormal : palette->bgNormal);
            auto fg = st->isActive ? palette->iconActiveFg : palette->iconFg;
            for (auto& fi : st->icons) fi.Foreground(fg);
            if (!st->statefulKey.empty()) {
                if (st->primaryIcon) st->primaryIcon.Glyph(GetStatefulBuiltinGlyph(st->statefulKey, st->isActive));
                if (st->labelTb) st->labelTb.Text(GetStatefulBuiltinLabel(st->statefulKey, st->isActive, lang));
            }
        };

        wuxm::SolidColorBrush transparentBrush(winrt::Windows::UI::Colors::Transparent());
        m_overlayTileElements.clear();
        m_overlayTileFocusTargets.clear();
        m_l1StatefulRefreshers.clear();

        wuxc::ControlTemplate bareBtnTemplate{ nullptr };
        try {
            bareBtnTemplate = wux::Markup::XamlReader::Load(
                LR"(<ControlTemplate xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation" TargetType="Button"><ContentPresenter /></ControlTemplate>)")
                .try_as<wuxc::ControlTemplate>();
        } catch (...) {}

        for (size_t i = 0; i < tileActions.size(); ++i) {
            const auto act = tileActions[i];

            wuxc::StackPanel tileRoot;
            tileRoot.Width(tileW);
            tileRoot.Height(tileH);
            tileRoot.Spacing(6);
            tileRoot.HorizontalAlignment(wux::HorizontalAlignment::Center);
            tileRoot.VerticalAlignment(wux::VerticalAlignment::Top);

            bool isFolder = (act.actionType == L"folder");
            bool isSplitFolder = isFolder && !act.folderActionType.empty();

            auto wireHoverPress = [palette](wuxc::Button const& btn, std::shared_ptr<TileSurfaceState> st) {
                btn.PointerEntered([st, palette](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
                    st->bg.Background(st->isActive ? palette->bgActiveHover : palette->bgHover);
                });
                btn.PointerExited([st, palette](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
                    st->bg.Background(st->isActive ? palette->bgActiveNormal : palette->bgNormal);
                });
                btn.PointerCanceled([st, palette](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
                    st->bg.Background(st->isActive ? palette->bgActiveNormal : palette->bgNormal);
                });
                btn.PointerCaptureLost([st, palette](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
                    st->bg.Background(st->isActive ? palette->bgActiveNormal : palette->bgNormal);
                });
                btn.AddHandler(wux::UIElement::PointerPressedEvent(),
                    winrt::box_value(wux::Input::PointerEventHandler(
                        [st, palette](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
                            st->bg.Background(st->isActive ? palette->bgActivePress : palette->bgPress);
                        })),
                    true);
                btn.AddHandler(wux::UIElement::PointerReleasedEvent(),
                    winrt::box_value(wux::Input::PointerEventHandler(
                        [st, palette](wf::IInspectable const&, wux::Input::PointerRoutedEventArgs const&) {
                            st->bg.Background(st->isActive ? palette->bgActiveNormal : palette->bgNormal);
                        })),
                    true);
            };

            auto runStatefulOrNormal = [this, applySurfaceState](const CustomActionConfig& runAct, std::shared_ptr<TileSurfaceState> st) {
                if (runAct.actionType == L"builtin" && IsStatefulBuiltinKey(runAct.target)) {
                    st->isActive = ToggleStatefulBuiltin(runAct.target);
                    applySurfaceState(st);
                    RefreshAllStatefulVisuals();
                    if (runAct.closeBeforeExecute) {
                        std::thread([]() { DismissControlCenter(); }).detach();
                    }
                } else if (IsWebhookToggleAction(runAct)) {
                    st->isActive = ToggleWebhookAction(runAct);
                    applySurfaceState(st);
                    RefreshAllStatefulVisuals();
                } else {
                    ExecuteCustomAction(runAct);
                }
            };

            wuxc::TextBlock label;
            label.FontFamily(uiFont);
            label.Text(act.title);
            label.FontSize(12);
            label.TextAlignment(wux::TextAlignment::Center);
            label.HorizontalAlignment(wux::HorizontalAlignment::Center);
            label.TextTrimming(wux::TextTrimming::CharacterEllipsis);
            label.MaxLines(1);

            wux::UIElement tileHitElement{ nullptr };
            if (isSplitFolder) {
                wuxc::Border outerFrame;
                outerFrame.Width(tileW);
                outerFrame.Height(48);
                outerFrame.CornerRadius(wux::CornerRadiusHelper::FromUniformRadius(4));
                outerFrame.Background(transparentBrush);
                outerFrame.BorderBrush(palette->borderGrad);
                outerFrame.BorderThickness(wux::ThicknessHelper::FromUniformLength(1));
                outerFrame.ManipulationMode(wux::Input::ManipulationModes::System);
                tileBorderOnly->push_back(outerFrame);

                wuxc::Grid splitGrid;
                splitGrid.HorizontalAlignment(wux::HorizontalAlignment::Stretch);
                splitGrid.VerticalAlignment(wux::VerticalAlignment::Stretch);
                wuxc::ColumnDefinition cL, cSep, cR;
                cL.Width(wux::GridLengthHelper::FromValueAndType(1.0, wux::GridUnitType::Star));
                cSep.Width(wux::GridLengthHelper::FromPixels(1.0));
                cR.Width(wux::GridLengthHelper::FromValueAndType(1.0, wux::GridUnitType::Star));
                splitGrid.ColumnDefinitions().Append(cL);
                splitGrid.ColumnDefinitions().Append(cSep);
                splitGrid.ColumnDefinitions().Append(cR);

                bool leftStateful = (act.folderActionType == L"builtin" && IsStatefulBuiltinKey(act.target));
                bool leftWhToggle = IsFolderPrimaryWebhookToggle(act);
                bool leftMonitor = (act.folderActionType == L"builtin" && IsMonitorBuiltinKey(act.target));
                bool leftActive = leftStateful ? QueryStatefulBuiltinActive(act.target)
                                               : (leftWhToggle ? QueryWebhookToggleActive(act.id) : false);
                wuxc::Border leftBg;
                leftBg.CornerRadius(wux::CornerRadiusHelper::FromRadii(3, 0, 0, 3));
                leftBg.Background(leftActive ? palette->bgActiveNormal : palette->bgNormal);

                wux::UIElement iconEl{ nullptr };
                wuxc::FontIcon primaryFi{ nullptr };
                if (leftStateful) {
                    primaryFi = wuxc::FontIcon();
                    primaryFi.FontFamily(wuxm::FontFamily(L"Segoe Fluent Icons"));
                    primaryFi.Glyph(GetStatefulBuiltinGlyph(act.target, leftActive));
                    primaryFi.FontSize(16);
                    primaryFi.Foreground(leftActive ? palette->iconActiveFg : palette->iconFg);
                    primaryFi.HorizontalAlignment(wux::HorizontalAlignment::Center);
                    primaryFi.VerticalAlignment(wux::VerticalAlignment::Center);
                    iconEl = primaryFi;
                    label.Text(GetStatefulBuiltinLabel(act.target, leftActive, lang));
                } else {
                    iconEl = CreateCustomIconVisual(act, overlay, 16.0, leftActive ? palette->iconActiveFg : palette->iconFg);
                    if (leftMonitor) {
                        ULONGLONG monMs = MonitorSpeedToMs(act.monitorSpeed);
                        label.Text(FormatMonitorLabel(act.target, lang, monMs));
                        monitorLabels->push_back({ label, act.target, monMs, GetTickCount64() });
                    } else if (!act.folderActionTitle.empty()) {
                        label.Text(act.folderActionTitle);
                    }
                }
                leftBg.Child(iconEl);
                leftBg.ManipulationMode(wux::Input::ManipulationModes::System);
                auto leftState = std::make_shared<TileSurfaceState>();
                leftState->bg = leftBg;
                leftState->isActive = leftActive;
                if (leftStateful) {
                    leftState->statefulKey = act.target;
                    leftState->primaryIcon = primaryFi;
                    leftState->labelTb = label;
                }
                if (auto fi = iconEl.try_as<wuxc::FontIcon>()) leftState->icons.push_back(fi);
                tileStates->push_back(leftState);

                wuxc::Button leftBtn;
                if (bareBtnTemplate) leftBtn.Template(bareBtnTemplate);
                leftBtn.HorizontalAlignment(wux::HorizontalAlignment::Stretch);
                leftBtn.VerticalAlignment(wux::VerticalAlignment::Stretch);
                leftBtn.Padding(wux::ThicknessHelper::FromUniformLength(0));
                leftBtn.BorderThickness(wux::ThicknessHelper::FromUniformLength(0));
                leftBtn.CornerRadius(wux::CornerRadiusHelper::FromRadii(3, 0, 0, 3));
                leftBtn.Background(transparentBrush);
                leftBtn.IsTabStop(true);
                leftBtn.UseSystemFocusVisuals(true);
                leftBtn.ManipulationMode(wux::Input::ManipulationModes::System);
                leftBtn.Content(leftBg);
                wuxa::AutomationProperties::SetName(leftBtn, label.Text());
                CustomActionConfig primaryAct = act;
                primaryAct.actionType = act.folderActionType;
                leftBtn.Click([primaryAct, leftState, runStatefulOrNormal](wf::IInspectable const&, wux::RoutedEventArgs const&) {
                    runStatefulOrNormal(primaryAct, leftState);
                });
                wireHoverPress(leftBtn, leftState);
                wuxc::Grid::SetColumn(leftBtn, 0);

                wuxc::Border sep;
                sep.Width(1.0);
                sep.VerticalAlignment(wux::VerticalAlignment::Stretch);
                sep.Background(palette->splitDiv);
                tileSplitDividers->push_back(sep);
                wuxc::Grid::SetColumn(sep, 1);

                wuxc::Border rightBg;
                rightBg.CornerRadius(wux::CornerRadiusHelper::FromRadii(0, 3, 3, 0));
                rightBg.Background(leftActive ? palette->bgActiveNormal : palette->bgNormal);
                wuxc::FontIcon chev;
                chev.FontFamily(wuxm::FontFamily(L"Segoe Fluent Icons"));
                chev.Glyph(L"\uE76C");
                chev.FontSize(14);
                chev.Foreground(leftActive ? palette->iconActiveFg : palette->iconFg);
                chev.HorizontalAlignment(wux::HorizontalAlignment::Center);
                chev.VerticalAlignment(wux::VerticalAlignment::Center);
                rightBg.Child(chev);
                rightBg.ManipulationMode(wux::Input::ManipulationModes::System);
                auto rightState = std::make_shared<TileSurfaceState>();
                rightState->bg = rightBg;
                rightState->isActive = leftActive;
                rightState->icons.push_back(chev);
                tileStates->push_back(rightState);
                if (leftStateful) {
                    std::wstring key = act.target;
                    m_l1StatefulRefreshers.push_back([key, leftState, rightState, applySurfaceState]() {
                        bool cur = QueryStatefulBuiltinActive(key);
                        leftState->isActive = cur;
                        rightState->isActive = cur;
                        applySurfaceState(leftState);
                        applySurfaceState(rightState);
                    });
                } else if (leftWhToggle) {
                    std::wstring id = act.id;
                    m_l1StatefulRefreshers.push_back([id, leftState, rightState, applySurfaceState]() {
                        bool cur = QueryWebhookToggleActive(id);
                        leftState->isActive = cur;
                        rightState->isActive = cur;
                        applySurfaceState(leftState);
                        applySurfaceState(rightState);
                    });
                }

                wuxc::Button rightBtn;
                if (bareBtnTemplate) rightBtn.Template(bareBtnTemplate);
                rightBtn.HorizontalAlignment(wux::HorizontalAlignment::Stretch);
                rightBtn.VerticalAlignment(wux::VerticalAlignment::Stretch);
                rightBtn.Padding(wux::ThicknessHelper::FromUniformLength(0));
                rightBtn.BorderThickness(wux::ThicknessHelper::FromUniformLength(0));
                rightBtn.CornerRadius(wux::CornerRadiusHelper::FromRadii(0, 3, 3, 0));
                rightBtn.Background(transparentBrush);
                rightBtn.IsTabStop(true);
                rightBtn.UseSystemFocusVisuals(true);
                rightBtn.ManipulationMode(wux::Input::ManipulationModes::System);
                rightBtn.Content(rightBg);
                wuxa::AutomationProperties::SetName(rightBtn, act.title);
                rightBtn.Click([this, act](wf::IInspectable const&, wux::RoutedEventArgs const&) {
                    OpenCustomFolderL2OnUI(act);
                });
                wireHoverPress(rightBtn, rightState);
                wuxc::Grid::SetColumn(rightBtn, 2);

                splitGrid.Children().Append(leftBtn);
                splitGrid.Children().Append(sep);
                splitGrid.Children().Append(rightBtn);
                outerFrame.Child(splitGrid);

                m_overlayTileFocusTargets.push_back({ leftBtn, (int)i });
                m_overlayTileFocusTargets.push_back({ rightBtn, (int)i });
                tileRoot.ManipulationMode(wux::Input::ManipulationModes::System);
                tileHitElement = outerFrame;
            } else {
                bool tileStateful = (!isFolder && act.actionType == L"builtin" && IsStatefulBuiltinKey(act.target));
                bool tileWhToggle = (!isFolder && IsWebhookToggleAction(act));
                bool tileMonitor = (!isFolder && act.actionType == L"builtin" && IsMonitorBuiltinKey(act.target));
                bool tileActive = tileStateful ? QueryStatefulBuiltinActive(act.target)
                                               : (tileWhToggle ? QueryWebhookToggleActive(act.id) : false);
                wuxc::Border surface;
                surface.Width(tileW);
                surface.Height(48);
                surface.CornerRadius(wux::CornerRadiusHelper::FromUniformRadius(4));
                surface.Background(tileActive ? palette->bgActiveNormal : palette->bgNormal);
                surface.BorderBrush(palette->borderGrad);
                surface.BorderThickness(wux::ThicknessHelper::FromUniformLength(1));

                auto surfaceState = std::make_shared<TileSurfaceState>();
                surfaceState->bg = surface;
                surfaceState->isActive = tileActive;

                wux::UIElement iconEl{ nullptr };
                if (tileStateful) {
                    wuxc::FontIcon primaryFi;
                    primaryFi.FontFamily(wuxm::FontFamily(L"Segoe Fluent Icons"));
                    primaryFi.Glyph(GetStatefulBuiltinGlyph(act.target, tileActive));
                    primaryFi.FontSize(16);
                    primaryFi.Foreground(tileActive ? palette->iconActiveFg : palette->iconFg);
                    primaryFi.HorizontalAlignment(wux::HorizontalAlignment::Center);
                    primaryFi.VerticalAlignment(wux::VerticalAlignment::Center);
                    iconEl = primaryFi;
                    label.Text(GetStatefulBuiltinLabel(act.target, tileActive, lang));
                    surfaceState->statefulKey = act.target;
                    surfaceState->primaryIcon = primaryFi;
                    surfaceState->labelTb = label;
                    std::wstring key = act.target;
                    m_l1StatefulRefreshers.push_back([key, surfaceState, applySurfaceState]() {
                        surfaceState->isActive = QueryStatefulBuiltinActive(key);
                        applySurfaceState(surfaceState);
                    });
                } else {
                    iconEl = CreateCustomIconVisual(act, overlay, 16.0, tileActive ? palette->iconActiveFg : palette->iconFg);
                    if (tileWhToggle) {
                        std::wstring id = act.id;
                        m_l1StatefulRefreshers.push_back([id, surfaceState, applySurfaceState]() {
                            surfaceState->isActive = QueryWebhookToggleActive(id);
                            applySurfaceState(surfaceState);
                        });
                    } else if (tileMonitor) {
                        ULONGLONG monMs = MonitorSpeedToMs(act.monitorSpeed);
                        label.Text(FormatMonitorLabel(act.target, lang, monMs));
                        monitorLabels->push_back({ label, act.target, monMs, GetTickCount64() });
                    }
                }

                if (isFolder) {
                    wuxc::StackPanel folderContent;
                    folderContent.Orientation(wuxc::Orientation::Horizontal);
                    folderContent.Spacing(6);
                    folderContent.HorizontalAlignment(wux::HorizontalAlignment::Center);
                    folderContent.VerticalAlignment(wux::VerticalAlignment::Center);
                    folderContent.Children().Append(iconEl);

                    wuxc::FontIcon chev;
                    chev.FontFamily(wuxm::FontFamily(L"Segoe Fluent Icons"));
                    chev.Glyph(L"\uE76C");
                    chev.FontSize(11);
                    chev.Foreground(palette->iconFg);
                    chev.VerticalAlignment(wux::VerticalAlignment::Center);
                    folderContent.Children().Append(chev);
                    surfaceState->icons.push_back(chev);

                    surface.Child(folderContent);
                } else {
                    surface.Child(iconEl);
                }
                if (auto fi = iconEl.try_as<wuxc::FontIcon>()) {
                    surfaceState->icons.push_back(fi);
                }
                tileStates->push_back(surfaceState);
                tileBorderOnly->push_back(surface);

                wuxc::Button hit;
                if (bareBtnTemplate) hit.Template(bareBtnTemplate);
                hit.Width(tileW);
                hit.Height(48);
                hit.Padding(wux::ThicknessHelper::FromUniformLength(0));
                hit.BorderThickness(wux::ThicknessHelper::FromUniformLength(0));
                hit.CornerRadius(wux::CornerRadiusHelper::FromUniformRadius(4));
                hit.Background(transparentBrush);
                hit.IsTabStop(true);
                hit.UseSystemFocusVisuals(true);
                hit.ManipulationMode(wux::Input::ManipulationModes::System);
                surface.ManipulationMode(wux::Input::ManipulationModes::System);
                tileRoot.ManipulationMode(wux::Input::ManipulationModes::System);
                hit.Content(surface);
                wuxa::AutomationProperties::SetName(hit, label.Text());
                wuxa::AutomationProperties::SetAutomationId(hit, L"WinControlBar.Custom." + act.id);

                hit.Click([this, act, surfaceState, runStatefulOrNormal](wf::IInspectable const&, wux::RoutedEventArgs const&) {
                    if (act.actionType == L"folder") OpenCustomFolderL2OnUI(act);
                    else runStatefulOrNormal(act, surfaceState);
                });
                wireHoverPress(hit, surfaceState);
                m_overlayTileFocusTargets.push_back({ hit, (int)i });
                tileHitElement = hit;
            }

            tileRoot.Children().Append(tileHitElement);
            tileRoot.Children().Append(label);

            overlay.Children().Append(tileRoot);
            m_overlayTileElements.push_back(tileRoot);
        }

        EnsureWebhookPollTimerOnUI();

        if (!monitorLabels->empty()) {
            ULONGLONG minMs = 2000;
            for (const auto& m : *monitorLabels) if (m.intervalMs < minMs) minMs = m.intervalMs;
            wux::DispatcherTimer perfTimer;
            perfTimer.Interval(std::chrono::milliseconds(minMs));
            perfTimer.Tick([monitorLabels, lang](wf::IInspectable const&, wf::IInspectable const&) {
                if (!g_ccVisible.load(std::memory_order_relaxed)) return;
                try {
                    ULONGLONG now = GetTickCount64();
                    for (auto& m : *monitorLabels) {
                        if (now - m.lastTick + 50 >= m.intervalMs) {
                            m.lastTick = now;
                            auto nextText = FormatMonitorLabel(m.key, lang, m.intervalMs);
                            if (nextText != m.lastText) {
                                m.lastText = nextText;
                                m.tb.Text(nextText);
                            }
                        }
                    }
                } catch (...) {}
            });
            overlay.Unloaded([perfTimer](wf::IInspectable const&, wux::RoutedEventArgs const&) {
                try { perfTimer.Stop(); } catch (...) {}
            });
            perfTimer.Start();
        }

        overlay.ActualThemeChanged([palette, tileStates, tileBorderOnly, tileSplitDividers, makeTilePalette, applySurfaceState](wux::FrameworkElement const& sender, wf::IInspectable const&) {
            try {
                auto newTheme = sender.ActualTheme();
                auto applyAll = [&](bool liveSample) {
                    *palette = makeTilePalette(newTheme, liveSample);
                    for (auto& st : *tileStates) applySurfaceState(st);
                    for (auto& b : *tileBorderOnly) b.BorderBrush(palette->borderGrad);
                    for (auto& d : *tileSplitDividers) d.Background(palette->splitDiv);
                };

                applyAll(false);
                if (auto disp = sender.Dispatcher()) {
                    disp.RunAsync(wuc::CoreDispatcherPriority::Low, [newTheme, palette, tileStates, tileBorderOnly, tileSplitDividers, makeTilePalette, applySurfaceState]() {
                        try {
                            *palette = makeTilePalette(newTheme, true);
                            for (auto& st : *tileStates) applySurfaceState(st);
                            for (auto& b : *tileBorderOnly) b.BorderBrush(palette->borderGrad);
                            for (auto& d : *tileSplitDividers) d.Background(palette->splitDiv);
                        } catch (...) {}
                    });
                }
            } catch (...) {}
        });

        uint32_t gvIdx = 0;
        if (hostGrid.Children().IndexOf(gv, gvIdx)) {
            hostGrid.Children().InsertAt(gvIdx + 1, overlay);
        } else {
            hostGrid.Children().Append(overlay);
        }

        m_customOverlayCanvas = overlay;
        m_customOverlayParent = hostGrid;

        auto weakGv = winrt::make_weak(gv);
        overlay.PreviewKeyDown([this, weakGv](wf::IInspectable const&, wux::Input::KeyRoutedEventArgs const& e) {
            if (auto g = weakGv.get()) HandleUnifiedGridArrowKey(g, e);
        });
        if (!m_hasGvKeyToken || m_trackedGvKeyTarget.get() != gv) {
            if (m_hasGvKeyToken) {
                if (auto oldGv = m_trackedGvKeyTarget.get()) {
                    try { oldGv.PreviewKeyDown(m_gvKeyToken); } catch (...) {}
                }
            }
            m_trackedGvKeyTarget = weakGv;
            m_gvKeyToken = gv.PreviewKeyDown([this, weakGv](wf::IInspectable const&, wux::Input::KeyRoutedEventArgs const& e) {
                if (auto g = weakGv.get()) HandleUnifiedGridArrowKey(g, e);
            });
            m_hasGvKeyToken = true;
        }

        if (sv) {
            m_trackedScrollViewer = winrt::make_weak(sv);

            if (!m_outerContentGrid || m_customOverlayParent != m_outerContentGrid) {
                m_viewChangedToken = sv.ViewChanged([this](wf::IInspectable const&,
                                                            wuxc::ScrollViewerViewChangedEventArgs const&) {
                    SyncOverlayTilePositions();
                });
                m_hasViewChangedToken = true;
            }
        }

        SyncOverlayTilePositions();
    }

    static void CollectFocusableButtons(wux::DependencyObject const& node, std::vector<wuxc::Control>& out, int depth = 0) {
        if (!node || depth > 12) return;
        if (auto bb = node.try_as<wuxp::ButtonBase>()) {
            if (bb.IsTabStop() && bb.IsEnabled() && bb.Visibility() == wux::Visibility::Visible) {
                out.push_back(bb);
                return;
            }
        }
        int cnt = wuxm::VisualTreeHelper::GetChildrenCount(node);
        for (int i = 0; i < cnt; ++i) {
            CollectFocusableButtons(wuxm::VisualTreeHelper::GetChild(node, i), out, depth + 1);
        }
    }

    int FindFocusedUnifiedSlot(wuxc::GridView const& gv, wux::DependencyObject const& hintSource, wuxc::GridViewItem* outGvi = nullptr) {
        auto tryWalk = [&](wux::DependencyObject cur) -> int {
            for (int up = 0; up < 20 && cur; ++up) {
                if (auto ctrl = cur.try_as<wuxc::Control>()) {
                    for (size_t k = 0; k < m_overlayTileFocusTargets.size(); ++k) {
                        if (m_overlayTileFocusTargets[k].first == ctrl) {
                            int ti = m_overlayTileFocusTargets[k].second;
                            return (ti >= 0 && (size_t)ti < m_overlayTileSlots.size()) ? m_overlayTileSlots[(size_t)ti] : -1;
                        }
                    }
                }
                if (auto gvi = cur.try_as<wuxc::GridViewItem>()) {
                    int idx = gv.IndexFromContainer(gvi);
                    if (idx >= 0 && (size_t)idx < m_nativeTileSlots.size()) {
                        if (outGvi) *outGvi = gvi;
                        return m_nativeTileSlots[(size_t)idx];
                    }
                }
                cur = wuxm::VisualTreeHelper::GetParent(cur);
            }
            return -1;
        };

        try {
            if (hintSource) {
                int s = tryWalk(hintSource);
                if (s >= 0) return s;
            }
            wf::IInspectable focused{ nullptr };
            if (auto xr = gv.XamlRoot()) {
                focused = wux::Input::FocusManager::GetFocusedElement(xr);
            }
            if (!focused) {
                focused = wux::Input::FocusManager::GetFocusedElement();
            }
            if (auto cur = focused ? focused.try_as<wux::DependencyObject>() : nullptr) {
                return tryWalk(cur);
            }
        } catch (...) {}
        return -1;
    }

    bool FocusUnifiedSlot(wuxc::GridView const& gv, int targetSlot, bool focusLastSubControl = false) {
        auto ensureRowVisible = [&](int slot) {
            if (!m_outerScrollViewer || m_cols <= 0 || m_strideY <= 0.0) return;
            try {
                int row = slot / m_cols;
                double topY = row * m_strideY;
                double botY = topY + m_strideY;
                double curY = m_outerScrollViewer.VerticalOffset();
                double vpH = m_outerScrollViewer.ViewportHeight();
                if (vpH > 10.0) {
                    if (topY < curY) {
                        m_outerScrollViewer.ChangeView(nullptr, topY, nullptr, false);
                    } else if (botY > curY + vpH) {
                        m_outerScrollViewer.ChangeView(nullptr, botY - vpH, nullptr, false);
                    }
                }
            } catch (...) {}
        };

        for (size_t ti = 0; ti < m_overlayTileSlots.size(); ++ti) {
            if (m_overlayTileSlots[ti] == targetSlot) {
                wuxc::Control picked{ nullptr };
                for (const auto& pair : m_overlayTileFocusTargets) {
                    if (pair.second == (int)ti) {
                        picked = pair.first;
                        if (!focusLastSubControl) break;
                    }
                }
                if (picked) {
                    try {
                        ensureRowVisible(targetSlot);
                        picked.Focus(wux::FocusState::Keyboard);
                        return true;
                    } catch (...) { return false; }
                }
            }
        }
        for (size_t n = 0; n < m_nativeTileSlots.size(); ++n) {
            if (m_nativeTileSlots[n] == targetSlot) {
                try {
                    auto cont = gv.ContainerFromIndex((int32_t)n);
                    if (!cont) return false;
                    ensureRowVisible(targetSlot);
                    std::vector<wuxc::Control> btns;
                    CollectFocusableButtons(cont, btns);
                    if (!btns.empty()) {
                        (focusLastSubControl ? btns.back() : btns.front()).Focus(wux::FocusState::Keyboard);
                        return true;
                    }
                    if (auto ctrl = cont.try_as<wuxc::Control>()) {
                        ctrl.Focus(wux::FocusState::Keyboard);
                        return true;
                    }
                } catch (...) { return false; }
            }
        }
        return false;
    }

    bool FocusFirstSliderAfterTiles() {
        try {
            if (m_brightnessRow) {
                if (auto s = FindNativeSlider(m_brightnessRow)) {
                    s.Focus(wux::FocusState::Keyboard);
                    return true;
                }
            }
            if (auto sg = FindNamedElement(L"SlidersGroup")) {
                if (auto s = FindNativeSlider(sg)) {
                    s.Focus(wux::FocusState::Keyboard);
                    return true;
                }
            }
        } catch (...) {}
        return false;
    }

    void HandleUnifiedGridArrowKey(wuxc::GridView const& gv, wux::Input::KeyRoutedEventArgs const& e) {
        if (!m_config.enabled || m_overlayTileFocusTargets.empty()) return;
        auto key = e.Key();
        bool isTab = (key == winrt::Windows::System::VirtualKey::Tab);
        bool isArrow = (key == winrt::Windows::System::VirtualKey::Left ||
                        key == winrt::Windows::System::VirtualKey::Right ||
                        key == winrt::Windows::System::VirtualKey::Up ||
                        key == winrt::Windows::System::VirtualKey::Down);
        if (!isTab && !isArrow) return;

        auto origSrc = e.OriginalSource().try_as<wux::DependencyObject>();
        wuxc::GridViewItem curGvi{ nullptr };
        int curSlot = FindFocusedUnifiedSlot(gv, origSrc, &curGvi);
        if (curSlot < 0) return;

        int cols = (std::max)(1, m_cols);
        int total = (int)(m_nativeTileSlots.size() + m_overlayTileSlots.size());

        if (isTab) {
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;

            if (!curGvi && origSrc) {
                wuxc::Control focusedCtrl{ nullptr };
                auto cur = origSrc;
                int matchedTileIdx = -1;
                int matchedPos = -1;
                for (int up = 0; up < 10 && cur && matchedPos < 0; ++up) {
                    if (auto c = cur.try_as<wuxc::Control>()) {
                        for (size_t k = 0; k < m_overlayTileFocusTargets.size(); ++k) {
                            if (m_overlayTileFocusTargets[k].first == c) {
                                matchedTileIdx = m_overlayTileFocusTargets[k].second;
                                matchedPos = (int)k;
                                break;
                            }
                        }
                    }
                    cur = wuxm::VisualTreeHelper::GetParent(cur);
                }
                if (matchedPos >= 0) {
                    if (!shift && matchedPos + 1 < (int)m_overlayTileFocusTargets.size() &&
                        m_overlayTileFocusTargets[(size_t)(matchedPos + 1)].second == matchedTileIdx) {
                        m_overlayTileFocusTargets[(size_t)(matchedPos + 1)].first.Focus(wux::FocusState::Keyboard);
                        e.Handled(true);
                        return;
                    }
                    if (shift && matchedPos > 0 &&
                        m_overlayTileFocusTargets[(size_t)(matchedPos - 1)].second == matchedTileIdx) {
                        m_overlayTileFocusTargets[(size_t)(matchedPos - 1)].first.Focus(wux::FocusState::Keyboard);
                        e.Handled(true);
                        return;
                    }
                }
            }

            if (curGvi) {
                std::vector<wuxc::Control> subBtns;
                CollectFocusableButtons(curGvi, subBtns);
                if (subBtns.size() > 1) {
                    int subIdx = -1;
                    auto cur = origSrc;
                    for (int up = 0; up < 10 && cur && subIdx < 0; ++up) {
                        if (auto c = cur.try_as<wuxc::Control>()) {
                            for (size_t j = 0; j < subBtns.size(); ++j) {
                                if (subBtns[j] == c) { subIdx = (int)j; break; }
                            }
                        }
                        cur = wuxm::VisualTreeHelper::GetParent(cur);
                    }
                    if (!shift && subIdx >= 0 && subIdx + 1 < (int)subBtns.size()) return;
                    if (shift && subIdx > 0) return;
                }
            }
            int nextSlot = shift ? (curSlot - 1) : (curSlot + 1);
            if (nextSlot >= 0 && nextSlot < total) {
                if (FocusUnifiedSlot(gv, nextSlot, shift)) {
                    e.Handled(true);
                }
            } else if (!shift && nextSlot >= total) {
                if (FocusFirstSliderAfterTiles()) {
                    e.Handled(true);
                }
            }
            return;
        }

        int nextSlot = -1;
        if (key == winrt::Windows::System::VirtualKey::Left) {
            if (curSlot > 0) nextSlot = curSlot - 1;
        } else if (key == winrt::Windows::System::VirtualKey::Right) {
            if (curSlot + 1 < total) nextSlot = curSlot + 1;
        } else if (key == winrt::Windows::System::VirtualKey::Up) {
            if (curSlot - cols >= 0) nextSlot = curSlot - cols;
        } else if (key == winrt::Windows::System::VirtualKey::Down) {
            if (curSlot + cols < total) nextSlot = curSlot + cols;
        }

        if (nextSlot >= 0 && FocusUnifiedSlot(gv, nextSlot, false)) {
            e.Handled(true);
        }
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
            bool isLight = (theme == wux::ElementTheme::Light);
            return wuxm::SolidColorBrush(isLight
                ? winrt::Windows::UI::ColorHelper::FromArgb(0xE4, 0x00, 0x00, 0x00)
                : winrt::Windows::UI::ColorHelper::FromArgb(0xFF, 0xFF, 0xFF, 0xFF));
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

        HookLang lang = ResolveHookLang(m_config.language);
        auto footerMonitorLabels = std::make_shared<std::vector<MonitorLabelEntry>>();
        m_footerStatefulRefreshers.clear();

        for (const auto& act : footerActions) {
            bool isStateful = (act.actionType == L"builtin" && IsStatefulBuiltinKey(act.target));
            bool isWhToggle = IsWebhookToggleAction(act);
            bool isMonitor = (act.actionType == L"builtin" && IsMonitorBuiltinKey(act.target));

            wuxc::Button btn;
            btn.Height(36);
            btn.Padding(wux::ThicknessHelper::FromLengths(10, 0, 10, 0));
            btn.CornerRadius(wux::CornerRadiusHelper::FromUniformRadius(4));
            btn.Background(transparentBrush);
            btn.BorderThickness(wux::ThicknessHelper::FromUniformLength(0));
            btn.FontFamily(uiFont);
            wuxa::AutomationProperties::SetAutomationId(btn, L"WinControlBar.Footer." + act.id);

            wuxc::StackPanel inner;
            inner.Orientation(wuxc::Orientation::Horizontal);
            inner.Spacing(6);
            inner.VerticalAlignment(wux::VerticalAlignment::Center);

            if (isStateful) {
                bool isOn = QueryStatefulBuiltinActive(act.target);
                wuxc::FontIcon iconFi;
                iconFi.FontFamily(wuxm::FontFamily(L"Segoe Fluent Icons"));
                iconFi.Glyph(GetStatefulBuiltinGlyph(act.target, isOn));
                iconFi.FontSize(15);
                iconFi.VerticalAlignment(wux::VerticalAlignment::Center);
                inner.Children().Append(iconFi);

                wuxc::TextBlock tb;
                tb.FontFamily(uiFont);
                tb.Text(GetStatefulBuiltinLabel(act.target, isOn, lang));
                tb.FontSize(12);
                tb.VerticalAlignment(wux::VerticalAlignment::Center);
                inner.Children().Append(tb);

                wuxa::AutomationProperties::SetName(btn, tb.Text());
                std::wstring key = act.target;
                m_footerStatefulRefreshers.push_back([key, iconFi, tb, lang]() {
                    bool cur = QueryStatefulBuiltinActive(key);
                    iconFi.Glyph(GetStatefulBuiltinGlyph(key, cur));
                    tb.Text(GetStatefulBuiltinLabel(key, cur, lang));
                });
                btn.Click([this, act, iconFi, tb, lang](wf::IInspectable const&, wux::RoutedEventArgs const&) {
                    bool nextOn = ToggleStatefulBuiltin(act.target);
                    iconFi.Glyph(GetStatefulBuiltinGlyph(act.target, nextOn));
                    tb.Text(GetStatefulBuiltinLabel(act.target, nextOn, lang));
                    RefreshAllStatefulVisuals();
                    if (act.closeBeforeExecute) {
                        std::thread([]() { DismissControlCenter(); }).detach();
                    }
                });
            } else if (isWhToggle) {
                bool isOn = QueryWebhookToggleActive(act.id);
                inner.Children().Append(CreateCustomIconVisual(act, btn, 15.0, nullptr));

                auto fmtFooterWh = [lang](const std::wstring& title, bool on) -> std::wstring {
                    if (title.empty()) return GetHookOnOffText(lang, on);
                    return title + L" · " + GetHookOnOffText(lang, on);
                };
                wuxc::TextBlock tb;
                tb.FontFamily(uiFont);
                tb.Text(fmtFooterWh(act.title, isOn));
                tb.FontSize(12);
                tb.VerticalAlignment(wux::VerticalAlignment::Center);
                inner.Children().Append(tb);

                wuxa::AutomationProperties::SetName(btn, tb.Text());
                std::wstring id = act.id;
                std::wstring title = act.title;
                m_footerStatefulRefreshers.push_back([id, title, tb, fmtFooterWh]() {
                    bool cur = QueryWebhookToggleActive(id);
                    tb.Text(fmtFooterWh(title, cur));
                });
                btn.Click([this, act, tb, fmtFooterWh](wf::IInspectable const&, wux::RoutedEventArgs const&) {
                    bool nextOn = ToggleWebhookAction(act);
                    tb.Text(fmtFooterWh(act.title, nextOn));
                    RefreshAllStatefulVisuals();
                });
            } else {
                inner.Children().Append(CreateCustomIconVisual(act, btn, 15.0, nullptr));

                ULONGLONG monMs = MonitorSpeedToMs(act.monitorSpeed);
                std::wstring dispText = isMonitor ? FormatMonitorLabel(act.target, lang, monMs) : act.title;
                if (!dispText.empty()) {
                    wuxc::TextBlock tb;
                    tb.FontFamily(uiFont);
                    tb.Text(dispText);
                    tb.FontSize(12);
                    tb.VerticalAlignment(wux::VerticalAlignment::Center);
                    inner.Children().Append(tb);
                    if (isMonitor) footerMonitorLabels->push_back({ tb, act.target, monMs, GetTickCount64() });
                }

                wuxa::AutomationProperties::SetName(btn, dispText);
                btn.Click([act](wf::IInspectable const&, wux::RoutedEventArgs const&) {
                    ExecuteCustomAction(act);
                });
            }

            btn.Content(inner);
            sp.Children().Append(btn);
        }

        EnsureWebhookPollTimerOnUI();

        if (!footerMonitorLabels->empty()) {
            ULONGLONG minMs = 2000;
            for (const auto& m : *footerMonitorLabels) if (m.intervalMs < minMs) minMs = m.intervalMs;
            wux::DispatcherTimer footerTimer;
            footerTimer.Interval(std::chrono::milliseconds(minMs));
            footerTimer.Tick([footerMonitorLabels, lang](wf::IInspectable const&, wf::IInspectable const&) {
                if (!g_ccVisible.load(std::memory_order_relaxed)) return;
                try {
                    ULONGLONG now = GetTickCount64();
                    for (auto& m : *footerMonitorLabels) {
                        if (now - m.lastTick + 50 >= m.intervalMs) {
                            m.lastTick = now;
                            auto nextText = FormatMonitorLabel(m.key, lang, m.intervalMs);
                            if (nextText != m.lastText) {
                                m.lastText = nextText;
                                m.tb.Text(nextText);
                            }
                        }
                    }
                } catch (...) {}
            });
            sp.Unloaded([footerTimer](wf::IInspectable const&, wux::RoutedEventArgs const&) {
                try { footerTimer.Stop(); } catch (...) {}
            });
            footerTimer.Start();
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

            std::unordered_set<std::wstring> folderIdSet;
            for (const auto& act : m_config.customActions) {
                if (act.actionType == L"folder") folderIdSet.insert(act.id);
            }

            std::vector<CustomActionConfig> tileActions;
            std::vector<CustomActionConfig> footerActions;
            for (const auto& act : m_config.customActions) {
                if (!act.enabled) continue;
                bool isFolder = (act.actionType == L"folder");
                if (!isFolder && !act.folderId.empty() && folderIdSet.count(act.folderId)) {
                    continue;
                }
                if (!isFolder && act.placement == L"footer") {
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
            m_nativeTileSlots = nativeUnifiedSlots;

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
                DWORD w = hEvent ? WaitForSingleObject(hEvent, 5000) : (Sleep(5000), WAIT_TIMEOUT);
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
