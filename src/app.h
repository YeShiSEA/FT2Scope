/*
 * app.h - Shared declarations for the native-UI FT2Scope front-end.
 */
#pragma once
#include <string>
#include <vector>
#include "native_ui.h"
#include "scope_view.h"
#include "tracker_view.h"
#include "tracker_api.h"

namespace FT2App {

/* Command IDs ------------------------------------------------------------ */
enum {
    /* File */
    CMD_OPEN = 100, CMD_SAVE, CMD_EXIT, CMD_NEW, CMD_PROPERTIES,
    /* Project properties dialog */
    GPU_BASE = 6550, GPU_API_COMBO, GPU_DEV_COMBO, GPU_COMPUTE_CHK, GPU_INFO_LABEL,
    PRJ_BASE = 6400, PRJ_TYPE, PRJ_CHANNELS, PRJ_BPM, PRJ_SPEED,
    PRJ_NAME, PRJ_ARTIST, PRJ_OK, PRJ_CANCEL,
    /* Edit */
    CMD_UNDO = 110, CMD_REDO,
    CMD_CUT_TRACK, CMD_COPY_TRACK, CMD_PASTE_TRACK, CMD_POROUS_TRACK,
    CMD_CUT_PATTERN, CMD_COPY_PATTERN, CMD_PASTE_PATTERN, CMD_POROUS_PATTERN,
    CMD_CUT_BLOCK, CMD_COPY_BLOCK, CMD_PASTE_BLOCK, CMD_POROUS_BLOCK,
    CMD_TRANSPOSE_TRACK_ALL_DN, CMD_TRANSPOSE_TRACK_ALL_UP,
    CMD_TRANSPOSE_TRACK_INS_DN, CMD_TRANSPOSE_TRACK_INS_UP,
    CMD_TRANSPOSE_PATT_ALL_DN, CMD_TRANSPOSE_PATT_ALL_UP,
    CMD_TRANSPOSE_PATT_INS_DN, CMD_TRANSPOSE_PATT_INS_UP,
    CMD_TRANSPOSE_BLOCK_ALL_DN, CMD_TRANSPOSE_BLOCK_ALL_UP,
    CMD_TRANSPOSE_BLOCK_INS_DN, CMD_TRANSPOSE_BLOCK_INS_UP,
    CMD_SCALE_TRACK, CMD_SCALE_PATT, CMD_SCALE_BLOCK,
    CMD_INSERT_NOTE, CMD_INSERT_LINE, CMD_DELETE_NOTE, CMD_DELETE_LINE, CMD_CLEAR_CELL,
    /* Playback */
    CMD_PLAY_START = 150, CMD_PLAY_POS, CMD_PLAY_ROW, CMD_STOP, CMD_LOOP_PATTERN,
    /* View */
    CMD_DETACH = 160, CMD_ALGO_0, CMD_ALGO_1, CMD_ALGO_2,
    CMD_FOLLOW, CMD_SETTINGS, CMD_LOG,
    /* Options */
    CMD_INTERP_0 = 170, CMD_INTERP_1, CMD_INTERP_2, CMD_INTERP_3, CMD_INTERP_4, CMD_INTERP_5,
    CMD_FREQ_AMIGA, CMD_FREQ_LINEAR,
    /* Help */
    CMD_ABOUT = 180, CMD_SAMPLE_ED, CMD_NOTE_PROPS,
    /* Toolbar (distinct IDs so menu check state and toolbar stay independent) */
    TB_OPEN = 200, TB_SAVE, TB_PLAY_START, TB_PLAY_POS, TB_PLAY_ROW, TB_STOP,
    TB_LOOP_PATTERN, TB_FOLLOW, TB_INTERP, TB_DETACH, TB_SETTINGS, TB_LOG, TB_SAMPLE_ED,
    /* Extended edit commands */
    CMD_SELECT_ALL = 300, CMD_MOVE_UP, CMD_MOVE_DOWN, CMD_MOVE_LEFT, CMD_MOVE_RIGHT,
    CMD_INTERPOLATE, CMD_STEP_UP, CMD_STEP_DOWN,
    CMD_MUTE_TOGGLE, CMD_UNMUTE_ALL, CMD_INVERT_MUTES,
    CMD_ORDER_INSERT, CMD_ORDER_DELETE,
    /* Command ID ranges are strictly disjoint.  Settings allocated IDs start
       at SETTINGS_BASE and never reach SETTINGS_END; dialogs each get their
       own 100-slot block.  Overlapping ranges silently swallowed commands. */
    SETTINGS_BASE = 1000,
    SETTINGS_END = 5000,
    /* Note Properties dialog */
    NOTE_BASE = 6100, NOTE_NOTE, NOTE_INSTR, NOTE_VOLCMD, NOTE_VOLVAL,
    NOTE_EFXCMD, NOTE_EFXVAL, NOTE_OK, NOTE_CANCEL,
    /* Instrument / Sample editor */
    SMPE_BASE = 6200, SMPE_INSTR, SMPE_SAMPLE, SMPE_VOL, SMPE_PAN,
    SMPE_FINETUNE, SMPE_RELNOTE, SMPE_LOOPSTART, SMPE_LOOPLEN,
    SMPE_LOOPTYPE, SMPE_PREVIEW, SMPE_LOAD, SMPE_SAVE, SMPE_SNAME, SMPE_INAME,
    /* Log window controls */
    LOG_BASE = 9000, LOG_INFO, LOG_WARN, LOG_ERROR, LOG_DEBUG_RENDER, LOG_DEBUG_UI,
    LOG_TAG, LOG_FILTER, LOG_MAXLINES, LOG_FOLLOW, LOG_EXPORT, LOG_CLEAR,
    SETTINGS_SAVE = 9500, SETTINGS_RELOAD, SETTINGS_RESET,
    SETTINGS_TAB_PREFIX = 10000
};

struct AppState {
    NativeUI::Window *mainWin = nullptr;
    NativeUI::Window *settingsWin = nullptr;
    NativeUI::Window *logWin = nullptr;
    NativeUI::Window *detachWin = nullptr;
    NativeUI::Window *noteWin = nullptr;
    NativeUI::Window *sampleWin = nullptr;
    NativeUI::Window *prjWin = nullptr;
    bool prjIsNew = true;

