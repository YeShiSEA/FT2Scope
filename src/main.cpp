/*
 * FT2Scope - FastTracker 2 compatible tracker + per-channel oscilloscope.
 *
 * All UI chrome is real native OS widgets (Win32 on Windows, GTK3 on Linux)
 * via native_ui.h; the pattern grid, oscilloscope and sample waveform are a
 * self-drawn SDL canvas.
 */
#include "app.h"
#include "gpu.h"
#include "native_ui.h"
#include "bitmap_font.h"
#include "applog.h"
#include "scope_capture.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <algorithm>
#include <deque>
#include <string>
#include <vector>
#include <csignal>

using namespace FT2App;
using namespace FT2Scope;
using namespace NativeUI;

static const int kLoopForward = 1, kLoopPingPong = 2;
static AppState g;
static void sigHandler(int) { g.running = false; }

/* Optional input script for automated UI regression (FT2SCOPE_INJECT=<file>).
   One event per frame: "key <sym> <scan> <mod>", "click <x> <y> <mod>",
   "release <x> <y> <mod>", "wheel <delta> <x> <y> <mod>". */
static std::vector<CanvasEvent> g_injectEvents;
static size_t g_injectIdx = 0;
static void loadInjectScript(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char kind[16] = {};
        CanvasEvent ce;
        if (sscanf(line, "%15s", kind) != 1) continue;
        if (!strcmp(kind, "wait")) {
            int n = 1;
            if (sscanf(line, "%*s %d", &n) == 1)
                for (int i = 0; i < std::clamp(n, 0, 1000); i++) {
                    ce.type = CanvasEvent::Wait;
                    g_injectEvents.push_back(ce);
                }
        } else if (!strcmp(kind, "key")) {
            int sym=0, scan=0, mod=0;
            if (sscanf(line, "%*s %d %d %d", &sym, &scan, &mod) == 3) {
                ce.type = CanvasEvent::KeyDown;
                ce.keySym = sym; ce.scanCode = scan; ce.mod = mod;
                g_injectEvents.push_back(ce);
            }
        } else if (!strcmp(kind, "move")) {
            int x=0, y=0, mod=0;
            if (sscanf(line, "%*s %d %d %d", &x, &y, &mod) == 3) {
                ce.type = CanvasEvent::MouseMove;
                ce.x = x; ce.y = y; ce.mod = mod;
                g_injectEvents.push_back(ce);
            }
        } else if (!strcmp(kind, "click") || !strcmp(kind, "release")) {
            int x=0, y=0, mod=0, btn=1;
            if (sscanf(line, "%*s %d %d %d %d", &x, &y, &mod, &btn) >= 3) {
                ce.type = (kind[0] == 'c') ? CanvasEvent::MouseDown : CanvasEvent::MouseUp;
                ce.x = x; ce.y = y; ce.mod = mod; ce.button = btn;
                g_injectEvents.push_back(ce);
            }
        } else if (!strcmp(kind, "wheel")) {
            int w=0, x=0, y=0, mod=0;
            if (sscanf(line, "%*s %d %d %d %d", &w, &x, &y, &mod) == 4) {
                ce.type = CanvasEvent::Wheel;
                ce.wheel = w; ce.x = x; ce.y = y; ce.mod = mod;
                g_injectEvents.push_back(ce);
            }
        }
    }
    fclose(f);
    AppLog::add("ui", "INFO", "inject script loaded: %zu events", g_injectEvents.size());
}

/* ------------------------------------------------------------------------ */
/* Helpers                                                                   */
/* ------------------------------------------------------------------------ */
static void setStatus(const char *msg)
{
    g.statusMessage = msg;
    g.statusTimer = 4.0f;
    if (g.mainWin) g.mainWin->setStatus(msg);
}

static void setFollowSongUI(bool on)
{
    g.tracker.setFollowSong(on);
    setStatus(on ? "Follow Song ON (green play row fixed at vertical centre)"
                 : "Follow Song OFF");
}

static void setLoopPatternUI(bool on)
{
    g.loopSinglePattern = on;
    AppLog::add("ui", "INFO", "loop single pattern = %s", on ? "on" : "off");
    setStatus(on ? "Loop single pattern ON" : "Loop single pattern OFF");
}

static void playFromUI(bool fromStart)
{
    if (g.loopSinglePattern)
        ft2scope_play_pattern_loop(g.tracker.pattern(), fromStart ? 0 : g.tracker.row());
    else if (fromStart)
        ft2scope_play_song_from_start();
    else
        ft2scope_play_song_from_cursor(g.tracker.order(), g.tracker.row());
    setFollowSongUI(true);
}

static void refreshTrackNames(int pat)
{
    const int nch = std::clamp(ft2scope_get_num_channels(), 0, FT2Scope::kMaxChannels);
    const int rows = ft2scope_get_pattern_rows(pat);
    for (int ch = 0; ch < FT2Scope::kMaxChannels; ch++) {
        g.scopeConfig.trackNames[ch][0] = '\0';
        if (ch >= nch) continue;
        int ins = 0;
        for (int r = 0; r < rows; r++) {
            const int v = ft2scope_get_note(pat, ch, r, FT2_FIELD_INSTR);
            if (v > 0) { ins = v; break; }
        }
        if (ins > 0) {
            const char *name = ft2scope_get_instrument_name(ins);
            snprintf(g.scopeConfig.trackNames[ch], sizeof(g.scopeConfig.trackNames[ch]),
                     "%02d %s", ch + 1, name && *name ? name : "INS");
        } else {
            snprintf(g.scopeConfig.trackNames[ch], sizeof(g.scopeConfig.trackNames[ch]),
                     "CH%02d", ch + 1);
        }
    }
    g.scopeView.setConfig(g.scopeConfig);
}

namespace FT2App {
void applyScopeChannel(int ch, bool enabled)
{
    if (ch < 0 || ch >= FT2Scope::kMaxChannels) return;
    g.scopeEnabled[ch] = enabled;
    ft2scope_set_channel_mute(ch, !enabled);
    g.scopeConfig.muted[ch] = !enabled;
    g.scopeView.setConfig(g.scopeConfig);
    saveUiPrefs(g);
}
}
static void onTrackerChannelMute(int ch, bool enabled)
{
    applyScopeChannel(ch, enabled);
}

/* All channels start enabled: the scope shows every track in the module and
   the settings window's 16 channel checkboxes are all checked by default. */
static void enableAllChannels()
{
    for (int ch = 0; ch < FT2Scope::kMaxChannels; ch++) {
        g.scopeEnabled[ch] = true;
        g.scopeConfig.muted[ch] = false;
        if (ft2scope_get_channel_mute(ch)) ft2scope_set_channel_mute(ch, false);
    }
    g.scopeView.setConfig(g.scopeConfig);
}

/* Recreate SDL renderers when the CPU/GPU backend setting changes. */
static Uint32 rendererFlagsFor(int backend)
{
    return backend == 1 ? SDL_RENDERER_ACCELERATED : SDL_RENDERER_SOFTWARE;
}
namespace FT2App {
/* Recreate a renderer on an existing SDL window, keeping the window size in
   sync with the current native canvas.  Destroying an OpenGL renderer on a
   hidden offscreen window can leave its surface stale; re-applying the size
   forces SDL to rebuild the drawable before the software renderer attaches. */
static SDL_Renderer *recreateRenderer(SDL_Window *win, SDL_Renderer *old, Uint32 flags)
{
    if (!win) return nullptr;
    if (old) { SDL_DestroyRenderer(old); old = nullptr; }
    int w = 0, h = 0;
    SDL_GetWindowSize(win, &w, &h);
    if (w > 0 && h > 0) SDL_SetWindowSize(win, w, h);
    SDL_Renderer *r = SDL_CreateRenderer(win, -1, flags);
    if (!r && flags != SDL_RENDERER_SOFTWARE)
        r = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    return r;
}
void rebuildRenderers(AppState &g)
{
    Uint32 flags = rendererFlagsFor(g.renderBackend);
    SDL_RendererInfo info = {};
    if (g.canvasWin) {
        /* Sync offscreen window dimensions to the live GTK canvas before
           attaching the new renderer (GPU->CPU must not keep a stale size). */
        if (g.mainWin && g.mainWin->usesExternalCanvas()) {
            int nw = 0, nh = 0;
            g.mainWin->getCanvasSize(nw, nh);
            if (nw > 0 && nh > 0) SDL_SetWindowSize(g.canvasWin, nw, nh);
        }
        if (g.scopeTex) { SDL_DestroyTexture(g.scopeTex); g.scopeTex = nullptr; }
        g.canvasRen = recreateRenderer(g.canvasWin, g.canvasRen, flags);
        if (g.canvasRen) {
            g.scopeTex = SDL_CreateTexture(g.canvasRen, SDL_PIXELFORMAT_ABGR8888,
                SDL_TEXTUREACCESS_STREAMING, g.dockRenderW, g.dockRenderH);
            SDL_GetRendererInfo(g.canvasRen, &info);
        }
    }
    if (g.detachCanvasWin && g.detachWin) {
        if (g.detachWin->usesExternalCanvas()) {
            int dw = 0, dh = 0;
            g.detachWin->getCanvasSize(dw, dh);
            if (dw > 0 && dh > 0) SDL_SetWindowSize(g.detachCanvasWin, dw, dh);
        }
        if (g.detachScopeTex) { SDL_DestroyTexture(g.detachScopeTex); g.detachScopeTex = nullptr; }
        g.detachRen = recreateRenderer(g.detachCanvasWin, g.detachRen, flags);
        if (g.detachRen)
            g.detachScopeTex = SDL_CreateTexture(g.detachRen, SDL_PIXELFORMAT_ABGR8888,
                SDL_TEXTUREACCESS_STREAMING, g.detachW, g.detachH);
    }
    if (g.smpCanvasWin && g.sampleWin) {
        if (g.sampleWin->usesExternalCanvas()) {
            int cw = 0, ch = 0;
            g.sampleWin->getCanvasSize(cw, ch);
            if (cw > 0 && ch > 0) SDL_SetWindowSize(g.smpCanvasWin, cw, ch);
        }
        g.smpCanvasRen = recreateRenderer(g.smpCanvasWin, g.smpCanvasRen, flags);
    }
    AppLog::add("ui", "INFO", "render backend = %s (%s)",
                g.renderBackend ? "GPU" : "CPU", info.name ? info.name : "n/a");
    setStatus(g.renderBackend ? "Backend: GPU (accelerated)" : "Backend: CPU (software)");
}
} // namespace FT2App

static void setLogDebugUI(bool on)
{
    AppLog::setDebugEnabled(on);
    AppLog::setRenderDebug(on);
    AppLog::setUIDebug(on);
    if (on) g.logLevelMask |= (8 | 16);
    else    g.logLevelMask &= ~(8 | 16);
    g.logFilterDirty = true;
    AppLog::add("ui", "DEBUG", "internal DEBUG mirror = %s", on ? "on" : "off");
}

static void refreshStatus()
{
    if (!g.mainWin) return;
    const char *modeName[] = {"Stopped", "Edit", "Play song", "Loop pattern",
                              "Record song", "Record pattern"};
    const int mode = ft2scope_get_play_mode();
    char buf[512];
    if (g.statusTimer > 0.0f) {
        snprintf(buf, sizeof(buf), "%s   |   Order %02X:%02X  Pattern %02X  Ch %02d  BPM %d  Speed %d  Ins %d",
                 g.statusMessage.c_str(), g.tracker.order() & 255, g.tracker.row() & 255,
                 g.tracker.pattern() & 255, g.tracker.channel() + 1,
                 ft2scope_get_bpm(), ft2scope_get_speed(), ft2scope_get_current_instrument());
    } else {
        snprintf(buf, sizeof(buf), "%s   |   Order %02X:%02X  Pattern %02X  Ch %02d  BPM %d  Speed %d  Ins %d  Follow:%s  Loop:%s  Scope %d FPS",
                 modeName[std::clamp(mode, 0, 5)],
                 g.tracker.order() & 255, g.tracker.row() & 255,
                 g.tracker.pattern() & 255, g.tracker.channel() + 1,
                 ft2scope_get_bpm(), ft2scope_get_speed(), ft2scope_get_current_instrument(),
                 g.tracker.followSong() ? "ON" : "OFF",
                 g.loopSinglePattern ? "ON" : "OFF",
                 g.scopeView.renderedFps());
    }
    g.mainWin->setStatus(buf);
}

/* FT2 two-row oscilloscope arrangement (ft2_scopes.c / ft2_tables.c):
   numChannels/2 cells per row, widths from scopeLenTab, split across two
   rows, filling the whole strip.  Identical in the docked strip and the
   detached window so detaching never reshuffles the layout. */
static void syncScopeAlignment(bool /*docked*/)
{
    const int nch = std::max(1, std::clamp(ft2scope_get_num_channels(), 0, FT2Scope::kMaxChannels));
    if (g.scopeConfig.ft2Layout && g.scopeConfig.ft2FitWidth &&
        g.scopeConfig.numChannels == nch)
        return; /* avoid taking the config mutex every frame */
    g.scopeConfig.ft2Layout = true;
    g.scopeConfig.ft2FitWidth = true;
    g.scopeConfig.numChannels = nch;
    g.scopeView.setConfig(g.scopeConfig);
}

/* ------------------------------------------------------------------------ */
/* Native menu / toolbar specification                                       */
/* ------------------------------------------------------------------------ */
static MenuItem MI(int id, const char *label, const char *accel = "",
                   bool checkable = false, bool checked = false)
{
    MenuItem m; m.id = id; m.label = label; m.accel = accel;
    m.checkable = checkable; m.checked = checked;
    return m;
}
static MenuItem sep() { MenuItem m; return m; }

