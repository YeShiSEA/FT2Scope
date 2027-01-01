/*
 * native_ui_win32.cpp - Win32 native UI backend for FT2Scope.
 *
 * The window frame, title bar, menu bar and common file dialogs are real OS
 * widgets. Everything else (toolbar, tabs, settings/log controls, scrollbar,
 * status bar, bottom buttons) is painted into a single double-buffered client
 * area. No stacked child controls -> no ghosting, no z-order穿模, no full-window
 * flicker on scroll/resize, and complete control over dark-mode contrast.
 * The pattern editor / oscilloscope still lives in an embedded SDL canvas HWND.
 */
#ifdef _WIN32
#include "native_ui.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include <map>
#include <algorithm>
#include <SDL2/SDL.h>

namespace NativeUI {

/* ---- Canvas input event queue (shared by both backends) ---------------- */
static std::vector<CanvasEvent> g_canvasEvents;
void pushCanvasEvent(const CanvasEvent &ev) { g_canvasEvents.push_back(ev); }
bool popCanvasEvent(CanvasEvent &out)
{
    if (g_canvasEvents.empty()) return false;
    out = g_canvasEvents.front();
    g_canvasEvents.erase(g_canvasEvents.begin());
    return true;
}
void clearCanvasEvents() { g_canvasEvents.clear(); }

static HINSTANCE g_hinst = nullptr;
static HFONT g_uiFont = nullptr;
static HFONT g_uiFontBold = nullptr;
static bool g_darkTheme = false;
static const wchar_t *kCanvasClass = L"FT2ScopeCanvasClass";
static const wchar_t *kMainClass   = L"FT2ScopeNativeWindow";
static std::vector<Window *> g_windows;

/* UTF-8 <-> UTF-16 */
static std::wstring toWide(const char *s)
{
    if (!s) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (n <= 0) return L"";
    std::wstring w((size_t)n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s, -1, &w[0], n);
    w.resize((size_t)(n - 1));
    return w;
}
static std::wstring toWide(const std::string &s) { return toWide(s.c_str()); }
static std::string toUtf8(const wchar_t *w)
{
    if (!w) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 0) return "";
    std::string s((size_t)n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
    s.resize((size_t)(n - 1));
    return s;
}

/* ---- Theme / DPI ------------------------------------------------------- */
struct Palette {
    COLORREF bg, bar, tab, tabActive, ctrl, ctrlBorder, ctrlHover,
              text, textDim, accent, track, groupLine, scrollBg, scrollThumb;
};
static const Palette darkPal = {
    RGB(30,30,32), RGB(37,37,40), RGB(37,37,40), RGB(48,48,54),
    RGB(46,46,50), RGB(72,72,80), RGB(62,62,70),
    RGB(232,232,236), RGB(160,160,170), RGB(0,122,204), RGB(74,74,82),
    RGB(70,70,78), RGB(24,24,26), RGB(100,100,110)
};
static const Palette lightPal = {
    RGB(245,245,247), RGB(232,232,236), RGB(232,232,236), RGB(255,255,255),
    RGB(255,255,255), RGB(170,170,178), RGB(224,224,230),
    RGB(24,24,28), RGB(90,90,100), RGB(0,120,215), RGB(190,190,198),
    RGB(190,190,198), RGB(235,235,238), RGB(150,150,160)
};
static inline const Palette &pal() { return g_darkTheme ? darkPal : lightPal; }

static bool detectDarkMode()
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        0, KEY_READ, &key) == ERROR_SUCCESS) {
        DWORD light = 1, sz = sizeof(light);
        if (RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, nullptr,
            (LPBYTE)&light, &sz) == ERROR_SUCCESS) {
            RegCloseKey(key);
            return light == 0;
        }
        RegCloseKey(key);
    }
    return false;
}

static void initDarkModeSupport()
{
    const char *env = getenv("FT2SCOPE_THEME");
    if (env && !strcmp(env, "dark")) g_darkTheme = true;
    else if (env && !strcmp(env, "light")) g_darkTheme = false;
    else g_darkTheme = detectDarkMode();
    HMODULE ux = GetModuleHandleW(L"uxtheme.dll");
    if (!ux) return;
    typedef int (WINAPI *SetPreferredAppModeFn)(int);
    SetPreferredAppModeFn setPref = (SetPreferredAppModeFn)GetProcAddress(ux, MAKEINTRESOURCEA(135));
    if (setPref) setPref(g_darkTheme ? 2 : 0);
    typedef void (WINAPI *RefreshFn)();
    RefreshFn refresh = (RefreshFn)GetProcAddress(ux, MAKEINTRESOURCEA(104));
    if (refresh) refresh();
    typedef void (WINAPI *FlushMenuFn)();
    FlushMenuFn flushMenu = (FlushMenuFn)GetProcAddress(ux, MAKEINTRESOURCEA(136));
    if (flushMenu) flushMenu();
}

static void enableDpiAwareness()
{
    typedef BOOL (WINAPI *SetDpiCtxFn)(DPI_AWARENESS_CONTEXT);
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (u32) {
        SetDpiCtxFn fn = (SetDpiCtxFn)GetProcAddress(u32, "SetProcessDpiAwarenessContext");
        if (fn) fn((DPI_AWARENESS_CONTEXT)-4);
    }
}

static void setDarkTitlebar(HWND hwnd)
{
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (!dwm) return;
    typedef HRESULT (WINAPI *SetAttrFn)(HWND, DWORD, const void *, DWORD);
    SetAttrFn fn = (SetAttrFn)GetProcAddress(dwm, "DwmSetWindowAttribute");
    if (fn) {
        DWORD dark = g_darkTheme ? 1 : 0;
        fn(hwnd, 20, &dark, sizeof(dark));
        fn(hwnd, 19, &dark, sizeof(dark));
    }
    FreeLibrary(dwm);
}

/* ---- GDI drawing helpers (single memory DC) ---------------------------- */
static void fillRect(HDC dc, int x, int y, int w, int h, COLORREF col)
{
    if (w <= 0 || h <= 0) return;
    HBRUSH br = (HBRUSH)GetStockObject(DC_BRUSH);
    SetDCBrushColor(dc, col);
    RECT r = { x, y, x + w, y + h };
    FillRect(dc, &r, br);
}
static void borderRect(HDC dc, int x, int y, int w, int h, COLORREF col)
{
    if (w <= 0 || h <= 0) return;
    HBRUSH old = (HBRUSH)SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
    HPEN pen = CreatePen(PS_SOLID, 1, col);
    HPEN oldPen = (HPEN)SelectObject(dc, pen);
    Rectangle(dc, x, y, x + w, y + h);
    SelectObject(dc, oldPen);
    DeleteObject(pen);
    SelectObject(dc, old);
}
static void drawText(HDC dc, const std::string &u8, int x, int y, int w, int h,
                     COLORREF col, UINT flags = DT_SINGLELINE | DT_VCENTER | DT_LEFT,
                     HFONT font = nullptr)
{
    if (w <= 0 || h <= 0) return;
    if (font) SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, col);
    RECT r = { x, y, x + w, y + h };
    std::wstring t = toWide(u8);
    DrawTextW(dc, t.c_str(), -1, &r, flags | DT_END_ELLIPSIS | DT_NOPREFIX);
    if (font) SelectObject(dc, g_uiFont);
}
static void drawTextW(HDC dc, const wchar_t *t, int x, int y, int w, int h,
                      COLORREF col, UINT flags = DT_SINGLELINE | DT_VCENTER | DT_LEFT,
                      HFONT font = nullptr)
{
    if (w <= 0 || h <= 0 || !t) return;
    if (font) SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, col);
    RECT r = { x, y, x + w, y + h };
    DrawTextW(dc, t, -1, &r, flags | DT_END_ELLIPSIS | DT_NOPREFIX);
    if (font) SelectObject(dc, g_uiFont);
}

static int pickColor(HWND owner, int initialRGB);

