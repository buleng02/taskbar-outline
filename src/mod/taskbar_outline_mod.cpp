// ==WindhawkMod==
// @id              taskbar-text-outline
// @name            Taskbar Text Outline
// @description     Adds a real glyph outline to taskbar text (labels, clock, date, tray text, search box) and a translucent contrast plate behind taskbar buttons/icons, so a transparent taskbar stays readable over any background.
// @version         1.1.0
// @author          Little Code Sauce
// @include         explorer.exe
// @architecture    x86-64
// @compilerOptions -lole32 -loleaut32 -lruntimeobject -lshcore -lwindowsapp -luser32 -ladvapi32
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
# Taskbar Text Outline

给透明任务栏上的文字加**真字形描边**：在每个文字元素下面叠 8 个方向偏移的描边副本；同时给任务栏按钮/图标垫一层**半透明圆角衬底**，这样任务栏压在亮色或暗色背景上都能看清。

- 文字目标：任务栏按钮标签（TextBlock#LabelControl）、时钟/日期（TimeInnerTextBlock / DateInnerTextBlock）、托盘区文字（InnerTextBlock / BatteryTextBlock）、搜索框文字（SearchBoxTextBlock）。
- 电池图标的字形（Grid#BatteryGlyphGrid 下的无名 TextBlock）也在托盘文字一组里描边。
- 描边颜色默认自动：浅色文字配深色描边，深色文字配浅色描边（读取文字实际前景色；读不到时按 Windows 深/浅色设置判断）。
- 图标衬底：给 Taskbar.* / SystemTray.* 里的 Border#BackgroundElement（任务栏按钮）和 Border#BackgroundBorder（托盘按钮）设置圆角衬底。
- 需要 Windows 11 与 Windhawk。启停模组或改设置后，若任务栏没刷新，重启一次 explorer.exe。

和 TranslucentTB 的 Clear 模式配合使用效果最好。
*/
// ==/WindhawkModReadme==

// ==WindhawkModSettings==
/*
- TextOutline: true
  $name: 文字描边
  $description: 给任务栏文字叠一圈描边
- OutlineThickness: 1
  $name: 描边粗细
  $description: 1 到 4 像素
- OutlineOpacity: 100
  $name: 描边不透明度
  $description: 0 到 100
- AutoColor: true
  $name: 自动选择对比色
  $description: 按文字颜色自动选黑或白描边与衬底
- OutlineColor: "#000000"
  $name: 描边颜色
  $description: 关闭自动对比色后生效，格式 RRGGBB 或 AARRGGBB
- LeftIconPlate: false
  $name: 左侧图标衬底
  $description: 给左侧/中间的任务栏图标加圆角衬底；关闭时完全不接管这些按钮的背景，Windows 原生悬停、活动窗口和运行高亮继续生效
- IconPlate: true
  $name: 右侧托盘衬底
  $description: 给右侧系统托盘图标垫一层半透明圆角衬底（保持原来的右侧效果）
- PlateOpacity: 45
  $name: 衬底不透明度
  $description: 0 到 100
- PlateRadius: 6
  $name: 衬底圆角
- PlateColor: "#000000"
  $name: 衬底颜色
  $description: 关闭自动对比色后生效，格式 RRGGBB 或 AARRGGBB
- OutlineLabels: true
  $name: 描边任务栏按钮标签
- OutlineClock: true
  $name: 描边时钟和日期
- OutlineTray: true
  $name: 描边托盘区文字
- OutlineSearch: true
  $name: 描边搜索框文字
*/
// ==/WindhawkModSettings==

#include <windhawk_utils.h>

#undef GetCurrentTime

#include <windows.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.Text.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Media.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <limits>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;
using namespace winrt::Windows::UI::Xaml::Media;