static MenuSpec buildMenuSpec()
{
    MenuSpec ms;
    {
        MenuItem r; r.label = "File";
        r.children = { MI(CMD_NEW, "New project...", "Ctrl+N"),
                       MI(CMD_OPEN, "Open module...", "Ctrl+O"),
                       MI(CMD_SAVE, "Save module...", "Ctrl+S"), sep(),
                       MI(CMD_PROPERTIES, "Properties...", ""), sep(),
                       MI(CMD_EXIT, "Exit", "Alt+F4") };
        ms.roots.push_back(r);
    }
    {
        MenuItem r; r.label = "Edit";
        r.children = {
            MI(CMD_UNDO, "Undo", "Ctrl+Z"), MI(CMD_REDO, "Redo", "Ctrl+Y"), sep(),
            MI(CMD_NOTE_PROPS, "Note properties...", "Double-click note"), sep(),
            MI(CMD_CUT_TRACK, "Cut track", "Shift+F3"),
            MI(CMD_COPY_TRACK, "Copy track", "Shift+F4"),
            MI(CMD_PASTE_TRACK, "Paste track", "Shift+F5"),
            MI(CMD_POROUS_TRACK, "Porous paste track", "Shift+F6"), sep(),
            MI(CMD_CUT_PATTERN, "Cut pattern", "Ctrl+F3"),
            MI(CMD_COPY_PATTERN, "Copy pattern", "Ctrl+F4"),
            MI(CMD_PASTE_PATTERN, "Paste pattern", "Ctrl+F5"),
            MI(CMD_POROUS_PATTERN, "Porous paste pattern", "Ctrl+F6"), sep(),
            MI(CMD_CUT_BLOCK, "Cut block", "Alt+F3"),
            MI(CMD_COPY_BLOCK, "Copy block", "Alt+F4"),
            MI(CMD_PASTE_BLOCK, "Paste block", "Alt+F5"),
            MI(CMD_POROUS_BLOCK, "Porous paste block", "Alt+F6"), sep(),
            MI(CMD_TRANSPOSE_TRACK_ALL_DN, "Transpose track all down", "Shift+F1"),
            MI(CMD_TRANSPOSE_TRACK_ALL_UP, "Transpose track all up", "Shift+F2"),
            MI(CMD_TRANSPOSE_PATT_ALL_DN, "Transpose pattern all down", "Ctrl+F1"),
            MI(CMD_TRANSPOSE_PATT_ALL_UP, "Transpose pattern all up", "Ctrl+F2"),
            MI(CMD_TRANSPOSE_BLOCK_ALL_DN, "Transpose block all down", "Alt+F1"),
            MI(CMD_TRANSPOSE_BLOCK_ALL_UP, "Transpose block all up", "Alt+F2"),
            MI(CMD_TRANSPOSE_TRACK_INS_DN, "Transpose track current instr down", "Shift+F7"),
            MI(CMD_TRANSPOSE_TRACK_INS_UP, "Transpose track current instr up", "Shift+F8"),
            MI(CMD_TRANSPOSE_PATT_INS_DN, "Transpose pattern current instr down", "Ctrl+F7"),
            MI(CMD_TRANSPOSE_PATT_INS_UP, "Transpose pattern current instr up", "Ctrl+F8"),
            MI(CMD_TRANSPOSE_BLOCK_INS_DN, "Transpose block current instr down", "Alt+F7"),
            MI(CMD_TRANSPOSE_BLOCK_INS_UP, "Transpose block current instr up", "Alt+F8"), sep(),
            MI(CMD_SCALE_TRACK, "Volume scale track (75%)", "Shift+V"),
            MI(CMD_SCALE_PATT, "Volume scale pattern (75%)", "Ctrl+V"),
            MI(CMD_SCALE_BLOCK, "Volume scale block (75%)", "Alt+V"), sep(),
            MI(CMD_INSERT_NOTE, "Insert note slot", "Insert"),
            MI(CMD_INSERT_LINE, "Insert line", "Shift+Insert"),
            MI(CMD_DELETE_NOTE, "Delete note slot", "Backspace"),
            MI(CMD_DELETE_LINE, "Delete line", "Shift+Backspace"),
            MI(CMD_CLEAR_CELL, "Clear cell", "Delete"), sep(),
            MI(CMD_SELECT_ALL, "Select entire pattern", "Ctrl+Alt+A"),
            MI(CMD_MOVE_UP, "Move selection up", "Ctrl+Alt+Up"),
            MI(CMD_MOVE_DOWN, "Move selection down", "Ctrl+Alt+Down"),
            MI(CMD_MOVE_LEFT, "Move selection left", "Ctrl+Alt+Left"),
            MI(CMD_MOVE_RIGHT, "Move selection right", "Ctrl+Alt+Right"),
            MI(CMD_INTERPOLATE, "Interpolate volume", "Shift+I"),
            MI(CMD_STEP_UP, "Edit step +1", ""),
            MI(CMD_STEP_DOWN, "Edit step -1", ""), sep(),
            MI(CMD_MUTE_TOGGLE, "Mute / unmute current channel", "Shift+M"),
            MI(CMD_UNMUTE_ALL, "Unmute all channels", "Shift+U"),
            MI(CMD_INVERT_MUTES, "Invert channel mutes", "Ctrl+Shift+M"),
            MI(CMD_ORDER_INSERT, "Insert order position", "Ctrl+F10"),
            MI(CMD_ORDER_DELETE, "Delete order position", "Ctrl+F9")
        };
        ms.roots.push_back(r);
    }
    {
        MenuItem r; r.label = "Playback";
        r.children = { MI(CMD_PLAY_START, "Play from start", "Shift+Right Ctrl"),
                       MI(CMD_PLAY_POS, "Play from current position", "Right Ctrl"),
                       MI(CMD_PLAY_ROW, "Play current row", "Right Alt"), sep(),
                       MI(CMD_LOOP_PATTERN, "Loop single pattern", "", true, g.loopSinglePattern),
                       sep(), MI(CMD_STOP, "Stop", "Space / Esc") };
        ms.roots.push_back(r);
    }
    {
        MenuItem r; r.label = "View";
        r.children = {
            MI(CMD_SAMPLE_ED, "Instrument / Sample editor...", "F3 ins"),
            MI(CMD_DETACH, g.detached ? "Dock scope" : "Detach scope", "Ctrl+D"),
            MI(CMD_ALGO_1, "Corrscope Correlation", "", true, g.scopeConfig.triggerAlgo == 1),
            MI(CMD_ALGO_2, "Cycle Fold", "", true, g.scopeConfig.triggerAlgo == 2),
            MI(CMD_FOLLOW, "Follow Song", "Ctrl+F", true, g.tracker.followSong()), sep(),
            MI(CMD_SETTINGS, "Settings..."),
            MI(CMD_LOG, "Log window", "Ctrl+L")
        };
        ms.roots.push_back(r);
    }
    {
        MenuItem r; r.label = "Options";
        static const char *inames[6] = {
            "No interpolation", "Sinc 8-point", "Linear (FT2)",
            "Sinc 16-point", "Cubic spline", "Quadratic spline" };
        for (int i = 0; i < 6; i++)
            r.children.push_back(MI(CMD_INTERP_0 + i, inames[i], "", true, g.interpIndex == i));
        r.children.push_back(sep());
        r.children.push_back(MI(CMD_FREQ_AMIGA, "Frequency slides: Amiga", "", true,
                                !ft2scope_get_linear_periods()));
        r.children.push_back(MI(CMD_FREQ_LINEAR, "Frequency slides: Linear (default)", "", true,
                                ft2scope_get_linear_periods()));
        ms.roots.push_back(r);
    }
    {
        MenuItem r; r.label = "Help";
        r.children = { MI(CMD_ABOUT, "About FT2Scope") };
        ms.roots.push_back(r);
    }
    return ms;
}

static std::vector<ToolItem> buildToolbarSpec()
{
    std::vector<ToolItem> t;
    auto btn = [&](int id, const char *label) { ToolItem x; x.id=id; x.label=label; x.kind=ToolItem::Button; t.push_back(x); };
    auto chk = [&](int id, const char *label, bool v) { ToolItem x; x.id=id; x.label=label; x.kind=ToolItem::Check; x.checked=v; t.push_back(x); };
    btn(TB_OPEN, "Open"); btn(TB_SAVE, "Save");
    ToolItem s1; s1.kind=ToolItem::Separator; t.push_back(s1);
    btn(TB_PLAY_START, "Play start"); btn(TB_PLAY_POS, "Play pos");
    btn(TB_PLAY_ROW, "Play row"); btn(TB_STOP, "Stop");
    chk(TB_LOOP_PATTERN, "Loop pattern", g.loopSinglePattern);
    chk(TB_FOLLOW, "Follow", g.tracker.followSong());
    ToolItem s2; s2.kind=ToolItem::Separator; t.push_back(s2);
    /* Interpolation combo removed from toolbar (Options menu still has it). */
    btn(TB_SAMPLE_ED, "Instr/Smp");
    btn(TB_DETACH, "Detach"); btn(TB_SETTINGS, "Settings"); btn(TB_LOG, "Log");
    return t;
}

/* ------------------------------------------------------------------------ */
/* Window creation / destruction                                             */
/* ------------------------------------------------------------------------ */
static std::unique_ptr<FT2Gpu::Renderer> g_gpuRenderer;
static bool gpuStatsProvider(void *ctx, const float *packed, int numCh, int n,
                             int stride, FT2Scope::ScopeView::WaveStat4 *out);

static void onCommand(int id, int value, const char *text, void *user);
static void onClose(void *user, int tag);

static void createDetachWindow()
{
    if (g.detachWin) return;
    WindowSpec s;
    s.title = "FT2Scope - Detached Oscilloscope";
    s.width = g.detachW; s.height = g.detachH;
    s.hasCanvas = true;
    Callbacks cb; cb.onCommand = onCommand; cb.onClose = onClose; cb.user = &g; cb.windowTag = 3;
    g.detachWin = createWindow(s, cb);
    if (!g.detachWin) { g.detached = false; return; }
    if (g.detachWin->usesExternalCanvas()) {
        g.detachCanvasWin = SDL_CreateWindow("detach-offscreen", 0, 0, g.detachW, g.detachH, SDL_WINDOW_HIDDEN);
        if (g.detachCanvasWin)
            g.detachRen = SDL_CreateRenderer(g.detachCanvasWin, -1, SDL_RENDERER_SOFTWARE);
    } else {
        g.detachCanvasWin = SDL_CreateWindowFrom(g.detachWin->canvasHandle());
        if (g.detachCanvasWin) {
            SDL_SetWindowResizable(g.detachCanvasWin, SDL_TRUE);
            const Uint32 flags = rendererFlagsFor(g.renderBackend);
            g.detachRen = SDL_CreateRenderer(g.detachCanvasWin, -1, flags);
            if (!g.detachRen && flags != SDL_RENDERER_SOFTWARE)
                g.detachRen = SDL_CreateRenderer(g.detachCanvasWin, -1, SDL_RENDERER_SOFTWARE);
        }
    }
    if (g.detachCanvasWin && g.detachRen)
        g.detachScopeTex = SDL_CreateTexture(g.detachRen, SDL_PIXELFORMAT_ABGR8888,
            SDL_TEXTUREACCESS_STREAMING, g.detachW, g.detachH);
    g.detached = true;
    g.tracker.setDetachedScope(true);
    g.scopeView.resize(g.detachW, g.detachH);
    syncScopeAlignment(false);
}

static void destroyDetachWindow()
{
    if (g.detachScopeTex) { SDL_DestroyTexture(g.detachScopeTex); g.detachScopeTex = nullptr; }
    if (g.detachRen) { SDL_DestroyRenderer(g.detachRen); g.detachRen = nullptr; }
    if (g.detachCanvasWin) { SDL_DestroyWindow(g.detachCanvasWin); g.detachCanvasWin = nullptr; }
    if (g.detachWin) { destroyWindow(g.detachWin); g.detachWin = nullptr; }
    g.detached = false;
    g.tracker.setDetachedScope(false);
    g.scopeView.resize(g.dockRenderW, g.dockRenderH);
    syncScopeAlignment(true);
}

static void createSettingsWindow()
{
    setSettingsAppState(&g);
    if (g.settingsWin) return;
    WindowSpec s = buildSettingsSpec();
    Callbacks cb; cb.onCommand = onCommand; cb.onClose = onClose; cb.user = &g; cb.windowTag = 1;
    g.settingsWin = createWindow(s, cb);
    g.showSettings = g.settingsWin != nullptr;
    syncSettingsControls(g);
}

static void createLogWindow()
{
    if (g.logWin) return;
    WindowSpec s;
    s.title = "FT2Scope - Log";
    s.width = 820; s.height = 560;
    s.hasCanvas = false; s.hasStatus = true;
    s.hasBottomButtons = true;
    s.isLog = true;
    s.scrollablePanels = true;
    PanelSpec p; p.title = "Log";

    {
        Control c; c.id = LOG_BASE; c.kind = CtrlKind::Group; c.label = "Filter";
        p.controls.push_back(c);
    }
    auto addCheck = [&](int id, const char *label, int value) {
        Control c; c.id = id; c.kind = CtrlKind::Check; c.label = label; c.value = value;
        p.controls.push_back(c);
    };
    addCheck(LOG_INFO, "INFO", (g.logLevelMask & 1) != 0);
    addCheck(LOG_WARN, "WARN", (g.logLevelMask & 2) != 0);
    addCheck(LOG_ERROR, "ERROR", (g.logLevelMask & 4) != 0);
    addCheck(LOG_DEBUG_RENDER, "DEBUG (Render / oscilloscope)", (g.logLevelMask & 8) != 0);
    addCheck(LOG_DEBUG_UI, "DEBUG (UI / editor)", (g.logLevelMask & 16) != 0);
    {
        Control c; c.id = LOG_TAG; c.kind = CtrlKind::Combo; c.label = "Tag";
        c.items = {"All", "ui", "engine", "scope", "tracker", "note", "sample", "phase"};
        c.value = g.logTagFilter;
        p.controls.push_back(c);
    }
    {
        Control c; c.id = LOG_FILTER; c.kind = CtrlKind::Entry; c.label = "Text contains";
        c.text = g.logFilter;
        p.controls.push_back(c);
    }
    {
        Control c; c.id = LOG_MAXLINES; c.kind = CtrlKind::Slider;
        c.label = "Max visible lines"; c.min = 100; c.max = 10000;
        c.value = g.logMaxLines;
        p.controls.push_back(c);
    }
    addCheck(LOG_FOLLOW, "Follow log (auto-scroll to newest)", g.logFollow);
    {
        Control c; c.id = 0; c.kind = CtrlKind::LogText;
        p.controls.push_back(c);
    }
    s.panels.push_back(p);
    Control b1; b1.id = LOG_EXPORT; b1.kind = CtrlKind::Button; b1.label = "Dump log (file)";
    Control b2; b2.id = LOG_CLEAR;  b2.kind = CtrlKind::Button; b2.label = "Clear";
    s.buttons.push_back(b1);
    s.buttons.push_back(b2);
    Callbacks cb; cb.onCommand = onCommand; cb.onClose = onClose; cb.user = &g; cb.windowTag = 2;
    g.logWin = createWindow(s, cb);
    g.showLog = g.logWin != nullptr;
    g.logFilterDirty = true;
    g.logGen = 0;
    if (g.logWin) {
        g.logWin->setLogFollow(g.logFollow);
        g.logWin->setStatus("Application log (rolling window; dump contains all events)");
    }
}

