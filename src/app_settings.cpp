/*
 * app_settings.cpp - Native settings dialog specification and change handler.
 *
 * Only settings that actually take effect in this native-UI build are shown:
 *   - ft2-clone audio / pattern layout / palette / macro / config fields
 *   - oscilloscope appearance & stabilization
 * DOS-only ft2-clone fields (custom DOS mouse shapes, Nibbles game options,
 * DPMI memory limits, DOS dialog warnings, DOS window/video flags, recording
 * & MIDI options, default DOS directories) have no effect here and are omitted
 * so every visible option is meaningful and has exactly one binding.
 */
#include "app.h"
#include "applog.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <cstddef>
#include <algorithm>
#include <cwchar>
#include <map>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace FT2App {

static AppState *s_settingsApp = nullptr;
void setSettingsAppState(AppState *a) { s_settingsApp = a; }

/* Helper implemented in main.cpp: keeps scopeEnabled[], engine mute and
   ScopeConfig::muted[] in sync. */
void applyScopeChannel(int ch, bool enabled);
void rebuildRenderers(AppState &g);

static FT2ScopeCfg g_cfg;

struct Bind {
    int id = 0;
    enum Kind {
        ACTION, U8, I16, U16, U32, RADIO_U32,
        FLAG_SET, FLAG_CLEAR, FLAG_GROUP,
        MACRO_COM, MACRO_VOL, USERPAL,
        SCOPE_BOOL, SCOPE_INT, SCOPE_FLOAT_INT, SCOPE_FLOAT10, SCOPE_FLOAT100, SCOPE_PAL,
        SCOPE_CH, SCOPE_ALGO, SCOPE_FPS, SCOPE_BACKEND
    } kind = ACTION;
    size_t offset = 0;
    uint32_t mask = 0;
    uint32_t groupMask = 0;
    int param = 0;
};
static std::vector<Bind> g_binds;
static int g_nextId = SETTINGS_BASE;
static uint32_t g_lastAudioFreq = 0;
static uint8_t g_lastAudioFlags = 0;
static bool g_firstCommit = true;

static int allocId() { return g_nextId++; }
static void bind(const Bind &b) { g_binds.push_back(b); }

static NativeUI::Control makeCtrl(const char *label, NativeUI::CtrlKind kind, int id)
{
    NativeUI::Control c;
    c.label = label;
    c.kind = kind;
    c.id = id;
    return c;
}

static uint8_t *field8(size_t off) { return (uint8_t *)((char *)&g_cfg + off); }

static void commitCfg()
{
    const uint32_t af = g_cfg.audioFreq;
    const uint8_t audioBits = (uint8_t)(g_cfg.specialFlags &
        (FT2_BUFFSIZE_512 | FT2_BUFFSIZE_1024 | FT2_BUFFSIZE_2048 |
         FT2_BITDEPTH_16 | FT2_BITDEPTH_32));
    ft2scope_set_ft2cfg(&g_cfg);
    if (g_firstCommit || af != g_lastAudioFreq || audioBits != g_lastAudioFlags)
        ft2scope_apply_audio_settings();
    g_lastAudioFreq = af;
    g_lastAudioFlags = audioBits;
    g_firstCommit = false;
}