struct WinItem {
    int id = 0;
    CtrlKind kind = CtrlKind::Label;
    std::string label;
    std::string text;
    std::vector<std::string> items;
    int panel = 0;
    int group = 0;
    int value = 0, min = 0, max = 100;
    int x = 0, y = 0, w = 0, h = 0;   // design coords (before scroll)
    bool checked = false;
    bool enabled = true;
    bool hover = false;
    float rgb[3] = {1,1,1};
};
struct ToolItemDraw {
    int id = 0;
    ToolItem::Kind kind = ToolItem::Button;
    std::string label;
    std::vector<std::string> items;
    int value = 0;
    bool checked = false;
    int x = 0, w = 0;
    bool hover = false;
};
struct LogLine { std::string text; int level = 0; };

class WinWindow : public Window {
public:
    WindowSpec spec;
    Callbacks cb;
    HWND hwnd = nullptr;
    HWND canvas = nullptr;
    HMENU menu = nullptr;

    std::vector<WinItem> items;          // panel controls
    std::vector<ToolItemDraw> toolItems;
    std::vector<WinItem> bottomBtns;
    std::vector<std::string> tabTitles;
    std::string statusText;
    std::vector<LogLine> logLines;

    int clientW = 0, clientH = 0;
    int scrollY = 0;
    int activeTabIdx = 0;
    int focusedEntry = 0;      // item id currently accepting WM_CHAR
    int editingSlider = 0;     // slider id whose numeric box is being typed into
    std::string sliderEditBuf; // typed digits for editingSlider
    int draggingSlider = 0;    // item id of slider being dragged
    int sliderDragValue = 0;   // value at drag start, to defer save until release
    bool sliderDragChanged = false;
    int draggingScroll = 0;    // 1 = dragging scrollbar thumb
    int logScrollY = 0;        // manual scroll of the log text view
    bool logFollow = true;
    int scrollThumbY = 0, scrollThumbH = 0;
    int hoverRegion = 0;       // 0 none, 1 tab, 2 bottom, 3 toolbar, 4 scroll
    int hoverId = 0;
    bool visible = true;
    bool syncing = false;

    /* Layout bands (computed in layout()) */
    int toolbarH = 0, tabH = 0, statusH = 0, btnH = 0, canvasH = 0;
    int vpTop = 0, vpH = 0, vpW = 0;
    std::vector<int> panelContentH;

    WinWindow(const WindowSpec &s, const Callbacks &c) : spec(s), cb(c) {}

    ~WinWindow() override {}

    void show(bool v) override
    {
        visible = v;
        ShowWindow(hwnd, v ? SW_SHOW : SW_HIDE);
        if (v) UpdateWindow(hwnd);
    }
    bool isVisible() const override { return visible && IsWindowVisible(hwnd); }
    void close() override { PostMessageW(hwnd, WM_CLOSE, 0, 0); }
    void setTitle(const char *t) override { SetWindowTextW(hwnd, toWide(t).c_str()); }
    void *canvasHandle() override { return canvas; }
    void getCanvasSize(int &w, int &h) override
    {
        RECT r = {};
        if (canvas && GetClientRect(canvas, &r)) { w = r.right; h = r.bottom; }
        else { w = 640; h = 320; }
    }
    void setMenuItem(int id, bool checked, bool enabled) override
    {
        if (!menu) return;
        EnableMenuItem(menu, id, MF_BYCOMMAND | (enabled ? MF_ENABLED : MF_GRAYED));
        CheckMenuItem(menu, id, MF_BYCOMMAND | (checked ? MF_CHECKED : MF_UNCHECKED));
    }
    void setToolItem(int id, bool checked, int value) override
    {
        for (auto &t : toolItems) {
            if (t.id != id) continue;
            t.checked = checked;
            if (t.kind == ToolItem::Combo) t.value = value;
        }
        invalidate();
    }
    void setControl(int id, int value, const char *text) override
    {
        bool found = false;
        for (auto &it : items) {
            if (it.id != id) continue;
            found = true;
            switch (it.kind) {
                case CtrlKind::Check:
                case CtrlKind::Radio: it.checked = (value != 0); break;
                case CtrlKind::Combo:
                case CtrlKind::Slider: it.value = value; break;
                case CtrlKind::Color:
                    if (value >= 0) {
                        it.rgb[0] = ((value >> 16) & 255) / 255.0f;
                        it.rgb[1] = ((value >> 8) & 255) / 255.0f;
                        it.rgb[2] = (value & 255) / 255.0f;
                    }
                    break;
                case CtrlKind::Entry: if (text) it.text = text; break;
                case CtrlKind::Label:
                case CtrlKind::Group: if (text) it.label = text; break;
                default: break;
            }
        }
        for (auto &b : bottomBtns) if (b.id == id) { found = true; }
        if (!found) return;
        invalidate();
    }
    int getControlValue(int id) const override
    {
        for (const auto &it : items) if (it.id == id) return it.value;
        return 0;
    }
    const char *getControlText(int id) const override
    {
        for (const auto &it : items) if (it.id == id) return it.text.c_str();
        return "";
    }
    void setControlEnabled(int id, bool enabled) override
    {
        for (auto &it : items) if (it.id == id) it.enabled = enabled;
        invalidate();
    }
    void setStatus(const char *text) override
    {
        statusText = text ? text : "";
        invalidate();
    }
    void invalidateLog()
    {
        if (!hwnd) return;
        for (const auto &it : items) {
            if (it.kind != CtrlKind::LogText) continue;
            int x, y, w, h; itemRect(it, x, y, w, h);
            RECT r = { x, y, x + w, y + h };
            InvalidateRect(hwnd, &r, FALSE);
            return;
        }
        invalidate();
    }
    void appendLog(const char *text, int level) override
    {
        if (!text) return;
        /* Strip CR/LF (DrawTextW renders CR as a tofu box). */
        std::string clean;
        clean.reserve(strlen(text));
        for (const char *p = text; *p; p++)
            if (*p != '\r' && *p != '\n') clean.push_back(*p);
        logLines.push_back({ clean, level });
        /* Bound stored lines to avoid unbounded memory growth. */
        if (logLines.size() > 20000)
            logLines.erase(logLines.begin(), logLines.begin() + (logLines.size() - 16000));
        invalidateLog();
    }
    void clearLog() override { logLines.clear(); invalidateLog(); }
    void setLogFollow(bool on) override { logFollow = on; if (on) logScrollY = 0; }
    int activeTab() const override { return activeTabIdx; }
    void setActiveTab(int idx) override
    {
        activeTabIdx = std::clamp(idx, 0, std::max(0, (int)tabTitles.size() - 1));
        scrollY = 0;
        invalidate();
    }
    void invalidate() { if (hwnd) InvalidateRect(hwnd, nullptr, FALSE); }

    void rebuildMenu()
    {
        if (!spec.hasMenu) return;
        menu = CreateMenu();
        for (const auto &root : spec.menu.roots) {
            HMENU sub = CreateMenu();
            for (const auto &item : root.children) addMenuItem(sub, item);
            AppendMenuW(menu, MF_POPUP, (UINT_PTR)sub, toWide(root.label).c_str());
        }
        SetMenu(hwnd, menu);
    }
    void addMenuItem(HMENU h, const MenuItem &item)
    {
        if (item.id == 0 && item.label.empty()) { AppendMenuW(h, MF_SEPARATOR, 0, nullptr); return; }
        UINT flags = MF_STRING;
        if (item.checkable && item.checked) flags |= MF_CHECKED;
        if (!item.enabled) flags |= MF_GRAYED;
        std::wstring label = item.accel.empty() ? toWide(item.label)
            : (toWide(item.label) + L"\t" + toWide(item.accel));
        if (!item.children.empty()) {
            HMENU sub = CreateMenu();
            for (const auto &ch : item.children) addMenuItem(sub, ch);
            AppendMenuW(h, MF_POPUP | flags, (UINT_PTR)sub, label.c_str());
        } else {
            AppendMenuW(h, flags, (UINT_PTR)item.id, label.c_str());
        }
    }