static const char *noteNameFor(int n)
{
    static const char *names[12] = {"C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-"};
    static char buf[98][5];
    static bool init = false;
    if (!init) {
        init = true;
        snprintf(buf[0], 5, "...");
        snprintf(buf[97], 5, "===");
        for (int i = 1; i <= 96; i++)
            snprintf(buf[i], 5, "%s%02d", names[(i - 1) % 12], (i - 1) / 12);
    }
    return (n >= 0 && n <= 97) ? buf[n] : "...";
}

static void openNoteProperties(int ch, int row)
{
    g.noteCh = ch;
    g.noteRow = row;
    g.notePat = g.tracker.pattern();
    g.noteNumber = ft2scope_get_note(g.notePat, ch, row, FT2_FIELD_NOTE);
    g.noteInstr = ft2scope_get_note(g.notePat, ch, row, FT2_FIELD_INSTR);
    g.noteVolCmd = ft2scope_get_note(g.notePat, ch, row, FT2_FIELD_VOL) >> 4;
    g.noteVolVal = ft2scope_get_note(g.notePat, ch, row, FT2_FIELD_VOL) & 15;
    g.noteEfxCmd = ft2scope_get_note(g.notePat, ch, row, FT2_FIELD_EFX);
    g.noteEfxVal = ft2scope_get_note(g.notePat, ch, row, FT2_FIELD_EFXDATA);

    WindowSpec s;
    char title[96];
    snprintf(title, sizeof(title), "Note Properties - Row %02X, Channel %d", row & 255, ch + 1);
    s.title = title;
    s.width = 430; s.height = 290;
    s.hasCanvas = false;
    PanelSpec p; p.title = "Note";
    const char *hexLetters[] = {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "A", "B", "C", "D", "E", "F"};
    const char *efxLetters[] = {"None", "1", "2", "3", "4", "5", "6", "7", "8", "9", "A", "B", "C", "D", "E", "F"};
    auto addCombo = [&](int id, const char *label, std::vector<std::string> items, int val) {
        Control c; c.id = id; c.kind = CtrlKind::Combo; c.label = label;
        c.items = items; c.value = val; p.controls.push_back(c);
    };
    {
        std::vector<std::string> notes;
        notes.push_back("---");
        for (int i = 1; i <= 96; i++) notes.push_back(noteNameFor(i));
        notes.push_back("===");
        addCombo(NOTE_NOTE, "Note:", notes, g.noteNumber);
    }
    {
        std::vector<std::string> ins;
        ins.push_back("00 - ..........................");
        for (int i = 1; i <= 128; i++) {
            char b[64];
            const char *nm = ft2scope_get_instrument_name(i);
            snprintf(b, sizeof(b), "%02X - %s", i, nm && *nm ? nm : "..........................");
            ins.push_back(b);
        }
        addCombo(NOTE_INSTR, "Instrument:", ins, g.noteInstr);
    }
    {
        std::vector<std::string> vc;
        vc.push_back("None");
        for (int i = 0; i < 16; i++) vc.push_back(hexLetters[i]);
        addCombo(NOTE_VOLCMD, "Volume Command:", vc, g.noteVolCmd == 0 ? 0 : (g.noteVolCmd + 1));
        Control c; c.id = NOTE_VOLVAL; c.kind = CtrlKind::Entry; c.label = "Volume value:";
        char b[8]; snprintf(b, sizeof(b), "%X", g.noteVolVal); c.text = b; c.widthChars = 6;
        p.controls.push_back(c);
    }
    {
        std::vector<std::string> ec;
        for (int i = 0; i < 16; i++) ec.push_back(efxLetters[i]);
        addCombo(NOTE_EFXCMD, "Effect Type:", ec, g.noteEfxCmd);
        Control c; c.id = NOTE_EFXVAL; c.kind = CtrlKind::Entry; c.label = "Effect value:";
        char b[8]; snprintf(b, sizeof(b), "%02X", g.noteEfxVal); c.text = b; c.widthChars = 6;
        p.controls.push_back(c);
    }
    s.panels.push_back(p);
    s.hasBottomButtons = true;
    Control ok; ok.id = NOTE_OK; ok.kind = CtrlKind::Button; ok.label = "OK";
    Control cancel; cancel.id = NOTE_CANCEL; cancel.kind = CtrlKind::Button; cancel.label = "Cancel";
    s.buttons.push_back(ok);
    s.buttons.push_back(cancel);
    Callbacks cb; cb.onCommand = onCommand; cb.onClose = onClose; cb.user = &g; cb.windowTag = 4;
    if (g.noteWin) destroyWindow(g.noteWin);
    g.noteWin = createWindow(s, cb);
}

static void closeNoteWindow()
{
    if (g.noteWin) { destroyWindow(g.noteWin); g.noteWin = nullptr; }
}

/* New project / Properties dialog (shared spec, driven by g.prjIsNew). */
static void createProjectWindow(bool isNew)
{
    g.prjIsNew = isNew;
    WindowSpec s;
    s.title = isNew ? "New Project" : "Project Properties";
    s.width = 620; s.height = 420;
    s.hasCanvas = false;
    PanelSpec p; p.title = "Project";
    auto addCombo = [&](int id, const char *label, std::vector<std::string> items, int val) {
        Control c; c.id = id; c.kind = CtrlKind::Combo; c.label = label;
        c.items = items; c.value = val; p.controls.push_back(c);
    };
    auto addSlider = [&](int id, const char *label, int lo, int hi, int val) {
        Control c; c.id = id; c.kind = CtrlKind::Slider; c.label = label;
        c.min = lo; c.max = hi; c.value = val; p.controls.push_back(c);
    };
    auto addEntry = [&](int id, const char *label, const char *val) {
        Control c; c.id = id; c.kind = CtrlKind::Entry; c.label = label;
        c.text = val ? val : ""; c.widthChars = 24; p.controls.push_back(c);
    };
    addCombo(PRJ_TYPE, "File type:", {"IT", "XM", "S3M", "MOD"}, ft2scope_get_project_type());
    addCombo(PRJ_CHANNELS, "Track count:", {"4", "6", "8", "12", "16", "32"},
             []() { int c = std::clamp(ft2scope_get_num_channels(), 2, 32);
                    if (c <= 4) return 0; if (c <= 6) return 1; if (c <= 8) return 2;
                    if (c <= 12) return 3; if (c <= 16) return 4; return 5; }());
    addSlider(PRJ_BPM, "BPM", 32, 255, ft2scope_get_bpm());
    addSlider(PRJ_SPEED, "Speed", 1, 31, ft2scope_get_speed());
    addEntry(PRJ_NAME, "Name:", ft2scope_get_song_name());
    addEntry(PRJ_ARTIST, "Artist:", ft2scope_get_project_artist());
    s.panels.push_back(p);
    s.hasBottomButtons = true;
    Control ok; ok.id = PRJ_OK; ok.kind = CtrlKind::Button; ok.label = "OK";
    Control cancel; cancel.id = PRJ_CANCEL; cancel.kind = CtrlKind::Button; cancel.label = "Cancel";
    s.buttons.push_back(ok);
    s.buttons.push_back(cancel);
    Callbacks cb; cb.onCommand = onCommand; cb.onClose = onClose; cb.user = &g; cb.windowTag = 6;
    if (g.prjWin) destroyWindow(g.prjWin);
    g.prjWin = createWindow(s, cb);
}

static void createSampleEditorWindow()
{
    if (g.sampleWin) return;
    WindowSpec s;
    s.title = "FT2Scope - Instrument / Sample Editor";
    s.width = 780; s.height = 660;
    s.hasCanvas = true;
    s.hasStatus = true;
    s.canvasHeight = 240;      /* waveform + FT2 piano keyboard docked below the form */
    s.scrollablePanels = true;

    PanelSpec p; p.title = "Instrument / Sample";
    const int insCount = std::clamp(ft2scope_get_instrument_count(), 0, 128);
    {
        Control c; c.id = SMPE_INAME; c.kind = CtrlKind::Entry; c.label = "Instrument name:";
        c.text = ft2scope_get_instrument_name(g.smpInstr);
        p.controls.push_back(c);
    }
    {
        char sname[32] = "";
        int vol=0,pan=0,ft=0,rel=0,len=0,ls=0,ll=0,fl=0;
        ft2scope_get_sample_info(g.smpInstr, g.smpSample, sname, sizeof(sname),
                                 &vol,&pan,&ft,&rel,&len,&ls,&ll,&fl);
        Control c; c.id = SMPE_SNAME; c.kind = CtrlKind::Entry; c.label = "Sample name:";
        c.text = sname;
        p.controls.push_back(c);
    }
    {
        std::vector<std::string> items;
        items.push_back("00 - (none)");
        for (int i = 1; i <= insCount; i++) {
            char b[64]; const char *nm = ft2scope_get_instrument_name(i);
            snprintf(b, sizeof(b), "%02X - %s", i, nm && *nm ? nm : "..........................");
            items.push_back(b);
        }
        Control c; c.id = SMPE_INSTR; c.kind = CtrlKind::Combo; c.label = "Instrument:";
        c.items = items; c.value = std::clamp(g.smpInstr, 0, insCount);
        p.controls.push_back(c);
    }
    {
        int nsmp = ft2scope_get_instrument_num_samples(g.smpInstr);
        std::vector<std::string> items;
        for (int i = 0; i < 16; i++) {
            char name[32] = "..........................";
            int vol=0,pan=0,ft=0,rel=0,len=0,ls=0,ll=0,fl=0;
            ft2scope_get_sample_info(g.smpInstr, i, name, sizeof(name),
                                     &vol,&pan,&ft,&rel,&len,&ls,&ll,&fl);
            char b[64]; snprintf(b, sizeof(b), "%02X - %s (%d)", i, name, len);
            items.push_back(b);
        }
        Control c; c.id = SMPE_SAMPLE; c.kind = CtrlKind::Combo; c.label = "Sample:";
        c.items = items; c.value = std::clamp(g.smpSample, 0, std::max(0, nsmp - 1));
        p.controls.push_back(c);
    }
    auto addSlider = [&](int id, const char *label, int lo, int hi, int val) {
        Control c; c.id = id; c.kind = CtrlKind::Slider; c.label = label;
        c.min = lo; c.max = hi; c.value = val; p.controls.push_back(c);
    };
    int vol=64,pan=128,ft=0,rel=0,len=0,ls=0,ll=0,fl=0;
    char sname[32] = "";
    ft2scope_get_sample_info(g.smpInstr, g.smpSample, sname, sizeof(sname),
                             &vol,&pan,&ft,&rel,&len,&ls,&ll,&fl);
    addSlider(SMPE_VOL, "Volume", 0, 64, vol);
    addSlider(SMPE_PAN, "Panning", 0, 255, pan);
    addSlider(SMPE_FINETUNE, "Finetune", -128, 127, ft);
    addSlider(SMPE_RELNOTE, "Relative note", -96, 96, rel);
    addSlider(SMPE_LOOPSTART, "Loop start", 0, std::max(1, len), ls);
    addSlider(SMPE_LOOPLEN, "Loop length", 0, std::max(1, len), ll);
    {
        Control c; c.id = SMPE_LOOPTYPE; c.kind = CtrlKind::Combo; c.label = "Loop type:";
        c.items = {"Off", "Forward", "Ping-pong"};
        c.value = (fl & 2) ? 2 : ((fl & 1) ? 1 : 0);
        p.controls.push_back(c);
    }
    s.panels.push_back(p);
    s.hasBottomButtons = true;
    Control load; load.id = SMPE_LOAD; load.kind = CtrlKind::Button; load.label = "Load WAV...";
    Control prev; prev.id = SMPE_PREVIEW; prev.kind = CtrlKind::Button; prev.label = "Play sample (C-4)";
    Control save; save.id = SMPE_SAVE; save.kind = CtrlKind::Button; save.label = "Export WAV...";
    s.buttons.push_back(load);
    s.buttons.push_back(prev);
    s.buttons.push_back(save);
    Callbacks cb; cb.onCommand = onCommand; cb.onClose = onClose; cb.user = &g; cb.windowTag = 5;
    g.sampleWin = createWindow(s, cb);
    if (g.sampleWin) {
        int cw=0, ch=0; g.sampleWin->getCanvasSize(cw, ch);
        g.smpCanvasW = std::max(64, cw); g.smpCanvasH = std::max(64, ch);
        if (g.sampleWin->usesExternalCanvas()) {
            g.smpCanvasWin = SDL_CreateWindow("smp-offscreen", 0, 0, g.smpCanvasW, g.smpCanvasH, SDL_WINDOW_HIDDEN);
            if (g.smpCanvasWin) g.smpCanvasRen = SDL_CreateRenderer(g.smpCanvasWin, -1, SDL_RENDERER_SOFTWARE);
        } else {
            g.smpCanvasWin = SDL_CreateWindowFrom(g.sampleWin->canvasHandle());
            if (g.smpCanvasWin) {
                const Uint32 flags = rendererFlagsFor(g.renderBackend);
                g.smpCanvasRen = SDL_CreateRenderer(g.smpCanvasWin, -1, flags);
                if (!g.smpCanvasRen && flags != SDL_RENDERER_SOFTWARE)
                    g.smpCanvasRen = SDL_CreateRenderer(g.smpCanvasWin, -1, SDL_RENDERER_SOFTWARE);
            }
        }
        g.sampleWin->setStatus("Instrument / Sample editor - sample waveform preview");
    }
}

