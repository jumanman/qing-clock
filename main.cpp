// ============================================================================
// 毫秒悬浮时钟
// ----------------------------------------------------------------------------
// 一个 Win32 悬浮窗程序，在桌面最上层显示当前时间，精确到毫秒。
//   * 无边框、半透明圆角背景、抗锯齿文字（分层窗口 + GDI+）
//   * 左键拖动移动位置，右键弹出设置菜单
//   * 支持显示日期/星期、12/24 小时制、字号、背景透明度、总在最前、鼠标穿透
//   * 设置与窗口位置保存在 exe 同目录的 settings.ini
//   * 全局热键 Ctrl+Alt+T 切换鼠标穿透（防止锁定后无法操作）
// ============================================================================

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include <algorithm>
using std::max;
using std::min;

#include <windows.h>
#include <objidl.h>   // GDI+ 头文件依赖 IStream / PROPID，WIN32_LEAN_AND_MEAN 会排除它
#include <timeapi.h>  // timeBeginPeriod / timeEndPeriod，WIN32_LEAN_AND_MEAN 会排除它
#include <shellapi.h> // Shell_NotifyIcon，托盘图标
#include <gdiplus.h>
#include <cmath>
#include <cerrno>     // errno / ERANGE，用于校验 wcstol 溢出
#include <climits>    // INT_MAX / INT_MIN，用于校验窄化截断
#include <cwchar>

#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")