NativeUI::WindowSpec buildSettingsSpec()
{
    g_binds.clear();
    g_nextId = SETTINGS_BASE;
    g_firstCommit = true;
    ft2scope_get_ft2cfg(&g_cfg);
    g_lastAudioFreq = g_cfg.audioFreq;
    g_lastAudioFlags = (uint8_t)(g_cfg.specialFlags &
        (FT2_BUFFSIZE_512 | FT2_BUFFSIZE_1024 | FT2_BUFFSIZE_2048 |
         FT2_BITDEPTH_16 | FT2_BITDEPTH_32));

    NativeUI::WindowSpec spec;
    spec.title = "Settings";
    spec.width = 760;
    spec.height = 620;
    spec.hasCanvas = false;
    spec.hasMenu = false;
    spec.hasToolbar = false;
    spec.hasStatus = true;
    spec.hasBottomButtons = true;
    spec.scrollablePanels = true;

    auto addGroup = [](NativeUI::PanelSpec &p, const char *label) {
        auto c = makeCtrl(label, NativeUI::CtrlKind::Group, 0);
        p.controls.push_back(c);
    };
    auto addCheck = [](NativeUI::PanelSpec &p, const char *label, size_t off) {
        int id = allocId();
        auto c = makeCtrl(label, NativeUI::CtrlKind::Check, id);
        c.value = *field8(off) ? 1 : 0;
        p.controls.push_back(c);
        bind({ id, Bind::U8, off });
        return id;
    };
    auto addFlag = [](NativeUI::PanelSpec &p, const char *label, size_t off,
                      uint32_t mask, bool inverted = false) {
        int id = allocId();
        auto c = makeCtrl(label, NativeUI::CtrlKind::Check, id);
        c.value = ((*field8(off) & mask) != 0) ^ inverted;
        p.controls.push_back(c);
        bind({ id, inverted ? Bind::FLAG_CLEAR : Bind::FLAG_SET, off, mask });
        return id;
    };
    auto addFlagGroup = [](NativeUI::PanelSpec &p, const char *label, size_t off,
                           uint32_t mask, uint32_t groupMask, bool inverted = false) {
        int id = allocId();
        auto c = makeCtrl(label, NativeUI::CtrlKind::Radio, id);
        c.group = (int)off;
        c.value = ((*field8(off) & mask) != 0) ^ inverted;
        p.controls.push_back(c);
        bind({ id, Bind::FLAG_GROUP, off, mask, groupMask });
        return id;
    };
    auto addI16 = [](NativeUI::PanelSpec &p, const char *label, size_t off, int lo, int hi) {
        int id = allocId();
        auto c = makeCtrl(label, NativeUI::CtrlKind::Slider, id);
        c.min = lo; c.max = hi;
        c.value = *(int16_t *)((char *)&g_cfg + off);
        p.controls.push_back(c);
        bind({ id, Bind::I16, off });
        return id;
    };
    auto addCombo = [](NativeUI::PanelSpec &p, const char *label, size_t off,
                       std::vector<std::string> items, int val, Bind::Kind kind = Bind::U16) {
        int id = allocId();
        auto c = makeCtrl(label, NativeUI::CtrlKind::Combo, id);
        c.items = items;
        c.value = val;
        p.controls.push_back(c);
        bind({ id, kind, off });
        return id;
    };
    auto addRadioValue = [](NativeUI::PanelSpec &p, const char *label, size_t off,
                            int group, int fixedValue, int currentValue) {
        int id = allocId();
        auto c = makeCtrl(label, NativeUI::CtrlKind::Radio, id);
        c.group = group;
        c.value = (currentValue == fixedValue) ? 1 : 0;
        p.controls.push_back(c);
        bind({ id, Bind::RADIO_U32, off, 0, 0, fixedValue });
        return id;
    };

    /* ---------------- Scope tab ---------------- */
    {
        NativeUI::PanelSpec p; p.title = "Scope";
        auto addScopeBool = [&](const char *label, size_t off) {
            int id = allocId();
            auto c = makeCtrl(label, NativeUI::CtrlKind::Check, id);
            p.controls.push_back(c);
            bind({ id, Bind::SCOPE_BOOL, off });
        };
        auto addScopeSlider = [&](const char *label, int lo, int hi, Bind::Kind kind, size_t off) {
            int id = allocId();
            auto c = makeCtrl(label, NativeUI::CtrlKind::Slider, id);
            c.min = lo; c.max = hi;
            p.controls.push_back(c);
            bind({ id, kind, off });
        };
        addGroup(p, "Waveform");
        addScopeBool("Center waveform (phase-lock)", offsetof(FT2Scope::ScopeConfig, center));
        addScopeBool("Force zero-crossing", offsetof(FT2Scope::ScopeConfig, forceZero));
        {
            int id = allocId();
            auto c = makeCtrl("Stabilization algorithm", NativeUI::CtrlKind::Combo, id);
            c.items = {"Phase Lock", "Corrscope Correlation", "Cycle Fold"};
            p.controls.push_back(c);
            bind({ id, Bind::SCOPE_ALGO });
        }
        addScopeSlider("Sensitivity (x10)", 10, 80, Bind::SCOPE_FLOAT10, offsetof(FT2Scope::ScopeConfig, sensitivity));
        addScopeSlider("Time span (ms)", 2, 600, Bind::SCOPE_FLOAT_INT, offsetof(FT2Scope::ScopeConfig, timeRangeMs));
        addScopeSlider("Wave precision", 1, 8, Bind::SCOPE_INT, offsetof(FT2Scope::ScopeConfig, precision));
        addScopeSlider("Rotation (deg)", -60, 60, Bind::SCOPE_FLOAT_INT, offsetof(FT2Scope::ScopeConfig, rotationDeg));
        addScopeSlider("Decay (%)", 0, 95, Bind::SCOPE_FLOAT100, offsetof(FT2Scope::ScopeConfig, decay));
        {
            int id = allocId();
            auto c = makeCtrl("Color scheme", NativeUI::CtrlKind::Combo, id);
            c.items = {"B/W", "Windows", "Neon", "Phosphor green", "Heat", "Custom",
                       "Light mode", "Dark mode"};
            p.controls.push_back(c);
            bind({ id, Bind::SCOPE_PAL });
        }
        {
            int id = allocId();
            auto c = makeCtrl("Custom color (click for color picker)", NativeUI::CtrlKind::Color, id);
            c.rgb[0] = 1.0f; c.rgb[1] = 1.0f; c.rgb[2] = 1.0f;
            p.controls.push_back(c);
            bind({ id, Bind::ACTION, 0, 0, 0, 1 });
        }
        {
            int id = allocId();
            auto c = makeCtrl("Target FPS", NativeUI::CtrlKind::Combo, id);
            c.items = {"30", "60", "120", "240"};
            p.controls.push_back(c);
            bind({ id, Bind::SCOPE_FPS });
        }
        {
            int id = allocId();
            auto c = makeCtrl("Render backend", NativeUI::CtrlKind::Combo, id);
            c.items = {"CPU (software)", "GPU (accelerated)"};
            p.controls.push_back(c);
            bind({ id, Bind::SCOPE_BACKEND });
        }
        {
            auto c = makeCtrl("Graphics API", NativeUI::CtrlKind::Combo, GPU_API_COMBO);
            c.items = {"Auto (OpenGL / Vulkan)", "OpenGL", "Vulkan", "CPU (no GPU)"};
            if (s_settingsApp) c.value = s_settingsApp->graphicsApi;
            p.controls.push_back(c);
        }
        {
            auto c = makeCtrl("Graphics card (GPU)", NativeUI::CtrlKind::Combo, GPU_DEV_COMBO);
            c.items = getGpuDeviceLabels();
            if (c.items.empty()) c.items = { "Default GPU" };
            if (s_settingsApp) c.value = std::clamp(s_settingsApp->gpuDeviceIndex, 0, (int)c.items.size() - 1);
            p.controls.push_back(c);
        }
        {
            auto c = makeCtrl("GPU compute pre-analysis", NativeUI::CtrlKind::Check, GPU_COMPUTE_CHK);
            c.value = s_settingsApp ? (s_settingsApp->gpuCompute ? 1 : 0) : 1;
            p.controls.push_back(c);
        }
        {
            auto c = makeCtrl("Active GPU: initializing", NativeUI::CtrlKind::Label, GPU_INFO_LABEL);
            if (s_settingsApp && !s_settingsApp->gpuStatusText.empty()) c.label = s_settingsApp->gpuStatusText;
            p.controls.push_back(c);
        }
        addGroup(p, "Scope channels (uncheck = mute track)");
        for (int ch = 0; ch < FT2Scope::kMaxChannels; ch++) {
            char lbl[32]; snprintf(lbl, sizeof(lbl), "Channel %02d", ch + 1);
            int id = allocId();
            auto c = makeCtrl(lbl, NativeUI::CtrlKind::Check, id);
            p.controls.push_back(c);
            bind({ id, Bind::SCOPE_CH, 0, 0, 0, ch });
        }
        {
            int id = allocId();
            auto c = makeCtrl("Enable all", NativeUI::CtrlKind::Button, id);
            p.controls.push_back(c); bind({ id, Bind::ACTION, 0, 0, 0, 2 });
            id = allocId();
            c = makeCtrl("Disable all", NativeUI::CtrlKind::Button, id);
            p.controls.push_back(c); bind({ id, Bind::ACTION, 0, 0, 0, 3 });
            id = allocId();
            c = makeCtrl("Re-trigger phase", NativeUI::CtrlKind::Button, id);
            p.controls.push_back(c); bind({ id, Bind::ACTION, 0, 0, 0, 4 });
            id = allocId();
            c = makeCtrl("Restore scope defaults", NativeUI::CtrlKind::Button, id);
            p.controls.push_back(c); bind({ id, Bind::ACTION, 0, 0, 0, 5 });
        }
        spec.panels.push_back(p);
    }

    /* ---------------- Audio tab ---------------- */
    {
        NativeUI::PanelSpec p; p.title = "Audio";
        addGroup(p, "Audio output rate");
        const uint32_t freqs[3] = {44100, 48000, 96000};
        const char *flbl[3] = {"44100 Hz", "48000 Hz", "96000 Hz"};
        for (int k = 0; k < 3; k++)
            addRadioValue(p, flbl[k], offsetof(FT2ScopeCfg, audioFreq), 10,
                          (int)freqs[k], (int)g_cfg.audioFreq);

        addGroup(p, "Latency");
        const uint8_t lmask[3] = {FT2_BUFFSIZE_512, FT2_BUFFSIZE_1024, FT2_BUFFSIZE_2048};
        const char *ll[3] = {"Smaller", "Medium", "Bigger"};
        for (int k = 0; k < 3; k++)
            addFlagGroup(p, ll[k], offsetof(FT2ScopeCfg, specialFlags),
                         lmask[k], FT2_BUFFSIZE_512 | FT2_BUFFSIZE_1024 | FT2_BUFFSIZE_2048);

        addGroup(p, "Audio bit depth");
        addFlagGroup(p, "16-bit", offsetof(FT2ScopeCfg, specialFlags),
                     FT2_BITDEPTH_16, FT2_BITDEPTH_16 | FT2_BITDEPTH_32);
        addFlagGroup(p, "32-bit float", offsetof(FT2ScopeCfg, specialFlags),
                     FT2_BITDEPTH_32, FT2_BITDEPTH_16 | FT2_BITDEPTH_32);

        addGroup(p, "Sound quality");
        addCombo(p, "Interpolation", offsetof(FT2ScopeCfg, interpolation),
            {"No interpolation", "Sinc 8-point", "Linear (FT2)", "Sinc 16-point",
             "Cubic spline", "Quadratic spline"}, g_cfg.interpolation, Bind::U8);
        addFlag(p, "Volume ramping", offsetof(FT2ScopeCfg, specialFlags), FT2_NO_VOLRAMP_FLAG, true);
        addFlag(p, "More precise BPM", offsetof(FT2ScopeCfg, specialFlags2), FT2_PRECISE_BPM);
        addI16(p, "Amplification (x)", offsetof(FT2ScopeCfg, boostLevel), 1, 32);
        addI16(p, "Master volume", offsetof(FT2ScopeCfg, masterVol), 0, 256);
        {
            int id = allocId();
            auto c = makeCtrl("Frequency slides", NativeUI::CtrlKind::Combo, id);
            c.items = {"Amiga", "Linear (default)"};
            c.value = ft2scope_get_linear_periods() ? 1 : 0;
            p.controls.push_back(c);
            bind({ id, Bind::ACTION, 0, 0, 0, 6 });
        }
        spec.panels.push_back(p);
    }

    /* ---------------- Pattern tab ---------------- */
    {
        NativeUI::PanelSpec p; p.title = "Pattern";
        addGroup(p, "Pattern layout");
        addCheck(p, "Pattern stretch", offsetof(FT2ScopeCfg, ptnStretch));
        addCheck(p, "Hex line numbers", offsetof(FT2ScopeCfg, ptnHex));
        addCheck(p, "Show zeroes", offsetof(FT2ScopeCfg, ptnInstrZero));
        addCheck(p, "Line number colors", offsetof(FT2ScopeCfg, ptnLineLight));
        addCheck(p, "Channel numbering", offsetof(FT2ScopeCfg, ptnChnNumbers));
        addCheck(p, "Show volume column", offsetof(FT2ScopeCfg, ptnShowVolColumn));
        addI16(p, "Line color step", offsetof(FT2ScopeCfg, ptnLineLightStep), 1, 64);
        addCombo(p, "Maximum visible channels", offsetof(FT2ScopeCfg, ptnMaxChannels),
                 {"4", "6", "8", "12"}, g_cfg.ptnMaxChannels, Bind::I16);
        {
            int id = allocId();
            auto c = makeCtrl("Scopes", NativeUI::CtrlKind::Combo, id);
            c.items = {"FT2", "Lined"};
            c.value = (g_cfg.specialFlags & FT2_LINED_SCOPES) ? 1 : 0;
            p.controls.push_back(c);
            bind({ id, Bind::ACTION, 0, 0, 0, 7 });
        }

        addGroup(p, "Colors");
        addCombo(p, "Palette preset", offsetof(FT2ScopeCfg, cfg_StdPalNum),
                 {"Arctic", "Aurora Borealis", "Blues", "Gold", "Heavy Metal", "Jungle",
                  "LiTHe dark", "Rose", "Dark mode", "Violent", "Why colors?", "User defined"},
                 g_cfg.cfg_StdPalNum, Bind::I16);
        static const char *palNames[6] = {"Pattern text", "Block mark", "Text on block",
                                          "Mouse", "Desktop", "Buttons"};
        for (int i = 0; i < 6; i++) {
            int id = allocId();
            auto c = makeCtrl(palNames[i], NativeUI::CtrlKind::Color, id);
            c.rgb[0] = g_cfg.userPal[i].r / 63.0f;
            c.rgb[1] = g_cfg.userPal[i].g / 63.0f;
            c.rgb[2] = g_cfg.userPal[i].b / 63.0f;
            p.controls.push_back(c);
            bind({ id, Bind::USERPAL, 0, 0, 0, i });
        }

        addGroup(p, "Configuration / playback");
        addCheck(p, "Auto save configuration", offsetof(FT2ScopeCfg, cfg_AutoSave));
        addCheck(p, "Kill voices at music stop", offsetof(FT2ScopeCfg, killNotesOnStopPlay));

        addGroup(p, "Command / volume macros (hex, Alt+1..0)");
        for (int i = 0; i < 10; i++) {
            char lbl[32];
            snprintf(lbl, sizeof(lbl), "Command %d", i + 1);
            int id = allocId();
            auto c = makeCtrl(lbl, NativeUI::CtrlKind::Entry, id);
            char buf[16]; snprintf(buf, sizeof(buf), "%04X", g_cfg.comMacro[i]);
            c.text = buf; c.widthChars = 8;
            p.controls.push_back(c);
            bind({ id, Bind::MACRO_COM, 0, 0, 0, i });

            snprintf(lbl, sizeof(lbl), "Volume %d", i + 1);
            id = allocId();
            c = makeCtrl(lbl, NativeUI::CtrlKind::Entry, id);
            snprintf(buf, sizeof(buf), "%02X", g_cfg.volMacro[i]);
            c.text = buf; c.widthChars = 8;
            p.controls.push_back(c);
            bind({ id, Bind::MACRO_VOL, 0, 0, 0, i });
        }
        spec.panels.push_back(p);
    }

    spec.buttons.push_back(makeCtrl("Save config", NativeUI::CtrlKind::Button, SETTINGS_SAVE));
    spec.buttons.push_back(makeCtrl("Reload config", NativeUI::CtrlKind::Button, SETTINGS_RELOAD));
    spec.buttons.push_back(makeCtrl("Reset defaults", NativeUI::CtrlKind::Button, SETTINGS_RESET));
    return spec;
}