static void closeSampleEditorWindow()
{
    if (g.smpCanvasRen) { SDL_DestroyRenderer(g.smpCanvasRen); g.smpCanvasRen = nullptr; }
    if (g.smpCanvasWin) { SDL_DestroyWindow(g.smpCanvasWin); g.smpCanvasWin = nullptr; }
    if (g.sampleWin) { destroyWindow(g.sampleWin); g.sampleWin = nullptr; }
}

static void refreshSampleEditorControls()
{
    if (!g.sampleWin) return;
    int vol=64,pan=128,ft=0,rel=0,len=0,ls=0,ll=0,fl=0;
    char sname[32] = "";
    ft2scope_get_sample_info(g.smpInstr, g.smpSample, sname, sizeof(sname),
                             &vol,&pan,&ft,&rel,&len,&ls,&ll,&fl);
    g.sampleWin->setControl(SMPE_VOL, vol, nullptr);
    g.sampleWin->setControl(SMPE_PAN, pan, nullptr);
    g.sampleWin->setControl(SMPE_FINETUNE, ft, nullptr);
    g.sampleWin->setControl(SMPE_RELNOTE, rel, nullptr);
    g.sampleWin->setControl(SMPE_LOOPSTART, ls, nullptr);
    g.sampleWin->setControl(SMPE_LOOPLEN, ll, nullptr);
    g.sampleWin->setControl(SMPE_LOOPTYPE, (fl & 2) ? 2 : ((fl & 1) ? 1 : 0), nullptr);
    g.sampleWin->setControl(SMPE_INAME, 0, ft2scope_get_instrument_name(g.smpInstr));
    g.sampleWin->setControl(SMPE_SNAME, 0, sname);
    char buf[256];
    snprintf(buf, sizeof(buf), "Instrument %02X  Sample %02X '%s'  Length %d  Flags %02X",
             g.smpInstr, g.smpSample, sname, len, fl);
    g.sampleWin->setStatus(buf);
}

/* Format an entry and test it against the active filters.  Returns 0 when
   filtered out, otherwise the level bit (1/2/4/8/16). */
static int logEntryBit(const AppLog::Entry &e, const char *tagFilter,
                       char *buf, size_t bufSize)
{
    int bit = 0;
    if (e.level == "INFO") bit = 1;
    else if (e.level == "WARN") bit = 2;
    else if (e.level == "ERROR") bit = 4;
    else if (e.level == "DEBUG")
        bit = (e.tag == "phase") ? 8 : 16; /* render vs UI DEBUG */
    else return 0;
    if (!(g.logLevelMask & bit)) return 0;
    if (strcmp(tagFilter, "All") != 0 && e.tag != tagFilter) return 0;
    if (!g.logFilter.empty() &&
        e.text.find(g.logFilter) == std::string::npos &&
        e.tag.find(g.logFilter) == std::string::npos)
        return 0;
    snprintf(buf, bufSize, "[%06.3f][%s][%s] %s\n",
             e.seconds, e.level.c_str(), e.tag.c_str(), e.text.c_str());
    return bit;
}

/* Replay the newest `cap` matching lines from the full AppLog history.
   Used on filter changes and when the rolling window overflows: old lines
   are discarded and new lines keep flowing in (FIFO). */
static void replayLogTail(const char *tagFilter, int cap)
{
    auto all = AppLog::snapshot();
    char buf[1024];
    std::deque<std::pair<int, std::string>> tail;
    for (const auto &e : all) {
        int bit = logEntryBit(e, tagFilter, buf, sizeof(buf));
        if (!bit) continue;
        tail.push_back({ bit, std::string(buf) });
        if ((int)tail.size() > cap) tail.pop_front();
    }
    g.logWin->clearLog();
    for (const auto &t : tail)
        g.logWin->appendLog(t.second.c_str(), t.first);
    g.logVisibleLines = (int)tail.size();
    g.logGen = AppLog::lastSeq();
}

static void syncLog()
{
    if (!g.logWin) return;
    static const char *tags[] = {"All", "ui", "engine", "scope", "tracker", "note", "sample", "phase"};
    const char *tagFilter = (g.logTagFilter >= 0 && g.logTagFilter < 8) ? tags[g.logTagFilter] : "All";
    /* Rolling FIFO window: new lines always keep flowing in, and once the
       cap is reached the oldest lines are dropped.  Export log still contains
       every stored event; AppLog keeps its own bounded history. */
    const int cap = std::clamp(g.logMaxLines, 100, 10000);
    const int kMaxVisiblePerFrame = 240;

    if (g.logFilterDirty) {
        g.logFilterDirty = false;
        g.logVisibleLines = 0;
        g.logGen = 0;
        replayLogTail(tagFilter, cap);
        return;
    }
    auto lines = AppLog::snapshotSince(g.logGen);
    if (lines.empty()) {
        g.logGen = AppLog::lastSeq();
        return;
    }
    char buf[1024];
    int shown = 0;
    unsigned long long lastSeq = g.logGen;
    for (const auto &e : lines) {
        lastSeq = e.seq;
        if (shown >= kMaxVisiblePerFrame) { lastSeq = e.seq - 1; break; }
        int bit = logEntryBit(e, tagFilter, buf, sizeof(buf));
        if (!bit) continue;
        g.logWin->appendLog(buf, bit);
        shown++;
    }
    g.logVisibleLines += shown;
    g.logGen = lastSeq;
    /* Drop the oldest lines once past the cap, leaving a small buffer so we
       don't have to rebuild the native widget on every single frame. */
    if (g.logVisibleLines > cap)
        replayLogTail(tagFilter, cap * 3 / 4);
}