namespace {

// ---------------------------------------------------------------------------
// 常量
// ---------------------------------------------------------------------------

const wchar_t* const kClassName = L"FloatingLightClock";
const wchar_t* const kAppTitle  = L"轻-Clock";
// 单实例互斥量名称，带 Local\ 前缀限定在当前登录会话内
const wchar_t* const kMutexName = L"Local\\LightClock.SingleInstance";
// 开机自启只能通过注册表 Run 键实现，配置项本身存在 exe 同目录的 settings.ini
const wchar_t* const kRunPath   = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t* const kRunValue  = L"LightClock";
// 程序更名前的自启项名称。老版本用它写入，升级后需要清掉，
// 否则注册表里会留下指向旧路径的失效项。
const wchar_t* const kRunValueLegacy = L"FloatingMillisecondClock";

const UINT_PTR kTimerRedraw = 1;
// 刷新间隔随「显示毫秒」联动。毫秒要高频刷新才平滑；
// 只显示到秒时时间每秒才变一次，按「距下一个整秒」动态设置定时器，
// 既保持低频又能准时跳秒，不会出现固定周期轮询带来的滞后。
const int      kRedrawMsWithMs   = 10;    // 显示毫秒：约 100 帧/秒
// 秒边界对齐时额外留的余量，确保定时器触发时系统时间已跨过整秒
const int      kSecondAlignSlackMs = 8;
const int      kHotkeyLock  = 0x4C4B;

// 托盘图标
const UINT      kTrayIconId     = 1;
const UINT      kMsgTray         = WM_APP + 2;   // 托盘回调消息
const UINT      kTrayRefreshMs   = 1000;          // 托盘提示文字刷新间隔
const UINT_PTR  kTimerTray       = 2;

// 单实例激活消息：新启动的进程用它请求已有实例激活自身。
// 由已有实例处理，避免新进程在配置尚未加载时改写 settings.ini。
const UINT kMsgActivate = WM_APP + 1;

// 激活时高亮边框的持续时间。窗口带 WS_EX_TOOLWINDOW 且无任务栏按钮，
// FlashWindow 只会闪任务栏按钮因而完全不可见，改用边框高亮做视觉提示。
const ULONGLONG kHighlightMs = 1200;

// 字号档位（逻辑像素，实际渲染时按系统 DPI 缩放）
const int kFontSizes[] = { 18, 22, 26, 32, 40, 52 };
const int kFontCount   = static_cast<int>(_countof(kFontSizes));

// 背景不透明度档位
const int kAlphaLevels[] = { 255, 220, 180, 140, 100, 60 };
const int kAlphaCount    = static_cast<int>(_countof(kAlphaLevels));

// 配色。集中在此便于统一调整主题，避免散落在绘制代码里的魔法数字。
const BYTE kColorBgR = 18,  kColorBgG = 20,  kColorBgB = 26;   // 背景底色
const BYTE kColorBorderR = 110, kColorBorderG = 120, kColorBorderB = 140; // 边框
const BYTE kColorTimeR = 240, kColorTimeG = 245, kColorTimeB = 250;       // 时间文字
const BYTE kColorDateR = 165, kColorDateG = 175, kColorDateB = 190;       // 日期文字
const BYTE kColorHighlightR = 90, kColorHighlightG = 170, kColorHighlightB = 255; // 激活高亮
// 日期文字透明度与背景透明度基线的加成，保持原视觉比例
const BYTE kDateTextAlpha    = 210;
const BYTE kBorderAlphaBoost = 30;

// 菜单命令 ID。顺序与菜单中出现的顺序一致，退出永远在最后。
enum MenuCommand : UINT {
    kCmdShowDate = 1001,
    kCmdShowWeek,
    kCmdShowMs,
    kCmdHour24,
    kCmdTopmost,
    kCmdLock,
    kCmdAutoStart,
    kCmdResetPos,
    kCmdExit,
    kCmdFontBase  = 1100,
    kCmdAlphaBase = 1200,
};

// ---------------------------------------------------------------------------
// 配置
// ---------------------------------------------------------------------------

struct Settings {
    bool hasPos    = false;
    int  posX      = 0;
    int  posY      = 0;
    bool showDate  = true;
    bool showWeek  = true;
    bool showMs    = true;
    bool hour24    = true;
    int  fontPx    = 26;
    int  bgAlpha   = 180;
    bool topmost   = true;
    bool locked    = false;
    bool autoStart = false;
};

Settings g_cfg;

// ---------------------------------------------------------------------------
// 全局状态
// ---------------------------------------------------------------------------

HWND      g_hwnd     = nullptr;
ULONG_PTR g_gdiToken = 0;

Gdiplus::Font*     g_fontTime = nullptr;
Gdiplus::Font*     g_fontDate = nullptr;
Gdiplus::Bitmap*   g_canvas   = nullptr;
Gdiplus::Graphics* g_gfx      = nullptr;

HDC     g_memDC  = nullptr;
HBITMAP g_dib    = nullptr;
HGDIOBJ g_oldBmp = nullptr;
void*   g_bits   = nullptr;
int     g_bufW   = 0;
int     g_bufH   = 0;

// 屏幕 DC 缓存。Paint 每帧都要用它做 UpdateLayeredWindow 与建画布，
// 每帧 GetDC/ReleaseDC 会反复申请释放 GDI 句柄，这里复用一份。
HDC g_screenDC = nullptr;

HDC GetCachedScreenDC()
{
    if (g_screenDC == nullptr) {
        g_screenDC = GetDC(nullptr);
    }
    return g_screenDC;
}

void ReleaseCachedScreenDC()
{
    if (g_screenDC != nullptr) {
        ReleaseDC(nullptr, g_screenDC);
        g_screenDC = nullptr;
    }
}

POINT g_pos {};
bool  g_posReady = false;
bool  g_dragging = false;
POINT g_dragCursor {};

// 高亮结束时刻（GetTickCount64 毫秒）。0 表示当前不高亮。
ULONGLONG g_highlightUntil = 0;
POINT g_dragOrigin {};

// 布局缓存：只在影响尺寸的配置变化时重算
struct Layout {
    int   width  = 0;
    int   height = 0;
    float padX   = 0.0f;
    float padY   = 0.0f;
    Gdiplus::RectF timeRect;
    Gdiplus::RectF dateRect;
};

Layout g_layout;
bool   g_layoutDirty = true;

// 绘制脏检查：记录上一帧实际画出的内容与外观参数。
// 若本帧与上一帧完全相同，说明画面不会有任何变化，
// 直接跳过整帧绘制与 UpdateLayeredWindow 提交。
struct PaintKey {
    wchar_t time[64];
    wchar_t date[96];
    int     fontPx;
    int     bgAlpha;
    POINT   pos;        // 位置变化也要重新提交，否则窗口不会移动
    bool    valid;      // false 表示尚未绘制过
};

PaintKey g_lastPaint {};

// 背景圆角路径缓存。只随窗口尺寸变化，尺寸不变时复用同一份路径。
// 用指针延迟创建：GDI+ 全局对象不能在 GdiplusStartup 之前构造。
Gdiplus::GraphicsPath* g_bgPath = nullptr;
int g_bgPathWidth  = 0;
int g_bgPathHeight = 0;

// 绘制用的 GDI+ 对象缓存。Paint 每秒执行约 100 次，这些对象每帧重建
// 会产生大量临时资源，且参数固定不变，因此只创建一次。
Gdiplus::StringFormat* g_textFormat = nullptr;

// 在 GDI+ 初始化之后创建缓存的绘制对象
void InitPaintResources()
{
    if (g_textFormat == nullptr) {
        g_textFormat = new Gdiplus::StringFormat();
        g_textFormat->SetAlignment(Gdiplus::StringAlignmentCenter);
        g_textFormat->SetLineAlignment(Gdiplus::StringAlignmentCenter);
        g_textFormat->SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    }
}

void FreePaintResources()
{
    delete g_textFormat;
    g_textFormat = nullptr;

    delete g_bgPath;
    g_bgPath = nullptr;
    g_bgPathWidth = 0;
    g_bgPathHeight = 0;
}

// ---------------------------------------------------------------------------
// 配置文件读写（settings.ini，与 exe 放在同一目录）
// ---------------------------------------------------------------------------

const wchar_t* const kIniSection = L"Settings";
const wchar_t* const kIniName    = L"settings.ini";

// 配置文件路径缓冲区大小。定义在此统一 GetIniPath 的输入与输出契约，
// 避免调用方各自写不同尺寸造成困惑。
const size_t kIniPathCch = MAX_PATH * 2;

// 取 exe 所在目录下的 settings.ini 完整路径。
// 要求 buf 至少 kIniPathCch 个 wchar_t。
bool GetIniPath(wchar_t* buf, size_t cch)
{
    if (cch < kIniPathCch) {
        return false;
    }

    wchar_t path[kIniPathCch] = {};
    const DWORD n = GetModuleFileNameW(nullptr, path, _countof(path));
    if (n == 0 || n >= _countof(path)) {
        return false;
    }

    wchar_t* slash = wcsrchr(path, L'\\');
    if (slash == nullptr) {
        return false;
    }
    *(slash + 1) = L'\0';

    return swprintf_s(buf, cch, L"%s%s", path, kIniName) > 0;
}

// 读取一个整数值；键不存在或内容非法时返回 false，调用方保留默认值
bool ReadIniValue(const wchar_t* iniPath, const wchar_t* key, int* out)
{
    wchar_t text[64] = {};
    const DWORD n = GetPrivateProfileStringW(kIniSection, key, L"", text,
                                             _countof(text), iniPath);
    if (n == 0 || text[0] == L'\0') {
        return false;
    }

    wchar_t* end = nullptr;
    errno = 0;
    const long value = wcstol(text, &end, 10);

    // end == text 表示没有解析出任何数字；
    // ERANGE 表示溢出，此时 value 是 LONG_MAX / LONG_MIN，强转 int 会截断成意外值
    if (end == text || errno == ERANGE) {
        return false;
    }

    // 再挡一层 int 范围的边界，避免 LONG 到 int 的窄化截断
    if (value > INT_MAX || value < INT_MIN) {
        return false;
    }

    *out = static_cast<int>(value);
    return true;
}

void WriteIniValue(const wchar_t* iniPath, const wchar_t* key, int value)
{
    wchar_t text[32] = {};
    swprintf_s(text, L"%d", value);
    WritePrivateProfileStringW(kIniSection, key, text, iniPath);
}

void LoadSettings()
{
    wchar_t ini[kIniPathCch] = {};
    if (!GetIniPath(ini, _countof(ini))) {
        return;
    }

    int v = 0;
    if (ReadIniValue(ini, L"hasPos", &v))   g_cfg.hasPos   = (v != 0);
    if (ReadIniValue(ini, L"posX", &v))     g_cfg.posX     = v;
    if (ReadIniValue(ini, L"posY", &v))     g_cfg.posY     = v;
    if (ReadIniValue(ini, L"showDate", &v)) g_cfg.showDate = (v != 0);
    if (ReadIniValue(ini, L"showWeek", &v)) g_cfg.showWeek = (v != 0);
    if (ReadIniValue(ini, L"showMs", &v))   g_cfg.showMs   = (v != 0);
    if (ReadIniValue(ini, L"hour24", &v))   g_cfg.hour24   = (v != 0);
    if (ReadIniValue(ini, L"fontPx", &v))   g_cfg.fontPx   = v;
    if (ReadIniValue(ini, L"bgAlpha", &v))  g_cfg.bgAlpha  = v;
    if (ReadIniValue(ini, L"topmost", &v))  g_cfg.topmost  = (v != 0);
    if (ReadIniValue(ini, L"locked", &v))   g_cfg.locked   = (v != 0);

    // 越界值兜底，避免手工改配置文件导致绘制异常
    if (g_cfg.fontPx < 10 || g_cfg.fontPx > 200) g_cfg.fontPx = 26;
    if (g_cfg.bgAlpha < 0 || g_cfg.bgAlpha > 255) g_cfg.bgAlpha = 180;
}

void SaveSettings()
{
    wchar_t ini[kIniPathCch] = {};
    if (!GetIniPath(ini, _countof(ini))) {
        return;
    }

    // 写入前以窗口实际位置为准。g_pos 是运行时唯一权威值，
    // 夹取或拖动后可能已与 g_cfg 不同步，直接写 g_cfg 会存下过期坐标。
    if (g_posReady) {
        g_cfg.posX = g_pos.x;
        g_cfg.posY = g_pos.y;
        g_cfg.hasPos = true;
    }

    WriteIniValue(ini, L"hasPos", g_cfg.hasPos ? 1 : 0);
    WriteIniValue(ini, L"posX", g_cfg.posX);
    WriteIniValue(ini, L"posY", g_cfg.posY);
    WriteIniValue(ini, L"showDate", g_cfg.showDate ? 1 : 0);
    WriteIniValue(ini, L"showWeek", g_cfg.showWeek ? 1 : 0);
    WriteIniValue(ini, L"showMs", g_cfg.showMs ? 1 : 0);
    WriteIniValue(ini, L"hour24", g_cfg.hour24 ? 1 : 0);
    WriteIniValue(ini, L"fontPx", g_cfg.fontPx);
    WriteIniValue(ini, L"bgAlpha", g_cfg.bgAlpha);
    WriteIniValue(ini, L"topmost", g_cfg.topmost ? 1 : 0);
    WriteIniValue(ini, L"locked", g_cfg.locked ? 1 : 0);
}

// ---------------------------------------------------------------------------
// 开机自启
// ---------------------------------------------------------------------------

bool IsAutoStartEnabled()
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunPath, 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return false;
    }

    wchar_t buf[MAX_PATH * 2] = {};
    DWORD size = sizeof(buf);
    DWORD type = 0;
    const bool found = RegQueryValueExW(key, kRunValue, nullptr, &type,
                                        reinterpret_cast<LPBYTE>(buf), &size) == ERROR_SUCCESS;
    RegCloseKey(key);
    return found && type == REG_SZ && buf[0] != L'\0';
}

void ApplyAutoStart()
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunPath, 0, nullptr, 0,
                        KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
        return;
    }

    if (g_cfg.autoStart) {
        wchar_t path[MAX_PATH] = {};
        if (GetModuleFileNameW(nullptr, path, _countof(path)) > 0) {
            wchar_t quoted[MAX_PATH + 4] = {};
            swprintf_s(quoted, L"\"%s\"", path);
            RegSetValueExW(key, kRunValue, 0, REG_SZ,
                           reinterpret_cast<const BYTE*>(quoted),
                           static_cast<DWORD>((wcslen(quoted) + 1) * sizeof(wchar_t)));
        }
    } else {
        RegDeleteValueW(key, kRunValue);
    }

    RegCloseKey(key);
}