    /* Build flat item models from WindowSpec. */
    void buildModels()
    {
        tabTitles.clear();
        for (const auto &p : spec.panels) tabTitles.push_back(p.title);
        activeTabIdx = 0;

        const int kLabelW = 200, kCtrlW = 320, kRowH = 28, kGroupH = 26;
        const int x0 = 14, xCtrl = x0 + kLabelW + 10, fullW = kLabelW + kCtrlW + 10;
        std::map<int,int> radioFirst;
        items.clear();
        panelContentH.assign(spec.panels.size(), 0);
        for (size_t pi = 0; pi < spec.panels.size(); pi++) {
            int y = 8;
            for (const auto &c : spec.panels[pi].controls) {
                WinItem it;
                it.id = c.id; it.kind = c.kind; it.label = c.label;
                it.text = c.text; it.items = c.items; it.panel = (int)pi;
                it.group = c.group; it.value = c.value; it.min = c.min; it.max = c.max;
                it.checked = (c.value != 0); it.enabled = true;
                for (int k = 0; k < 3; k++) it.rgb[k] = c.rgb[k];
                it.x = x0; it.y = y; it.w = fullW; it.h = 20;
                switch (c.kind) {
                    case CtrlKind::Label:
                        it.h = 20; y += 22; break;
                    case CtrlKind::Group:
                        it.h = 20; y += kGroupH; break;
                    case CtrlKind::Button:
                        it.x = xCtrl; it.w = 150; it.h = 24; y += kRowH; break;
                    case CtrlKind::Check:
                    case CtrlKind::Radio: {
                        /* Fit checkbox/radio to its label instead of spanning the row. */
                        int cw = std::min(fullW, std::max(140, (int)toWide(c.label).size() * 9 + 44));
                        it.w = cw; it.h = 22; y += kRowH; break;
                    }
                    case CtrlKind::Combo:
                        it.x = xCtrl; it.w = kCtrlW; it.h = 22; y += kRowH; break;
                    case CtrlKind::Slider:
                        it.x = xCtrl; it.w = kCtrlW; it.h = 24; y += kRowH; break;
                    case CtrlKind::Entry:
                        it.x = xCtrl;
                        it.w = c.widthChars > 0 ? std::min(kCtrlW, c.widthChars * 9 + 16) : kCtrlW;
                        it.h = 22; y += kRowH; break;
                    case CtrlKind::Color:
                        it.x = xCtrl; it.w = 150; it.h = 24; y += kRowH; break;
                    case CtrlKind::LogText:
                        it.x = x0; it.w = fullW; it.h = 320; y += 328; break;
                }
                items.push_back(it);
            }
            panelContentH[pi] = y + 8;
        }
        bottomBtns.clear();
        if (spec.hasBottomButtons) {
            int bx = 12;
            for (const auto &b : spec.buttons) {
                WinItem it;
                it.id = b.id; it.kind = CtrlKind::Button; it.label = b.label;
                it.x = bx; it.w = 110; it.h = 26;
                bottomBtns.push_back(it);
                bx += 118;
            }
        }
        toolItems.clear();
        if (spec.hasToolbar) {
            int x = 4;
            for (const auto &t : spec.toolbar) {
                ToolItemDraw d;
                d.id = t.id; d.kind = t.kind; d.label = t.label;
                d.items = t.items; d.value = t.value; d.checked = t.checked;
                if (t.kind == ToolItem::Separator) { d.x = x; d.w = 10; x += 10; }
                else if (t.kind == ToolItem::Button || t.kind == ToolItem::Check) {
                    int w = (int)(toWide(t.label).size() * 7 + 18);
                    if (w < 44) w = 44;
                    d.x = x; d.w = w; x += w + 4;
                } else if (t.kind == ToolItem::Combo) {
                    d.x = x; d.w = 200; x += 204;
                } else {
                    int w = (int)(toWide(t.label).size() * 7 + 8);
                    d.x = x; d.w = w; x += w + 4;
                }
                toolItems.push_back(d);
            }
        }
    }

    void layout()
    {
        RECT r = {};
        GetClientRect(hwnd, &r);
        clientW = r.right; clientH = r.bottom;
        toolbarH = spec.hasToolbar ? 36 : 0;
        tabH = (tabTitles.size() > 1) ? 30 : 0;
        statusH = spec.hasStatus ? 26 : 0;
        btnH = spec.hasBottomButtons ? 38 : 0;
        canvasH = spec.canvasHeight > 0 ? spec.canvasHeight : 0;
        int bottom = statusH + btnH + canvasH;
        vpTop = toolbarH + tabH;
        vpH = std::max(40, clientH - vpTop - bottom);
        int scrollW = (spec.scrollablePanels && !spec.panels.empty()) ? 16 : 0;
        vpW = std::max(40, clientW - scrollW);

        int contentH = (!panelContentH.empty() && activeTabIdx >= 0 && activeTabIdx < (int)panelContentH.size())
                       ? panelContentH[activeTabIdx] : 0;
        int maxScroll = std::max(0, contentH - vpH);
        scrollY = std::clamp(scrollY, 0, maxScroll);

        /* Scrollbar thumb geometry */
        if (maxScroll > 0) {
            int trackH = vpH - 32;
            scrollThumbH = std::max(24, (int)((float)vpH / (float)contentH * trackH));
            scrollThumbY = vpTop + 16 + (int)((float)scrollY / (float)maxScroll * (trackH - scrollThumbH));
        } else { scrollThumbH = 0; scrollThumbY = 0; }

        if (canvas) {
            if (canvasH > 0) MoveWindow(canvas, 0, clientH - bottom, clientW, canvasH, FALSE);
            else MoveWindow(canvas, 0, toolbarH, clientW, std::max(1, clientH - toolbarH - bottom), FALSE);
        }
        invalidate();
    }

    /* Effective geometry of an item in screen (client) coordinates. */
    void itemRect(const WinItem &it, int &x, int &y, int &w, int &h) const
    {
        x = it.x; y = it.y - scrollY + vpTop; w = it.w; h = it.h;
        if (it.kind == CtrlKind::LogText) {
            /* Log text view always fills the remaining viewport height. */
            w = std::max(200, vpW - 28);
            h = std::max(80, (vpTop + vpH) - y - 8);
        }
    }
    WinItem *hitTest(int mx, int my)
    {
        if (my >= vpTop && my < vpTop + vpH && mx >= 0 && mx < vpW) {
            for (auto &it : items) {
                if (it.panel != activeTabIdx) continue;
                int x, y, w, h; itemRect(it, x, y, w, h);
                if (mx >= x && mx < x + w && my >= y && my < y + h) return &it;
            }
        }
        if (btnH > 0 && my >= clientH - statusH - btnH && my < clientH - statusH) {
            for (auto &b : bottomBtns)
                if (mx >= b.x && mx < b.x + b.w) return &b;
        }
        return nullptr;
    }