void applySettingChange(AppState &g, int id, int value, const char *text)
{
    for (const auto &b : g_binds) {
        if (b.id != id) continue;
        switch (b.kind) {
            case Bind::U8:
                *field8(b.offset) = (uint8_t)(b.mask ? b.mask : value);
                commitCfg();
                return;
            case Bind::RADIO_U32:
                *(uint32_t *)((char *)&g_cfg + b.offset) = (uint32_t)b.param;
                commitCfg();
                return;
            case Bind::I16:
                *(int16_t *)((char *)&g_cfg + b.offset) = (int16_t)value;
                commitCfg();
                return;
            case Bind::U16:
                *(uint16_t *)((char *)&g_cfg + b.offset) = (uint16_t)value;
                commitCfg();
                return;
            case Bind::U32:
                *(uint32_t *)((char *)&g_cfg + b.offset) = (uint32_t)value;
                commitCfg();
                return;
            case Bind::FLAG_SET:
                if (value) *field8(b.offset) |= (uint8_t)b.mask;
                else       *field8(b.offset) &= (uint8_t)~b.mask;
                commitCfg();
                return;
            case Bind::FLAG_CLEAR:
                if (value) *field8(b.offset) &= (uint8_t)~b.mask;
                else       *field8(b.offset) |= (uint8_t)b.mask;
                commitCfg();
                return;
            case Bind::FLAG_GROUP:
                *field8(b.offset) = (uint8_t)((*field8(b.offset) & ~b.groupMask) |
                                              (value ? b.mask : 0));
                commitCfg();
                return;
            case Bind::MACRO_COM:
                if (text) g_cfg.comMacro[b.param] = (uint16_t)strtol(text, nullptr, 16);
                commitCfg(); return;
            case Bind::MACRO_VOL:
                if (text) g_cfg.volMacro[b.param] = (uint16_t)strtol(text, nullptr, 16);
                commitCfg(); return;
            case Bind::USERPAL: {
                /* value = 0x00RRGGBB from the native color picker; FT2 userPal
                   channels are 6-bit 0..63. */
                FT2ScopePal16 *c = &g_cfg.userPal[b.param];
                c->r = (uint8_t)(((value >> 16) & 255) >> 2);
                c->g = (uint8_t)(((value >> 8) & 255) >> 2);
                c->b = (uint8_t)((value & 255) >> 2);
                commitCfg();
                return;
            }
            case Bind::SCOPE_BOOL:
                *(bool *)((char *)&g.scopeConfig + b.offset) = (value != 0);
                g.scopeView.setConfig(g.scopeConfig);
                return;
            case Bind::SCOPE_INT:
                *(int *)((char *)&g.scopeConfig + b.offset) = value;
                g.scopeView.setConfig(g.scopeConfig);
                return;
            case Bind::SCOPE_FLOAT_INT:
                *(float *)((char *)&g.scopeConfig + b.offset) = (float)value;
                g.scopeView.setConfig(g.scopeConfig);
                return;
            case Bind::SCOPE_FLOAT10:
                *(float *)((char *)&g.scopeConfig + b.offset) = value / 10.0f;
                g.scopeView.setConfig(g.scopeConfig);
                return;
            case Bind::SCOPE_FLOAT100:
                *(float *)((char *)&g.scopeConfig + b.offset) = value / 100.0f;
                g.scopeView.setConfig(g.scopeConfig);
                return;
            case Bind::SCOPE_PAL:
                g.scopeConfig.palette = std::clamp(value, 0, FT2Scope::PALETTE_COUNT - 1);
                g.scopeView.setConfig(g.scopeConfig);
                /* Light/Dark mode presets also switch the native UI theme. */
                if (g.scopeConfig.palette == FT2Scope::PALETTE_LIGHT)
                    NativeUI::setTheme(0);
                else if (g.scopeConfig.palette == FT2Scope::PALETTE_DARK)
                    NativeUI::setTheme(1);
                return;
            case Bind::SCOPE_ALGO:
                g.scopeConfig.triggerAlgo = value;
                g.scopeView.retrigger();
                g.scopeView.setConfig(g.scopeConfig);
                AppLog::add("scope", "INFO", "trigger algorithm = %d", value);
                return;
            case Bind::SCOPE_FPS: {
                static const int vals[4] = {30, 60, 120, 240};
                g.targetFps = vals[std::clamp(value, 0, 3)];
                g.scopeView.setTargetFps(g.targetFps);
                return;
            }
            case Bind::SCOPE_BACKEND:
                g.renderBackend = std::clamp(value, 0, 1);
                rebuildRenderers(g);
                return;
            case Bind::SCOPE_CH:
                applyScopeChannel(b.param, value != 0);
                return;
            case Bind::ACTION:
                switch (b.param) {
                    case 1: {
                        /* value = 0x00RRGGBB from the native color picker. */
                        float *a = &g.scopeConfig.accent[0];
                        if (value >= 0) {
                            a[0] = ((value >> 16) & 255) / 255.0f;
                            a[1] = ((value >> 8) & 255) / 255.0f;
                            a[2] = (value & 255) / 255.0f;
                        }
                        g.scopeConfig.palette = FT2Scope::PALETTE_CUSTOM;
                        g.scopeView.setConfig(g.scopeConfig);
                        break;
                    }
                    case 2: for (int c = 0; c < FT2Scope::kMaxChannels; c++) applyScopeChannel(c, true); break;
                    case 3: for (int c = 0; c < FT2Scope::kMaxChannels; c++) applyScopeChannel(c, false); break;
                    case 4: g.scopeView.retrigger(); break;
                    case 5: { FT2Scope::ScopeConfig def; g.scopeConfig = def;
                              g.scopeView.setConfig(g.scopeConfig); break; }
                    case 6: ft2scope_set_linear_periods(value != 0); break;
                    case 7:
                        if (value) g_cfg.specialFlags |= FT2_LINED_SCOPES;
                        else       g_cfg.specialFlags &= ~FT2_LINED_SCOPES;
                        g.scopeConfig.linedScopes = (g_cfg.specialFlags & FT2_LINED_SCOPES) != 0;
                        g.scopeView.setConfig(g.scopeConfig);
                        commitCfg(); break;
                }
                return;
        }
        return;
    }
    (void)text;
}