namespace {

constexpr wchar_t kCopyName[] = L"TaskbarOutlineCopy";
constexpr wchar_t kHostName[] = L"TaskbarOutlineHost";
constexpr uint32_t kInvalidIndex = 0xFFFFFFFFu;

struct Settings {
    bool textOutline = true;
    int outlineThickness = 1;
    int outlineOpacity = 100;
    bool autoColor = true;
    uint32_t outlineColor = 0xFF000000u;
    bool leftIconPlate = false;
    bool iconPlate = true;  // 右侧托盘；沿用旧设置键，升级后右侧效果不变
    int plateOpacity = 45;
    int plateRadius = 6;
    uint32_t plateColor = 0xFF000000u;
    bool outlineLabels = true;
    bool outlineClock = true;
    bool outlineTray = true;
    bool outlineSearch = true;
};

Settings g_settings;

std::atomic<bool> g_unloading{false};
std::atomic<bool> g_taskbarViewDllLoaded{false};
std::atomic<bool> g_hooksApplied{false};
std::atomic<bool> g_kickPending{false};
std::atomic<uint64_t> g_lastSyncTick{0};
std::atomic<uint64_t> g_lastKickTick{0};

bool g_renderingHooked = false;
winrt::event_token g_renderingToken{};
std::vector<winrt::weak_ref<FrameworkElement>> g_roots;
std::vector<winrt::weak_ref<FrameworkElement>> g_candidates;
void RememberCandidate(FrameworkElement const& elem);
FrameworkElement FindRootFrom(FrameworkElement start);
void ResolveCandidates();

struct WrapEntry {
    winrt::weak_ref<FrameworkElement> label;
    winrt::weak_ref<Grid> host;
    Thickness margin{};
    HorizontalAlignment hAlign{HorizontalAlignment::Stretch};
    VerticalAlignment vAlign{VerticalAlignment::Stretch};
    double width{std::numeric_limits<double>::quiet_NaN()};
    double height{std::numeric_limits<double>::quiet_NaN()};
    double minWidth{0.0};
    double minHeight{0.0};
    double maxWidth{std::numeric_limits<double>::infinity()};
    double maxHeight{std::numeric_limits<double>::infinity()};
    int32_t gridRow{0};
    int32_t gridColumn{0};
    int32_t gridRowSpan{1};
    int32_t gridColumnSpan{1};
    double canvasLeft{0.0};
    double canvasTop{0.0};
};

enum class PlateSide {
    Unknown,
    Left,
    Right,
};

struct PlateEntry {
    winrt::weak_ref<Border> border;
    PlateSide side = PlateSide::Unknown;
    bool backgroundSet = false;
    bool radiusSet = false;
};

std::vector<WrapEntry> g_wrapEntries;
std::vector<PlateEntry> g_plateEntries;

[[clang::no_destroy]] winrt::Windows::UI::Core::CoreDispatcher g_dispatcher{nullptr};

// 调试日志：写到 %TEMP%\\taskbar-outline-debug.log（最多 400 行）
void DbgLog(PCWSTR fmt, ...) {
    static std::atomic<int> s_logCount{0};
    if (s_logCount.fetch_add(1) > 400) return;
    wchar_t msg[1024];
    va_list args;
    va_start(args, fmt);
    _vsnwprintf_s(msg, _countof(msg), _TRUNCATE, fmt, args);
    va_end(args);
    wchar_t tempPath[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, tempPath);
    if (n == 0 || n >= MAX_PATH) return;
    std::wstring path = std::wstring(tempPath) + L"taskbar-outline-debug.log";
    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t line[1200];
    int len = swprintf_s(line, _countof(line), L"[%02u:%02u:%02u.%03u] %s\r\n",
                         st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, msg);
    if (len > 0) {
        char utf8[4096];
        int n8 = WideCharToMultiByte(CP_UTF8, 0, line, len, utf8, sizeof(utf8), nullptr, nullptr);
        if (n8 > 0) {
            DWORD written = 0;
            WriteFile(h, utf8, (DWORD)n8, &written, nullptr);
        }
    }
    CloseHandle(h);
}

// ---------------------------------------------------------------- helpers

double Luminance(winrt::Windows::UI::Color const& c) {
    return (0.2126 * c.R + 0.7152 * c.G + 0.0722 * c.B) / 255.0;
}

winrt::Windows::UI::Color MakeColor(uint32_t argb, int opacityPercent) {
    int pct = std::clamp(opacityPercent, 0, 100);
    int a = (int)((argb >> 24) & 0xFF);
    a = a * pct / 100;
    winrt::Windows::UI::Color c{};
    c.A = (uint8_t)a;
    c.R = (uint8_t)((argb >> 16) & 0xFF);
    c.G = (uint8_t)((argb >> 8) & 0xFF);
    c.B = (uint8_t)(argb & 0xFF);
    return c;
}

bool SameColor(winrt::Windows::UI::Color const& a, winrt::Windows::UI::Color const& b) {
    return a.A == b.A && a.R == b.R && a.G == b.G && a.B == b.B;
}

uint32_t ParseColor(PCWSTR s, uint32_t fallback) {
    if (!s) return fallback;
    PCWSTR p = s;
    while (*p == L' ' || *p == L'\t') ++p;
    if (*p == L'#') ++p;
    size_t n = wcslen(p);
    if (n != 6 && n != 8) return fallback;
    for (size_t i = 0; i < n; i++) {
        wchar_t c = p[i];
        bool hex = (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') ||
                   (c >= L'A' && c <= L'F');
        if (!hex) return fallback;
    }
    uint32_t v = (uint32_t)wcstoul(p, nullptr, 16);
    if (n == 6) v |= 0xFF000000u;
    return v;
}

// true = 任务栏是深色（文字为浅色）
bool IsTaskbarDarkTheme() {
    DWORD value = 1, size = sizeof(value);
    LONG r = RegGetValueW(HKEY_CURRENT_USER,
                          L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                          L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size);
    if (r != ERROR_SUCCESS) return true;
    return value == 0;
}

uint32_t ResolveOutlineArgb(bool textIsLight) {
    if (!g_settings.autoColor) return g_settings.outlineColor;
    return textIsLight ? 0xFF000000u : 0xFFFFFFFFu;
}

uint32_t ResolvePlateArgb(bool textIsLight) {
    if (!g_settings.autoColor) return g_settings.plateColor;
    return textIsLight ? 0xFF000000u : 0xFFFFFFFFu;
}

bool IsLightForeground(TextBlock const& tb, bool fallback) {
    try {
        auto fg = tb.Foreground();
        if (fg) {
            if (auto sb = fg.try_as<SolidColorBrush>()) {
                auto c = sb.Color();
                if (c.A > 0) return Luminance(c) > 0.55;
            }
        }
    } catch (...) {}
    return fallback;
}

bool TryGetLightForeground(TextBlock const& tb, bool& isLight) {
    try {
        auto fg = tb.Foreground();
        if (fg) {
            if (auto sb = fg.try_as<SolidColorBrush>()) {
                auto c = sb.Color();
                if (c.A > 0) {
                    isLight = Luminance(c) > 0.55;
                    return true;
                }
            }
        }
    } catch (...) {}
    return false;
}

bool MatchesTarget(TextBlock const& tb) {
    auto name = tb.Name();
    if (name == L"LabelControl") return g_settings.outlineLabels;
    if (name == L"TimeInnerTextBlock" || name == L"DateInnerTextBlock") return g_settings.outlineClock;
    if (name == L"InnerTextBlock" || name == L"BatteryTextBlock") return g_settings.outlineTray;
    if (name == L"SearchBoxTextBlock") return g_settings.outlineSearch;
    if (name.size() == 0) {
        // 电池图标的字形：Grid#BatteryGlyphGrid 下的无名 TextBlock
        try {
            auto p = VisualTreeHelper::GetParent(tb);
            for (int i = 0; i < 3 && p; i++) {
                auto fe = p.try_as<FrameworkElement>();
                if (!fe) break;
                if (fe.Name() == L"BatteryGlyphGrid") return g_settings.outlineTray;
                p = VisualTreeHelper::GetParent(fe);
            }
        } catch (...) {}
    }
    return false;
}

uint64_t GetSourceAbi(FrameworkElement const& fe) {
    try {
        auto tag = fe.Tag();
        if (tag) return winrt::unbox_value<uint64_t>(tag);
    } catch (...) {}
    return 0;
}

uint32_t IndexOfChild(Panel const& panel, UIElement const& child) {
    try {
        auto ch = panel.Children();
        void* abi = winrt::get_abi(child);
        for (uint32_t i = 0; i < ch.Size(); i++) {
            if (winrt::get_abi(ch.GetAt(i)) == abi) return i;
        }
    } catch (...) {}
    return kInvalidIndex;
}

bool RemoveChild(Panel const& panel, UIElement const& child) {
    try {
        auto ch = panel.Children();
        void* abi = winrt::get_abi(child);
        for (uint32_t i = ch.Size(); i > 0; i--) {
            if (winrt::get_abi(ch.GetAt(i - 1)) == abi) {
                ch.RemoveAt(i - 1);
                return true;
            }
        }
    } catch (...) {}
    return false;
}

void InsertChildAt(Panel const& panel, uint32_t index, UIElement const& child) {
    auto children = panel.Children();
    uint32_t size = children.Size();
    if (index >= size) {
        children.Append(child);
        return;
    }
    std::vector<UIElement> tail;
    tail.reserve(size - index);
    for (uint32_t i = index; i < size; i++) tail.push_back(children.GetAt(i));
    for (uint32_t i = size; i > index; i--) children.RemoveAt(i - 1);
    children.Append(child);
    for (auto const& el : tail) children.Append(el);
}

void ApplyOutlineBrush(TextBlock const& copy, bool textIsLight) {
    try {
        winrt::Windows::UI::Color want = MakeColor(ResolveOutlineArgb(textIsLight), g_settings.outlineOpacity);
        bool needs = true;
        if (auto fg = copy.Foreground()) {
            if (auto sb = fg.try_as<SolidColorBrush>()) {
                if (SameColor(sb.Color(), want)) needs = false;
            }
        }
        if (needs) {
            SolidColorBrush b;
            b.Color(want);
            copy.Foreground(b);
        }
    } catch (...) {}
}

void SetupCopyFromSource(TextBlock const& copy, TextBlock const& src, bool textIsLight,
                         double dx, double dy) {
    copy.Name(kCopyName);
    copy.Tag(winrt::box_value(reinterpret_cast<uint64_t>(winrt::get_abi(src))));
    copy.Text(src.Text());
    copy.FontFamily(src.FontFamily());
    copy.FontSize(src.FontSize());
    copy.FontWeight(src.FontWeight());
    copy.FontStyle(src.FontStyle());
    copy.FontStretch(src.FontStretch());
    copy.CharacterSpacing(src.CharacterSpacing());
    copy.LineHeight(src.LineHeight());
    copy.MaxLines(src.MaxLines());
    copy.TextAlignment(src.TextAlignment());
    copy.TextTrimming(src.TextTrimming());
    copy.TextWrapping(src.TextWrapping());
    copy.TextDecorations(src.TextDecorations());
    copy.FlowDirection(src.FlowDirection());
    copy.HorizontalAlignment(HorizontalAlignment::Stretch);
    copy.VerticalAlignment(VerticalAlignment::Stretch);
    copy.Margin(Thickness{0, 0, 0, 0});
    copy.Padding(src.Padding());
    copy.Opacity(src.Opacity());
    copy.Visibility(src.Visibility());
    copy.IsHitTestVisible(false);
    ApplyOutlineBrush(copy, textIsLight);
    TranslateTransform tt;
    tt.X(dx);
    tt.Y(dy);
    copy.RenderTransform(tt);
}

void SyncCopy(TextBlock const& copy, TextBlock const& src, bool textIsLight) {
    if (copy.Text() != src.Text()) copy.Text(src.Text());
    if (copy.Visibility() != src.Visibility()) copy.Visibility(src.Visibility());
    if (copy.Opacity() != src.Opacity()) copy.Opacity(src.Opacity());
    if (copy.FontSize() != src.FontSize()) copy.FontSize(src.FontSize());
    if (copy.FontWeight().Weight != src.FontWeight().Weight) copy.FontWeight(src.FontWeight());
    if (copy.TextTrimming() != src.TextTrimming()) copy.TextTrimming(src.TextTrimming());
    if (copy.TextWrapping() != src.TextWrapping()) copy.TextWrapping(src.TextWrapping());
    if (copy.MaxLines() != src.MaxLines()) copy.MaxLines(src.MaxLines());
    if (copy.TextAlignment() != src.TextAlignment()) copy.TextAlignment(src.TextAlignment());
    ApplyOutlineBrush(copy, textIsLight);
}

void CreateCopiesInto(Panel const& host, TextBlock const& src, bool textIsLight) {
    uint32_t labelIndex = IndexOfChild(host, src);
    if (labelIndex == kInvalidIndex) labelIndex = 0;
    auto children = host.Children();
    int rings = std::clamp(g_settings.outlineThickness, 1, 4);
    const double pi = 3.14159265358979323846;
    uint32_t inserted = 0;
    for (int ring = rings; ring >= 1; --ring) {
        for (int k = 0; k < 8; k++) {
            double angle = k * pi / 4.0;
            double dx = ring * std::cos(angle);
            double dy = ring * std::sin(angle);
            if (std::abs(dx) < 1e-9) dx = 0.0;
            if (std::abs(dy) < 1e-9) dy = 0.0;
            TextBlock copy;
            SetupCopyFromSource(copy, src, textIsLight, dx, dy);
            InsertChildAt(host, labelIndex + inserted, copy);
            inserted++;
        }
    }
}

bool WrapElement(FrameworkElement const& outer, TextBlock const& textSource) {
    auto parentObj = VisualTreeHelper::GetParent(outer);
    auto parent = parentObj ? parentObj.try_as<Panel>() : nullptr;
    if (!parent) {
        DbgLog(L"WrapElement: %s parent is not Panel", winrt::get_class_name(outer).c_str());
        return false;
    }
    if (parent.Name() == kHostName) return true;
    DbgLog(L"WrapElement: text=%s outer=%s parent=%s", textSource.Name().c_str(),
           winrt::get_class_name(outer).c_str(), winrt::get_class_name(parent).c_str());

    uint32_t idx = IndexOfChild(parent, outer);
    if (idx == kInvalidIndex) return false;

    WrapEntry entry;
    entry.label = winrt::make_weak(outer);
    entry.margin = outer.Margin();
    entry.hAlign = outer.HorizontalAlignment();
    entry.vAlign = outer.VerticalAlignment();
    entry.width = outer.Width();
    entry.height = outer.Height();
    entry.minWidth = outer.MinWidth();
    entry.minHeight = outer.MinHeight();
    entry.maxWidth = outer.MaxWidth();
    entry.maxHeight = outer.MaxHeight();
    entry.gridRow = Grid::GetRow(outer);
    entry.gridColumn = Grid::GetColumn(outer);
    entry.gridRowSpan = Grid::GetRowSpan(outer);
    entry.gridColumnSpan = Grid::GetColumnSpan(outer);
    entry.canvasLeft = Canvas::GetLeft(outer);
    entry.canvasTop = Canvas::GetTop(outer);

    Grid host;
    host.Name(kHostName);
    host.HorizontalAlignment(outer.HorizontalAlignment());
    host.VerticalAlignment(outer.VerticalAlignment());
    host.Margin(outer.Margin());
    host.Width(outer.Width());
    host.Height(outer.Height());
    host.MinWidth(outer.MinWidth());
    host.MinHeight(outer.MinHeight());
    host.MaxWidth(outer.MaxWidth());
    host.MaxHeight(outer.MaxHeight());
    host.FlowDirection(outer.FlowDirection());
    Grid::SetRow(host, Grid::GetRow(outer));
    Grid::SetColumn(host, Grid::GetColumn(outer));
    Grid::SetRowSpan(host, Grid::GetRowSpan(outer));
    Grid::SetColumnSpan(host, Grid::GetColumnSpan(outer));
    Canvas::SetLeft(host, Canvas::GetLeft(outer));
    Canvas::SetTop(host, Canvas::GetTop(outer));
    Canvas::SetZIndex(host, Canvas::GetZIndex(outer));

    bool light = IsLightForeground(textSource, IsTaskbarDarkTheme());

    // 先在 host 里把描边副本建好，再搬外层元素，避免搬一半抛异常
    CreateCopiesInto(host, textSource, light);

    parent.Children().RemoveAt(idx);
    outer.Margin(Thickness{0, 0, 0, 0});
    outer.HorizontalAlignment(HorizontalAlignment::Stretch);
    outer.VerticalAlignment(VerticalAlignment::Stretch);
    outer.Width(std::numeric_limits<double>::quiet_NaN());
    outer.Height(std::numeric_limits<double>::quiet_NaN());
    outer.MinWidth(0.0);
    outer.MinHeight(0.0);
    outer.MaxWidth(std::numeric_limits<double>::infinity());
    outer.MaxHeight(std::numeric_limits<double>::infinity());
    Grid::SetRow(outer, 0);
    Grid::SetColumn(outer, 0);
    Grid::SetRowSpan(outer, 1);
    Grid::SetColumnSpan(outer, 1);
    Canvas::SetLeft(outer, 0.0);
    Canvas::SetTop(outer, 0.0);

    host.Children().Append(outer);
    InsertChildAt(parent, idx, host);
    entry.host = winrt::make_weak(host);
    g_wrapEntries.push_back(std::move(entry));
    Wh_Log(L"Wrapped element: %s", textSource.Name().c_str());
    return true;
}

bool WrapLabel(TextBlock const& tb) {
    return WrapElement(tb, tb);
}

void EnsureAndSyncCopies(Grid const& host, TextBlock const& src, bool textIsLight) {
    uint64_t srcAbi = reinterpret_cast<uint64_t>(winrt::get_abi(src));
    int rings = std::clamp(g_settings.outlineThickness, 1, 4);
    int expected = 8 * rings;
    auto children = host.Children();
    int count = 0;
    for (uint32_t i = 0; i < children.Size(); i++) {
        auto fe = children.GetAt(i).try_as<TextBlock>();
        if (fe && fe.Name() == kCopyName && GetSourceAbi(fe) == srcAbi) count++;
    }
    if (count != expected) {
        DbgLog(L"EnsureCopies: %s count=%d expected=%d -> recreate", src.Name().c_str(), count, expected);
        for (uint32_t i = children.Size(); i > 0; i--) {
            auto fe = children.GetAt(i - 1).try_as<TextBlock>();
            if (fe && fe.Name() == kCopyName) children.RemoveAt(i - 1);
        }
        CreateCopiesInto(host, src, textIsLight);
    }
    for (uint32_t i = 0; i < children.Size(); i++) {
        auto fe = children.GetAt(i).try_as<TextBlock>();
        if (fe && fe.Name() == kCopyName && GetSourceAbi(fe) == srcAbi) {
            try {
                SyncCopy(fe, src, textIsLight);
            } catch (...) {}
        }
    }
}

// ---------------------------------------------------------------- plates (native border styling)

PlateSide GetPlateSide(Border const& border) {
    // BackgroundElement 属于左侧/中间的任务栏按钮（应用、开始、搜索等）；
    // BackgroundBorder 属于右侧系统托盘按钮。保持按元素名区分，避免把右侧算进左侧。
    auto name = border.Name();
    if (name == L"BackgroundBorder") return PlateSide::Right;
    if (name == L"BackgroundElement") return PlateSide::Left;
    return PlateSide::Unknown;
}

bool IsPlateEnabled(PlateSide side) {
    if (side == PlateSide::Left) return g_settings.leftIconPlate;
    if (side == PlateSide::Right) return g_settings.iconPlate;
    return false;
}

void ApplyPlate(Border const& border, PlateEntry& entry, bool textIsLight, int opacity,
                int radiusSetting) {
    winrt::Windows::UI::Color want = MakeColor(ResolvePlateArgb(textIsLight), opacity);
    try {
        bool needs = true;
        auto bg = border.Background();
        if (bg) {
            if (auto sb = bg.try_as<SolidColorBrush>()) {
                if (SameColor(sb.Color(), want)) needs = false;
            }
        }
        if (needs) {
            SolidColorBrush b;
            b.Color(want);
            border.Background(b);
            entry.backgroundSet = true;
        }
        double radius = (double)std::clamp(radiusSetting, 0, 24);
        auto r = border.CornerRadius();
        if (r.TopLeft != radius || r.TopRight != radius || r.BottomRight != radius ||
            r.BottomLeft != radius) {
            CornerRadius cr{};
            cr.TopLeft = radius;
            cr.TopRight = radius;
            cr.BottomRight = radius;
            cr.BottomLeft = radius;
            border.CornerRadius(cr);
            entry.radiusSet = true;
        }
    } catch (...) {}
}

PlateEntry* TrackPlate(Border const& border, PlateSide side) {
    void* abi = winrt::get_abi(border);
    for (auto& e : g_plateEntries) {
        if (auto b = e.border.get()) {
            if (winrt::get_abi(b) == abi) {
                if (e.side == PlateSide::Unknown) e.side = side;
                return &e;
            }
        }
    }
    PlateEntry pe;
    pe.border = winrt::make_weak(border);
    pe.side = side;
    g_plateEntries.push_back(std::move(pe));
    return &g_plateEntries.back();
}

void ReleasePlateEntry(PlateEntry& entry) {
    if (auto b = entry.border.get()) {
        // 不把之前读到的“当前有效值”写回去：活动窗口的动画高亮可能正停在那里，
        // 写回本地值会把那一瞬间的高亮永久钉在按钮上。清除本地值，交还给 Windows
        // 的 VisualState / 动画来显示原生悬停与运行高亮。
        try {
            if (entry.backgroundSet) b.ClearValue(Border::BackgroundProperty());
        } catch (...) {
        }
        try {
            if (entry.radiusSet) b.ClearValue(Border::CornerRadiusProperty());
        } catch (...) {
        }
    }
    entry.backgroundSet = false;
    entry.radiusSet = false;
}

void RestorePlates() {
    for (auto& e : g_plateEntries) ReleasePlateEntry(e);
    g_plateEntries.clear();
}

// ---------------------------------------------------------------- tree scan

struct ScanResult {
    std::vector<TextBlock> sources;
    std::vector<TextBlock> copies;
    std::vector<Border> borders;  // BackgroundElement（任务栏按钮）/ BackgroundBorder（托盘按钮）
};

void CollectTree(FrameworkElement const& el, ScanResult& out) {
    int count = VisualTreeHelper::GetChildrenCount(el);
    for (int i = 0; i < count; i++) {
        auto fe = VisualTreeHelper::GetChild(el, i).try_as<FrameworkElement>();
        if (!fe) continue;
        if (auto tb = fe.try_as<TextBlock>()) {
            if (tb.Name() == kCopyName) {
                out.copies.push_back(tb);
            } else if (MatchesTarget(tb)) {
                out.sources.push_back(tb);
            }
        } else if (auto border = fe.try_as<Border>()) {
            auto n = border.Name();
            if (n == L"BackgroundElement" || n == L"BackgroundBorder") {
                out.borders.push_back(border);
            }
        }
        CollectTree(fe, out);
    }
}

void PruneRoots() {
    for (auto it = g_roots.begin(); it != g_roots.end();) {
        if (!it->get()) {
            it = g_roots.erase(it);
        } else {
            ++it;
        }
    }
}

void RegisterRoot(FrameworkElement const& root) {
    void* abi = winrt::get_abi(root);
    for (auto& wr : g_roots) {
        if (auto r = wr.get()) {
            if (winrt::get_abi(r) == abi) return;
        }
    }
    g_roots.push_back(winrt::make_weak(root));
}

void SyncPlates(ScanResult const& scan, bool fallbackLight) {
    // 先只释放“已经被关闭的那一侧”。右侧仍在启用时保持原引用与本地值，
    // 切换左侧开关不会重建、闪动或改写右侧托盘。
    int released = 0;
    for (auto it = g_plateEntries.begin(); it != g_plateEntries.end();) {
        if (!it->border.get()) {
            it = g_plateEntries.erase(it);
        } else if (!IsPlateEnabled(it->side)) {
            ReleasePlateEntry(*it);
            ++released;
            it = g_plateEntries.erase(it);
        } else {
            ++it;
        }
    }
    if (released > 0) {
        DbgLog(L"plates released: %d (leftOn=%d rightOn=%d)", released,
               (int)g_settings.leftIconPlate, (int)g_settings.iconPlate);
    }

    if (!g_settings.leftIconPlate && !g_settings.iconPlate) return;

    bool light = fallbackLight;
    int lightCount = 0;
    int darkCount = 0;
    for (auto const& s : scan.sources) {
        bool isLight = false;
        if (TryGetLightForeground(s, isLight)) {
            if (isLight) lightCount++; else darkCount++;
        }
    }
    if (lightCount + darkCount > 0) light = lightCount >= darkCount;

    int leftApplied = 0;
    int rightApplied = 0;
    for (auto const& border : scan.borders) {
        PlateSide side = GetPlateSide(border);
        if (!IsPlateEnabled(side)) continue;
        try {
            PlateEntry* entry = TrackPlate(border, side);
            ApplyPlate(border, *entry, light, g_settings.plateOpacity, g_settings.plateRadius);
            if (side == PlateSide::Left) leftApplied++; else rightApplied++;
        } catch (...) {}
    }
    static int s_lastLeft = -1, s_lastRight = -1;
    if (leftApplied != s_lastLeft || rightApplied != s_lastRight) {
        s_lastLeft = leftApplied;
        s_lastRight = rightApplied;
        DbgLog(L"plates applied: left=%d right=%d", leftApplied, rightApplied);
    }
}

void SyncScan(ScanResult const& scan, bool fallbackLight) {
    std::unordered_map<uint64_t, TextBlock> sourcesByAbi;
    for (auto const& tb : scan.sources) {
        sourcesByAbi.emplace(reinterpret_cast<uint64_t>(winrt::get_abi(tb)), tb);
    }

    for (auto const& copy : scan.copies) {
        uint64_t tag = GetSourceAbi(copy);
        bool keep = sourcesByAbi.find(tag) != sourcesByAbi.end();
        if (keep) {
            auto hostObj = VisualTreeHelper::GetParent(copy);
            auto host = hostObj ? hostObj.try_as<Panel>() : nullptr;
            if (!host || host.Name() != kHostName) keep = false;
        }
        if (!keep) {
            try {
                auto parentObj = VisualTreeHelper::GetParent(copy);
                if (auto parent = parentObj ? parentObj.try_as<Panel>() : nullptr) {
                    RemoveChild(parent, copy);
                }
            } catch (...) {}
        }
    }

    for (auto const& src : scan.sources) {
        bool light = IsLightForeground(src, fallbackLight);
        Grid host = nullptr;
        FrameworkElement cur = src;
        for (int depth = 0; depth < 4; depth++) {
            auto pObj = VisualTreeHelper::GetParent(cur);
            auto pFe = pObj ? pObj.try_as<FrameworkElement>() : nullptr;
            if (!pFe) break;
            auto g = pFe.try_as<Grid>();
            if (g && g.Name() == kHostName) { host = g; break; }
            cur = pFe;
        }
        if (!host) {
            continue;  // 下一轮会重试 wrap
        }
        try {
            EnsureAndSyncCopies(host, src, light);
        } catch (...) {}
    }

    SyncPlates(scan, fallbackLight);
}

void PruneWrapEntries() {
    for (auto it = g_wrapEntries.begin(); it != g_wrapEntries.end();) {
        if (!it->label.get() || !it->host.get()) {
            it = g_wrapEntries.erase(it);
        } else {
            ++it;
        }
    }
}

void PrunePlateEntries() {
    for (auto it = g_plateEntries.begin(); it != g_plateEntries.end();) {
        if (!it->border.get()) {
            it = g_plateEntries.erase(it);
        } else {
            ++it;
        }
    }
}

void DoScanAndSync() {
    if (g_unloading) return;
    PruneRoots();
    bool fallbackLight = IsTaskbarDarkTheme();

    for (auto& wr : g_roots) {
        auto root = wr.get();
        if (!root) continue;
        ScanResult scan;
        CollectTree(root, scan);
        {
            static size_t s_lastSources = 0, s_lastCopies = 0, s_lastBorders = 0, s_lastState = 0;
            size_t state = (g_settings.leftIconPlate ? 1u : 0u) |
                           (g_settings.iconPlate ? 2u : 0u) |
                           (g_settings.textOutline ? 4u : 0u);
            if (scan.sources.size() != s_lastSources || scan.copies.size() != s_lastCopies ||
                scan.borders.size() != s_lastBorders || state != s_lastState) {
                s_lastSources = scan.sources.size();
                s_lastCopies = scan.copies.size();
                s_lastBorders = scan.borders.size();
                s_lastState = state;
                DbgLog(L"scan: sources=%d copies=%d borders=%d fallbackLight=%d textOn=%d leftPlate=%d rightPlate=%d",
                       (int)scan.sources.size(), (int)scan.copies.size(), (int)scan.borders.size(),
                       (int)fallbackLight, (int)g_settings.textOutline,
                       (int)g_settings.leftIconPlate, (int)g_settings.iconPlate);
            }
        }
        bool wrappedAny = false;
        if (g_settings.textOutline) {
            for (auto const& tb : scan.sources) {
                FrameworkElement outer = nullptr;
                auto parentObj = VisualTreeHelper::GetParent(tb);
                if (parentObj && parentObj.try_as<Panel>()) {
                    outer = tb;
                } else if (auto container = parentObj ? parentObj.try_as<FrameworkElement>() : nullptr) {
                    auto gpObj = VisualTreeHelper::GetParent(container);
                    if (gpObj && gpObj.try_as<Panel>()) outer = container;
                }
                if (!outer) {
                    static std::atomic<int> s_skipLog{0};
                    if (s_skipLog.fetch_add(1) < 20) {
                        DbgLog(L"skip source %s: parent=%s", tb.Name().c_str(), parentObj ? winrt::get_class_name(parentObj).c_str() : L"null");
                    }
                    continue;
                }
                auto outerParentObj = VisualTreeHelper::GetParent(outer);
                auto outerParent = outerParentObj ? outerParentObj.try_as<Panel>() : nullptr;
                if (!outerParent || outerParent.Name() == kHostName) continue;
                try {
                    if (WrapElement(outer, tb)) wrappedAny = true;
                } catch (const winrt::hresult_error& e) {
                    DbgLog(L"wrap hresult for %s: %s", tb.Name().c_str(), e.message().c_str());
                } catch (...) {
                    DbgLog(L"wrap exception for %s", tb.Name().c_str());
                }
            }
            if (wrappedAny) {
                scan = ScanResult{};
                CollectTree(root, scan);
            }
        }
        SyncScan(scan, fallbackLight);
    }
    PruneWrapEntries();
    PrunePlateEntries();
}

void UnwrapAll() {
    for (auto& e : g_wrapEntries) {
        auto label = e.label.get();
        if (!label) continue;
        auto parentObj = VisualTreeHelper::GetParent(label);
        auto host = parentObj ? parentObj.try_as<Panel>() : nullptr;
        if (!host || host.Name() != kHostName) continue;

        try {
            label.Margin(e.margin);
            label.HorizontalAlignment(e.hAlign);
            label.VerticalAlignment(e.vAlign);
            label.Width(e.width);
            label.Height(e.height);
            label.MinWidth(e.minWidth);
            label.MinHeight(e.minHeight);
            label.MaxWidth(e.maxWidth);
            label.MaxHeight(e.maxHeight);
            Grid::SetRow(label, e.gridRow);
            Grid::SetColumn(label, e.gridColumn);
            Grid::SetRowSpan(label, e.gridRowSpan);
            Grid::SetColumnSpan(label, e.gridColumnSpan);
            Canvas::SetLeft(label, e.canvasLeft);
            Canvas::SetTop(label, e.canvasTop);
        } catch (...) {}

        auto hostParentObj = VisualTreeHelper::GetParent(host);
        auto hostParent = hostParentObj ? hostParentObj.try_as<Panel>() : nullptr;
        RemoveChild(host, label);
        if (hostParent) {
            uint32_t idx = IndexOfChild(hostParent, host);
            if (idx != kInvalidIndex) {
                try {
                    hostParent.Children().RemoveAt(idx);
                    InsertChildAt(hostParent, idx, label);
                } catch (...) {}
            }
        }
    }
    g_wrapEntries.clear();
}

void RebuildAll() {
    UnwrapAll();
    RestorePlates();
    g_lastSyncTick = 0;
    DoScanAndSync();
}

// ---------------------------------------------------------------- render hook

void OnCompositionRendering(winrt::Windows::Foundation::IInspectable const&,
                            winrt::Windows::Foundation::IInspectable const&) {
    if (g_unloading) return;
    uint64_t now = GetTickCount64();
    uint64_t last = g_lastSyncTick.load();
    if (now - last < 350) return;
    if (!g_lastSyncTick.compare_exchange_strong(last, now)) return;
    try {
        if (!g_candidates.empty()) ResolveCandidates();
        DoScanAndSync();
    } catch (...) {}
}

void EnsureRenderingHook() {
    if (g_renderingHooked) return;
    try {
        g_renderingToken = CompositionTarget::Rendering(OnCompositionRendering);
        g_renderingHooked = true;
    } catch (...) {}
}

// ---------------------------------------------------------------- settings

void LoadSettings() {
    g_settings.textOutline = Wh_GetIntSetting(L"TextOutline") != 0;
    g_settings.outlineThickness = std::clamp(Wh_GetIntSetting(L"OutlineThickness"), 1, 4);
    g_settings.outlineOpacity = std::clamp(Wh_GetIntSetting(L"OutlineOpacity"), 0, 100);
    g_settings.autoColor = Wh_GetIntSetting(L"AutoColor") != 0;

    PCWSTR s = Wh_GetStringSetting(L"OutlineColor");
    g_settings.outlineColor = ParseColor(s, 0xFF000000u);
    if (s) Wh_FreeStringSetting(s);

    g_settings.leftIconPlate = Wh_GetIntSetting(L"LeftIconPlate") != 0;
    g_settings.iconPlate = Wh_GetIntSetting(L"IconPlate") != 0;
    g_settings.plateOpacity = std::clamp(Wh_GetIntSetting(L"PlateOpacity"), 0, 100);
    g_settings.plateRadius = std::clamp(Wh_GetIntSetting(L"PlateRadius"), 0, 24);

    s = Wh_GetStringSetting(L"PlateColor");
    g_settings.plateColor = ParseColor(s, 0xFF000000u);
    if (s) Wh_FreeStringSetting(s);

    g_settings.outlineLabels = Wh_GetIntSetting(L"OutlineLabels") != 0;
    g_settings.outlineClock = Wh_GetIntSetting(L"OutlineClock") != 0;
    g_settings.outlineTray = Wh_GetIntSetting(L"OutlineTray") != 0;
    g_settings.outlineSearch = Wh_GetIntSetting(L"OutlineSearch") != 0;
}

// ---------------------------------------------------------------- hooks

using TaskListButton_UpdateVisualStates_t = void(WINAPI*)(void*);
TaskListButton_UpdateVisualStates_t TaskListButton_UpdateVisualStates_Original;

using TaskListButton_UpdateButtonPadding_t = void(WINAPI*)(void*);
TaskListButton_UpdateButtonPadding_t TaskListButton_UpdateButtonPadding_Original;

using ExperienceToggleButton_UpdateVisualStates_t = void(WINAPI*)(void*);
ExperienceToggleButton_UpdateVisualStates_t ExperienceToggleButton_UpdateVisualStates_Original;

FrameworkElement GetFrameworkElementFromNative(void* pThis) {
    try {
        void* iUnknownPtr = (void**)pThis + 3;
        winrt::Windows::Foundation::IUnknown iUnknown;
        winrt::copy_from_abi(iUnknown, iUnknownPtr);
        return iUnknown.try_as<FrameworkElement>();
    } catch (...) {
        return nullptr;
    }
}

void RememberCandidate(FrameworkElement const& elem) {
    void* abi = winrt::get_abi(elem);
    for (auto& wr : g_candidates) {
        if (auto c = wr.get()) {
            if (winrt::get_abi(c) == abi) return;
        }
    }
    if (g_candidates.size() >= 16) {
        for (auto it = g_candidates.begin(); it != g_candidates.end();) {
            if (!it->get()) it = g_candidates.erase(it); else ++it;
        }
        if (g_candidates.size() >= 16) g_candidates.erase(g_candidates.begin());
    }
    g_candidates.push_back(winrt::make_weak(elem));
}

FrameworkElement FindRootFrom(FrameworkElement start) {
    try {
        FrameworkElement cur = start;
        for (int depth = 0; depth < 64 && cur; depth++) {
            if (winrt::get_class_name(cur) == L"Taskbar.TaskbarFrame") return cur;
            auto parent = VisualTreeHelper::GetParent(cur);
            cur = parent ? parent.try_as<FrameworkElement>() : nullptr;
        }
    } catch (...) {}
    return nullptr;
}

void ResolveCandidates() {
    for (auto it = g_candidates.begin(); it != g_candidates.end();) {
        auto c = it->get();
        if (!c) { it = g_candidates.erase(it); continue; }
        auto root = FindRootFrom(c);
        if (root) {
            RegisterRoot(root);
            it = g_candidates.erase(it);
        } else {
            ++it;
        }
    }
}

void OnTaskbarElement(void* pThis) {
    if (g_unloading) return;
    {
        uint64_t now = GetTickCount64();
        uint64_t lastKick = g_lastKickTick.load();
        if (now - lastKick < 500) return;
        if (!g_lastKickTick.compare_exchange_strong(lastKick, now)) return;
    }
    try {
        FrameworkElement elem = GetFrameworkElementFromNative(pThis);
        if (!elem) { DbgLog(L"OnTaskbarElement: no elem"); return; }

        FrameworkElement root = FindRootFrom(elem);
        if (root) {
            RegisterRoot(root);
        } else {
            RememberCandidate(elem);
        }
        DbgLog(L"OnTaskbarElement: elem=%s root=%d", winrt::get_class_name(elem).c_str(), root ? 1 : 0);

        auto dispatcher = elem.Dispatcher();
        if (!dispatcher) return;
        if (!g_dispatcher) g_dispatcher = dispatcher;

        if (g_kickPending.exchange(true)) return;
        auto weakElem = winrt::make_weak(elem);
        dispatcher.RunAsync(
            winrt::Windows::UI::Core::CoreDispatcherPriority::Low,
            [weakElem]() {
                g_kickPending = false;
                if (g_unloading) return;
                auto e = weakElem.get();
                if (!e) return;
                auto r = FindRootFrom(e);
                if (r) RegisterRoot(r);
                EnsureRenderingHook();
                DbgLog(L"kick: renderingHooked=%d roots=%d cands=%d", (int)g_renderingHooked, (int)g_roots.size(), (int)g_candidates.size());
                try {
                    DoScanAndSync();
                } catch (const winrt::hresult_error& ex) {
                    DbgLog(L"kick scan hresult: %s", ex.message().c_str());
                } catch (...) {
                    DbgLog(L"kick scan exception");
                }
            });
    } catch (...) {
        g_kickPending = false;
    }
}

void WINAPI TaskListButton_UpdateVisualStates_Hook(void* pThis) {
    static std::atomic<int> s_calls{0};
    if (s_calls.fetch_add(1) < 2) DbgLog(L"hook: UpdateVisualStates");
    if (TaskListButton_UpdateVisualStates_Original) TaskListButton_UpdateVisualStates_Original(pThis);
    OnTaskbarElement(pThis);
}

void WINAPI TaskListButton_UpdateButtonPadding_Hook(void* pThis) {
    static std::atomic<int> s_calls{0};
    if (s_calls.fetch_add(1) < 2) DbgLog(L"hook: UpdateButtonPadding");
    if (TaskListButton_UpdateButtonPadding_Original) TaskListButton_UpdateButtonPadding_Original(pThis);
    OnTaskbarElement(pThis);
}

void WINAPI ExperienceToggleButton_UpdateVisualStates_Hook(void* pThis) {
    static std::atomic<int> s_calls{0};
    if (s_calls.fetch_add(1) < 2) DbgLog(L"hook: ExperienceUpdateVisualStates");
    if (ExperienceToggleButton_UpdateVisualStates_Original) ExperienceToggleButton_UpdateVisualStates_Original(pThis);
    OnTaskbarElement(pThis);
}

using TaskbarFrame_OnPointerMoved_t = int(WINAPI*)(void* pThis, void* pArgs);
TaskbarFrame_OnPointerMoved_t TaskbarFrame_OnPointerMoved_Original;

int WINAPI TaskbarFrame_OnPointerMoved_Hook(void* pThis, void* pArgs) {
    static std::atomic<int> s_calls{0};
    if (s_calls.fetch_add(1) < 2) DbgLog(L"hook: OnPointerMoved");
    OnTaskbarElement(pThis);
    return TaskbarFrame_OnPointerMoved_Original ? TaskbarFrame_OnPointerMoved_Original(pThis, pArgs) : 0;
}

bool HookTaskbarViewDllSymbols(HMODULE module) {
    WindhawkUtils::SYMBOL_HOOK taskbarViewHooks[] = {
        {
            {LR"(private: void __cdecl winrt::Taskbar::implementation::TaskListButton::UpdateVisualStates(void))"},
            &TaskListButton_UpdateVisualStates_Original,
            TaskListButton_UpdateVisualStates_Hook,
            true,
        },
        {
            {LR"(private: void __cdecl winrt::Taskbar::implementation::TaskListButton::UpdateButtonPadding(void))"},
            &TaskListButton_UpdateButtonPadding_Original,
            TaskListButton_UpdateButtonPadding_Hook,
            true,
        },
        {
            {LR"(private: void __cdecl winrt::Taskbar::implementation::ExperienceToggleButton::UpdateVisualStates(void))"},
            &ExperienceToggleButton_UpdateVisualStates_Original,
            ExperienceToggleButton_UpdateVisualStates_Hook,
            true,
        },
        {
            {LR"(public: virtual int __cdecl winrt::impl::produce<struct winrt::Taskbar::implementation::TaskbarFrame,struct winrt::Windows::UI::Xaml::Controls::IControlOverrides>::OnPointerMoved(void *))"},
            &TaskbarFrame_OnPointerMoved_Original,
            TaskbarFrame_OnPointerMoved_Hook,
            true,
        },
    };

    if (!HookSymbols(module, taskbarViewHooks, ARRAYSIZE(taskbarViewHooks))) {
        Wh_Log(L"HookSymbols failed");
        return false;
    }
    return true;
}

HMODULE GetTaskbarViewModuleHandle() {
    HMODULE m = GetModuleHandle(L"Taskbar.View.dll");
    return m ? m : GetModuleHandle(L"ExplorerExtensions.dll");
}

using LoadLibraryExW_t = decltype(&LoadLibraryExW);
LoadLibraryExW_t LoadLibraryExW_Original;

HMODULE WINAPI LoadLibraryExW_Hook(LPCWSTR lpLibFileName, HANDLE hFile, DWORD dwFlags) {
    HMODULE module = LoadLibraryExW_Original(lpLibFileName, hFile, dwFlags);
    if (module && lpLibFileName && wcsstr(lpLibFileName, L"Taskbar") != nullptr) {
        DbgLog(L"LoadLibraryExW_Hook: %s -> %p (loadedFlag=%d, cur=%p)", lpLibFileName, (void*)module, (int)g_taskbarViewDllLoaded.load(), (void*)GetTaskbarViewModuleHandle());
    }
    if (module && !g_taskbarViewDllLoaded &&
        GetTaskbarViewModuleHandle() == module &&
        !g_taskbarViewDllLoaded.exchange(true)) {
        DbgLog(L"LoadLibraryExW_Hook: taskbar module matched, hooking symbols");
        if (HookTaskbarViewDllSymbols(module)) {
            g_hooksApplied = true;
            Wh_ApplyHookOperations();
            DbgLog(L"LoadLibraryExW_Hook: symbols hooked o1=%p o2=%p o3=%p o4=%p", (void*)TaskListButton_UpdateVisualStates_Original, (void*)TaskListButton_UpdateButtonPadding_Original, (void*)ExperienceToggleButton_UpdateVisualStates_Original, (void*)TaskbarFrame_OnPointerMoved_Original);
        } else {
            DbgLog(L"LoadLibraryExW_Hook: HookTaskbarViewDllSymbols failed");
        }
    }
    return module;
}

}  // namespace

BOOL Wh_ModInit() {
    Wh_Log(L"Taskbar Text Outline: init");
    DbgLog(L"Wh_ModInit start");
    g_unloading = false;
    LoadSettings();

    if (HMODULE module = GetTaskbarViewModuleHandle()) {
        g_taskbarViewDllLoaded = true;
        if (!HookTaskbarViewDllSymbols(module)) { DbgLog(L"Wh_ModInit: HookSymbols failed"); return FALSE; }
        DbgLog(L"Wh_ModInit: hooks ok o1=%p o2=%p o3=%p o4=%p", (void*)TaskListButton_UpdateVisualStates_Original, (void*)TaskListButton_UpdateButtonPadding_Original, (void*)ExperienceToggleButton_UpdateVisualStates_Original, (void*)TaskbarFrame_OnPointerMoved_Original);
    } else {
        DbgLog(L"Wh_ModInit: Taskbar.View.dll not loaded yet");
        HMODULE kb = GetModuleHandle(L"kernelbase.dll");
        if (!kb) return TRUE;
        auto pLoadLibraryExW = (decltype(&LoadLibraryExW))GetProcAddress(kb, "LoadLibraryExW");
        if (!pLoadLibraryExW) { DbgLog(L"Wh_ModInit: LoadLibraryExW not found"); return TRUE; }
        WindhawkUtils::SetFunctionHook(pLoadLibraryExW, LoadLibraryExW_Hook, &LoadLibraryExW_Original);
        DbgLog(L"Wh_ModInit: LoadLibraryExW hook queued at %p", (void*)pLoadLibraryExW);
    }
    return TRUE;
}

void Wh_ModUninit() {
    Wh_Log(L"Taskbar Text Outline: uninit");
    g_unloading = true;
    winrt::Windows::UI::Core::CoreDispatcher dispatcher = g_dispatcher;
    if (dispatcher) {
        auto cleanup = []() {
            try {
                if (g_renderingHooked) {
                    CompositionTarget::Rendering(g_renderingToken);
                    g_renderingHooked = false;
                }
                UnwrapAll();
                RestorePlates();
            } catch (...) {}
        };
        try {
            if (dispatcher.HasThreadAccess()) {
                cleanup();
            } else {
                dispatcher
                    .RunAsync(winrt::Windows::UI::Core::CoreDispatcherPriority::Normal, cleanup)
                    .get();
            }
        } catch (...) {}
    }
    g_roots.clear();
    g_dispatcher = nullptr;
}

BOOL Wh_ModSettingsChanged(BOOL* bReload) {
    if (bReload) *bReload = FALSE;
    Settings old = g_settings;
    LoadSettings();
    bool textChanged =
        old.textOutline != g_settings.textOutline ||
        old.outlineThickness != g_settings.outlineThickness ||
        old.outlineOpacity != g_settings.outlineOpacity ||
        old.autoColor != g_settings.autoColor ||
        old.outlineColor != g_settings.outlineColor ||
        old.outlineLabels != g_settings.outlineLabels ||
        old.outlineClock != g_settings.outlineClock ||
        old.outlineTray != g_settings.outlineTray ||
        old.outlineSearch != g_settings.outlineSearch;
    bool plateChanged =
        old.leftIconPlate != g_settings.leftIconPlate ||
        old.iconPlate != g_settings.iconPlate ||
        old.plateOpacity != g_settings.plateOpacity ||
        old.plateRadius != g_settings.plateRadius ||
        old.plateColor != g_settings.plateColor;
    DbgLog(L"Wh_ModSettingsChanged: text=%d leftPlate=%d rightPlate=%d textChanged=%d plateChanged=%d",
           (int)g_settings.textOutline, (int)g_settings.leftIconPlate, (int)g_settings.iconPlate,
           (int)textChanged, (int)plateChanged);
    winrt::Windows::UI::Core::CoreDispatcher dispatcher = g_dispatcher;
    if (dispatcher && (textChanged || plateChanged)) {
        try {
            dispatcher.RunAsync(
                winrt::Windows::UI::Core::CoreDispatcherPriority::Normal,
                [textChanged]() {
                    if (g_unloading) return;
                    try {
                        if (textChanged) {
                            RebuildAll();
                        } else {
                            // 只改衬底：直接增量同步，右侧继续使用原来的元素和设置。
                            DoScanAndSync();
                        }
                    } catch (...) {}
                });
        } catch (...) {}
    }
    return TRUE;
}