/* ------------------------------------------------------------------------ */
/* Command dispatch                                                          */
/* ------------------------------------------------------------------------ */
static void onCommand(int id, int value, const char *text, void *user)
{
    (void)user;
    if (id >= SETTINGS_TAB_PREFIX) return;
    if (id >= SETTINGS_BASE && id < SETTINGS_END) {
        applySettingChange(g, id, value, text);
        saveUiPrefs(g);
        return;
    }
    if (id >= NOTE_BASE && id < NOTE_BASE + 100) {
        switch (id) {
            case NOTE_NOTE: g.noteNumber = value; break;
            case NOTE_INSTR: g.noteInstr = value; break;
            case NOTE_VOLCMD: g.noteVolCmd = (value == 0) ? 0 : (value - 1); break;
            case NOTE_VOLVAL: if (text) g.noteVolVal = strtol(text, nullptr, 16) & 15; break;
            case NOTE_EFXCMD: g.noteEfxCmd = value; break;
            case NOTE_EFXVAL: if (text) g.noteEfxVal = strtol(text, nullptr, 16) & 255; break;
            case NOTE_OK: {
                ft2scope_undo_push();
                ft2scope_set_note(g.notePat, g.noteCh, g.noteRow, FT2_FIELD_NOTE, g.noteNumber);
                ft2scope_set_note(g.notePat, g.noteCh, g.noteRow, FT2_FIELD_INSTR, g.noteInstr);
                ft2scope_set_note(g.notePat, g.noteCh, g.noteRow, FT2_FIELD_VOL,
                                  g.noteVolCmd ? ((g.noteVolCmd << 4) | (g.noteVolVal & 15)) : 0);
                ft2scope_set_note(g.notePat, g.noteCh, g.noteRow, FT2_FIELD_EFX, g.noteEfxCmd);
                ft2scope_set_note(g.notePat, g.noteCh, g.noteRow, FT2_FIELD_EFXDATA, g.noteEfxVal);
                AppLog::add("note", "INFO", "note properties row=%02X ch=%d", g.noteRow, g.noteCh + 1);
                closeNoteWindow();
                setStatus("Note properties applied");
                break;
            }
            case NOTE_CANCEL: closeNoteWindow(); break;
        }
        return;
    }
    if (id >= GPU_BASE && id < GPU_BASE + 100) {
        switch (id) {
            case GPU_API_COMBO:
                g.graphicsApi = std::clamp(value, 0, 3);
                saveUiPrefs(g);
                FT2App::rebuildGpuRenderer(g);
                syncSettingsControls(g);
                break;
            case GPU_DEV_COMBO:
                g.gpuDeviceIndex = std::max(0, value);
                saveUiPrefs(g);
                FT2App::rebuildGpuRenderer(g);
                syncSettingsControls(g);
                break;
            case GPU_COMPUTE_CHK:
                g.gpuCompute = (value != 0);
                saveUiPrefs(g);
                g.scopeView.setStatsProvider((g.gpuCompute && g_gpuRenderer) ? gpuStatsProvider : nullptr, nullptr);
                syncSettingsControls(g);
                break;
        }
        return;
    }
    if (id >= PRJ_BASE && id < PRJ_BASE + 100) {
        switch (id) {
            case PRJ_OK: {
                int type = 1, chans = 8, bpm = 125, speed = 6;
                char name[32] = "", artist[64] = "";
                if (g.prjWin) {
                    type = g.prjWin->getControlValue(PRJ_TYPE);
                    chans = g.prjWin->getControlValue(PRJ_CHANNELS);
                    const int cmap[6] = {4, 6, 8, 12, 16, 32};
                    chans = cmap[std::clamp(chans, 0, 5)];
                    bpm = g.prjWin->getControlValue(PRJ_BPM);
                    speed = g.prjWin->getControlValue(PRJ_SPEED);
                    const char *nm = g.prjWin->getControlText(PRJ_NAME);
                    const char *ar = g.prjWin->getControlText(PRJ_ARTIST);
                    if (nm) strncpy(name, nm, sizeof(name) - 1);
                    if (ar) strncpy(artist, ar, sizeof(artist) - 1);
                }
                if (g.prjIsNew) {
                    ft2scope_new_project(type, chans, bpm, speed, name, artist);
                    setStatus("New project created");
                } else {
                    ft2scope_set_project_props(type, chans, bpm, speed, name, artist);
                    setStatus("Project properties updated");
                }
                if (g.prjWin) { destroyWindow(g.prjWin); g.prjWin = nullptr; }
                return;
            }
            case PRJ_CANCEL:
                if (g.prjWin) { destroyWindow(g.prjWin); g.prjWin = nullptr; }
                return;
        }
        return;
    }
    if (id >= SMPE_BASE && id < SMPE_BASE + 100) {
        int vol=0,pan=0,ft=0,rel=0,len=0,ls=0,ll=0,fl=0;
        char sname[32] = "";
        ft2scope_get_sample_info(g.smpInstr, g.smpSample, sname, sizeof(sname),
                                 &vol,&pan,&ft,&rel,&len,&ls,&ll,&fl);
        switch (id) {
            case SMPE_INSTR:
                g.smpInstr = std::clamp(value, 1, 128);
                g.smpSample = 0;
                refreshSampleEditorControls();
                return;
            case SMPE_SAMPLE:
                g.smpSample = std::clamp(value, 0, 15);
                refreshSampleEditorControls();
                return;
            case SMPE_VOL: ft2scope_set_sample_volume(g.smpInstr, g.smpSample, value); break;
            case SMPE_PAN: ft2scope_set_sample_panning(g.smpInstr, g.smpSample, value); break;
            case SMPE_FINETUNE: ft2scope_set_sample_finetune(g.smpInstr, g.smpSample, value); break;
            case SMPE_RELNOTE: ft2scope_set_sample_relative_note(g.smpInstr, g.smpSample, value); break;
            case SMPE_LOOPSTART: {
                int l = (fl & 3) ? 1 : 0;
                ft2scope_set_sample_loop(g.smpInstr, g.smpSample, value, std::max(l, ll), fl);
                break;
            }
            case SMPE_LOOPLEN: {
                int l = (fl & 3) ? 1 : 0;
                ft2scope_set_sample_loop(g.smpInstr, g.smpSample, ls, std::max(l, value), fl);
                break;
            }
            case SMPE_LOOPTYPE: {
                int loops = (value == 2) ? (kLoopForward | kLoopPingPong)
                          : (value == 1) ? kLoopForward : 0;
                ft2scope_set_sample_loop(g.smpInstr, g.smpSample, ls,
                                         loops ? std::max(1, ll) : ll, loops);
                break;
            }
            case SMPE_PREVIEW:
                ft2scope_preview_sample(g.smpInstr, g.smpSample, 49);
                return;
            case SMPE_INAME:
                if (text) ft2scope_set_instrument_name(g.smpInstr, text);
                return;
            case SMPE_SNAME:
                if (text) ft2scope_set_sample_name(g.smpInstr, g.smpSample, text);
                return;
            case SMPE_LOAD: {
                std::string p = openFileDialog(g.sampleWin, "Load sample",
                    "Audio samples\0*.wav;*.aif;*.aiff;*.raw;*.smp\0All files\0*.*\0");
                if (!p.empty()) {
                    if (ft2scope_load_sample_file(g.smpInstr, g.smpSample, p.c_str())) {
                        setStatus(("Loaded sample " + p).c_str());
                        refreshSampleEditorControls();
                    } else messageBox(g.sampleWin, "FT2Scope", "Could not load sample", true);
                }
                return;
            }
            case SMPE_SAVE: {
                std::string p = saveFileDialog(g.sampleWin, "Export sample as WAV", "WAV files\0*.wav\0");
                if (!p.empty()) {
                    if (ft2scope_save_sample_file(g.smpInstr, g.smpSample, p.c_str()))
                        setStatus(("Exported sample " + p).c_str());
                    else messageBox(g.sampleWin, "FT2Scope", "Could not export sample", true);
                }
                return;
            }
        }
        refreshSampleEditorControls();
        return;
    }
    if (id >= LOG_BASE && id < LOG_BASE + 100) {
        switch (id) {
            case LOG_INFO:  if (value) g.logLevelMask |= 1; else g.logLevelMask &= ~1; break;
            case LOG_WARN:  if (value) g.logLevelMask |= 2; else g.logLevelMask &= ~2; break;
            case LOG_ERROR: if (value) g.logLevelMask |= 4; else g.logLevelMask &= ~4; break;
            case LOG_DEBUG_RENDER:
                if (value) g.logLevelMask |= 8; else g.logLevelMask &= ~8;
                AppLog::setRenderDebug(value != 0);
                break;
            case LOG_DEBUG_UI:
                if (value) g.logLevelMask |= 16; else g.logLevelMask &= ~16;
                AppLog::setUIDebug(value != 0);
                break;
            case LOG_TAG: g.logTagFilter = value; break;
            case LOG_FILTER: g.logFilter = text ? text : ""; break;
            case LOG_MAXLINES:
                g.logMaxLines = std::clamp(value, 100, 10000);
                if (g.logVisibleLines > g.logMaxLines) g.logFilterDirty = true;
                break;
            case LOG_FOLLOW:
                g.logFollow = value != 0;
                if (g.logWin) g.logWin->setLogFollow(g.logFollow);
                return;
            case LOG_CLEAR:
                AppLog::clear();
                if (g.logWin) g.logWin->clearLog();
                g.logGen = AppLog::lastSeq();
                g.logVisibleLines = 0;
                return;
            case LOG_EXPORT: {
                std::string p = saveFileDialog(g.logWin, "Export log", "Text files\0*.txt\0All files\0*.*\0");
                if (!p.empty()) {
                    if (AppLog::exportToFile(p.c_str())) setStatus("Log exported");
                    else messageBox(g.logWin, "FT2Scope", "Could not export log", true);
                }
                return;
            }
        }
        g.logFilterDirty = true; /* immediately rebuild the visible log view */
        saveUiPrefs(g);
        return;
    }
    switch (id) {
        case SETTINGS_SAVE:
            saveUiPrefs(g);
            syncSettingsControls(g);
            setStatus("Configuration saved next to executable"); break;
        case SETTINGS_RELOAD:
            ft2scope_reload_ft2cfg();
            syncSettingsControls(g);
            setStatus("Configuration reloaded"); break;
        case SETTINGS_RESET:
            ft2scope_reset_ft2cfg();
            { FT2Scope::ScopeConfig def; g.scopeConfig = def;
              g.scopeConfig.linedScopes = false;
              g.targetFps = 60; g.scopeView.setTargetFps(60);
              g.renderBackend = 0; FT2App::rebuildRenderers(g);
              g.scopeView.setConfig(g.scopeConfig); }
            syncSettingsControls(g);
            saveUiPrefs(g);
            setStatus("Configuration reset to defaults"); break;
        case CMD_NEW: createProjectWindow(true); break;
        case CMD_PROPERTIES: createProjectWindow(false); break;
        case CMD_OPEN: case TB_OPEN: {
            std::string p = openFileDialog(g.mainWin, "Open module",
                "Modules\0*.xm;*.mod;*.s3m;*.it;*.669;*.mtm;*.stm\0All files\0*.*\0");
            if (!p.empty()) {
                if (ft2scope_load_module(p.c_str())) {
                    g.modulePath = p;
                    g.tracker.selectOrder(0);
                    g.tracker.setRow(0);
                    enableAllChannels();
                    g.scopeView.retrigger();
                    setStatus(("Loaded " + p).c_str());
                } else messageBox(g.mainWin, "FT2Scope", "Could not load module", true);
            }
            break;
        }
        case CMD_SAVE: case TB_SAVE: {
            std::string p = saveFileDialog(g.mainWin, "Save XM module", "XM modules\0*.xm\0");
            if (!p.empty()) {
                if (ft2scope_save_module(p.c_str())) setStatus(("Saved " + p).c_str());
                else messageBox(g.mainWin, "FT2Scope", "Could not save module", true);
            }
            break;
        }
        case CMD_EXIT: g.running = false; break;
        case CMD_PLAY_START: case TB_PLAY_START: playFromUI(true); break;
        case CMD_PLAY_POS: case TB_PLAY_POS: playFromUI(false); break;
        case CMD_PLAY_ROW: case TB_PLAY_ROW:
            ft2scope_play_row(g.tracker.pattern(), g.tracker.row()); break;
        case CMD_STOP: case TB_STOP: ft2scope_stop(); break;
        case CMD_LOOP_PATTERN: case TB_LOOP_PATTERN: setLoopPatternUI(value != 0); break;
        case CMD_FOLLOW: case TB_FOLLOW: setFollowSongUI(value != 0); break;
        case CMD_DETACH: case TB_DETACH:
            if (g.detached) destroyDetachWindow(); else createDetachWindow();
            break;
        case CMD_ALGO_0: case CMD_ALGO_1: case CMD_ALGO_2:
            g.scopeConfig.triggerAlgo = id - CMD_ALGO_0;
            g.scopeView.retrigger(); g.scopeView.setConfig(g.scopeConfig);
            AppLog::add("scope", "INFO", "trigger algorithm = %d", g.scopeConfig.triggerAlgo);
            break;
        case CMD_SETTINGS: case TB_SETTINGS: createSettingsWindow(); break;
        case CMD_LOG: case TB_LOG: createLogWindow(); break;
        case CMD_SAMPLE_ED: case TB_SAMPLE_ED: createSampleEditorWindow(); break;
        case CMD_NOTE_PROPS: openNoteProperties(g.tracker.channel(), g.tracker.row()); break;
        case CMD_ABOUT:
            messageBox(g.mainWin, "About FT2Scope",
                "FT2Scope 2.2 - FastTracker 2 compatible tracker + per-channel oscilloscope\n"
                "Audio engine: ft2-clone (BSD-3-Clause)\n"
                "Native UI: Win32 (Windows) / GTK3 (Linux)", false);
            break;
        case TB_INTERP: { /* toolbar interpolation combo (CBN_SELCHANGE) */
            const int idx = std::clamp(value, 0, 5);
            g.interpIndex = idx;
            ft2scope_set_interpolation((uint8_t)idx);
            for (int i = 0; i < 6; i++)
                g.mainWin->setMenuItem(CMD_INTERP_0 + i, i == idx, true);
            AppLog::add("ui", "INFO", "interpolation = %d", idx);
            saveUiPrefs(g);
            break;
        }
        case CMD_INTERP_0: case CMD_INTERP_1: case CMD_INTERP_2:
        case CMD_INTERP_3: case CMD_INTERP_4: case CMD_INTERP_5: {
            const int idx = id - CMD_INTERP_0;
            g.interpIndex = idx;
            ft2scope_set_interpolation((uint8_t)idx);
            g.mainWin->setToolItem(TB_INTERP, false, idx);
            for (int i = 0; i < 6; i++)
                g.mainWin->setMenuItem(CMD_INTERP_0 + i, i == idx, true);
            saveUiPrefs(g);
            break;
        }
        case CMD_FREQ_AMIGA: ft2scope_set_linear_periods(false); break;
        case CMD_FREQ_LINEAR: ft2scope_set_linear_periods(true); break;
        /* Edit menu */
        case CMD_UNDO: g.tracker.menuUndo(); break;
        case CMD_REDO: g.tracker.menuRedo(); break;
        case CMD_CUT_TRACK: g.tracker.menuClipboard(FT2_CLIP_TRACK, FT2_CLIP_CUT); break;
        case CMD_COPY_TRACK: g.tracker.menuClipboard(FT2_CLIP_TRACK, FT2_CLIP_COPY); break;
        case CMD_PASTE_TRACK: g.tracker.menuClipboard(FT2_CLIP_TRACK, FT2_CLIP_PASTE); break;
        case CMD_POROUS_TRACK: g.tracker.menuClipboard(FT2_CLIP_TRACK, FT2_CLIP_POROUS); break;
        case CMD_CUT_PATTERN: g.tracker.menuClipboard(FT2_CLIP_PATTERN, FT2_CLIP_CUT); break;
        case CMD_COPY_PATTERN: g.tracker.menuClipboard(FT2_CLIP_PATTERN, FT2_CLIP_COPY); break;
        case CMD_PASTE_PATTERN: g.tracker.menuClipboard(FT2_CLIP_PATTERN, FT2_CLIP_PASTE); break;
        case CMD_POROUS_PATTERN: g.tracker.menuClipboard(FT2_CLIP_PATTERN, FT2_CLIP_POROUS); break;
        case CMD_CUT_BLOCK: g.tracker.menuClipboard(FT2_CLIP_BLOCK, FT2_CLIP_CUT); break;
        case CMD_COPY_BLOCK: g.tracker.menuClipboard(FT2_CLIP_BLOCK, FT2_CLIP_COPY); break;
        case CMD_PASTE_BLOCK: g.tracker.menuClipboard(FT2_CLIP_BLOCK, FT2_CLIP_PASTE); break;
        case CMD_POROUS_BLOCK: g.tracker.menuClipboard(FT2_CLIP_BLOCK, FT2_CLIP_POROUS); break;
        case CMD_TRANSPOSE_TRACK_ALL_DN: g.tracker.menuTranspose(FT2_CLIP_TRACK, 0, -1); break;
        case CMD_TRANSPOSE_TRACK_ALL_UP: g.tracker.menuTranspose(FT2_CLIP_TRACK, 0, +1); break;
        case CMD_TRANSPOSE_TRACK_INS_DN: g.tracker.menuTranspose(FT2_CLIP_TRACK, 1, -1); break;
        case CMD_TRANSPOSE_TRACK_INS_UP: g.tracker.menuTranspose(FT2_CLIP_TRACK, 1, +1); break;
        case CMD_TRANSPOSE_PATT_ALL_DN: g.tracker.menuTranspose(FT2_CLIP_PATTERN, 0, -1); break;
        case CMD_TRANSPOSE_PATT_ALL_UP: g.tracker.menuTranspose(FT2_CLIP_PATTERN, 0, +1); break;
        case CMD_TRANSPOSE_PATT_INS_DN: g.tracker.menuTranspose(FT2_CLIP_PATTERN, 1, -1); break;
        case CMD_TRANSPOSE_PATT_INS_UP: g.tracker.menuTranspose(FT2_CLIP_PATTERN, 1, +1); break;
        case CMD_TRANSPOSE_BLOCK_ALL_DN: g.tracker.menuTranspose(FT2_CLIP_BLOCK, 0, -1); break;
        case CMD_TRANSPOSE_BLOCK_ALL_UP: g.tracker.menuTranspose(FT2_CLIP_BLOCK, 0, +1); break;
        case CMD_TRANSPOSE_BLOCK_INS_DN: g.tracker.menuTranspose(FT2_CLIP_BLOCK, 1, -1); break;
        case CMD_TRANSPOSE_BLOCK_INS_UP: g.tracker.menuTranspose(FT2_CLIP_BLOCK, 1, +1); break;
        case CMD_SCALE_TRACK: g.tracker.menuVolumeScale(FT2_CLIP_TRACK, 75); break;
        case CMD_SCALE_PATT: g.tracker.menuVolumeScale(FT2_CLIP_PATTERN, 75); break;
        case CMD_SCALE_BLOCK: g.tracker.menuVolumeScale(FT2_CLIP_BLOCK, 75); break;
        case CMD_INSERT_NOTE: g.tracker.menuInsertNote(); break;
        case CMD_INSERT_LINE: g.tracker.menuInsertLine(); break;
        case CMD_DELETE_NOTE: g.tracker.menuDeleteNote(); break;
        case CMD_DELETE_LINE: g.tracker.menuDeleteLine(); break;
        case CMD_CLEAR_CELL: g.tracker.menuClearCell(); break;
        case CMD_SELECT_ALL: g.tracker.menuSelectAll(); break;
        case CMD_MOVE_UP: g.tracker.menuMoveBlock(0, -1); break;
        case CMD_MOVE_DOWN: g.tracker.menuMoveBlock(0, +1); break;
        case CMD_MOVE_LEFT: g.tracker.menuMoveBlock(-1, 0); break;
        case CMD_MOVE_RIGHT: g.tracker.menuMoveBlock(+1, 0); break;
        case CMD_INTERPOLATE: g.tracker.menuInterpolate(); break;
        case CMD_STEP_UP: g.tracker.menuSetEditStep(g.tracker.editStep() + 1); break;
        case CMD_STEP_DOWN: g.tracker.menuSetEditStep(g.tracker.editStep() - 1); break;
        case CMD_MUTE_TOGGLE:
            g.tracker.menuMuteChannel(g.tracker.channel(),
                !ft2scope_get_channel_mute(g.tracker.channel())); break;
        case CMD_UNMUTE_ALL: g.tracker.menuUnmuteAll(); break;
        case CMD_INVERT_MUTES: g.tracker.menuInvertMutes(); break;
        case CMD_ORDER_INSERT:
            ft2scope_insert_order(g.tracker.order());
            g.tracker.selectOrder(g.tracker.order());
            break;
        case CMD_ORDER_DELETE:
            ft2scope_delete_order(g.tracker.order());
            g.tracker.selectOrder(std::min(g.tracker.order(), ft2scope_get_order_length() - 1));
            break;
    }
    (void)text;
}

static void onClose(void *user, int tag)
{
    (void)user;
    if (tag == 1) { destroyWindow(g.settingsWin); g.settingsWin = nullptr; g.showSettings = false; }
    else if (tag == 2) { destroyWindow(g.logWin); g.logWin = nullptr; g.showLog = false; }
    else if (tag == 3) { destroyDetachWindow(); }
    else if (tag == 4) { closeNoteWindow(); }
    else if (tag == 5) { closeSampleEditorWindow(); }
    else if (tag == 6) { if (g.prjWin) { destroyWindow(g.prjWin); g.prjWin = nullptr; } }
    else { g.running = false; }
}

