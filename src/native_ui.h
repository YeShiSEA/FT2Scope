/*
 * native_ui.h - Platform-native UI abstraction for FT2Scope.
 *
 * The window frame, title bar, menu bar, toolbar, status bar, settings/log
 * dialogs and file dialogs are created with the real OS toolkit:
 *   - Windows: Win32 API + Common Controls + Common Dialogs
 *   - Linux:   GTK3 (loaded dynamically via dlopen from libgtk-3.so.0)
 *
 * The pattern editor grid and oscilloscope are a self-drawn SDL canvas
 * embedded via SDL_CreateWindowFrom(), exactly like FT2/OpenMPT/MilkyTracker.
 */
#pragma once

#include <string>
#include <vector>

namespace NativeUI {

using Handle = void *; // HWND on Windows, GtkWidget* on Linux

struct MenuItem {
    int id = 0;                 // 0 => separator
    std::string label;
    std::string accel;          // display-only shortcut text
    bool checkable = false;
    bool checked = false;
    bool enabled = true;
    std::vector<MenuItem> children; // non-empty => submenu
};

struct MenuSpec {
    std::vector<MenuItem> roots;
};

struct ToolItem {
    int id = 0;
    std::string label;
    enum Kind { Button, Check, Combo, Label, Separator } kind = Button;
    bool checked = false;
    int value = 0;
    std::vector<std::string> items;
    std::string text;
};

enum class CtrlKind {
    Label,      // static text (id ignored)
    Group,      // section header (id ignored)
    Button,     // push button
    Check,      // check box
    Radio,      // one radio in a group identified by `group`
    Combo,      // drop-down list
    Slider,     // integer slider min..max
    Entry,      // single-line text entry
    Color,      // color swatch button -> rgb
    LogText     // read-only multi-line log view
};

struct Control {
    int id = 0;
    CtrlKind kind = CtrlKind::Label;
    std::string label;
    int group = 0;              // radio group id
    int value = 0;              // check / radio / combo / slider
    int min = 0, max = 100;
    std::string text;           // entry initial text
    std::vector<std::string> items; // combo options
    float rgb[3] = {1.0f, 1.0f, 1.0f};
    int widthChars = 0;         // entry width hint
    int _panel = 0;             // internal: owning panel index
};

struct PanelSpec {
    std::string title;          // tab title; empty for a single flat panel
    std::vector<Control> controls;
};

struct WindowSpec {
    std::string title;
    int width = 1200, height = 800;
    bool hasCanvas = true;      // embedded SDL canvas area
    bool hasMenu = false;
    bool hasToolbar = false;
    bool hasStatus = false;
    bool hasBottomButtons = false;
    bool isLog = false;
    int canvasHeight = 0;       // >0: fixed-height canvas docked at bottom (panels above), no overlap
    bool scrollablePanels = false; // add native vertical scrollbar when panel content exceeds height
    MenuSpec menu;
    std::vector<ToolItem> toolbar;
    std::vector<PanelSpec> panels;   // >1 => tabbed notebook
    std::vector<Control> buttons;    // bottom button row
};

struct Callbacks {
    void (*onCommand)(int id, int value, const char *text, void *user) = nullptr;
    void (*onClose)(void *user, int windowTag) = nullptr;
    void *user = nullptr;
    int windowTag = 0;
};

class Window {
public:
    virtual ~Window() {}
    virtual void show(bool visible) = 0;
    virtual bool isVisible() const = 0;
    virtual void close() = 0;
    virtual void setTitle(const char *title) = 0;
    virtual void *canvasHandle() = 0;       // HWND (Win32) or unused (GTK3)
    virtual void getCanvasSize(int &w, int &h) = 0;
    virtual bool usesExternalCanvas() const { return false; }
    virtual void setCanvasPixels(const void *pixels, int w, int h, int pitch) { (void)pixels; (void)w; (void)h; (void)pitch; }
    virtual void setMenuItem(int id, bool checked, bool enabled) = 0;
    virtual void setToolItem(int id, bool checked, int value) = 0;
    virtual void setControl(int id, int value, const char *text) = 0;
    virtual int getControlValue(int id) const { (void)id; return 0; }
    virtual const char *getControlText(int id) const { (void)id; return ""; }
    virtual void setControlEnabled(int id, bool enabled) { (void)id; (void)enabled; }
    virtual void setStatus(const char *text) = 0;
    virtual void appendLog(const char *text, int level) = 0;
    virtual void clearLog() = 0;
    virtual void setLogFollow(bool on) { (void)on; }
    virtual void setTheme(int /*dark*/) {}
    virtual int activeTab() const = 0;
    virtual void setActiveTab(int idx) = 0;
};

/* Backend lifecycle. */
bool init();
void shutdown();
void setTheme(int dark); /* -1 = follow system, 0 = light, 1 = dark */
Window *createWindow(const WindowSpec &spec, const Callbacks &cb);
void destroyWindow(Window *win);

/* Canvas input events forwarded from the real OS widget (GtkDrawingArea /
   Win32 child window) to the self-drawn pattern editor.  Key codes use SDL
   values so the tracker's FT2 scancode map works identically on both OSes. */
struct CanvasEvent {
    enum Type { KeyDown, KeyUp, MouseDown, MouseUp, MouseMove, Wheel, Wait } type = KeyDown;
    int windowTag = 0;      // 0 = main window, 3 = detached scope, 5 = sample editor
    int x = 0, y = 0;       // canvas-local coordinates
    int keySym = 0;         // SDL_Keycode
    int scanCode = 0;       // SDL_Scancode
    int mod = 0;            // SDL KMOD_* bitmask
    int button = 0;         // 1 = left, 2 = middle, 3 = right
    int wheel = 0;          // +1 = up, -1 = down
};
void pushCanvasEvent(const CanvasEvent &ev);
bool popCanvasEvent(CanvasEvent &out);
void clearCanvasEvents();

/* Pump native events once (non-blocking). Returns false when the app should quit. */
bool pumpEvents();

/* Native file / message dialogs. Returns empty string on cancel. */
std::string openFileDialog(Window *parent, const char *title, const char *filters);
std::string saveFileDialog(Window *parent, const char *title, const char *filters);
void messageBox(Window *parent, const char *title, const char *msg, bool error);

} // namespace NativeUI