void syncSettingsControls(AppState &g)
{
    if (!g.settingsWin) return;
    ft2scope_get_ft2cfg(&g_cfg);
    g.scopeConfig.linedScopes = (g_cfg.specialFlags & FT2_LINED_SCOPES) != 0;
    g.scopeView.setConfig(g.scopeConfig);
    char buf[256];
    for (const auto &b : g_binds) {
        int v = 0;
        const char *txt = nullptr;
        switch (b.kind) {
            case Bind::U8:
                v = b.mask ? b.mask : *field8(b.offset); break;
            case Bind::RADIO_U32:
                v = (*(uint32_t *)((char *)&g_cfg + b.offset) == (uint32_t)b.param) ? 1 : 0; break;
            case Bind::I16: v = *(int16_t *)((char *)&g_cfg + b.offset); break;
            case Bind::U16: v = *(uint16_t *)((char *)&g_cfg + b.offset); break;
            case Bind::U32: v = (int)*(uint32_t *)((char *)&g_cfg + b.offset); break;
            case Bind::FLAG_SET: v = (*field8(b.offset) & b.mask) ? 1 : 0; break;
            case Bind::FLAG_CLEAR: v = (*field8(b.offset) & b.mask) ? 0 : 1; break;
            case Bind::FLAG_GROUP: v = (*field8(b.offset) & b.mask) ? 1 : 0; break;
            case Bind::MACRO_COM:
                snprintf(buf, sizeof(buf), "%04X", g_cfg.comMacro[b.param]); txt = buf; break;
            case Bind::MACRO_VOL:
                snprintf(buf, sizeof(buf), "%02X", g_cfg.volMacro[b.param]); txt = buf; break;
            case Bind::USERPAL:
                v = (g_cfg.userPal[b.param].r << 16) |
                    (g_cfg.userPal[b.param].g << 8) |
                     g_cfg.userPal[b.param].b;
                v = ((v & 0x3F) << 2) | ((v & 0x3F00) << 2) | ((v & 0x3F0000) << 2);
                break;
            case Bind::SCOPE_BOOL: v = *(bool *)((char *)&g.scopeConfig + b.offset) ? 1 : 0; break;
            case Bind::SCOPE_INT: v = *(int *)((char *)&g.scopeConfig + b.offset); break;
            case Bind::SCOPE_FLOAT_INT: v = (int)std::lround(*(float *)((char *)&g.scopeConfig + b.offset)); break;
            case Bind::SCOPE_FLOAT10: v = (int)(*(float *)((char *)&g.scopeConfig + b.offset) * 10); break;
            case Bind::SCOPE_FLOAT100: v = (int)(*(float *)((char *)&g.scopeConfig + b.offset) * 100); break;
            case Bind::SCOPE_PAL: v = g.scopeConfig.palette; break;
            case Bind::SCOPE_ALGO: v = g.scopeConfig.triggerAlgo; break;
            case Bind::SCOPE_FPS:
                v = (g.targetFps <= 30) ? 0 : (g.targetFps <= 60 ? 1 : (g.targetFps <= 120 ? 2 : 3));
                break;
            case Bind::SCOPE_BACKEND: v = g.renderBackend; break;
            case Bind::SCOPE_CH: v = g.scopeEnabled[b.param] ? 1 : 0; break;
            case Bind::ACTION:
                if (b.param == 1) {
                    v = ((int)std::clamp(g.scopeConfig.accent[0], 0.0f, 1.0f) * 255) << 16 |
                        ((int)std::clamp(g.scopeConfig.accent[1], 0.0f, 1.0f) * 255) << 8 |
                        ((int)std::clamp(g.scopeConfig.accent[2], 0.0f, 1.0f) * 255);
                }
                else if (b.param == 6) v = ft2scope_get_linear_periods() ? 1 : 0;
                else if (b.param == 7) v = (g_cfg.specialFlags & FT2_LINED_SCOPES) ? 1 : 0;
                break;
        }
        g.settingsWin->setControl(b.id, v, txt);
    }
    snprintf(buf, sizeof(buf), "Config: %s", ft2scope_config_path());
    g.settingsWin->setStatus(buf);
    g.settingsWin->setControl(GPU_API_COMBO, g.graphicsApi, nullptr);
    g.settingsWin->setControl(GPU_DEV_COMBO, std::max(0, g.gpuDeviceIndex), nullptr);
    g.settingsWin->setControl(GPU_COMPUTE_CHK, g.gpuCompute ? 1 : 0, nullptr);
    g.settingsWin->setControl(GPU_INFO_LABEL, 0, g.gpuStatusText.c_str());
}