/* ------------------------------------------------------------------------ */
/* Canvas rendering                                                          */
/* ------------------------------------------------------------------------ */
/* ------------------------------------------------------------------------ */
/* GPU backend lifecycle & layered canvas renderer (OpenGL / Vulkan)         */
/* ------------------------------------------------------------------------ */
static std::vector<FT2Gpu::GpuDeviceInfo> g_gpuDeviceList;
static std::vector<std::string> g_gpuDeviceLabels;
static SDL_Surface *g_cpuSurf = nullptr;
static SDL_Renderer *g_cpuSurfRen = nullptr;
static SDL_Texture *g_gpuOutTex = nullptr;
static std::vector<uint32_t> g_scopeStaticPixels;
static std::vector<float> g_segXY, g_segCol;
static std::vector<FT2Gpu::GpuVertex> g_gpuLineVerts;
static std::vector<uint32_t> g_gpuPixels;

static bool gpuStatsProvider(void * /*ctx*/, const float *packed, int numCh, int n,
                             int stride, FT2Scope::ScopeView::WaveStat4 *out)
{
    if (!g_gpuRenderer || !g_gpuRenderer->valid()) return false;
    std::vector<FT2Gpu::WaveStats> st;
    if (!g_gpuRenderer->computeWaveStats(packed, numCh, n, stride, st)) return false;
    for (int i = 0; i < numCh; i++) {
        out[i].mn = st[i].mn; out[i].mx = st[i].mx;
        out[i].sum = st[i].sum; out[i].maxSlope = st[i].maxSlope;
    }
    return true;
}

static void ensureGpuDeviceList()
{
    if (!g_gpuDeviceList.empty()) return;
    g_gpuDeviceList = FT2Gpu::enumerateDevices();
    g_gpuDeviceLabels.clear();
    for (const auto &d : g_gpuDeviceList) g_gpuDeviceLabels.push_back(d.label());
    if (g_gpuDeviceLabels.empty()) g_gpuDeviceLabels.push_back("Default GPU");
}

namespace FT2App {
const std::vector<std::string> &getGpuDeviceLabels()
{
    ensureGpuDeviceList();
    return g_gpuDeviceLabels;
}

void rebuildGpuRenderer(AppState &g)
{
    g.scopeView.setExternalRenderMode(false);
    g.scopeView.setStatsProvider(nullptr, nullptr);
    g_gpuRenderer.reset();

    if (g.graphicsApi == 3) { /* explicit CPU choice */
        g.gpuStatusText = "GPU acceleration: OFF (CPU rendering)";
        AppLog::add("ui", "INFO", "GPU render path disabled by user (CPU mode)");
        return;
    }
    ensureGpuDeviceList();

    std::vector<FT2Gpu::GpuApi> apis;
    if (g.graphicsApi == 1) apis = { FT2Gpu::GPU_API_OPENGL };
    else if (g.graphicsApi == 2) apis = { FT2Gpu::GPU_API_VULKAN };
    else apis = { FT2Gpu::GPU_API_OPENGL, FT2Gpu::GPU_API_VULKAN }; /* Auto */

    int sel = std::clamp(g.gpuDeviceIndex, 0, (int)g_gpuDeviceList.size() - 1);
    for (FT2Gpu::GpuApi api : apis) {
        /* Build an ordered candidate list starting at the selected GPU. */
        std::vector<int> order;
        order.push_back(sel);
        for (size_t i = 0; i < g_gpuDeviceList.size(); i++)
            if ((int)i != sel) order.push_back((int)i);
        for (int di : order) {
            const FT2Gpu::GpuDeviceInfo &d = g_gpuDeviceList[di];
            if (api == FT2Gpu::GPU_API_VULKAN && !d.supportsVulkan) continue;
            std::unique_ptr<FT2Gpu::Renderer> r = FT2Gpu::createRenderer(api, d);
            if (!r || !r->valid()) continue;
            g_gpuRenderer = std::move(r);
            if (di != sel) {
                g.gpuDeviceIndex = di; /* keep UI consistent with actual device */
                AppLog::add("ui", "INFO", "GPU selection adjusted to '%s' (selected device unsupported for API)", d.name.c_str());
            }
            g.scopeView.setExternalRenderMode(true);
            g.scopeView.setStatsProvider(g.gpuCompute ? gpuStatsProvider : nullptr, nullptr);
            g.gpuStatusText = std::string("GPU: ") + g_gpuRenderer->backendInfo();
            AppLog::add("ui", "INFO", "GPU render active: %s (selected device %d)", g.gpuStatusText.c_str(), di);
            return;
        }
    }
    g_gpuRenderer.reset();
    g.gpuStatusText = "GPU unavailable (using CPU rendering fallback)";
    AppLog::add("ui", "WARN", "GPU renderer could not be created; falling back to CPU");
}
} // namespace FT2App

static double s_geoAcc = 0;
/* Render ONLY the oscilloscope strip on the selected GPU (OpenGL/Vulkan).
   Tracker grid & window presentation stay on the original SDL renderer path,
   so visuals are identical and there is no full-screen CPU<->GPU round-trip. */
static bool renderScopeStripGpu(SDL_Renderer *ren, SDL_Texture *&tex,
                                int scopeW, int scopeH, int &outW, int &outH)
{
    if (!g_gpuRenderer || !g_gpuRenderer->valid() || scopeW < 8 || scopeH < 8) return false;
    bool staticChanged = g.scopeView.renderStaticLayer(g_scopeStaticPixels, scopeW, scopeH, g.scopeConfig);
    static int lastSw = 0, lastSh = 0;
    static bool forceUpload = true;
    if (scopeW != lastSw || scopeH != lastSh) { forceUpload = true; lastSw = scopeW; lastSh = scopeH; }

    g.scopeView.resize(scopeW, scopeH);
    if (staticChanged || forceUpload) {
        if (!g_gpuRenderer->resize(scopeW, scopeH)) return false;
        if (!g_gpuRenderer->uploadBackground(g_scopeStaticPixels.data(), scopeW, scopeH)) return false;
        forceUpload = false;
    } else {
        if (!g_gpuRenderer->resize(scopeW, scopeH)) return false;
    }

    /* Pull segments computed on the background worker thread. */
    int segCount = 0;
    g.scopeView.beginGpuSegments(segCount);
    const std::vector<float> *sxy = g.scopeView.gpuSegXY();
    const std::vector<float> *scol = g.scopeView.gpuSegCol();
    if (segCount > 0 && sxy && scol && (int)sxy->size() >= segCount * 4 && (int)scol->size() >= segCount * 8) {
        g_gpuLineVerts.resize((size_t)segCount * 2);
        for (int i = 0; i < segCount * 2; i++) {
            FT2Gpu::GpuVertex &gv = g_gpuLineVerts[i];
            gv.x = (*sxy)[i * 2];
            gv.y = (*sxy)[i * 2 + 1];
            gv.u = 0.0f; gv.v = 0.0f;
            const float *c = &(*scol)[i * 4];
            gv.r = c[0]; gv.g = c[1]; gv.b = c[2]; gv.a = c[3];
        }
    } else {
        g_gpuLineVerts.clear();
    }
    g.scopeView.endGpuSegments();

    if (!g_gpuRenderer->renderFrame(g_gpuLineVerts.empty() ? 0 : g_gpuLineVerts.data(),
                                    (int)g_gpuLineVerts.size(), g_gpuPixels))
        return false;

    /* Periodic GPU compute analysis on the selected GPU (async cadence). */
    static int computeTick = 0;
    if (g.gpuCompute && (++computeTick % 30 == 0)) {
        std::vector<float> tmpXY, tmpCol;
        g.scopeView.buildWaveGeometry(g.scopeConfig, scopeW, scopeH, tmpXY, tmpCol, true);
    }

    int tw = 0, th = 0;
    if (tex) SDL_QueryTexture(tex, 0, 0, &tw, &th);
    if (!tex || tw != scopeW || th != scopeH) {
        if (tex) SDL_DestroyTexture(tex);
        tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, scopeW, scopeH);
    }
    if (!tex) return false;
    if (SDL_UpdateTexture(tex, 0, g_gpuPixels.data(), scopeW * 4) != 0) return false;
    outW = scopeW; outH = scopeH;
    return true;
}

static std::vector<unsigned char> g_canvasPixels;
static void renderCanvas(NativeUI::Window *target, SDL_Renderer *ren, SDL_Texture *&tex,
                         int w, int h, bool showTracker, CanvasInput &in,
                         bool drawScope = true)
{
    SDL_SetRenderDrawColor(ren, 4, 6, 16, 255);
    SDL_RenderClear(ren);

    /* FT2 layout: two-row oscilloscope framework above the pattern columns,
       pattern grid below, pattern manager spanning the full left column.
       While detached, the main canvas shows only the pattern grid so a single
       ScopeView feeds the detached window with no size/config contention. */
    int scopeX = 0, scopeY = 0, scopeW = w, scopeH = h;
    if (showTracker) {
        scopeX = g.tracker.gridLeft();
        scopeY = 0;
        scopeW = std::max(64, w - scopeX);
        scopeH = g.tracker.scopeStripHeight();
        g.tracker.draw(ren, 0, 0, w, h, in);
    }

    /* Oscilloscope texture (only for the active scope target).
       With a GPU backend active and decay off, the scope strip is rasterised
       by the GPU; otherwise the original CPU worker frame is used. */
    if (drawScope) {
        int sw = 0, sh = 0;
        bool gpuScope = false;
        if (g_gpuRenderer && g_gpuRenderer->valid() && g.scopeConfig.decay < 0.001f) {
            gpuScope = renderScopeStripGpu(ren, tex, scopeW, scopeH, sw, sh);
            if (!gpuScope) {
                g_gpuRenderer.reset();
                g.scopeView.setExternalRenderMode(false);
                g.gpuStatusText = "GPU render error - reverted to CPU";
                AppLog::add("ui", "WARN", "GPU scope render failed, reverting to CPU path");
            }
        }
        const void *pixels = gpuScope ? (const void *)1 : g.scopeView.beginFrame(sw, sh);
        if (pixels && sw > 0 && sh > 0) {
            int tw = 0, th = 0;
            if (tex) SDL_QueryTexture(tex, nullptr, nullptr, &tw, &th);
            if (!tex || tw != sw || th != sh) {
                if (tex) SDL_DestroyTexture(tex);
                tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888,
                                        SDL_TEXTUREACCESS_STREAMING, sw, sh);
            }
            if (tex) {
                if (!gpuScope) SDL_UpdateTexture(tex, nullptr, pixels, sw * 4);
                SDL_Rect dst = { scopeX, scopeY, scopeW, scopeH };
                SDL_RenderCopy(ren, tex, nullptr, &dst);
            }
            if (!gpuScope) g.scopeView.endFrame();
        }
    }
    if (target && target->usesExternalCanvas()) {
        const int pitch = w * 4;
        if ((int)g_canvasPixels.size() < pitch * h) g_canvasPixels.resize((size_t)pitch * h);
        if (SDL_RenderReadPixels(ren, nullptr, SDL_PIXELFORMAT_ARGB8888, g_canvasPixels.data(), pitch) == 0) {
            target->setCanvasPixels(g_canvasPixels.data(), w, h, pitch);
            g.readPixelsFails = 0;
        } else if (target == g.mainWin && g.renderBackend == 1 && ++g.readPixelsFails >= 3) {
            /* An accelerated offscreen renderer cannot always be read back
               (OpenGL on hidden windows).  Fall back to CPU so the native
               canvas never freezes blank. */
            g.readPixelsFails = 0;
            g.renderBackend = 0;
            FT2App::rebuildRenderers(g);
            AppLog::add("ui", "WARN", "GPU readback failed, fell back to CPU renderer");
        }
    } else {
        SDL_RenderPresent(ren);
    }
    if (getenv("FT2SCOPE_SHOT")) {
        static int shotFrames = 0; static bool shotDone = false;
        if (++shotFrames > 40 && !shotDone) {
            shotDone = true;
            SDL_Surface *surf = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ABGR8888);
            if (surf && SDL_RenderReadPixels(ren, nullptr, SDL_PIXELFORMAT_ABGR8888, surf->pixels, surf->pitch) == 0)
                SDL_SaveBMP(surf, "/tmp/ft2scope_screen.bmp");
            if (surf) SDL_FreeSurface(surf);
        }
    }
}

/* Full 96-key FT2 piano keyboard (8 octaves, notes 0..95 = C-0..B-7).
   56 white keys across the width; black keys sit between the white keys.
   Active notes while the song/audition plays are highlighted green. */
static const int kWhiteSemi[7] = {0, 2, 4, 5, 7, 9, 11};
static const int kBlackAfter[5] = {0, 1, 3, 4, 5}; /* C#,D#,F#,G#,A# */

/* Black key after white index kWhiteSemi value kBlackAfter[k] sits on the
   boundary between white keys (o*7+kBlackAfter[k]) and the next one. */
static void blackKeyGeom(int o, int k, double kw, int &bx, int &bw)
{
    int wIdx = o * 7 + kBlackAfter[k];
    bx = (int)((wIdx + 1) * kw - kw / 3.0);
    bw = std::max(2, (int)(kw * 2.0 / 3.0));
}

static int pianoKeyAt(int px, int py, int w, int h, int top)
{
    if (py < top || py >= h || w < 28) return -1;
    const double kw = (double)w / 56.0; /* 56 white keys = 8 octaves */
    const int blackH = (h - top) * 3 / 5;
    /* Black keys first (they overlay the white keys). */
    if (py < top + blackH) {
        for (int o = 0; o < 8; o++)
            for (int k = 0; k < 5; k++) {
                int bx, bw; blackKeyGeom(o, k, kw, bx, bw);
                if (px >= bx && px < bx + bw) return o * 12 + kBlackAfter[k] + 1;
            }
    }
    int wIdx = std::clamp((int)(px / kw), 0, 55);
    int octave = wIdx / 7, whiteInOct = wIdx % 7;
    return octave * 12 + kWhiteSemi[whiteInOct];
}