// 清理更名前的旧自启项。
// 旧项指向旧 exe 路径，升级后若不清掉，用户会看到菜单里「开机自动启动」未勾选，
// 但开机仍被旧项拉起来，且旧项本身可能已失效。
void RemoveLegacyAutoStart()
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunPath, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) {
        return;
    }

    // 删除不存在的值会返回 ERROR_FILE_NOT_FOUND，属正常情况，无需处理
    RegDeleteValueW(key, kRunValueLegacy);
    RegCloseKey(key);
}

// ---------------------------------------------------------------------------
// 时间
// ---------------------------------------------------------------------------

// 取本地时间，保留毫秒。GetSystemTimePreciseAsFileTime 提供亚毫秒精度，
// 用 FileTimeToSystemTime 转换后 wMilliseconds 是真实毫秒而非 15.6ms 取整值。
void GetLocalPreciseTime(SYSTEMTIME* st)
{
    FILETIME ft {};
    GetSystemTimePreciseAsFileTime(&ft);

    SYSTEMTIME utc {};
    FileTimeToSystemTime(&ft, &utc);

    if (!SystemTimeToTzSpecificLocalTime(nullptr, &utc, st)) {
        *st = utc;
    }
}

// 返回 0=星期日 … 6=星期六
int WeekdayIndex(const SYSTEMTIME& st)
{
    SYSTEMTIME day = st;
    day.wHour = 0;
    day.wMinute = 0;
    day.wSecond = 0;
    day.wMilliseconds = 0;

    FILETIME ft {};
    if (!SystemTimeToFileTime(&day, &ft)) {
        return 0;
    }

    ULARGE_INTEGER u {};
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;

    // 1601-01-01 为星期一，days 为自该日起的天数
    const ULONGLONG days = u.QuadPart / 864000000000ULL;
    return static_cast<int>((days + 1) % 7);
}

// 时间文本由调用方传入已取好的时间，避免同一帧内时间与日期来自不同时刻。
// 例如跨日边界时，分别取时间会出现「00:00:00.001 配昨天的日期」。
void BuildTimeText(const SYSTEMTIME& st, wchar_t* buf, size_t cch)
{
    int hour = st.wHour;
    const wchar_t* suffix = L"";
    if (!g_cfg.hour24) {
        suffix = (hour < 12) ? L" 上午" : L" 下午";
        hour %= 12;
        if (hour == 0) {
            hour = 12;
        }
    }

    if (g_cfg.showMs) {
        swprintf_s(buf, cch, L"%02d:%02d:%02d.%03d%s",
                   hour, st.wMinute, st.wSecond, st.wMilliseconds, suffix);
    } else {
        swprintf_s(buf, cch, L"%02d:%02d:%02d%s", hour, st.wMinute, st.wSecond, suffix);
    }
}

void BuildDateText(const SYSTEMTIME& st, wchar_t* buf, size_t cch)
{
    static const wchar_t* const kWeekNames[] = {
        L"星期日", L"星期一", L"星期二", L"星期三",
        L"星期四", L"星期五", L"星期六"
    };

    const wchar_t* week = kWeekNames[WeekdayIndex(st)];

    // 日期与星期是两个独立开关，任一开启都需要输出内容
    if (g_cfg.showDate && g_cfg.showWeek) {
        swprintf_s(buf, cch, L"%04d-%02d-%02d %s", st.wYear, st.wMonth, st.wDay, week);
    } else if (g_cfg.showDate) {
        swprintf_s(buf, cch, L"%04d-%02d-%02d", st.wYear, st.wMonth, st.wDay);
    } else if (g_cfg.showWeek) {
        swprintf_s(buf, cch, L"%s", week);
    } else {
        buf[0] = L'\0';
    }
}

// ---------------------------------------------------------------------------
// 字体
// ---------------------------------------------------------------------------

Gdiplus::Font* CreateFontSafe(const wchar_t* family, const wchar_t* fallback, float px)
{
    Gdiplus::Font* font = new Gdiplus::Font(family, px, Gdiplus::FontStyleRegular,
                                            Gdiplus::UnitPixel);
    if (font->GetLastStatus() != Gdiplus::Ok) {
        delete font;
        font = new Gdiplus::Font(fallback, px, Gdiplus::FontStyleRegular,
                                 Gdiplus::UnitPixel);
    }
    return font;
}

// 自适应缩放系数。字号档位在小屏幕或高缩放下可能让窗口超出工作区，
// 此时按比例缩小，保证整个窗口始终完整可见。1.0 表示不缩放。
float g_fitScale = 1.0f;

// 缩放下限。再小就没法阅读了，宁可有轻微裁切也不再缩。
const float kMinFitScale = 0.4f;

// 按指定 DPI 重建字体。dpi 传 0 时取窗口所在显示器的实际 DPI，
// 这样跨不同缩放的显示器拖动后字号仍与系统一致。
void RebuildFonts(UINT dpi = 0)
{
    delete g_fontTime;
    g_fontTime = nullptr;
    delete g_fontDate;
    g_fontDate = nullptr;

    if (dpi == 0) {
        // GetDpiForWindow 在 Win10 1607 起可用，失败时退回系统 DPI
        dpi = (g_hwnd != nullptr) ? GetDpiForWindow(g_hwnd) : 0;
        if (dpi == 0) {
            HDC hdc = GetDC(nullptr);
            dpi = static_cast<UINT>(GetDeviceCaps(hdc, LOGPIXELSY));
            ReleaseDC(nullptr, hdc);
        }
    }

    const float scale = (dpi > 0) ? (static_cast<float>(dpi) / 96.0f) : 1.0f;
    const float basePx = static_cast<float>(g_cfg.fontPx) * scale * g_fitScale;
    const float timePx = max(10.0f, basePx);
    const float datePx = max(11.0f, basePx * 0.52f);

    // 时间用等宽字体，毫秒跳动时整体宽度不变，避免文字左右抖动
    g_fontTime = CreateFontSafe(L"Consolas", L"Segoe UI", timePx);
    // 日期含中文，用雅黑保证字形完整
    g_fontDate = CreateFontSafe(L"Microsoft YaHei UI", L"Microsoft YaHei", datePx);
}

// ---------------------------------------------------------------------------
// 布局
// ---------------------------------------------------------------------------

// 取指定位置所在显示器的工作区。
// SPI_GETWORKAREA 固定返回主显示器工作区，多显示器下会把窗口强行拉回主屏，
// 因此这里按坐标定位到实际显示器。任务栏位置不同也能正确避开。
RECT GetWorkAreaAt(POINT pt)
{
    MONITORINFO mi {};
    mi.cbSize = sizeof(mi);

    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    if (mon != nullptr && GetMonitorInfoW(mon, &mi)) {
        return mi.rcWork;
    }

    // 取不到时退回主显示器工作区，保证仍有可用范围
    RECT fallback {};
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &fallback, 0)) {
        fallback = RECT { 0, 0, GetSystemMetrics(SM_CXSCREEN),
                                 GetSystemMetrics(SM_CYSCREEN) };
    }
    return fallback;
}