/* ------------------------------------------------------------------------ */
/* Front-end preferences persistence                                         */
/* FT2.CFG stores the ft2-clone engine config (managed by ft2-clone using     */
/* wide-char paths). All native front-end state lives in FT2Scope.ini, a      */
/* human-readable UTF-8 key=value file next to the executable.               */
/* On Windows every file operation uses wide-character paths derived from    */
/* GetModuleFileNameW so non-ASCII install directories work reliably.        */
/* ------------------------------------------------------------------------ */
using IniMap = std::map<std::string, std::string>;
constexpr int kPrefsVersion = 2;

/* Directory containing the running executable, encoded as UTF-8. */
static std::string prefsDir()
{
#ifdef _WIN32
    wchar_t exe[4096];
    DWORD n = GetModuleFileNameW(nullptr, exe, (DWORD)(sizeof(exe) / sizeof(exe[0])));
    if (n == 0 || n >= sizeof(exe) / sizeof(exe[0])) return ".";
    wchar_t *slash = wcsrchr(exe, L'\\');
    if (slash) *slash = 0;
    int len = WideCharToMultiByte(CP_UTF8, 0, exe, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 0) return ".";
    std::string dir((size_t)len, 0);
    WideCharToMultiByte(CP_UTF8, 0, exe, -1, &dir[0], len, nullptr, nullptr);
    dir.resize((size_t)(len - 1));
    return dir;
#else
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return ".";
    buf[n] = 0;
    char *slash = strrchr(buf, '/');
    if (slash) *slash = 0;
    return std::string(buf);
#endif
}