static void drawPianoKeyboard(SDL_Renderer *ren, int w, int h, int top, uint64_t activeMask)
{
    auto rect = [&](int x, int y, int rw, int rh, uint8_t r, uint8_t g, uint8_t b) {
        SDL_SetRenderDrawColor(ren, r, g, b, 255);
        SDL_Rect q = { x, y, rw, rh };
        SDL_RenderFillRect(ren, &q);
    };
    const double kw = std::max(2.0, (double)w / 56.0);
    const int kh = h - top;
    const int blackH = kh * 3 / 5;
    rect(0, top, w, kh, 22, 24, 34);
    for (int o = 0; o < 8; o++)
        for (int k = 0; k < 7; k++) {
            int note = o * 12 + kWhiteSemi[k];
            int wIdx = o * 7 + k;
            int x = (int)(wIdx * kw);
            int nw = (int)((wIdx + 1) * kw) - x;
            bool hi = (activeMask >> note) & 1;
            rect(x + 1, top + 1, std::max(1, nw - 2), kh - 2,
                 hi ? 60 : 232, hi ? 220 : 232, hi ? 90 : 226);
            SDL_SetRenderDrawColor(ren, 60, 60, 70, 255);
            SDL_RenderDrawLine(ren, x, top, x, h - 1);
            if (nw >= 26 && (k == 0 || o == 7)) {
                char lbl[8]; snprintf(lbl, sizeof(lbl), "%d", note);
                FT2Scope::drawBitmapText(ren, x + 3, h - 13, lbl, 0x404040);
            }
        }
    for (int o = 0; o < 8; o++)
        for (int k = 0; k < 5; k++) {
            int note = o * 12 + kBlackAfter[k] + 1;
            int bx, bw; blackKeyGeom(o, k, kw, bx, bw);
            bool hi = (activeMask >> note) & 1;
            rect(bx, top, bw, blackH, hi ? 50 : 26, hi ? 200 : 28, hi ? 75 : 36);
        }
    rect(0, top, w, 2, 90, 100, 130);
}

static void renderSampleWaveform()
{
    if (!g.sampleWin || !g.smpCanvasRen) return;
    int cw=0, ch=0;
    g.sampleWin->getCanvasSize(cw, ch);
    if (cw < 64) cw = 64;
    if (ch < 64) ch = 64;
    if (g.sampleWin->usesExternalCanvas() && (cw != g.smpCanvasW || ch != g.smpCanvasH)) {
        g.smpCanvasW = cw; g.smpCanvasH = ch;
        SDL_SetWindowSize(g.smpCanvasWin, cw, ch);
    }
    const int pianoTop = std::max(60, ch - 88);
    SDL_SetRenderDrawColor(g.smpCanvasRen, 12, 16, 28, 255);
    SDL_RenderClear(g.smpCanvasRen);
    SDL_SetRenderDrawColor(g.smpCanvasRen, 40, 60, 90, 255);
    SDL_RenderDrawLine(g.smpCanvasRen, 0, pianoTop / 2, cw, pianoTop / 2);

    static std::vector<int16_t> data;
    int vol=0,pan=0,ft=0,rel=0,len=0,ls=0,ll=0,fl=0;
    char sname[32] = "";
    ft2scope_get_sample_info(g.smpInstr, g.smpSample, sname, sizeof(sname),
                             &vol,&pan,&ft,&rel,&len,&ls,&ll,&fl);
    const int maxFrames = std::min(len, 1 << 20);
    data.resize(std::max(1, maxFrames));
    const int n = ft2scope_get_sample_data(g.smpInstr, g.smpSample, data.data(), maxFrames);
    if (n > 1) {
        SDL_SetRenderDrawColor(g.smpCanvasRen, 90, 220, 140, 255);
        const double amp = (pianoTop * 0.45) / 32768.0;
        const int step = std::max(1, n / std::max(1, cw));
        /* Connected polyline: min/max envelope per column joined to the
           previous column so the waveform reads as a continuous line, not
           a comb of disconnected dots. */
        int prevHi = pianoTop / 2, prevLo = pianoTop / 2;
        bool havePrev = false;
        for (int px = 0; px < cw; px++) {
            int i0 = px * n / cw, i1 = std::min(n, i0 + step);
            int lo = 32767, hi = -32768;
            for (int i = i0; i < i1; i++) {
                if (data[i] < lo) lo = data[i];
                if (data[i] > hi) hi = data[i];
            }
            if (lo > hi) continue;
            int yHi = pianoTop / 2 - (int)(hi * amp);
            int yLo = pianoTop / 2 - (int)(lo * amp);
            if (havePrev) {
                SDL_RenderDrawLine(g.smpCanvasRen, px - 1, prevHi, px, yHi);
                SDL_RenderDrawLine(g.smpCanvasRen, px - 1, prevLo, px, yLo);
            }
            SDL_RenderDrawLine(g.smpCanvasRen, px, yHi, px, yLo);
            prevHi = yHi; prevLo = yLo; havePrev = true;
        }
        if ((fl & 3) && len > 0) {
            int x0 = (int)((double)ls / len * cw);
            int x1 = (int)((double)(ls + ll) / len * cw);
            SDL_SetRenderDrawColor(g.smpCanvasRen, 240, 180, 60, 255);
            SDL_RenderDrawLine(g.smpCanvasRen, x0, 0, x0, pianoTop);
            SDL_RenderDrawLine(g.smpCanvasRen, x1, 0, x1, pianoTop);
        }
        FT2Scope::drawBitmapText(g.smpCanvasRen, 6, 5, sname, 0xBED2FF);
    }
    uint64_t active = ft2scope_active_piano_keys(g.smpInstr);
    if (g.smpPreviewNote > 0 && g.smpPreviewNote < 96) active |= (uint64_t)1 << g.smpPreviewNote;
    drawPianoKeyboard(g.smpCanvasRen, cw, ch, pianoTop, active);
    if (g.sampleWin->usesExternalCanvas()) {
        const int pitch = cw * 4;
        if ((int)g_canvasPixels.size() < pitch * ch) g_canvasPixels.resize((size_t)pitch * ch);
        if (SDL_RenderReadPixels(g.smpCanvasRen, nullptr, SDL_PIXELFORMAT_ARGB8888,
                                 g_canvasPixels.data(), pitch) == 0)
            g.sampleWin->setCanvasPixels(g_canvasPixels.data(), cw, ch, pitch);
    } else {
        SDL_RenderPresent(g.smpCanvasRen);
    }
    if (getenv("FT2SCOPE_SMP_SHOT")) {
        static int sFrames = 0; static bool sDone = false;
        if (++sFrames > 40 && !sDone) {
            sDone = true;
            SDL_Surface *surf = SDL_CreateRGBSurfaceWithFormat(0, cw, ch, 32, SDL_PIXELFORMAT_ABGR8888);
            if (surf && SDL_RenderReadPixels(g.smpCanvasRen, nullptr, SDL_PIXELFORMAT_ABGR8888,
                                             surf->pixels, surf->pitch) == 0)
                SDL_SaveBMP(surf, "/tmp/ft2scope_sample.bmp");
            if (surf) SDL_FreeSurface(surf);
        }
    }
}