void ComputeLayout(Gdiplus::Graphics& g, Layout* L)
{
    // 日期行在「日期」或「星期」任一开启时都要占位
    const bool hasSubLine = g_cfg.showDate || g_cfg.showWeek;

    // 用固定宽度的模板串测量，实际内容宽度不会超过模板，窗口尺寸因此保持稳定。
    // 模板与 BuildTimeText 的输出格式保持一致，否则隐藏毫秒后窗口会留白。
    const wchar_t* timeTemplate;
    if (g_cfg.showMs) {
        timeTemplate = g_cfg.hour24 ? L"00:00:00.000" : L"00:00:00.000 上午";
    } else {
        timeTemplate = g_cfg.hour24 ? L"00:00:00" : L"00:00:00 上午";
    }
    const wchar_t* subTemplate;
    if (g_cfg.showDate && g_cfg.showWeek) {
        subTemplate = L"0000-00-00 星期三";
    } else if (g_cfg.showDate) {
        subTemplate = L"0000-00-00";
    } else {
        subTemplate = L"星期三";
    }

    Gdiplus::RectF bounds {};
    g.MeasureString(timeTemplate, -1, g_fontTime, Gdiplus::PointF(0.0f, 0.0f), &bounds);
    const float timeW = bounds.Width;
    const float timeH = bounds.Height;

    float dateW = 0.0f;
    float dateH = 0.0f;
    if (hasSubLine) {
        g.MeasureString(subTemplate, -1, g_fontDate, Gdiplus::PointF(0.0f, 0.0f), &bounds);
        dateW = bounds.Width;
        dateH = bounds.Height;
    }

    const float padX = max(12.0f, static_cast<float>(g_cfg.fontPx) * 0.70f);
    const float padY = max(8.0f, static_cast<float>(g_cfg.fontPx) * 0.42f);
    const float gap = hasSubLine ? max(2.0f, static_cast<float>(g_cfg.fontPx) * 0.08f) : 0.0f;

    const float contentW = max(timeW, dateW);
    const float contentH = timeH + (hasSubLine ? (dateH + gap) : 0.0f);

    L->padX = padX;
    L->padY = padY;
    L->width = static_cast<int>(ceilf(contentW + padX * 2.0f));
    L->height = static_cast<int>(ceilf(contentH + padY * 2.0f));

    float y = padY;
    L->timeRect = Gdiplus::RectF(padX, y, contentW, timeH);
    y += timeH + gap;
    L->dateRect = hasSubLine ? Gdiplus::RectF(padX, y, contentW, dateH)
                             : Gdiplus::RectF(0.0f, 0.0f, 0.0f, 0.0f);
}

void UpdateLayoutIfNeeded()
{
    if (!g_layoutDirty) {
        return;
    }

    HDC hdc = GetDC(nullptr);
    {
        Gdiplus::Graphics measure(hdc);
        measure.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);

        // 字号档位固定，靠缩放系数适配小屏幕或高缩放：窗口超出所在显示器
        // 工作区时需要按比例缩小，保证整个窗口完整可见。
        const RECT workArea = GetWorkAreaAt(g_pos);
        const int availW = static_cast<int>(workArea.right - workArea.left);
        const int availH = static_cast<int>(workArea.bottom - workArea.top);

        // 先按 1.0 测一次，确认是否需要缩放。
        // 若上一轮曾缩放过，字体仍是按旧系数建的，需先重建回 1.0。
        if (g_fitScale != 1.0f) {
            g_fitScale = 1.0f;
            RebuildFonts();
        }
        ComputeLayout(measure, &g_layout);

        // 只在确实超限时才缩放。缩放系数按超出比例直接算出，
        // 避免逐次乘以 0.85 反复重建字体。
        if (g_layout.width > availW || g_layout.height > availH) {
            float ratio = 1.0f;
            if (availW > 0 && g_layout.width > availW) {
                ratio = min(ratio, static_cast<float>(availW) / g_layout.width);
            }
            if (availH > 0 && g_layout.height > availH) {
                ratio = min(ratio, static_cast<float>(availH) / g_layout.height);
            }

            // 留一点余量，避免浮点取整后仍超出边界；同时不低于下限
            g_fitScale = max(kMinFitScale, ratio * 0.98f);
            RebuildFonts();
            ComputeLayout(measure, &g_layout);
        }
    }
    ReleaseDC(nullptr, hdc);

    g_layoutDirty = false;
}

// ---------------------------------------------------------------------------
// 离屏画布
// ---------------------------------------------------------------------------

void ReleaseCanvas()
{
    delete g_gfx;
    g_gfx = nullptr;
    delete g_canvas;
    g_canvas = nullptr;

    if (g_memDC) {
        if (g_oldBmp) {
            SelectObject(g_memDC, g_oldBmp);
            g_oldBmp = nullptr;
        }
        DeleteDC(g_memDC);
        g_memDC = nullptr;
    }
    if (g_dib) {
        DeleteObject(g_dib);
        g_dib = nullptr;
    }

    g_bits = nullptr;
    g_bufW = 0;
    g_bufH = 0;
}

bool EnsureCanvas(int w, int h)
{
    if (w <= 0 || h <= 0) {
        return false;
    }
    if (g_canvas && w == g_bufW && h == g_bufH) {
        return true;
    }

    ReleaseCanvas();

    HDC screen = GetCachedScreenDC();
    g_memDC = CreateCompatibleDC(screen);

    BITMAPINFO bmi {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;          // 负数表示自上而下
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    g_dib = CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, &g_bits, nullptr, 0);

    if (!g_dib || !g_bits) {
        ReleaseCanvas();
        return false;
    }

    g_oldBmp = SelectObject(g_memDC, g_dib);

    // 预乘 alpha 的 32 位位图，分层窗口要求
    g_canvas = new Gdiplus::Bitmap(w, h, w * 4, PixelFormat32bppPARGB,
                                   static_cast<BYTE*>(g_bits));
    if (g_canvas->GetLastStatus() != Gdiplus::Ok) {
        ReleaseCanvas();
        return false;
    }

    g_gfx = new Gdiplus::Graphics(g_canvas);
    if (g_gfx->GetLastStatus() != Gdiplus::Ok) {
        ReleaseCanvas();
        return false;
    }

    g_bufW = w;
    g_bufH = h;
    return true;
}

// ---------------------------------------------------------------------------
// 绘制
// ---------------------------------------------------------------------------

// 把窗口位置约束在可见区域内，避免拖出屏幕后无法找回。
// 以窗口中心点判定所属显示器：拖到另一块屏幕时，只要窗口主体已进入该屏，
// 就按该屏的工作区约束，而不是按左上角所在的旧屏幕。
// 返回位置是否被调整过，调用方可据此决定是否需要回写配置。
bool ClampPositionToScreen()
{
    POINT center {
        g_pos.x + g_layout.width / 2,
        g_pos.y + g_layout.height / 2
    };
    const RECT workArea = GetWorkAreaAt(center);

    const int maxX = static_cast<int>(workArea.right) - g_layout.width;
    const int maxY = static_cast<int>(workArea.bottom) - g_layout.height;

    const int minX = static_cast<int>(workArea.left);
    const int minY = static_cast<int>(workArea.top);

    // g_pos 的成员类型是 LONG，与 int 混用会让 std::min/max 模板推导失败，
    // 因此统一在 int 域内计算后再写回。
    const int curX = static_cast<int>(g_pos.x);
    const int curY = static_cast<int>(g_pos.y);

    // 把坐标夹在 [min, max] 区间内。窗口比工作区还大时 max < min，
    // 此时取 min，保证窗口左上角不会跑到工作区之外。
    const int newX = min(max(curX, minX), max(maxX, minX));
    const int newY = min(max(curY, minY), max(maxY, minY));

    g_pos.x = newX;
    g_pos.y = newY;

    return newX != curX || newY != curY;
}

void AddRoundRect(Gdiplus::GraphicsPath* path, float x, float y,
                  float w, float h, float radius)
{
    const float d = radius * 2.0f;
    if (radius <= 0.0f || w < d || h < d) {
        path->AddRectangle(Gdiplus::RectF(x, y, w, h));
        return;
    }

    path->AddArc(x, y, d, d, 180.0f, 90.0f);
    path->AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path->AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path->AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path->CloseFigure();
}