    /* ---- Painting ------------------------------------------------------- */
    void paint(HDC dc)
    {
        const Palette &p = pal();
        fillRect(dc, 0, 0, clientW, clientH, p.bg);
        SelectObject(dc, g_uiFont);

        if (toolbarH > 0) {
            fillRect(dc, 0, 0, clientW, toolbarH, p.bar);
            fillRect(dc, 0, toolbarH - 1, clientW, 1, p.ctrlBorder);
            for (auto &t : toolItems) {
                int y = 4, h = 28;
                if (t.kind == ToolItem::Separator) {
                    fillRect(dc, t.x + 4, y + 4, 1, h - 8, p.ctrlBorder);
                } else if (t.kind == ToolItem::Label) {
                    drawTextW(dc, toWide(t.label).c_str(), t.x, y, t.w, h, p.textDim,
                              DT_SINGLELINE | DT_VCENTER | DT_LEFT);
                } else if (t.kind == ToolItem::Combo) {
                    fillRect(dc, t.x, y, t.w, h, p.ctrl);
                    borderRect(dc, t.x, y, t.w, h, p.ctrlBorder);
                    std::string lbl = (t.value >= 0 && t.value < (int)t.items.size())
                                      ? t.items[t.value] : t.label;
                    drawText(dc, lbl, t.x + 6, y, t.w - 22, h, p.text);
                    drawTextW(dc, L"v", t.x + t.w - 18, y, 16, h, p.textDim,
                              DT_SINGLELINE | DT_VCENTER | DT_CENTER);
                } else {
                    COLORREF bg = t.hover ? p.ctrlHover : p.ctrl;
                    if (t.checked) bg = p.accent;
                    fillRect(dc, t.x, y, t.w, h, bg);
                    borderRect(dc, t.x, y, t.w, h, p.ctrlBorder);
                    drawTextW(dc, toWide(t.label).c_str(), t.x, y, t.w, h,
                              t.checked ? RGB(255,255,255) : p.text,
                              DT_SINGLELINE | DT_VCENTER | DT_CENTER);
                }
            }
        }

        if (tabH > 0) {
            fillRect(dc, 0, toolbarH, clientW, tabH, p.bar);
            int tx = 4;
            for (size_t i = 0; i < tabTitles.size(); i++) {
                int tw = (int)(toWide(tabTitles[i]).size() * 8 + 24);
                bool act = ((int)i == activeTabIdx);
                fillRect(dc, tx, toolbarH + 2, tw, tabH - 2, act ? p.tabActive : p.bar);
                drawText(dc, tabTitles[i], tx, toolbarH + 2, tw, tabH - 2,
                         act ? p.text : p.textDim,
                         DT_SINGLELINE | DT_VCENTER | DT_CENTER,
                         act ? g_uiFontBold : g_uiFont);
                if (act) fillRect(dc, tx, toolbarH + tabH - 2, tw, 2, p.accent);
                tx += tw + 2;
            }
        }

        /* Panel content clipped to viewport */
        if (!spec.panels.empty()) {
            RECT clip = { 0, vpTop, vpW, vpTop + vpH };
            SaveDC(dc);
            IntersectClipRect(dc, clip.left, clip.top, clip.right, clip.bottom);
            for (const auto &it : items) {
                if (it.panel != activeTabIdx) continue;
                drawItem(dc, it);
            }
            RestoreDC(dc, -1);

            /* Self-drawn scrollbar */
            int maxScroll = std::max(0, (panelContentH.empty() ? 0 : panelContentH[activeTabIdx]) - vpH);
            if (maxScroll > 0 || spec.scrollablePanels) {
                int sx = clientW - 16;
                fillRect(dc, sx, vpTop, 16, vpH, p.scrollBg);
                if (scrollThumbH > 0) {
                    fillRect(dc, sx + 2, scrollThumbY, 12, scrollThumbH,
                             (hoverRegion == 4) ? p.accent : p.scrollThumb);
                }
            }
        }

        /* Status bar */
        if (statusH > 0) {
            int sy = clientH - statusH;
            fillRect(dc, 0, sy, clientW, statusH, p.bar);
            fillRect(dc, 0, sy, clientW, 1, p.ctrlBorder);
            drawText(dc, statusText, 8, sy, clientW - 16, statusH, p.textDim);
        }

        /* Bottom buttons */
        if (btnH > 0) {
            int by = clientH - statusH - btnH;
            fillRect(dc, 0, by, clientW, btnH, p.bg);
            fillRect(dc, 0, by, clientW, 1, p.ctrlBorder);
            for (const auto &b : bottomBtns) {
                int y = by + 6, h = 26;
                fillRect(dc, b.x, y, b.w, h, b.hover ? p.ctrlHover : p.ctrl);
                borderRect(dc, b.x, y, b.w, h, p.ctrlBorder);
                drawText(dc, b.label, b.x, y, b.w, h, p.text,
                         DT_SINGLELINE | DT_VCENTER | DT_CENTER);
            }
        }
    }