/* ------------------------------------------------------------------------ */
/* Main                                                                      */
/* ------------------------------------------------------------------------ */
int main(int argc, char **argv)
{
    signal(SIGTERM, sigHandler);
    signal(SIGINT, sigHandler);
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_EVENTS) != 0) {
        fprintf(stderr, "FT2Scope: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    const char *initialModule = argc > 1 ? argv[1] : nullptr;
    int rc = ft2scope_init_engine(initialModule);
    if (rc != 0) AppLog::add("ui", "WARN", "engine init returned %d", rc);
    AppLog::add("ui", "INFO", "config file: %s", ft2scope_config_path());
    if (!NativeUI::init()) {
        fprintf(stderr, "FT2Scope: no native UI toolkit available\n");
        return 1;
    }

    /* Environment hooks */
    if (const char *v = getenv("FT2SCOPE_FPS")) {
        int f = atoi(v); if (f >= 30 && f <= 480) g.targetFps = f;
    }
    g.scopeView.setTargetFps(g.targetFps);
    if (const char *v = getenv("FT2SCOPE_BACKEND"))
        g.renderBackend = std::clamp(atoi(v), 0, 1);
    if (const char *v = getenv("FT2SCOPE_TRIGGER_ALGO"))
        g.scopeConfig.triggerAlgo = std::clamp(atoi(v), 0, FT2Scope::TRIGGER_ALGO_COUNT - 1);
    if (const char *v = getenv("FT2SCOPE_SENS")) g.scopeConfig.sensitivity = (float)atof(v);
    if (const char *v = getenv("FT2SCOPE_ROT")) g.scopeConfig.rotationDeg = (float)atof(v);
    if (const char *v = getenv("FT2SCOPE_DECAY")) g.scopeConfig.decay = (float)atof(v);
    if (const char *v = getenv("FT2SCOPE_PAL")) g.scopeConfig.palette = std::clamp(atoi(v), 0, 5);
    if (const char *v = getenv("FT2SCOPE_FREQ_SLIDES")) ft2scope_set_linear_periods(atoi(v) != 0);
    if (const char *v = getenv("FT2SCOPE_MASTER_VOL")) ft2scope_set_master_volume(std::clamp(atoi(v), 0, 256));
    if (getenv("FT2SCOPE_LOGDEBUG")) { g.logLevelMask |= 8; setLogDebugUI(true); }

    g.tracker.setChannelMuteCallback(onTrackerChannelMute);
    g.interpIndex = std::clamp((int)ft2scope_get_interpolation(), 0, 5);
    const int nch = std::clamp(ft2scope_get_num_channels(), 0, FT2Scope::kMaxChannels);
    enableAllChannels();
    loadUiPrefs(g); /* restore saved front-end state; defaults stay if none */
    g.scopeView.setTargetFps(g.targetFps);
    ft2scope_set_interpolation((uint8_t)g.interpIndex);
    g.scopeConfig.numChannels = nch;
    if (initialModule) {
        g.modulePath = initialModule;
        g.tracker.selectOrder(0);
        g.tracker.setRow(0);
    }
    { FT2ScopeCfg initCfg; ft2scope_get_ft2cfg(&initCfg);
      g.scopeConfig.linedScopes = (initCfg.specialFlags & FT2_LINED_SCOPES) != 0;
      g.scopeView.setConfig(g.scopeConfig); }
    refreshTrackNames(g.tracker.pattern());
    g.dockRenderW = 960; g.dockRenderH = 480;
    g.scopeView.resize(g.dockRenderW, g.dockRenderH);
    g.scopeView.start();
    if (const char *ga = getenv("FT2SCOPE_GPU_API")) g.graphicsApi = std::clamp(atoi(ga), 0, 3);
    if (const char *gd = getenv("FT2SCOPE_GPU_DEV")) g.gpuDeviceIndex = std::max(0, atoi(gd));
    FT2App::rebuildGpuRenderer(g);

    /* Native main window */
    WindowSpec ms;
    ms.title = "FT2Scope - FastTracker 2 Player";
    ms.width = 1200; ms.height = 800;
    ms.hasCanvas = true; ms.hasMenu = true; ms.hasToolbar = true; ms.hasStatus = true;
    ms.menu = buildMenuSpec();
    ms.toolbar = buildToolbarSpec();
    Callbacks cb; cb.onCommand = onCommand; cb.onClose = onClose; cb.user = &g; cb.windowTag = 0;
    g.mainWin = createWindow(ms, cb);
    if (!g.mainWin) { fprintf(stderr, "FT2Scope: could not create main window\n"); return 1; }

    int cw = 0, ch = 0;
    g.mainWin->getCanvasSize(cw, ch);
    g.tracker.layout(std::max(64, cw), std::max(64, ch));
    g.dockRenderW = std::max(64, cw - g.tracker.gridLeft());
    g.dockRenderH = std::max(48, g.tracker.scopeStripHeight());
    g.scopeView.resize(g.dockRenderW, g.dockRenderH);
    syncScopeAlignment(true);
    const Uint32 initFlags = rendererFlagsFor(g.renderBackend);
    if (g.mainWin->usesExternalCanvas()) {
        g.canvasWin = SDL_CreateWindow("canvas-offscreen", 0, 0, g.dockRenderW, g.dockRenderH, SDL_WINDOW_HIDDEN);
        if (g.canvasWin) g.canvasRen = SDL_CreateRenderer(g.canvasWin, -1, SDL_RENDERER_SOFTWARE);
    } else {
        g.canvasWin = SDL_CreateWindowFrom(g.mainWin->canvasHandle());
        if (g.canvasWin) g.canvasRen = SDL_CreateRenderer(g.canvasWin, -1, initFlags);
        if (g.canvasWin && !g.canvasRen && initFlags != SDL_RENDERER_SOFTWARE)
            g.canvasRen = SDL_CreateRenderer(g.canvasWin, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!g.canvasWin || !g.canvasRen) { fprintf(stderr, "FT2Scope: canvas init failed: %s\n", SDL_GetError()); return 1; }
    g.scopeTex = SDL_CreateTexture(g.canvasRen, SDL_PIXELFORMAT_ABGR8888,
        SDL_TEXTUREACCESS_STREAMING, g.dockRenderW, g.dockRenderH);

    if (getenv("FT2SCOPE_LOOP_PATTERN")) setLoopPatternUI(atoi(getenv("FT2SCOPE_LOOP_PATTERN")) != 0);
    if (getenv("FT2SCOPE_SETTINGS")) createSettingsWindow();
    if (getenv("FT2SCOPE_LOGWIN")) createLogWindow();
    if (getenv("FT2SCOPE_DETACH")) createDetachWindow();
    if (getenv("FT2SCOPE_SAMPLE_ED")) createSampleEditorWindow();
    if (getenv("FT2SCOPE_NOTE_PROPS")) openNoteProperties(g.tracker.channel(), g.tracker.row());
    if (const char *v = getenv("FT2SCOPE_AUTOSTART")) {
        if (atoi(v) == 1) playFromUI(true);
        else if (atoi(v) == 2) playFromUI(false);
        else if (atoi(v) == 3) ft2scope_play_row(g.tracker.pattern(), g.tracker.row());
    }
    if (const char *v = getenv("FT2SCOPE_SETTINGS_TAB"))
        if (g.settingsWin) g.settingsWin->setActiveTab(std::clamp(atoi(v), 0, 2));

    AppLog::add("ui", "INFO", "native UI main loop entered");
    if (const char *v = getenv("FT2SCOPE_INJECT")) loadInjectScript(v);

    /* Main loop */
    Uint32 lastClickTime = 0;
    int lastClickX = -1, lastClickY = -1;
    bool leftDown = false;
    int downX = -1, downY = -1;
    int lastMouseX = -1, lastMouseY = -1;
    int frame = 0;
    while (g.running && pumpEvents()) {
        CanvasInput in;
        in.mouseX = lastMouseX; in.mouseY = lastMouseY;

        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { g.running = false; break; }
        }

        /* Feed one scripted event per frame (automated UI regression). */
        if (g_injectIdx < g_injectEvents.size())
            pushCanvasEvent(g_injectEvents[g_injectIdx++]);

        /* Consume input forwarded by the native OS canvas widget. */
        CanvasEvent ce;
        while (popCanvasEvent(ce)) {
            if (ce.type == CanvasEvent::Wait) continue;
            if (ce.windowTag == 5 && ce.type == CanvasEvent::MouseDown && ce.button == 1) {
                const int cw = g.smpCanvasW, ch = g.smpCanvasH;
                const int pianoTop = std::max(60, ch - 88);
                const int note = pianoKeyAt(ce.x, ce.y, cw, ch, pianoTop);
                if (note >= 0 && note < 96) {
                    g.smpPreviewNote = note;
                    ft2scope_preview_sample(g.smpInstr, g.smpSample, note);
                }
                continue;
            }
            if (ce.windowTag == 3 && ce.type == CanvasEvent::MouseDown && ce.button == 1) {
                const int nchNow = std::clamp(ft2scope_get_num_channels(), 0, FT2Scope::kMaxChannels);
                const int ch = FT2Scope::ft2ScopeCellAt(ce.x, ce.y, nchNow, g.detachW, g.detachH,
                                                        g.scopeConfig.ft2FitWidth);
                if (ch >= 0 && ch < nchNow) applyScopeChannel(ch, !g.scopeEnabled[ch]);
                continue;
            }
            if (ce.windowTag != 0) continue; /* only main canvas edits the pattern */
            in.keyShift = (ce.mod & KMOD_SHIFT) != 0;
            in.keyAlt = (ce.mod & KMOD_ALT) != 0;
            in.keyCtrl = (ce.mod & (KMOD_LCTRL | KMOD_RCTRL)) != 0;
            if (ce.type == CanvasEvent::KeyDown) {
                SDL_KeyboardEvent ke = {};
                ke.type = SDL_KEYDOWN;
                ke.keysym.sym = (SDL_Keycode)ce.keySym;
                ke.keysym.scancode = (SDL_Scancode)ce.scanCode;
                ke.keysym.mod = (Uint16)ce.mod;
                TrackerAction act = TrackerAction::None;
                g.tracker.handleKey(ke, act);
                switch (act) {
                    case TrackerAction::PlayStart: playFromUI(true); break;
                    case TrackerAction::PlayCursor: playFromUI(false); break;
                    case TrackerAction::PlayPattern:
                        ft2scope_play_pattern_loop(g.tracker.pattern(), g.tracker.row());
                        setFollowSongUI(true); break;
                    case TrackerAction::Stop: ft2scope_stop(); break;
                    case TrackerAction::Save: onCommand(CMD_SAVE, 0, nullptr, &g); break;
                    case TrackerAction::Open: onCommand(CMD_OPEN, 0, nullptr, &g); break;
                    case TrackerAction::ToggleDetach:
                        onCommand(CMD_DETACH, 0, nullptr, &g); break;
                    case TrackerAction::ToggleLog:
                        onCommand(CMD_LOG, 0, nullptr, &g); break;
                    case TrackerAction::ToggleFollow:
                        setFollowSongUI(g.tracker.followSong()); break;
                    default: break;
                }
            } else if (ce.type == CanvasEvent::MouseDown ||
                       ce.type == CanvasEvent::MouseUp ||
                       ce.type == CanvasEvent::MouseMove) {
                in.mouseX = lastMouseX = ce.x;
                in.mouseY = lastMouseY = ce.y;
                if (ce.type == CanvasEvent::MouseDown) {
                    if (ce.button == 1) {
                        leftDown = true; downX = ce.x; downY = ce.y;
                        in.mouseClicked = true; in.mouseDown = true;
                        Uint32 now = SDL_GetTicks();
                        if (now - lastClickTime < 350 &&
                            std::abs(ce.x - lastClickX) < 6 &&
                            std::abs(ce.y - lastClickY) < 6) {
                            in.mouseDoubleClicked = true;
                            lastClickTime = 0;
                        } else {
                            lastClickTime = now;
                            lastClickX = ce.x; lastClickY = ce.y;
                        }
                    } else if (ce.button == 3) {
                        in.rightClicked = true;
                    }
                } else if (ce.type == CanvasEvent::MouseUp) {
                    if (ce.button == 1) {
                        leftDown = false;
                        in.mouseDown = false;
                        in.mouseReleased = true;
                    }
                } else if (leftDown) {
                    in.mouseDown = true;
                    in.mouseDragging = (std::abs(ce.x - downX) > 3 ||
                                        std::abs(ce.y - downY) > 3);
                }
            } else if (ce.type == CanvasEvent::Wheel) {
                in.wheel += ce.wheel;
            }
        }
        in.mouseDown = leftDown || in.mouseDown;

        /* Canvas size / stable-resize handling (FT2 scope strip on top). */
        int nw = 0, nh = 0;
        g.mainWin->getCanvasSize(nw, nh);
        if (nw < 64) nw = 64;
        if (nh < 64) nh = 64;
        g.tracker.layout(nw, nh);
        const int targetScopeW = std::max(64, nw - g.tracker.gridLeft());
        const int targetScopeH = std::max(48, g.tracker.scopeStripHeight());
        if (!g.detached &&
            (targetScopeW != g.dockRenderW || targetScopeH != g.dockRenderH)) {
            if (!g.mainResizePending || g.mainResizeLastW != targetScopeW || g.mainResizeLastH != targetScopeH) {
                g.mainResizePending = true;
                g.mainResizeLastW = targetScopeW; g.mainResizeLastH = targetScopeH;
                g.mainResizeStable = 0;
            } else if (++g.mainResizeStable > 10) {
                g.dockRenderW = targetScopeW; g.dockRenderH = targetScopeH;
                g.mainResizePending = false;
                g.scopeView.resize(g.dockRenderW, g.dockRenderH);
                if (g.scopeTex) { SDL_DestroyTexture(g.scopeTex); g.scopeTex = nullptr; }
                g.scopeTex = SDL_CreateTexture(g.canvasRen, SDL_PIXELFORMAT_ABGR8888,
                    SDL_TEXTUREACCESS_STREAMING, g.dockRenderW, g.dockRenderH);
            }
        }
        if (g.mainWin->usesExternalCanvas()) {
            int ow = 0, oh = 0;
            SDL_GetWindowSize(g.canvasWin, &ow, &oh);
            if (ow != nw || oh != nh) SDL_SetWindowSize(g.canvasWin, nw, nh);
        }
        syncScopeAlignment(true);
        renderCanvas(g.mainWin, g.canvasRen, g.scopeTex, nw, nh, true, in, !g.detached);

        /* Quick-edit (OpenMPT-style Note Properties) on double-click or
           right-click on any pattern cell, including command / volume columns.
           Use the exact grid geometry cached by the last drawGrid() so the
           clicked cell (not merely the cursor row) is edited. */
        if ((in.mouseDoubleClicked || in.doubleCh >= 0 || in.rightClicked) &&
            in.mouseY >= g.tracker.scopeSplitY() && in.mouseX >= g.tracker.gridLeft()) {
            int ch = -1, row = -1;
            if (g.tracker.cellAt(in.mouseX, in.mouseY, ch, row))
                openNoteProperties(ch, row);
            else if (in.doubleCh >= 0 && in.doubleRow >= 0)
                openNoteProperties(in.doubleCh, in.doubleRow);
            else if (in.rightClicked)
                openNoteProperties(g.tracker.channel(), g.tracker.row());
        }

        /* FT2 two-row scope click: clicking a scope cell toggles mute. */
        if (!g.detached && in.mouseClicked && in.mouseY < g.tracker.scopeSplitY() &&
            in.mouseX >= g.tracker.gridLeft()) {
            const int sx = in.mouseX - g.tracker.gridLeft();
            const int sy = in.mouseY;
            const int sw = std::max(64, nw - g.tracker.gridLeft());
            const int sh = g.tracker.scopeStripHeight();
            const int nchNow = std::clamp(ft2scope_get_num_channels(), 0, FT2Scope::kMaxChannels);
            const int ch = FT2Scope::ft2ScopeCellAt(sx, sy, nchNow, sw, sh,
                                                    g.scopeConfig.ft2FitWidth);
            if (ch >= 0 && ch < nchNow) {
                applyScopeChannel(ch, !g.scopeEnabled[ch]);
                AppLog::add("scope", "INFO", "scope cell ch=%d -> %s", ch + 1,
                            g.scopeEnabled[ch] ? "on" : "off");
            }
        }

        if (g.detached && g.detachRen) {
            int dw = 0, dh = 0;
            g.detachWin->getCanvasSize(dw, dh);
            if (dw != g.detachW || dh != g.detachH) {
                if (dw > 64 && dh > 64) {
                    g.detachW = dw; g.detachH = dh;
                    g.scopeView.resize(dw, dh);
                    if (g.detachScopeTex) { SDL_DestroyTexture(g.detachScopeTex); g.detachScopeTex = nullptr; }
                    g.detachScopeTex = SDL_CreateTexture(g.detachRen, SDL_PIXELFORMAT_ABGR8888,
                        SDL_TEXTUREACCESS_STREAMING, dw, dh);
                }
            }
            CanvasInput empty;
            int dw2 = std::max(64, dw), dh2 = std::max(64, dh);
            if (g.detachWin->usesExternalCanvas()) {
                int ow = 0, oh = 0;
                SDL_GetWindowSize(g.detachCanvasWin, &ow, &oh);
                if (ow != dw2 || oh != dh2) SDL_SetWindowSize(g.detachCanvasWin, dw2, dh2);
            }
            renderCanvas(g.detachWin, g.detachRen, g.detachScopeTex, dw2, dh2, false, empty);
        }
        if (g.sampleWin) renderSampleWaveform();

        /* Regression hook: FT2SCOPE_BACKEND_CYCLE=1 switches GPU->CPU at
           fixed frames so the rebuild path can be verified in automation. */
        if (getenv("FT2SCOPE_BACKEND_CYCLE")) {
            if (frame == 20) { g.renderBackend = 1; FT2App::rebuildRenderers(g); }
            else if (frame == 40) { g.renderBackend = 0; FT2App::rebuildRenderers(g); }
        }
        /* Regression hook: FT2SCOPE_TEST_CMD=<id>[:<value>] fires a command
           once on frame 15 (e.g. SETTINGS_RESET=9502, TB_INTERP=208:5). */
        if (frame == 15) {
            if (const char *tc = getenv("FT2SCOPE_TEST_CMD")) {
                int tid = atoi(tc), tval = 0;
                const char *colon = strchr(tc, ':');
                if (colon) tval = atoi(colon + 1);
                onCommand(tid, tval, nullptr, &g);
            }
        }
        if (g.statusTimer > 0.0f) g.statusTimer -= 0.016f;
        if ((frame % 6) == 0) {
            refreshTrackNames(g.tracker.pattern());
            refreshStatus();
        }
        syncLog();
        if (getenv("FT2SCOPE_BENCH")) {
            static Uint64 benchStart = 0, benchFrames = 0;
            static double benchDur = 4.0;
            static bool benchInit = false;
            if (!benchInit) { benchInit = true; benchStart = SDL_GetTicks64(); benchDur = atof(getenv("FT2SCOPE_BENCH")); }
            benchFrames++;
            double elapsed = (double)(SDL_GetTicks64() - benchStart) / 1000.0;
            if (elapsed >= benchDur) {
                printf("BENCH_RESULT api=%d frames=%llu seconds=%.3f fps=%.2f\n",
                       g.graphicsApi, (unsigned long long)benchFrames, elapsed,
                       (double)benchFrames / elapsed);
                fflush(stdout);
                g.running = false;
            }
        }
        frame++;
        SDL_Delay(16);
    }

    saveUiPrefs(g);
    g_gpuRenderer.reset();
    if (g_gpuOutTex) { SDL_DestroyTexture(g_gpuOutTex); g_gpuOutTex = nullptr; }
    if (g_cpuSurfRen) { SDL_DestroyRenderer(g_cpuSurfRen); g_cpuSurfRen = nullptr; }
    if (g_cpuSurf) { SDL_FreeSurface(g_cpuSurf); g_cpuSurf = nullptr; }
    g.scopeView.stop();
    closeNoteWindow();
    closeSampleEditorWindow();
    destroyDetachWindow();
    if (g.settingsWin) destroyWindow(g.settingsWin);
    if (g.logWin) destroyWindow(g.logWin);
    if (g.prjWin) destroyWindow(g.prjWin);
    if (g.scopeTex) SDL_DestroyTexture(g.scopeTex);
    if (g.canvasRen) SDL_DestroyRenderer(g.canvasRen);
    if (g.canvasWin) SDL_DestroyWindow(g.canvasWin);
    if (g.mainWin) destroyWindow(g.mainWin);
    ft2scope_shutdown_engine();
    NativeUI::shutdown();
    SDL_Quit();
    AppLog::add("ui", "INFO", "main loop exiting");
    return 0;
}