void Paint()
{
    if (!g_hwnd || !g_fontTime || !g_fontDate || !g_textFormat) {
        return;
    }

    UpdateLayoutIfNeeded();

    if (!EnsureCanvas(g_layout.width, g_layout.height)) {
        return;
    }

    // 位置初始化必须早于脏检查：首次绘制要先把位置落到配置或默认位置
    if (!g_posReady) {
        if (g_cfg.hasPos) {
            g_pos.x = g_cfg.posX;
            g_pos.y = g_cfg.posY;
        } else {
            // 首次运行放到光标所在显示器的右上角，多屏时不会跑到别的屏幕上
            POINT cursor {};
            GetCursorPos(&cursor);
            const RECT workArea = GetWorkAreaAt(cursor);
            g_pos.x = static_cast<int>(workArea.right) - g_layout.width - 48;
            g_pos.y = static_cast<int>(workArea.top) + 48;
            g_cfg.hasPos = true;
            g_cfg.posX = g_pos.x;
            g_cfg.posY = g_pos.y;
        }
        g_posReady = true;
    }

    // 分辨率、字号或 DPI 变化后窗口可能超出可见范围，绘制前统一约束。
    // 位置被调整时同步回配置并落盘，避免配置文件里留下超界的坐标。
    // 夹取只在真正发生位移时返回 true，因此不会造成每帧写盘。
    if (ClampPositionToScreen()) {
        g_cfg.posX = g_pos.x;
        g_cfg.posY = g_pos.y;
        g_cfg.hasPos = true;
        SaveSettings();
    }

    wchar_t timeBuf[64] = {};
    wchar_t dateBuf[96] = {};
    // 同一帧内只取一次时间，保证时间行与日期行严格对应同一时刻
    SYSTEMTIME now {};
    GetLocalPreciseTime(&now);
    BuildTimeText(now, timeBuf, _countof(timeBuf));
    BuildDateText(now, dateBuf, _countof(dateBuf));

    // 脏检查：内容、外观与位置都没变时不重绘。
    // 高亮进行中要持续刷新，以便高亮边框到期后能被擦除。
    // 注意：布局变化（显示日期/星期/毫秒、12-24 小时制）会改变 timeBuf 或
    // dateBuf 的内容，下面的字符串比较自然会判定为不同，无需额外判断布局脏标记。
    const bool highlightActive = (g_highlightUntil != 0);
    const bool sameAsLast =
        g_lastPaint.valid &&
        g_cfg.fontPx  == g_lastPaint.fontPx &&
        g_cfg.bgAlpha == g_lastPaint.bgAlpha &&
        g_pos.x == g_lastPaint.pos.x &&
        g_pos.y == g_lastPaint.pos.y &&
        wcscmp(timeBuf, g_lastPaint.time) == 0 &&
        wcscmp(dateBuf, g_lastPaint.date) == 0;

    if (sameAsLast && !highlightActive) {
        return;
    }

    Gdiplus::Graphics& g = *g_gfx;
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    g.Clear(Gdiplus::Color(0, 0, 0, 0));

    const float w = static_cast<float>(g_layout.width);
    const float h = static_cast<float>(g_layout.height);
    const float inset = 0.5f;

    // 背景路径只依赖窗口尺寸，尺寸不变时复用，避免每帧重算四个圆角弧
    if (g_bgPath == nullptr) {
        g_bgPath = new Gdiplus::GraphicsPath();
        g_bgPathWidth = 0;
        g_bgPathHeight = 0;
    }
    if (g_bgPathWidth != g_layout.width || g_bgPathHeight != g_layout.height) {
        g_bgPath->Reset();
        AddRoundRect(g_bgPath, inset, inset, w - inset * 2.0f, h - inset * 2.0f,
                     min(w, h) * 0.24f);
        g_bgPathWidth  = g_layout.width;
        g_bgPathHeight = g_layout.height;
    }
    const Gdiplus::GraphicsPath& background = *g_bgPath;

    Gdiplus::SolidBrush backBrush(Gdiplus::Color(
        static_cast<BYTE>(g_cfg.bgAlpha), kColorBgR, kColorBgG, kColorBgB));
    g.FillPath(&backBrush, &background);

    if (g_cfg.bgAlpha > 30) {
        Gdiplus::Pen border(Gdiplus::Color(
            static_cast<BYTE>(min(255, g_cfg.bgAlpha + kBorderAlphaBoost)),
            kColorBorderR, kColorBorderG, kColorBorderB), 1.0f);
        g.DrawPath(&border, &background);
    }

    // 被另一个进程激活时，用明亮的粗边框提示窗口位置
    if (g_highlightUntil != 0) {
        if (GetTickCount64() < g_highlightUntil) {
            Gdiplus::Pen highlight(Gdiplus::Color(255,
                kColorHighlightR, kColorHighlightG, kColorHighlightB), 3.0f);
            g.DrawPath(&highlight, &background);
        } else {
            g_highlightUntil = 0;
        }
    }

    Gdiplus::SolidBrush timeBrush(Gdiplus::Color(255,
        kColorTimeR, kColorTimeG, kColorTimeB));
    g.DrawString(timeBuf, -1, g_fontTime, g_layout.timeRect, g_textFormat, &timeBrush);

    if (dateBuf[0] != L'\0') {
        Gdiplus::SolidBrush dateBrush(Gdiplus::Color(kDateTextAlpha,
            kColorDateR, kColorDateG, kColorDateB));
        g.DrawString(dateBuf, -1, g_fontDate, g_layout.dateRect, g_textFormat, &dateBrush);
    }

    HDC screen = GetCachedScreenDC();
    POINT dst { g_pos.x, g_pos.y };
    POINT src { 0, 0 };
    SIZE size { g_layout.width, g_layout.height };
    BLENDFUNCTION blend { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(g_hwnd, screen, &dst, &size, g_memDC, &src, 0, &blend, ULW_ALPHA);

    // 记录本帧内容与外观，供下一次脏检查比对
    wcscpy_s(g_lastPaint.time, timeBuf);
    wcscpy_s(g_lastPaint.date, dateBuf);
    g_lastPaint.fontPx  = g_cfg.fontPx;
    g_lastPaint.bgAlpha = g_cfg.bgAlpha;
    g_lastPaint.pos     = g_pos;
    g_lastPaint.valid   = true;
}

// ---------------------------------------------------------------------------
// 重绘定时器
// ---------------------------------------------------------------------------

// 当前是否已把系统定时器精度提高到 1ms
bool g_highResTimer = false;

// 按需提高系统定时器精度。timeBeginPeriod(1) 会把整机定时器分辨率拉到 1ms，
// 影响其他进程的休眠与唤醒频率，因此只在显示毫秒（需要高频刷新）时启用，
// 关闭毫秒后立即恢复默认精度。
void ApplyTimerResolution()
{
    const bool want = g_cfg.showMs;
    if (want == g_highResTimer) {
        return;
    }

    if (want) {
        timeBeginPeriod(1);
    } else {
        timeEndPeriod(1);
    }
    g_highResTimer = want;
}

// 当前应使用的刷新间隔。
// 显示毫秒时需要高频刷新才平滑，用固定 10ms。
// 只显示到秒时，按「距下一个整秒还有多久」计算，让定时器恰好落在秒边界上。
// 若用固定周期（如 200ms）轮询，秒边界与周期不同步，实测最多滞后约 200ms。
int RedrawIntervalMs()
{
    if (g_cfg.showMs) {
        return kRedrawMsWithMs;
    }

    // 取当前毫秒数，算出到下一整秒的剩余时间
    SYSTEMTIME now {};
    GetLocalPreciseTime(&now);

    const int remain = 1000 - static_cast<int>(now.wMilliseconds) + kSecondAlignSlackMs;
    // 兜底：极端情况下（脏检查导致提前返回）保证间隔在合理范围
    return (remain > 0 && remain <= 1000 + kSecondAlignSlackMs) ? remain : 1000;
}

// 启动或重启重绘定时器。切换毫秒开关后间隔会变，需要重新 SetTimer。
void RestartRedrawTimer()
{
    if (g_hwnd == nullptr) {
        return;
    }
    SetTimer(g_hwnd, kTimerRedraw, static_cast<UINT>(RedrawIntervalMs()), nullptr);
}

// 窗口隐藏时停掉重绘定时器。分层窗口的 UpdateLayeredWindow 即使不可见也照常
// 执行绘制与合成，10ms 一次的刷新会白白占用 CPU。
void SetRedrawEnabled(bool enabled)
{
    if (g_hwnd == nullptr) {
        return;
    }

    if (enabled) {
        RestartRedrawTimer();
    } else {
        KillTimer(g_hwnd, kTimerRedraw);
    }
}

// ---------------------------------------------------------------------------
// 应用图标
// ---------------------------------------------------------------------------

// 从 exe 内嵌资源加载图标。资源缺失时退回系统默认图标，
// 避免窗口或托盘出现空白图标。*owned 返回图标是否由本函数创建，
// 调用方据此决定是否需要 DestroyIcon（系统共享图标不可销毁）。
HICON LoadAppIcon(int cx, int cy, bool* owned)
{
    HICON icon = static_cast<HICON>(LoadImageW(
        GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON,
        cx, cy, LR_DEFAULTCOLOR));

    if (icon != nullptr) {
        if (owned != nullptr) {
            *owned = true;
        }
        return icon;
    }

    if (owned != nullptr) {
        *owned = false;
    }
    return LoadIconW(nullptr, reinterpret_cast<LPCWSTR>(IDI_APPLICATION));
}

// ---------------------------------------------------------------------------
// 托盘图标
// ---------------------------------------------------------------------------

// 定义在后面的「窗口样式与命令」一节
void ToggleLock();
bool AppendSettingsItems(HMENU menu);
void TrackMenuAtCursor(HMENU menu, HWND hwnd);

NOTIFYICONDATAW g_nid {};
HICON           g_trayIcon  = nullptr;
// 系统共享图标不能 DestroyIcon，用它区分图标来源
bool            g_trayIconOwned = false;
bool            g_trayAdded = false;
// 上一次写入托盘的提示文字，用于跳过内容未变的 NIM_MODIFY 调用
wchar_t         g_trayTip[128] = {};

// 托盘菜单命令。设置项与窗口菜单共用 MenuCommand 的 1000 段，
// 这里只保留托盘独有的两项，避免同一功能出现两套命令 ID。
enum TrayCommand : UINT {
    kTrayShowHide = 2001,
    kTrayExit     = 2002,
};

void UpdateTrayTip()
{
    if (!g_trayAdded) {
        return;
    }

    // 提示文字显示当前时间，鼠标悬停即可查看，无需看悬浮窗
    wchar_t timeText[64] = {};
    wchar_t dateText[96] = {};
    SYSTEMTIME now {};
    GetLocalPreciseTime(&now);
    BuildTimeText(now, timeText, _countof(timeText));
    BuildDateText(now, dateText, _countof(dateText));

    wchar_t tip[128] = {};
    if (dateText[0] != L'\0') {
        swprintf_s(tip, L"%s\n%s", timeText, dateText);
    } else {
        swprintf_s(tip, L"%s", timeText);
    }

    // 内容与上次相同时跳过系统调用。托盘提示每秒刷新一次，
    // 关闭毫秒或隐藏日期后内容并非每秒都变，无谓的 NIM_MODIFY 可以省掉。
    if (wcscmp(tip, g_trayTip) == 0) {
        return;
    }
    wcscpy_s(g_trayTip, tip);

    swprintf_s(g_nid.szTip, L"%s", tip);
    g_nid.uFlags = NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

bool AddTrayIcon(HWND hwnd)
{
    if (g_trayIcon == nullptr) {
        // 尺寸取系统小图标，适配不同 DPI
        g_trayIcon = LoadAppIcon(GetSystemMetrics(SM_CXSMICON),
                                 GetSystemMetrics(SM_CYSMICON),
                                 &g_trayIconOwned);
    }

    g_nid = {};
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = hwnd;
    g_nid.uID = kTrayIconId;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = kMsgTray;
    g_nid.hIcon = g_trayIcon;

    // 新建托盘图标时清空提示缓存，否则首次 UpdateTrayTip 可能因内容相同被跳过，
    // 导致 szTip 保持为空。
    g_trayTip[0] = L'\0';

    wchar_t timeText[64] = {};
    SYSTEMTIME now {};
    GetLocalPreciseTime(&now);
    BuildTimeText(now, timeText, _countof(timeText));
    swprintf_s(g_nid.szTip, L"%s", timeText);

    g_trayAdded = Shell_NotifyIconW(NIM_ADD, &g_nid) != FALSE;
    if (g_trayAdded) {
        UpdateTrayTip();
    }
    return g_trayAdded;
}

void RemoveTrayIcon()
{
    if (g_trayAdded) {
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        g_trayAdded = false;
    }
    if (g_trayIcon != nullptr) {
        // 只销毁自己创建的图标，系统共享图标由系统管理
        if (g_trayIconOwned) {
            DestroyIcon(g_trayIcon);
        }
        g_trayIcon = nullptr;
        g_trayIconOwned = false;
    }
}

// 托盘菜单：包含完整的设置项，锁定状态下也能直接修改设置，
// 无需先解锁再右键窗口。
// 首项「显示/隐藏悬浮窗」是动作而非设置，固定文案且不带勾选，
// 否则它的文字与勾选会随窗口可见性变化，看起来像下面设置项的状态。
void ShowTrayMenu(HWND hwnd)
{
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr) {
        return;
    }

    const bool visible = IsWindowVisible(hwnd) != FALSE;
    AppendMenuW(menu, MF_STRING, kTrayShowHide,
                visible ? L"隐藏悬浮窗" : L"显示悬浮窗");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    if (!AppendSettingsItems(menu)) {
        DestroyMenu(menu);
        return;
    }

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kTrayExit, L"退出");

    TrackMenuAtCursor(menu, hwnd);
}