    SDL_Window *canvasWin = nullptr;
    SDL_Renderer *canvasRen = nullptr;
    SDL_Texture *scopeTex = nullptr;
    SDL_Window *detachCanvasWin = nullptr;
    SDL_Renderer *detachRen = nullptr;
    SDL_Texture *detachScopeTex = nullptr;

    FT2Scope::ScopeView scopeView;
    FT2Scope::TrackerView tracker;
    FT2Scope::ScopeConfig scopeConfig;

    bool scopeEnabled[FT2Scope::kMaxChannels] = {};
    bool loopSinglePattern = false;
    bool detached = false;
    bool showSettings = false;
    bool showLog = false;
    bool running = true;
    int targetFps = 60;
    int renderBackend = 0;     // 0 = CPU (software), 1 = GPU (SDL accelerated)
    int graphicsApi = 0;       // 0 = Auto (GPU), 1 = OpenGL, 2 = Vulkan, 3 = CPU (original path)
    int gpuDeviceIndex = 0;    // selected GPU in the enumerated device list
    bool gpuCompute = true;    // GPU compute shader pre-analysis
    std::string gpuStatusText; // label showing the active GPU renderer/device
    int readPixelsFails = 0;   // consecutive GPU readback failures before CPU fallback
    int interpIndex = 2;
    std::string modulePath;
    std::string statusMessage;
    float statusTimer = 0.0f;
    int detachW = 960, detachH = 640;
    int dockRenderW = 640, dockRenderH = 320;
    bool mainResizePending = false;
    int mainResizeLastW = 0, mainResizeLastH = 0;
    int mainResizeStable = 0;
    unsigned long long logGen = 0;
    int logVisibleLines = 0;   // lines currently in the native log widget
    int logMaxLines = 1500;    // user-configurable cap on visible log lines
    bool logFollow = true;     // auto-scroll log view to newest line
    int logLevelMask = 7;      // bit1 INFO | bit2 WARN | bit4 ERROR | bit8 RENDER DEBUG | bit16 UI DEBUG
    int logTagFilter = 0;      // 0 = All
    std::string logFilter;
    bool logFilterDirty = true; // rebuild the visible log when filter state changes
    int noteCh = 0, noteRow = 0, notePat = 0;
    int noteNumber = 0;        // 0 = ---, 1..96 = C-0..B-9, 97 = ===
    int noteInstr = 0, noteVolCmd = 0, noteVolVal = 0, noteEfxCmd = 0, noteEfxVal = 0;
    int smpInstr = 1, smpSample = 0;
    int smpPreviewNote = 0;
    int smpCanvasW = 0, smpCanvasH = 0;
    SDL_Window *smpCanvasWin = nullptr;
    SDL_Renderer *smpCanvasRen = nullptr;
};

/* Engine C API (from engine_glue.c) */
extern "C" {
int  ft2scope_init_engine(const char *);
void ft2scope_shutdown_engine(void);
void ft2scope_stop(void);
int  ft2scope_get_num_channels(void);
int  ft2scope_get_order_length(void);
int  ft2scope_get_current_order(void);
int  ft2scope_get_current_row(void);
int  ft2scope_is_playing(void);
int  ft2scope_get_bpm(void);
int  ft2scope_get_speed(void);
int  ft2scope_get_current_instrument(void);
const char *ft2scope_get_song_name(void);
bool ft2scope_load_module(const char *);
bool ft2scope_save_module(const char *);
void ft2scope_set_linear_periods(bool);
bool ft2scope_get_linear_periods(void);
int  ft2scope_get_sample_rate(void);
int  ft2scope_get_interpolation(void);
void ft2scope_set_interpolation(uint8_t);
int  ft2scope_get_master_volume(void);
void ft2scope_set_master_volume(int);
int  ft2scope_get_play_mode(void);
void ft2scope_set_channel_mute(int ch, bool mute);
bool ft2scope_get_channel_mute(int ch);
const char *ft2scope_get_instrument_name(int ins);
uint64_t ft2scope_active_piano_keys(int ins);
void ft2scope_play_song_from_start(void);
void ft2scope_play_song_from_cursor(int order, int row);
void ft2scope_play_pattern_loop(int patternNum, int row);
void ft2scope_play_row(int patternNum, int row);
const char *ft2scope_config_path(void);
void ft2scope_get_ft2cfg(FT2ScopeCfg *out);
void ft2scope_set_ft2cfg(const FT2ScopeCfg *in);
void ft2scope_save_ft2cfg(void);
void ft2scope_reset_ft2cfg(void);
void ft2scope_reload_ft2cfg(void);
int  ft2scope_get_project_type(void);
void ft2scope_set_project_type(int);
const char *ft2scope_get_project_artist(void);
void ft2scope_set_project_artist(const char *);
void ft2scope_set_project_props(int type, int channels, int bpm, int speed,
                                const char *name, const char *artist);
void ft2scope_new_project(int type, int channels, int bpm, int speed,
                          const char *name, const char *artist);
}

/* Settings window: spec builder + control change handler. */
NativeUI::WindowSpec buildSettingsSpec();
void applySettingChange(AppState &g, int id, int value, const char *text = nullptr);
void syncSettingsControls(AppState &g);
void loadUiPrefs(AppState &g);
void saveUiPrefs(const AppState &g);
void rebuildGpuRenderer(AppState &g);
const std::vector<std::string> &getGpuDeviceLabels();
void setSettingsAppState(AppState *a);

} // namespace FT2App