static std::wstring widePath(const std::string &utf8)
{
#ifdef _WIN32
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    if (n <= 0) return L"";
    std::wstring w((size_t)n, 0);
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, &w[0], n);
    w.resize((size_t)(n - 1));
    return w;
#else
    (void)utf8;
    return L"";
#endif
}

/* Open a file relative to the executable directory, using wide paths on Win32. */
static FILE *openPrefsFile(const char *leaf, const char *modeAscii)
{
    std::string full = prefsDir() + "/" + leaf;
#ifdef _WIN32
    std::wstring wm = widePath(std::string(modeAscii));
    return _wfopen(widePath(full).c_str(), wm.c_str());
#else
    return std::fopen(full.c_str(), modeAscii);
#endif
}

static IniMap readPrefs()
{
    IniMap m;
    FILE *f = openPrefsFile("FT2Scope.ini", "rb");
    if (!f) return m;
    char line[1024];
    while (fgets(line, sizeof(line), f)) {
        char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        if (*s == '#' || *s == ';' || *s == '\n' || *s == '\r' || *s == 0) continue;
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = 0;
        std::string k(s), v(eq + 1);
        auto trim = [](std::string &t) {
            while (!t.empty() && (t.back() == ' ' || t.back() == '\t' ||
                                  t.back() == '\r' || t.back() == '\n')) t.pop_back();
        };
        trim(k); trim(v);
        if (!k.empty()) m[k] = v;
    }
    std::fclose(f);
    return m;
}