// 切换悬浮窗显示状态。隐藏时停掉重绘定时器，显示时恢复并立即重绘一次。
void ToggleWindowVisible(HWND hwnd)
{
    const bool visible = IsWindowVisible(hwnd) != FALSE;
    if (visible) {
        ShowWindow(hwnd, SW_HIDE);
        SetRedrawEnabled(false);
    } else {
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        SetRedrawEnabled(true);
        Paint();
    }
}

// 托盘命令段（2000 起）只包含显隐与退出，其余设置项与窗口菜单共用 1000 段，
// 因此这里只需处理这两个，其它交给 HandleMenuCommand。
void HandleTrayCommand(HWND hwnd, UINT id)
{
    switch (id) {
    case kTrayShowHide:
        ToggleWindowVisible(hwnd);
        break;
    case kTrayExit:
        DestroyWindow(hwnd);
        break;
    default:
        break;
    }
}

// ---------------------------------------------------------------------------
// 窗口样式与命令
// ---------------------------------------------------------------------------

void ApplyTopmost()
{
    SetWindowPos(g_hwnd, g_cfg.topmost ? HWND_TOPMOST : HWND_NOTOPMOST,
                 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void ApplyLock()
{
    LONG_PTR exStyle = GetWindowLongPtrW(g_hwnd, GWL_EXSTYLE);
    if (g_cfg.locked) {
        exStyle |= WS_EX_TRANSPARENT | WS_EX_NOACTIVATE;
    } else {
        exStyle &= ~(WS_EX_TRANSPARENT | WS_EX_NOACTIVATE);
    }
    SetWindowLongPtrW(g_hwnd, GWL_EXSTYLE, exStyle);
}

// 热键注册结果：注册失败时不允许进入锁定状态，否则窗口既无法点击
// 也无法用热键解锁，会把用户彻底锁死。
bool g_hotkeyAvailable = false;

void ToggleLock()
{
    if (!g_cfg.locked && !g_hotkeyAvailable) {
        MessageBoxW(g_hwnd,
                    L"全局热键 Ctrl+Alt+T 被其他程序占用，无法启用锁定。\n"
                    L"请关闭占用该热键的程序后重试。",
                    kAppTitle, MB_ICONWARNING);
        return;
    }

    g_cfg.locked = !g_cfg.locked;
    ApplyLock();
    SaveSettings();
}

void ResetPosition()
{
    // 先确保布局是最新的：刚改过字号或显示项时 g_layout.width 可能还是旧值，
    // 用旧宽度算出的复位位置会偏移。
    UpdateLayoutIfNeeded();

    // 复位到光标所在显示器，而不是固定的主屏
    POINT cursor {};
    GetCursorPos(&cursor);
    const RECT workArea = GetWorkAreaAt(cursor);

    g_pos.x = static_cast<int>(workArea.right) - g_layout.width - 48;
    g_pos.y = static_cast<int>(workArea.top) + 48;
    g_posReady = true;

    g_cfg.hasPos = true;
    g_cfg.posX = g_pos.x;
    g_cfg.posY = g_pos.y;
}

// 向菜单追加全部设置项。窗口右键菜单与托盘菜单共用同一份构建逻辑，
// 保证两处的选项、顺序与勾选状态始终一致。
bool AppendSettingsItems(HMENU menu)
{
    HMENU fontMenu = CreatePopupMenu();
    HMENU alphaMenu = CreatePopupMenu();
    if (fontMenu == nullptr || alphaMenu == nullptr) {
        if (fontMenu != nullptr) DestroyMenu(fontMenu);
        if (alphaMenu != nullptr) DestroyMenu(alphaMenu);
        return false;
    }

    static const wchar_t* const kFontLabels[] = {
        L"小 (18)", L"较小 (22)", L"中 (26)", L"较大 (32)", L"大 (40)", L"特大 (52)"
    };
    static const wchar_t* const kAlphaLabels[] = {
        L"不透明", L"90%", L"75%", L"60%", L"45%", L"25%"
    };

    for (int i = 0; i < kFontCount; ++i) {
        const UINT flags = MF_STRING | ((g_cfg.fontPx == kFontSizes[i]) ? MF_CHECKED : 0);
        AppendMenuW(fontMenu, flags, kCmdFontBase + static_cast<UINT>(i), kFontLabels[i]);
    }
    for (int i = 0; i < kAlphaCount; ++i) {
        const UINT flags = MF_STRING | ((g_cfg.bgAlpha == kAlphaLevels[i]) ? MF_CHECKED : 0);
        AppendMenuW(alphaMenu, flags, kCmdAlphaBase + static_cast<UINT>(i), kAlphaLabels[i]);
    }

    AppendMenuW(menu, MF_STRING | (g_cfg.showDate ? MF_CHECKED : 0), kCmdShowDate, L"显示日期");
    AppendMenuW(menu, MF_STRING | (g_cfg.showWeek ? MF_CHECKED : 0), kCmdShowWeek, L"显示星期");
    AppendMenuW(menu, MF_STRING | (g_cfg.showMs ? MF_CHECKED : 0), kCmdShowMs, L"显示毫秒");
    AppendMenuW(menu, MF_STRING | (g_cfg.hour24 ? MF_CHECKED : 0), kCmdHour24, L"24 小时制");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(fontMenu), L"字号");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(alphaMenu), L"背景透明度");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (g_cfg.topmost ? MF_CHECKED : 0), kCmdTopmost, L"总在最前");
    AppendMenuW(menu, MF_STRING | (g_cfg.locked ? MF_CHECKED : 0), kCmdLock,
                L"锁定（鼠标穿透）\tCtrl+Alt+T");
    AppendMenuW(menu, MF_STRING | (g_cfg.autoStart ? MF_CHECKED : 0), kCmdAutoStart, L"开机自动启动");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdResetPos, L"恢复默认位置");
    return true;
}