    void drawItem(HDC dc, const WinItem &it)
    {
        const Palette &p = pal();
        int x, y, w, h; itemRect(it, x, y, w, h);
        COLORREF txt = it.enabled ? p.text : p.textDim;
        switch (it.kind) {
            case CtrlKind::Label:
                drawText(dc, it.label, x, y, w, h, txt);
                break;
            case CtrlKind::Group:
                fillRect(dc, x, y + h - 2, w, 1, p.groupLine);
                drawText(dc, it.label, x, y, 240, h - 3, txt,
                         DT_SINGLELINE | DT_VCENTER | DT_LEFT, g_uiFontBold);
                break;
            case CtrlKind::Button: {
                fillRect(dc, x, y, w, h, it.hover ? p.ctrlHover : p.ctrl);
                borderRect(dc, x, y, w, h, p.ctrlBorder);
                drawText(dc, it.label, x, y, w, h, txt, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
                break;
            }
            case CtrlKind::Color: {
                fillRect(dc, x, y, 40, h, RGB((int)(it.rgb[0]*255),(int)(it.rgb[1]*255),(int)(it.rgb[2]*255)));
                borderRect(dc, x, y, 40, h, p.ctrlBorder);
                fillRect(dc, x + 46, y, w - 46, h, it.hover ? p.ctrlHover : p.ctrl);
                borderRect(dc, x + 46, y, w - 46, h, p.ctrlBorder);
                drawText(dc, it.label, x + 46, y, w - 46, h, txt,
                         DT_SINGLELINE | DT_VCENTER | DT_CENTER);
                break;
            }
            case CtrlKind::Check:
            case CtrlKind::Radio: {
                int box = 15;
                int by = y + (h - box) / 2;
                fillRect(dc, x, by, box, box, p.ctrl);
                borderRect(dc, x, by, box, box, p.ctrlBorder);
                if (it.checked) {
                    if (it.kind == CtrlKind::Check) {
                        MoveToEx(dc, x + 3, by + 7, nullptr);
                        LineTo(dc, x + 6, by + 11);
                        LineTo(dc, x + 12, by + 3);
                        /* redraw with accent pen */
                        HPEN pen = CreatePen(PS_SOLID, 2, p.accent);
                        HPEN old = (HPEN)SelectObject(dc, pen);
                        MoveToEx(dc, x + 3, by + 7, nullptr);
                        LineTo(dc, x + 6, by + 11);
                        LineTo(dc, x + 12, by + 4);
                        SelectObject(dc, old);
                        DeleteObject(pen);
                    } else {
                        HBRUSH old = (HBRUSH)SelectObject(dc, GetStockObject(DC_BRUSH));
                        SetDCBrushColor(dc, p.accent);
                        Ellipse(dc, x + 4, by + 4, x + 11, by + 11);
                        SelectObject(dc, old);
                    }
                }
                drawText(dc, it.label, x + box + 6, y, w - box - 6, h, txt);
                break;
            }
            case CtrlKind::Combo: {
                drawText(dc, it.label, x - 214, y, 200, h, txt,
                         DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
                fillRect(dc, x, y, w, h, p.ctrl);
                borderRect(dc, x, y, w, h, it.hover ? p.accent : p.ctrlBorder);
                std::string lbl = (it.value >= 0 && it.value < (int)it.items.size())
                                  ? it.items[it.value] : it.label;
                drawText(dc, lbl, x + 6, y, w - 22, h, txt);
                drawTextW(dc, L"v", x + w - 18, y, 16, h, p.textDim,
                          DT_SINGLELINE | DT_VCENTER | DT_CENTER);
                break;
            }
            case CtrlKind::Slider: {
                drawText(dc, it.label + ":", x - 214, y, 200, h, txt,
                         DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
                int tw = 220;
                int ty = y + h / 2;
                fillRect(dc, x, ty - 2, tw, 4, p.track);
                float frac = (it.max > it.min)
                    ? (float)(it.value - it.min) / (float)(it.max - it.min) : 0.0f;
                frac = std::clamp(frac, 0.0f, 1.0f);
                int thumbX = x + (int)(frac * (tw - 12));
                fillRect(dc, thumbX, ty - 8, 12, 16, p.accent);
                borderRect(dc, thumbX, ty - 8, 12, 16, RGB(255,255,255));
                int ew = 66, ex = x + 228;
                fillRect(dc, ex, y + 1, ew, h - 2, p.ctrl);
                borderRect(dc, ex, y + 1, ew, h - 2,
                           (editingSlider == it.id) ? p.accent : p.ctrlBorder);
                char num[32];
                if (editingSlider == it.id) {
                    std::string disp = sliderEditBuf + "|";
                    drawText(dc, disp, ex + 4, y + 1, ew - 8, h - 2, txt,
                             DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
                } else {
                    snprintf(num, sizeof(num), "%d", it.value);
                    drawText(dc, num, ex + 4, y + 1, ew - 8, h - 2, txt,
                             DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
                }
                break;
            }
            case CtrlKind::Entry: {
                drawText(dc, it.label, x - 214, y, 200, h, txt,
                         DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
                fillRect(dc, x, y, w, h, p.ctrl);
                borderRect(dc, x, y, w, h,
                           (focusedEntry == it.id) ? p.accent : p.ctrlBorder);
                std::string display = it.text;
                if (focusedEntry == it.id) display += "|";
                drawText(dc, display, x + 5, y, w - 10, h, txt);
                break;
            }
            case CtrlKind::LogText: {
                fillRect(dc, x, y, w, h, g_darkTheme ? RGB(20,20,22) : RGB(255,255,255));
                borderRect(dc, x, y, w, h, p.ctrlBorder);
                int lineH = 15;
                int maxLines = std::max(1, (h - 6) / lineH);
                size_t maxStart = (logLines.size() > (size_t)maxLines)
                                  ? logLines.size() - (size_t)maxLines : 0;
                size_t start = logFollow ? maxStart
                    : std::clamp((size_t)logScrollY, (size_t)0, maxStart);
                RECT clip = { x + 2, y + 2, x + w - 2, y + h - 2 };
                SaveDC(dc);
                IntersectClipRect(dc, clip.left, clip.top, clip.right, clip.bottom);
                int line = 0;
                for (size_t i = start; i < logLines.size(); i++) {
                    COLORREF c = p.text;
                    const std::string &t = logLines[i].text;
                    if (t.find("[ERROR]") != std::string::npos) c = RGB(255,110,110);
                    else if (t.find("[WARN]") != std::string::npos) c = RGB(255,200,90);
                    else if (t.find("[DEBUG]") != std::string::npos) c = p.textDim;
                    drawText(dc, t, x + 4, y + 3 + line * lineH, w - 8, lineH, c,
                             DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOCLIP);
                    line++;
                }
                RestoreDC(dc, -1);
                break;
            }
        }
    }

    /* ---- Mouse / keyboard ---------------------------------------------- */
    void fireCommand(int id, int value, const char *text = nullptr)
    {
        if (cb.onCommand) cb.onCommand(id, value, text, cb.user);
    }
    void openComboMenu(HWND owner, WinItem &it, int x, int y)
    {
        if (it.items.empty()) return;
        HMENU popup = CreatePopupMenu();
        for (size_t i = 0; i < it.items.size(); i++)
            AppendMenuW(popup, MF_STRING, (UINT_PTR)(i + 1), toWide(it.items[i]).c_str());
        POINT pt = { x, y };
        ClientToScreen(owner, &pt);
        int sel = TrackPopupMenu(popup, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN,
                                 pt.x, pt.y, 0, owner, nullptr);
        DestroyMenu(popup);
        if (sel > 0) {
            it.value = sel - 1;
            invalidate();
            fireCommand(it.id, it.value);
        }
    }
    void onMouseDown(int mx, int my)
    {
        /* Scrollbar */
        if (scrollThumbH > 0 && mx >= clientW - 16) {
            if (my >= scrollThumbY && my < scrollThumbY + scrollThumbH) {
                draggingScroll = my - scrollThumbY;
            } else {
                int maxScroll = std::max(0, (panelContentH.empty() ? 0 : panelContentH[activeTabIdx]) - vpH);
                scrollY = (my < scrollThumbY) ? std::max(0, scrollY - vpH * 2 / 3)
                                              : scrollY + vpH * 2 / 3;
                scrollY = std::clamp(scrollY, 0, maxScroll);
                layout();
            }
            return;
        }
        /* Tab bar */
        if (tabH > 0 && my >= toolbarH && my < toolbarH + tabH) {
            int tx = 4;
            for (size_t i = 0; i < tabTitles.size(); i++) {
                int tw = (int)(toWide(tabTitles[i]).size() * 8 + 24);
                if (mx >= tx && mx < tx + tw) {
                    activeTabIdx = (int)i;
                    scrollY = 0;
                    layout();
                    fireCommand(10000 + activeTabIdx, 0);
                    return;
                }
                tx += tw + 2;
            }
            return;
        }
        /* Toolbar */
        if (toolbarH > 0 && my < toolbarH) {
            for (auto &t : toolItems) {
                if (mx < t.x || mx >= t.x + t.w || t.kind == ToolItem::Separator) continue;
                if (t.kind == ToolItem::Combo) {
                    POINT pt = { t.x, toolbarH };
                    ClientToScreen(hwnd, &pt);
                    HMENU pop = CreatePopupMenu();
                    for (size_t i = 0; i < t.items.size(); i++)
                        AppendMenuW(pop, MF_STRING, (UINT_PTR)(i + 1), toWide(t.items[i]).c_str());
                    int sel = TrackPopupMenu(pop, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN,
                                             pt.x, pt.y, 0, hwnd, nullptr);
                    DestroyMenu(pop);
                    if (sel > 0) { t.value = sel - 1; invalidate(); fireCommand(t.id, t.value); }
                } else if (t.kind != ToolItem::Label) {
                    if (t.kind == ToolItem::Check) t.checked = !t.checked;
                    invalidate();
                    fireCommand(t.id, t.checked ? 1 : 0);
                }
                return;
            }
            return;
        }
        focusedEntry = 0;
        editingSlider = 0;
        /* Bottom buttons */
        if (btnH > 0 && my >= clientH - statusH - btnH && my < clientH - statusH) {
            for (auto &b : bottomBtns) {
                if (mx >= b.x && mx < b.x + b.w) { fireCommand(b.id, 0); return; }
            }
            return;
        }
        /* Panel items */
        if (my >= vpTop && my < vpTop + vpH && mx < vpW) {
            for (auto &it : items) {
                if (it.panel != activeTabIdx || !it.enabled) continue;
                int x, y, w, h; itemRect(it, x, y, w, h);
                if (mx < x || mx >= x + w || my < y || my >= y + h) continue;
                switch (it.kind) {
                    case CtrlKind::Check:
                    case CtrlKind::Radio:
                        it.checked = !it.checked;
                        if (it.kind == CtrlKind::Radio) {
                            for (auto &o : items)
                                if (o.panel == it.panel && o.kind == CtrlKind::Radio &&
                                    o.group == it.group && o.id != it.id) o.checked = false;
                        }
                        invalidate();
                        fireCommand(it.id, it.checked ? 1 : 0);
                        break;
                    case CtrlKind::Button:
                        fireCommand(it.id, 0);
                        break;
                    case CtrlKind::Color: {
                        /* Real color picker: pack 0x00RRGGBB into value. */
                        int cur = (int)(it.rgb[0] * 255) << 16 |
                                  (int)(it.rgb[1] * 255) << 8 |
                                  (int)(it.rgb[2] * 255);
                        int picked = pickColor(hwnd, cur);
                        if (picked >= 0) {
                            it.rgb[0] = ((picked >> 16) & 255) / 255.0f;
                            it.rgb[1] = ((picked >> 8) & 255) / 255.0f;
                            it.rgb[2] = (picked & 255) / 255.0f;
                            invalidate();
                            fireCommand(it.id, picked);
                        }
                        break;
                    }
                    case CtrlKind::Combo:
                        openComboMenu(hwnd, it, x, y + h);
                        break;
                    case CtrlKind::Slider: {
                        int ex = x + 228, ew = 66;
                        if (mx >= ex && mx < ex + ew) {
                            /* Clicked numeric box: type a value directly. */
                            editingSlider = it.id;
                            sliderEditBuf.clear();
                            SetFocus(hwnd);
                            invalidate();
                            break;
                        }
                        int tw = 220;
                        float frac = std::clamp((float)(mx - x) / (float)(tw - 12), 0.0f, 1.0f);
                        it.value = it.min + (int)(frac * (it.max - it.min) + 0.5f);
                        it.value = std::clamp(it.value, it.min, it.max);
                        draggingSlider = it.id;
                        sliderDragValue = it.value;
                        sliderDragChanged = true; /* commit on release */
                        SetCapture(hwnd);
                        invalidate();
                        /* Defer fireCommand until mouse-up so dragging doesn't
                           spam settings saves on every pixel. */
                        break;
                    }
                    case CtrlKind::Entry:
                        focusedEntry = it.id;
                        SetFocus(hwnd);
                        invalidate();
                        break;
                    default: break;
                }
                return;
            }
        }
    }
    void onMouseMove(int mx, int my)
    {
        bool changed = false;
        if (draggingScroll > 0) {
            int maxScroll = std::max(0, (panelContentH.empty() ? 0 : panelContentH[activeTabIdx]) - vpH);
            int trackH = vpH - 32;
            int th = std::max(24, (int)((float)vpH /
                      (float)std::max(1, panelContentH.empty() ? 0 : panelContentH[activeTabIdx]) * trackH));
            int pos = std::clamp(my - draggingScroll - vpTop - 16, 0, trackH - th);
            scrollY = (int)((float)pos / (float)std::max(1, trackH - th) * maxScroll);
            scrollY = std::clamp(scrollY, 0, maxScroll);
            layout();
            return;
        }
        if (draggingSlider > 0) {
            for (auto &it : items) {
                if (it.id != draggingSlider || it.kind != CtrlKind::Slider) continue;
                int x, y, w, h; itemRect(it, x, y, w, h);
                int tw = 220;
                float frac = std::clamp((float)(mx - x) / (float)(tw - 12), 0.0f, 1.0f);
                int nv = std::clamp(it.min + (int)(frac * (it.max - it.min) + 0.5f), it.min, it.max);
                if (nv != it.value) {
                    it.value = nv;
                    sliderDragChanged = true;
                    invalidate();
                    /* Save only on mouse-up; live value shown in the box. */
                }
                return;
            }
        }
        int oldHover = hoverId, oldRegion = hoverRegion;
        hoverId = 0; hoverRegion = 0;
        if (scrollThumbH > 0 && mx >= clientW - 16) hoverRegion = 4;
        else if (WinItem *it = hitTest(mx, my)) hoverId = it->id;
        if (hoverId != oldHover || hoverRegion != oldRegion) {
            for (auto &it : items) it.hover = (it.id != 0 && it.id == hoverId);
            for (auto &b : bottomBtns) b.hover = (b.id != 0 && b.id == hoverId);
            for (auto &t : toolItems) t.hover = false;
            changed = true;
        }
        if (toolbarH > 0 && my < toolbarH) {
            for (auto &t : toolItems) {
                bool hv = (mx >= t.x && mx < t.x + t.w && t.kind != ToolItem::Separator);
                if (hv != t.hover) { t.hover = hv; changed = true; }
            }
        } else {
            for (auto &t : toolItems) if (t.hover) { t.hover = false; changed = true; }
        }
        if (changed) invalidate();
    }
    void onMouseUp()
    {
        if (draggingSlider) {
            for (auto &it : items) {
                if (it.id != draggingSlider || it.kind != CtrlKind::Slider) continue;
                if (it.value != sliderDragValue || sliderDragChanged)
                    fireCommand(it.id, it.value);
                break;
            }
        }
        if (draggingSlider || draggingScroll) { ReleaseCapture(); draggingSlider = 0; draggingScroll = 0; }
    }
    void onWheel(int delta, int mx, int my)
    {
        if (spec.panels.empty()) return;
        /* If the cursor is over the log text view, scroll the log lines. */
        for (auto &it : items) {
            if (it.panel != activeTabIdx || it.kind != CtrlKind::LogText) continue;
            int x, y, w, h; itemRect(it, x, y, w, h);
            if (mx >= x && mx < x + w && my >= y && my < y + h) {
                int lineH = 15;
                int maxLines = std::max(1, (h - 6) / lineH);
                size_t maxStart = (logLines.size() > (size_t)maxLines)
                                  ? logLines.size() - (size_t)maxLines : 0;
                logFollow = false;
                logScrollY = std::clamp(logScrollY - (delta > 0 ? 3 : -3), 0, (int)maxStart);
                invalidateLog();
                return;
            }
        }
        int maxScroll = std::max(0, (panelContentH.empty() ? 0 : panelContentH[activeTabIdx]) - vpH);
        scrollY = std::clamp(scrollY - (delta > 0 ? 56 : -56), 0, maxScroll);
        layout();
    }
    void onChar(WCHAR ch)
    {
        if (editingSlider) {
            for (auto &it : items) {
                if (it.id != editingSlider || it.kind != CtrlKind::Slider) continue;
                if (ch == VK_RETURN || ch == VK_ESCAPE) {
                    if (ch == VK_RETURN && !sliderEditBuf.empty()) {
                        int nv = std::clamp(atoi(sliderEditBuf.c_str()), it.min, it.max);
                        it.value = nv;
                        fireCommand(it.id, nv);
                    }
                    editingSlider = 0;
                    invalidate();
                    return;
                }
                if (ch == VK_BACK) {
                    if (!sliderEditBuf.empty()) sliderEditBuf.erase(sliderEditBuf.size() - 1);
                } else if ((ch >= '0' && ch <= '9') || ch == '-') {
                    if (sliderEditBuf.size() < 8) sliderEditBuf.push_back((char)ch);
                }
                invalidate();
                return;
            }
        }
        if (!focusedEntry) return;
        for (auto &it : items) {
            if (it.id != focusedEntry || it.kind != CtrlKind::Entry) continue;
            if (ch == VK_BACK) {
                if (!it.text.empty()) it.text.erase(it.text.size() - 1);
            } else if (ch >= 32) {
                char buf[8] = {};
                int n = WideCharToMultiByte(CP_UTF8, 0, &ch, 1, buf, sizeof(buf) - 1, nullptr, nullptr);
                if (n > 0) it.text.append(buf, n);
            }
            invalidate();
            fireCommand(it.id, 0, it.text.c_str());
            return;
        }
    }
};

static WinWindow *findWindow(HWND h)
{
    for (Window *p : g_windows) {
        WinWindow *w = (WinWindow *)p;
        if (w->hwnd == h || (w->canvas && w->canvas == h)) return w;
    }
    return nullptr;
}

/* Translate a Win32 virtual key to an SDL keycode (US-layout physical keys). */
static int vkToSDLKey(WPARAM vk)
{
    if (vk >= '0' && vk <= '9') return (int)vk;
    if (vk >= 'A' && vk <= 'Z') return SDLK_a + (int)(vk - 'A');
    switch (vk) {
        case VK_OEM_1: return SDLK_SEMICOLON;
        case VK_OEM_PLUS: return SDLK_EQUALS;
        case VK_OEM_COMMA: return SDLK_COMMA;
        case VK_OEM_MINUS: return SDLK_MINUS;
        case VK_OEM_PERIOD: return SDLK_PERIOD;
        case VK_OEM_2: return SDLK_SLASH;
        case VK_OEM_3: return SDLK_BACKQUOTE;
        case VK_OEM_4: return SDLK_LEFTBRACKET;
        case VK_OEM_5: return SDLK_BACKSLASH;
        case VK_OEM_6: return SDLK_RIGHTBRACKET;
        case VK_OEM_7: return SDLK_QUOTE;
        case VK_BACK: return SDLK_BACKSPACE;
        case VK_TAB: return SDLK_TAB;
        case VK_RETURN: return SDLK_RETURN;
        case VK_ESCAPE: return SDLK_ESCAPE;
        case VK_SPACE: return SDLK_SPACE;
        case VK_PRIOR: return SDLK_PAGEUP;
        case VK_NEXT: return SDLK_PAGEDOWN;
        case VK_END: return SDLK_END;
        case VK_HOME: return SDLK_HOME;
        case VK_LEFT: return SDLK_LEFT;
        case VK_UP: return SDLK_UP;
        case VK_RIGHT: return SDLK_RIGHT;
        case VK_DOWN: return SDLK_DOWN;
        case VK_INSERT: return SDLK_INSERT;
        case VK_DELETE: return SDLK_DELETE;
        case VK_CAPITAL: return SDLK_CAPSLOCK;
        case VK_SHIFT: case VK_LSHIFT: return SDLK_LSHIFT;
        case VK_RSHIFT: return SDLK_RSHIFT;
        case VK_CONTROL: case VK_LCONTROL: return SDLK_LCTRL;
        case VK_RCONTROL: return SDLK_RCTRL;
        case VK_MENU: case VK_LMENU: return SDLK_LALT;
        case VK_RMENU: return SDLK_RALT;
        case VK_NUMPAD0: case VK_NUMPAD1: case VK_NUMPAD2: case VK_NUMPAD3:
        case VK_NUMPAD4: case VK_NUMPAD5: case VK_NUMPAD6: case VK_NUMPAD7:
        case VK_NUMPAD8: case VK_NUMPAD9:
            return SDLK_KP_0 + (int)(vk - VK_NUMPAD0);
        case VK_MULTIPLY: return SDLK_KP_MULTIPLY;
        case VK_ADD: return SDLK_KP_PLUS;
        case VK_SUBTRACT: return SDLK_KP_MINUS;
        case VK_DECIMAL: return SDLK_KP_DECIMAL;
        case VK_DIVIDE: return SDLK_KP_DIVIDE;
        default:
            if (vk >= VK_F1 && vk <= VK_F12) return SDLK_F1 + (int)(vk - VK_F1);
            return 0;
    }
}
static int win32ModState()
{
    int m = 0;
    if (GetKeyState(VK_SHIFT) & 0x8000) m |= KMOD_SHIFT;
    if (GetKeyState(VK_CONTROL) & 0x8000) m |= KMOD_LCTRL;
    if (GetKeyState(VK_MENU) & 0x8000) m |= KMOD_LALT;
    if (GetKeyState(VK_CAPITAL) & 0x8000) m |= KMOD_CAPS;
    return m;
}

static LRESULT CALLBACK canvasProc(HWND h, UINT msg, WPARAM w, LPARAM l)
{
    WinWindow *win = findWindow(h);
    if (!win) return DefWindowProcW(h, msg, w, l);
    switch (msg) {
        case WM_PAINT:
            ValidateRect(h, nullptr);
            return 0;
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            const int sym = vkToSDLKey(w);
            if (sym) {
                CanvasEvent ce;
                ce.type = CanvasEvent::KeyDown;
                ce.windowTag = win->cb.windowTag;
                ce.keySym = sym;
                ce.scanCode = SDL_GetScancodeFromKey((SDL_Keycode)sym);
                ce.mod = win32ModState();
                pushCanvasEvent(ce);
            }
            return 0;
        }
        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_RBUTTONUP:
        case WM_MBUTTONUP: {
            SetFocus(h);
            CanvasEvent ce;
            const bool down = (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN);
            ce.type = down ? CanvasEvent::MouseDown : CanvasEvent::MouseUp;
            ce.windowTag = win->cb.windowTag;
            ce.x = (int)(short)LOWORD(l);
            ce.y = (int)(short)HIWORD(l);
            ce.button = (msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP) ? 3
                      : (msg == WM_MBUTTONDOWN || msg == WM_MBUTTONUP) ? 2 : 1;
            ce.mod = win32ModState();
            pushCanvasEvent(ce);
            return 0;
        }
        case WM_MOUSEMOVE: {
            CanvasEvent ce;
            ce.type = CanvasEvent::MouseMove;
            ce.windowTag = win->cb.windowTag;
            ce.x = (int)(short)LOWORD(l);
            ce.y = (int)(short)HIWORD(l);
            ce.mod = win32ModState();
            pushCanvasEvent(ce);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            const int delta = GET_WHEEL_DELTA_WPARAM(w);
            CanvasEvent ce;
            ce.type = CanvasEvent::Wheel;
            ce.windowTag = win->cb.windowTag;
            ce.wheel = (delta > 0) ? 1 : (delta < 0 ? -1 : 0);
            ce.mod = win32ModState();
            pushCanvasEvent(ce);
            return 0;
        }
    }
    return DefWindowProcW(h, msg, w, l);
}

/* Regression hook: FT2SCOPE_WIN_SHOT=<path> dumps the painted client area
   of the first non-canvas window to a 24-bit BMP once. */
static void dumpBitmapBMP(HDC mem, int w, int h, const char *path)
{
    if (w <= 0 || h <= 0) return;
    int rowBytes = ((w * 3 + 3) / 4) * 4;
    DWORD imgSize = (DWORD)(rowBytes * h);
    BITMAPFILEHEADER fh = {};
    BITMAPINFOHEADER ih = {};
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(fh) + sizeof(ih);
    fh.bfSize = fh.bfOffBits + imgSize;
    ih.biSize = sizeof(ih); ih.biWidth = w; ih.biHeight = h;
    ih.biPlanes = 1; ih.biBitCount = 24; ih.biCompression = BI_RGB;
    ih.biSizeImage = imgSize;
    std::vector<unsigned char> buf(imgSize);
    BITMAPINFO bi = {}; bi.bmiHeader = ih;
    GetDIBits(mem, (HBITMAP)GetCurrentObject(mem, OBJ_BITMAP), 0, h, buf.data(), &bi, DIB_RGB_COLORS);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(&fh, sizeof(fh), 1, f);
    fwrite(&ih, sizeof(ih), 1, f);
    fwrite(buf.data(), 1, imgSize, f);
    fclose(f);
}

/* Native color picker (ChooseColor) returning 0x00RRGGBB, or -1 on cancel. */
static int pickColor(HWND owner, int initialRGB)
{
    static COLORREF customColors[16] = {
        RGB(255,255,255), RGB(0,0,0), RGB(255,80,80), RGB(80,255,80),
        RGB(80,120,255), RGB(255,220,80), RGB(255,80,255), RGB(80,255,255),
        RGB(0,122,204), RGB(40,40,48), RGB(180,180,190), RGB(255,160,60)
    };
    CHOOSECOLORW cc = {};
    cc.lStructSize = sizeof(cc);
    cc.hwndOwner = owner;
    cc.rgbResult = (COLORREF)initialRGB;
    cc.lpCustColors = customColors;
    cc.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (ChooseColorW(&cc))
        return (int)(cc.rgbResult & 0x00FFFFFF);
    return -1;
}

static LRESULT CALLBACK windowProc(HWND h, UINT msg, WPARAM w, LPARAM l)
{
    WinWindow *win = findWindow(h);
    if (!win) return DefWindowProcW(h, msg, w, l);
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            RECT cr = {}; GetClientRect(h, &cr);
            int cw = cr.right, ch = cr.bottom;
            /* Double-buffer: paint once to memory DC, single BitBlt -> zero flicker. */
            HDC mem = CreateCompatibleDC(dc);
            HBITMAP bmp = CreateCompatibleBitmap(dc, cw, ch);
            HBITMAP oldBmp = (HBITMAP)SelectObject(mem, bmp);
            win->paint(mem);
            BitBlt(dc, 0, 0, cw, ch, mem, 0, 0, SRCCOPY);
            if (!win->spec.hasCanvas && getenv("FT2SCOPE_WIN_SHOT")) {
                static int shots = 0;
                if (shots++ < 3)
                    dumpBitmapBMP(mem, cw, ch, getenv("FT2SCOPE_WIN_SHOT"));
            }
            SelectObject(mem, oldBmp);
            DeleteObject(bmp);
            DeleteDC(mem);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1; /* no separate erase -> no flash */
        case WM_COMMAND: {
            /* Native menu bar commands (File/Open, File/New, File/Properties,
               View/..., Options/...).  The panel controls are self-drawn, so
               WM_COMMAND here always originates from a menu selection or an
               accelerator; LOWORD(w) is the MenuItem id. */
            const int id = LOWORD(w);
            if (id != 0 && win->cb.onCommand) {
                win->cb.onCommand(id, 0, nullptr, win->cb.user);
                return 0;
            }
            break;
        }
        case WM_SIZE:
            win->layout();
            return 0;
        case WM_LBUTTONDOWN:
            SetFocus(h);
            win->onMouseDown((int)(short)LOWORD(l), (int)(short)HIWORD(l));
            return 0;
        case WM_MOUSEMOVE:
            win->onMouseMove((int)(short)LOWORD(l), (int)(short)HIWORD(l));
            return 0;
        case WM_LBUTTONUP:
            win->onMouseUp();
            return 0;
        case WM_MOUSEWHEEL: {
            POINT pt = { (short)LOWORD(l), (short)HIWORD(l) };
            ScreenToClient(h, &pt);
            win->onWheel(GET_WHEEL_DELTA_WPARAM(w), pt.x, pt.y);
            return 0;
        }
        case WM_CHAR:
            win->onChar((WCHAR)w);
            return 0;
        case WM_THEMECHANGED:
        case WM_SETTINGCHANGE: {
            if (msg == WM_SETTINGCHANGE && l && wcscmp((LPCWSTR)l, L"ImmersiveColorSet") != 0)
                break;
            const char *env = getenv("FT2SCOPE_THEME");
            if (!env) g_darkTheme = detectDarkMode();
            setDarkTitlebar(h);
            win->invalidate();
            return 0;
        }
        case WM_CLOSE:
            if (win->cb.onClose) win->cb.onClose(win->cb.user, win->cb.windowTag);
            else win->close();
            return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

bool init()
{
    if (g_hinst) return true;
    g_hinst = GetModuleHandleW(nullptr);
    enableDpiAwareness();
    initDarkModeSupport();
    INITCOMMONCONTROLSEX ic = { sizeof(ic), ICC_TAB_CLASSES | ICC_BAR_CLASSES };
    InitCommonControlsEx(&ic);
    g_uiFont = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    g_uiFontBold = CreateFontW(-12, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");

    WNDCLASSW cc = {};
    cc.lpfnWndProc = canvasProc;
    cc.hInstance = g_hinst;
    cc.lpszClassName = kCanvasClass;
    cc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    cc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    RegisterClassW(&cc);

    WNDCLASSW wc = {};
    wc.lpfnWndProc = windowProc;
    wc.hInstance = g_hinst;
    wc.lpszClassName = kMainClass;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(NULL_BRUSH);
    RegisterClassW(&wc);
    return true;
}

void shutdown()
{
    for (Window *w : g_windows) destroyWindow(w);
    g_windows.clear();
    if (g_uiFont) DeleteObject(g_uiFont);
    if (g_uiFontBold) DeleteObject(g_uiFontBold);
    g_uiFont = g_uiFontBold = nullptr;
    g_hinst = nullptr;
}

void setTheme(int dark)
{
    if (dark < 0) g_darkTheme = detectDarkMode();
    else g_darkTheme = (dark != 0);
    for (Window *p : g_windows) {
        WinWindow *w = (WinWindow *)p;
        setDarkTitlebar(w->hwnd);
        w->invalidate();
    }
}

Window *createWindow(const WindowSpec &spec, const Callbacks &cb)
{
    if (!init()) return nullptr;
    WinWindow *w = new WinWindow(spec, cb);
    DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    RECT rc = { 0, 0, spec.width, spec.height };
    AdjustWindowRectEx(&rc, style, spec.hasMenu ? TRUE : FALSE, 0);
    w->hwnd = CreateWindowExW(0, kMainClass, toWide(spec.title.c_str()).c_str(), style,
        CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top,
        nullptr, nullptr, g_hinst, nullptr);
    if (!w->hwnd) { delete w; return nullptr; }
    SetWindowLongPtrW(w->hwnd, GWLP_USERDATA, (LONG_PTR)w);
    g_windows.push_back(w);

    w->rebuildMenu();
    if (spec.hasCanvas) {
        w->canvas = CreateWindowExW(0, kCanvasClass, nullptr,
            WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
            0, 0, spec.width, spec.height, w->hwnd, nullptr, g_hinst, nullptr);
    }
    w->buildModels();
    setDarkTitlebar(w->hwnd);
    w->layout();
    /* Don't UpdateWindow() here: callers sync control values right after
       createWindow() returns, so defer the first paint so it shows real values
       instead of a one-frame flash of zeros. */
    ShowWindow(w->hwnd, SW_SHOW);
    if (w->canvas) SetFocus(w->canvas);
    return w;
}

void destroyWindow(Window *win)
{
    if (!win) return;
    WinWindow *w = (WinWindow *)win;
    for (size_t i = 0; i < g_windows.size(); i++)
        if (g_windows[i] == win) { g_windows.erase(g_windows.begin() + i); break; }
    if (w->hwnd) DestroyWindow(w->hwnd);
    delete w;
}

bool pumpEvents()
{
    /* Regression hook: FT2SCOPE_TEST_MENU=<id> posts a real WM_COMMAND to the
       main window, exercising the native menu dispatch path (not a direct
       onCommand call). */
    static bool menuFired = false;
    if (!menuFired) {
        if (const char *mc = getenv("FT2SCOPE_TEST_MENU")) {
            menuFired = true;
            const int id = atoi(mc);
            if (id != 0 && !g_windows.empty()) {
                WinWindow *main = (WinWindow *)g_windows[0];
                PostMessageW(main->hwnd, WM_COMMAND, (WPARAM)id, 0);
            }
        }
    }
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) return false;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return true;
}

static std::string commonFileDialog(Window *parent, bool save, const char *title, const char *filters)
{
    WinWindow *pw = (WinWindow *)parent;
    OPENFILENAMEW of = {};
    of.lStructSize = sizeof(of);
    of.hwndOwner = pw ? pw->hwnd : nullptr;
    std::wstring t = toWide(title);
    of.lpstrTitle = t.c_str();
    std::wstring f;
    {
        const char *src = filters ? filters : "All Files\0*.*\0";
        size_t len = strlen(src) + 1;
        size_t need = 0;
        while (src[need] || (need + 1 < len && src[need + 1])) need++;
        need += 2;
        f.resize(need, 0);
        MultiByteToWideChar(CP_UTF8, 0, src, (int)len, &f[0], (int)need);
    }
    of.lpstrFilter = f.c_str();
    wchar_t buf[2048] = {};
    of.lpstrFile = buf;
    of.nMaxFile = 2048;
    of.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
    if (save) of.Flags = OFN_EXPLORER | OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY;
    BOOL ok = save ? GetSaveFileNameW(&of) : GetOpenFileNameW(&of);
    return ok ? toUtf8(buf) : "";
}

std::string openFileDialog(Window *parent, const char *title, const char *filters)
{
    return commonFileDialog(parent, false, title, filters);
}
std::string saveFileDialog(Window *parent, const char *title, const char *filters)
{
    return commonFileDialog(parent, true, title, filters);
}
void messageBox(Window *parent, const char *title, const char *msg, bool error)
{
    WinWindow *pw = (WinWindow *)parent;
    MessageBoxW(pw ? pw->hwnd : nullptr, toWide(msg).c_str(), toWide(title).c_str(),
        MB_OK | (error ? MB_ICONERROR : MB_ICONINFORMATION));
}

} // namespace NativeUI
#endif