static bool writePrefs(const IniMap &m)
{
    FILE *f = openPrefsFile("FT2Scope.ini.tmp", "wb");
    if (!f) return false;
    std::fprintf(f, "# FT2Scope front-end preferences (UTF-8)\n"
                    "# Written automatically on setting changes; edit while closed.\n");
    for (const auto &kv : m)
        std::fprintf(f, "%s=%s\n", kv.first.c_str(), kv.second.c_str());
    std::fclose(f);
    std::string dst = prefsDir() + "/FT2Scope.ini";
    std::string tmp = prefsDir() + "/FT2Scope.ini.tmp";
#ifdef _WIN32
    return MoveFileExW(widePath(tmp).c_str(), widePath(dst).c_str(),
                       MOVEFILE_REPLACE_EXISTING) != 0;
#else
    return std::rename(tmp.c_str(), dst.c_str()) == 0;
#endif
}

static int gi(const IniMap &m, const char *k, int def)
{
    auto it = m.find(k);
    return it == m.end() ? def : (int)std::strtol(it->second.c_str(), nullptr, 10);
}
static float gf(const IniMap &m, const char *k, float def)
{
    auto it = m.find(k);
    return it == m.end() ? def : (float)std::strtod(it->second.c_str(), nullptr);
}
static bool gb(const IniMap &m, const char *k, bool def)
{
    return gi(m, k, def ? 1 : 0) != 0;
}
static std::string boolCsv(const bool *a, int n)
{
    std::string s;
    for (int i = 0; i < n; i++) { if (i) s += ','; s += a[i] ? '1' : '0'; }
    return s;
}
static void parseBoolCsv(const std::string &s, bool *a, int n)
{
    size_t pos = 0;
    for (int i = 0; i < n; i++) {
        size_t comma = s.find(',', pos);
        std::string tok = s.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
        a[i] = (tok == "1" || tok == "true");
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
}

void loadUiPrefs(AppState &g)
{
    IniMap m = readPrefs();
    if (m.empty() || gi(m, "version", 0) != kPrefsVersion) return;
    FT2Scope::ScopeConfig sc = g.scopeConfig;
    sc.center        = gb(m, "scope.center", sc.center);
    sc.forceZero     = gb(m, "scope.forceZero", sc.forceZero);
    sc.sensitivity   = gf(m, "scope.sensitivity", sc.sensitivity);
    sc.timeRangeMs   = gf(m, "scope.timeRangeMs", sc.timeRangeMs);
    sc.precision     = std::clamp(gi(m, "scope.precision", sc.precision), 1, 8);
    sc.timeZoom      = std::clamp(gi(m, "scope.timeZoom", sc.timeZoom), 1, 16);
    sc.sampleRate    = std::clamp(gi(m, "scope.sampleRate", sc.sampleRate), 8000, 192000);
    sc.rotationDeg   = gf(m, "scope.rotationDeg", sc.rotationDeg);
    sc.decay         = std::clamp(gf(m, "scope.decay", sc.decay), 0.0f, 0.95f);
    sc.palette       = std::clamp(gi(m, "scope.palette", sc.palette), 0, FT2Scope::PALETTE_COUNT - 1);
    sc.accent[0]     = gf(m, "scope.accent0", sc.accent[0]);
    sc.accent[1]     = gf(m, "scope.accent1", sc.accent[1]);
    sc.accent[2]     = gf(m, "scope.accent2", sc.accent[2]);
    sc.triggerAlgo   = std::clamp(gi(m, "scope.triggerAlgo", sc.triggerAlgo), 0, FT2Scope::TRIGGER_ALGO_COUNT - 1);
    sc.linedScopes   = gb(m, "scope.linedScopes", sc.linedScopes);
    sc.ft2Layout     = gb(m, "scope.ft2Layout", sc.ft2Layout);
    sc.ft2FitWidth   = gb(m, "scope.ft2FitWidth", sc.ft2FitWidth);
    g.scopeConfig = sc;

    g.targetFps      = std::clamp(gi(m, "targetFps", g.targetFps), 30, 480);
    g.renderBackend  = std::clamp(gi(m, "renderBackend", g.renderBackend), 0, 1);
    g.graphicsApi    = std::clamp(gi(m, "gpu.api", g.graphicsApi), 0, 3);
    g.gpuDeviceIndex = std::max(0, gi(m, "gpu.device", g.gpuDeviceIndex));
    g.gpuCompute     = gb(m, "gpu.compute", g.gpuCompute);
    g.interpIndex    = std::clamp(gi(m, "interpIndex", g.interpIndex), 0, 5);
    g.logMaxLines    = std::clamp(gi(m, "logMaxLines", g.logMaxLines), 100, 10000);
    g.logLevelMask   = gi(m, "logLevelMask", g.logLevelMask);
    g.logTagFilter   = std::clamp(gi(m, "logTagFilter", g.logTagFilter), 0, 7);
    g.logFollow      = gb(m, "logFollow", g.logFollow);

    auto it = m.find("scopeEnabled");
    if (it != m.end()) {
        bool en[FT2Scope::kMaxChannels] = {};
        parseBoolCsv(it->second, en, FT2Scope::kMaxChannels);
        for (int ch = 0; ch < FT2Scope::kMaxChannels; ch++) g.scopeEnabled[ch] = en[ch];
    }
    for (int ch = 0; ch < FT2Scope::kMaxChannels; ch++) {
        g.scopeConfig.muted[ch] = !g.scopeEnabled[ch];
        if (ft2scope_get_channel_mute(ch) == g.scopeEnabled[ch])
            ft2scope_set_channel_mute(ch, !g.scopeEnabled[ch]);
    }
    /* Push restored config into the scope view immediately. */
    g.scopeView.setConfig(g.scopeConfig);
    g.scopeView.setTargetFps(g.targetFps);
    AppLog::add("ui", "INFO", "preferences loaded from FT2Scope.ini");
}

void saveUiPrefs(const AppState &g)
{
    IniMap m;
    char buf[64];
    auto put = [&](const char *k, int v) { snprintf(buf, sizeof(buf), "%d", v); m[k] = buf; };
    auto putf = [&](const char *k, float v) { snprintf(buf, sizeof(buf), "%.6f", v); m[k] = buf; };
    put("version", kPrefsVersion);
    put("targetFps", g.targetFps);
    put("renderBackend", g.renderBackend);
    put("gpu.api", g.graphicsApi);
    put("gpu.device", g.gpuDeviceIndex);
    put("gpu.compute", g.gpuCompute ? 1 : 0);
    put("interpIndex", g.interpIndex);
    put("logMaxLines", g.logMaxLines);
    put("logLevelMask", g.logLevelMask);
    put("logTagFilter", g.logTagFilter);
    put("logFollow", g.logFollow ? 1 : 0);
    const FT2Scope::ScopeConfig &sc = g.scopeConfig;
    put("scope.center", sc.center ? 1 : 0);
    put("scope.forceZero", sc.forceZero ? 1 : 0);
    putf("scope.sensitivity", sc.sensitivity);
    putf("scope.timeRangeMs", sc.timeRangeMs);
    put("scope.precision", sc.precision);
    put("scope.timeZoom", sc.timeZoom);
    put("scope.sampleRate", sc.sampleRate);
    putf("scope.rotationDeg", sc.rotationDeg);
    putf("scope.decay", sc.decay);
    put("scope.palette", sc.palette);
    putf("scope.accent0", sc.accent[0]);
    putf("scope.accent1", sc.accent[1]);
    putf("scope.accent2", sc.accent[2]);
    put("scope.triggerAlgo", sc.triggerAlgo);
    put("scope.linedScopes", sc.linedScopes ? 1 : 0);
    put("scope.ft2Layout", sc.ft2Layout ? 1 : 0);
    put("scope.ft2FitWidth", sc.ft2FitWidth ? 1 : 0);
    m["scopeEnabled"] = boolCsv(g.scopeEnabled, FT2Scope::kMaxChannels);
    writePrefs(m);
    /* Also persist the engine config so FT2.CFG changes stick across restarts. */
    ft2scope_save_ft2cfg();
}

} // namespace FT2App