// 在光标处弹出菜单并等待用户选择。
// 托盘菜单必须先置前台，否则点击菜单外部时菜单不会消失。
void TrackMenuAtCursor(HMENU menu, HWND hwnd)
{
    POINT cursor {};
    GetCursorPos(&cursor);

    SetForegroundWindow(hwnd);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN,
                   cursor.x, cursor.y, 0, hwnd, nullptr);
    PostMessageW(hwnd, WM_NULL, 0, 0);

    DestroyMenu(menu);
}

void ShowContextMenu()
{
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr) {
        return;
    }

    if (!AppendSettingsItems(menu)) {
        DestroyMenu(menu);
        return;
    }

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdExit, L"退出");

    TrackMenuAtCursor(menu, g_hwnd);
}

void HandleMenuCommand(UINT id)
{
    if (id >= kCmdFontBase && id < kCmdFontBase + static_cast<UINT>(kFontCount)) {
        g_cfg.fontPx = kFontSizes[id - kCmdFontBase];
        RebuildFonts();
        g_layoutDirty = true;
        // 先重绘再保存：字号变化会改变窗口尺寸，Paint 内部会重新夹取位置，
        // 只有夹取后的坐标才是最终值，此时保存才不会写进过期坐标。
        Paint();
        SaveSettings();
        return;
    }

    if (id >= kCmdAlphaBase && id < kCmdAlphaBase + static_cast<UINT>(kAlphaCount)) {
        g_cfg.bgAlpha = kAlphaLevels[id - kCmdAlphaBase];
        Paint();
        SaveSettings();
        return;
    }

    switch (id) {
    case kCmdShowDate:
        g_cfg.showDate = !g_cfg.showDate;
        g_layoutDirty = true;
        break;
    case kCmdShowWeek:
        g_cfg.showWeek = !g_cfg.showWeek;
        g_layoutDirty = true;
        break;
    case kCmdShowMs:
        g_cfg.showMs = !g_cfg.showMs;
        g_layoutDirty = true;
        // 刷新间隔与系统定时器精度都随毫秒开关变化
        ApplyTimerResolution();
        RestartRedrawTimer();
        break;
    case kCmdHour24:
        g_cfg.hour24 = !g_cfg.hour24;
        g_layoutDirty = true;
        break;
    case kCmdTopmost:
        g_cfg.topmost = !g_cfg.topmost;
        ApplyTopmost();
        break;
    case kCmdLock:
        ToggleLock();
        break;
    case kCmdAutoStart:
        g_cfg.autoStart = !g_cfg.autoStart;
        ApplyAutoStart();
        break;
    case kCmdResetPos:
        ResetPosition();
        break;
    case kCmdExit:
        DestroyWindow(g_hwnd);
        return;
    default:
        return;
    }

    // 与上面两处一致：先重绘让位置夹取生效，再保存最终坐标
    Paint();
    SaveSettings();
}

// 结束拖拽：约束位置、保存并重绘。三处退出路径共用，避免逻辑分叉。
void FinishDrag()
{
    g_dragging = false;
    ReleaseCapture();

    // 松开时才约束位置，拖动过程中不夹取以便跨显示器移动
    ClampPositionToScreen();

    g_cfg.hasPos = true;
    g_cfg.posX = g_pos.x;
    g_cfg.posY = g_pos.y;
    SaveSettings();
    Paint();
}

// ---------------------------------------------------------------------------
// 窗口过程
// ---------------------------------------------------------------------------

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE:
        g_hwnd = hwnd;
        RestartRedrawTimer();
        g_hotkeyAvailable =
            RegisterHotKey(hwnd, kHotkeyLock, MOD_CONTROL | MOD_ALT, 'T') != FALSE;

        // 若上次退出时处于锁定状态，而本次热键注册失败，窗口会以穿透模式启动，
        // 既点不到也无法用热键解锁，因此强制解除锁定。
        if (g_cfg.locked && !g_hotkeyAvailable) {
            g_cfg.locked = false;
            ApplyLock();
            SaveSettings();
        }

        // 托盘图标：窗口本身无任务栏按钮，托盘是唯一的常驻入口
        AddTrayIcon(hwnd);
        SetTimer(hwnd, kTimerTray, kTrayRefreshMs, nullptr);
        return 0;

    case WM_TIMER:
        if (wParam == kTimerRedraw) {
            // 兜底：窗口被系统或其它途径隐藏时不绘制
            if (IsWindowVisible(hwnd)) {
                Paint();
                // 关闭毫秒时刷新间隔是动态计算的（对齐到下一个整秒），
                // 每次触发后都要按新的剩余时间重设，否则会沿用旧间隔。
                if (!g_cfg.showMs) {
                    RestartRedrawTimer();
                }
            }
        } else if (wParam == kTimerTray) {
            UpdateTrayTip();
        }
        return 0;

    case kMsgTray:
        switch (LOWORD(lParam)) {
        case WM_LBUTTONUP:
            // 左键点击托盘：切换悬浮窗显示
            ToggleWindowVisible(hwnd);
            break;
        case WM_RBUTTONUP:
        case WM_CONTEXTMENU:
            ShowTrayMenu(hwnd);
            break;
        default:
            break;
        }
        return 0;

    case WM_COMMAND:
        // 托盘菜单里既有 2000 段的托盘专属项，也有 1000 段的共用设置项，
        // 因此按 ID 段分别交给对应处理函数。
        if (LOWORD(wParam) >= 2000) {
            HandleTrayCommand(hwnd, LOWORD(wParam));
        } else {
            HandleMenuCommand(LOWORD(wParam));
        }
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT ps {};
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_LBUTTONDOWN:
        if (!g_cfg.locked) {
            g_dragging = true;
            SetCapture(hwnd);
            GetCursorPos(&g_dragCursor);
            g_dragOrigin = g_pos;
        }
        return 0;

    case WM_MOUSEMOVE:
        if (g_dragging) {
            // 若左键已在窗口外抬起，WM_LBUTTONUP 不会送达本窗口，
            // 这里主动校验按键状态，避免拖拽状态卡死导致窗口跟随鼠标乱跑。
            if ((GetKeyState(VK_LBUTTON) & 0x8000) == 0) {
                FinishDrag();
                return 0;
            }

            POINT cursor {};
            GetCursorPos(&cursor);
            g_pos.x = g_dragOrigin.x + (cursor.x - g_dragCursor.x);
            g_pos.y = g_dragOrigin.y + (cursor.y - g_dragCursor.y);
            // 拖动过程中不夹取位置。夹取是按窗口左上角所在显示器计算的，
            // 一旦夹住就无法把窗口拖到另一块屏幕。松开时再统一约束。
            Paint();
        }
        return 0;

    case WM_CAPTURECHANGED:
        // 捕获被系统或其他窗口夺走时结束拖拽，防止状态残留
        if (g_dragging) {
            FinishDrag();
        }
        return 0;

    case WM_LBUTTONUP:
        if (g_dragging) {
            FinishDrag();
        }
        return 0;

    case WM_RBUTTONUP:
        if (!g_cfg.locked) {
            ShowContextMenu();
        }
        return 0;

    case WM_HOTKEY:
        if (wParam == kHotkeyLock) {
            ToggleLock();
        }
        return 0;

    case kMsgActivate:
        // 另一个进程尝试启动时由本实例接管：解除锁定并置顶，让用户看到时钟。
        // 这里持有已加载的配置，改动是安全的。
        if (g_cfg.locked) {
            g_cfg.locked = false;
            ApplyLock();
            SaveSettings();
        }
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        // 窗口无任务栏按钮，FlashWindow 不可见；用边框高亮做提示
        g_highlightUntil = GetTickCount64() + kHighlightMs;
        Paint();
        return 0;

    case WM_DPICHANGED: {
        // 跨不同缩放的显示器移动时系统发来新 DPI。
        // 这里只置布局脏标记交给 Paint 统一处理：UpdateLayoutIfNeeded 会通过
        // GetDpiForWindow 取到窗口当前的最新 DPI 并按需重建字体，
        // 因此不必在此直接调用 RebuildFonts，避免重复创建字体对象。
        g_layoutDirty = true;

        // 系统同时给出建议的新窗口位置与尺寸。窗口是 WS_POPUP 且尺寸完全由
        // 文字布局决定（见 ComputeLayout），因此只采用建议位置，尺寸交由布局重算。
        const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
        if (suggested != nullptr) {
            g_pos.x = suggested->left;
            g_pos.y = suggested->top;
        }
        Paint();
        return 0;
    }

    case WM_DISPLAYCHANGE:
        // 显示器增删或分辨率变化后，原位置可能已不可见，重新夹取一次
        g_layoutDirty = true;
        Paint();
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd, kTimerRedraw);
        KillTimer(hwnd, kTimerTray);
        RemoveTrayIcon();
        UnregisterHotKey(hwnd, kHotkeyLock);
        g_hwnd = nullptr;
        PostQuitMessage(0);
        return 0;

    default:
        break;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

// ---------------------------------------------------------------------------
// 入口
// ---------------------------------------------------------------------------

int APIENTRY wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int)
{
    // 单实例检查：已有实例在运行时，请求它激活自身并退出本次启动。
    // 多个实例会各自读写同一份 settings.ini 并争夺全局热键，必须限制为一个。
    // 注意：此处的 g_cfg 尚未加载（LoadSettings 在后面才调用），
    // 因此绝不能在本分支里调用 SaveSettings，否则会用默认值覆盖用户配置。
    HANDLE mutex = CreateMutexW(nullptr, FALSE, kMutexName);
    if (mutex != nullptr && GetLastError() == ERROR_ALREADY_EXISTS) {
        // 交给已有实例处理解锁与置顶，它持有正确的运行时状态
        HWND existing = FindWindowW(kClassName, nullptr);
        if (existing != nullptr) {
            PostMessageW(existing, kMsgActivate, 0, 0);
        }
        CloseHandle(mutex);
        return 0;
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    Gdiplus::GdiplusStartupInput gdiplusInput;
    if (Gdiplus::GdiplusStartup(&g_gdiToken, &gdiplusInput, nullptr) != Gdiplus::Ok) {
        MessageBoxW(nullptr, L"GDI+ 初始化失败，程序无法启动。", kAppTitle, MB_ICONERROR);
        return 1;
    }
    InitPaintResources();

    LoadSettings();
    // 先清理更名前的旧自启项，再读取当前状态，避免读到残留的旧值
    RemoveLegacyAutoStart();
    g_cfg.autoStart = IsAutoStartEnabled();
    RebuildFonts();

    WNDCLASSEXW wc {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_SIZEALL);
    wc.lpszClassName = kClassName;
    // 窗口图标取自 exe 内嵌资源，任务栏、Alt+Tab 与窗口缩略图都会使用它
    bool iconOwned = false;
    bool iconSmOwned = false;
    wc.hIcon = LoadAppIcon(GetSystemMetrics(SM_CXICON),
                           GetSystemMetrics(SM_CYICON), &iconOwned);
    wc.hIconSm = LoadAppIcon(GetSystemMetrics(SM_CXSMICON),
                             GetSystemMetrics(SM_CYSMICON), &iconSmOwned);

    if (!RegisterClassExW(&wc)) {
        MessageBoxW(nullptr, L"窗口类注册失败，程序无法启动。", kAppTitle, MB_ICONERROR);
        Gdiplus::GdiplusShutdown(g_gdiToken);
        return 1;
    }

    DWORD exStyle = WS_EX_LAYERED | WS_EX_TOOLWINDOW;
    if (g_cfg.topmost) {
        exStyle |= WS_EX_TOPMOST;
    }
    if (g_cfg.locked) {
        exStyle |= WS_EX_TRANSPARENT | WS_EX_NOACTIVATE;
    }

    g_hwnd = CreateWindowExW(exStyle, kClassName, kAppTitle, WS_POPUP,
                             0, 0, 260, 100, nullptr, nullptr, hInstance, nullptr);
    if (!g_hwnd) {
        MessageBoxW(nullptr, L"窗口创建失败，程序无法启动。", kAppTitle, MB_ICONERROR);
        Gdiplus::GdiplusShutdown(g_gdiToken);
        return 1;
    }

    ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);
    UpdateWindow(g_hwnd);

    ApplyTimerResolution();
    Paint();

    MSG msg {};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    ApplyTimerResolution();

    ReleaseCanvas();
    ReleaseCachedScreenDC();
    FreePaintResources();
    delete g_fontTime;
    g_fontTime = nullptr;
    delete g_fontDate;
    g_fontDate = nullptr;

    // 窗口类持有的图标句柄需在注销类之后释放，否则类仍引用它们。
    // 只释放由本进程创建的图标，回退用的系统共享图标不可销毁。
    HICON classIcon = wc.hIcon;
    HICON classIconSm = wc.hIconSm;
    UnregisterClassW(kClassName, hInstance);
    if (iconOwned && classIcon != nullptr) {
        DestroyIcon(classIcon);
    }
    if (iconSmOwned && classIconSm != nullptr && classIconSm != classIcon) {
        DestroyIcon(classIconSm);
    }

    Gdiplus::GdiplusShutdown(g_gdiToken);

    if (mutex != nullptr) {
        CloseHandle(mutex);
    }

    return 0;
}
