/*
 * engine_glue.c - C bridge between the FT2Scope SDL2/ImGui front-end and the
 * ft2-clone replayer/mixer engine.  The audio path itself is 100% ft2-clone
 * code (see ft2-clone-src/src/mixer and src/ft2_audio.c); this file only
 * performs startup/shutdown and translates UI actions into engine calls.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdarg.h>
#include <limits.h>
#ifdef _WIN32
#include <direct.h>   /* _fullpath */
#endif

#include "ft2_header.h"
#include "ft2_config.h"
#include "ft2_video.h"
#include "ft2_gui.h"
#include "ft2_mouse.h"
#include "ft2_keyboard.h"
#include "ft2_audio.h"
#include "ft2_replayer.h"
#include "ft2_module_loader.h"
#include "ft2_diskop.h"
#include "ft2_structs.h"
#include "ft2_sysreqs.h"
#include "ft2_pattern_ed.h"
#include "ft2_module_saver.h"
#include "ft2_wav_renderer.h"
#include "ft2_audioselector.h"
#include "ft2_palette.h"
#include "ft2_tables.h"
#include "tracker_api.h"
#include "ft2_pattern_draw.h"
#include "ft2_sample_ed.h"
#include "applog_c.h"

#define ELOG(lvl, ...) ft2scope_log("engine", lvl, ##__VA_ARGS__)
#include "scopes/ft2_scopes.h"
#include "mixer/ft2_windowed_sinc.h"

/* ------------------------------------------------------------------------ */
/* Public C API used by main.cpp                                             */
/* ------------------------------------------------------------------------ */

extern void (*ft2scope_loaderMsgBoxOverride)(const char *, ...);
extern int16_t (*ft2scope_loaderSysReqOverride)(int16_t, const char *, const char *, void (*)(void));
bool ft2scope_load_music_sync(const char *filename);

static void printLoaderMsg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    ft2scope_logv("loader", "INFO", fmt, ap);
    va_end(ap);
}

static int16_t printLoaderSysReq(int16_t type, const char *headline,
                                  const char *text, void (*callback)(void))
{
    (void)type;
    (void)callback;
    ELOG("WARN", "[%s] %s", headline ? headline : "Note", text ? text : "");
    return 0;
}

static bool engineReady = false;

int ft2scope_init_engine(const char *modulePath)
{
    if (engineReady)
    {
        ELOG("INFO", "engine already initialized");
        return 0;
    }
    ELOG("INFO", "engine init: module=%s", modulePath ? modulePath : "(none)");

    /* ft2-clone's config loader changes the process working directory, so
       resolve a relative module path before any engine init happens. */
    char absModulePath[PATH_MAX + 1] = {0};
    if (modulePath != NULL && modulePath[0] != '\0')
    {
#ifdef _WIN32
        if (_fullpath(absModulePath, modulePath, PATH_MAX) == NULL)
            strncpy(absModulePath, modulePath, PATH_MAX);
#else
        if (realpath(modulePath, absModulePath) == NULL)
            strncpy(absModulePath, modulePath, PATH_MAX);
#endif
    }

    memset(&video, 0, sizeof (video));
    memset(&mouse, 0, sizeof (mouse));
    memset(&keyb, 0, sizeof (keyb));
    memset(&editor, 0, sizeof (editor));
    memset(&ui, 0, sizeof (ui));
    memset(&song, 0, sizeof (song));
    memset(&pattSync, 0, sizeof (pattSync));
    memset(&chSync, 0, sizeof (chSync));

    calcMiscReplayerVars();

    for (int32_t i = 0; i < MAX_CHANNELS; i++)
    {
        lastChInstr[i].instrNum = 255;
        lastChInstr[i].smpNum = 255;
    }

    audio.locked = true;
    audio.rescanAudioDevicesSupported = true;
    audio.linearPeriodsFlag = true;

    editor.programRunning = true;
    editor.moduleSaveMode = 0;
    editor.sampleSaveMode = 0;
    editor.editRowSkip = 1;
    editor.diskOpReadOnOpen = true;
    loadConfigOrSetDefaults();
    if (!setupWindowedSincTables()) { ELOG("ERROR", "setupWindowedSincTables failed"); return -1; }

    /* FT2 reference rate is 44.1 kHz; ft2-clone defaults to 48 kHz.  Use the
       reference rate so playback timing matches the original program. */
    config.audioFreq = 44100;
    config.specialFlags &= ~(BITDEPTH_32 | BUFFSIZE_512 | BUFFSIZE_2048);
    config.specialFlags |= (BITDEPTH_16 | BUFFSIZE_1024);
    if (!setupAudio(true)) { ELOG("ERROR", "setupAudio failed"); return -2; }
    ELOG("INFO", "audio opened: %d Hz, device=%d", (int)audio.freq, (int)audio.dev);
    rescanAudioDevices();
    if (!setupReplayer()) { ELOG("ERROR", "setupReplayer failed"); return -3; }

    /* The loader expects two filename buffers normally allocated by setupGUI().
       Allocate just those, without touching the DOS-style GUI state. */
    editor.tmpFilenameU = (UNICHAR *)malloc((PATH_MAX + 1) * sizeof (UNICHAR));
    editor.tmpInstrFilenameU = (UNICHAR *)malloc((PATH_MAX + 1) * sizeof (UNICHAR));
    if (editor.tmpFilenameU == NULL || editor.tmpInstrFilenameU == NULL)
        return -6;
    editor.tmpFilenameU[0] = 0;
    editor.tmpInstrFilenameU[0] = 0;

    if (!initScopes()) { ELOG("ERROR", "initScopes failed"); return -4; }

    if (!setupDiskOp()) { ELOG("ERROR", "setupDiskOp failed"); return -7; }

    pauseAudio();
    resumeAudio();

    audioSetInterpolationType(INTERPOLATION_LINEAR);
    audioSetVolRamp(true);
    setAudioAmp(config.boostLevel, config.masterVol, false);

    engineReady = true;
    ft2scope_loaderMsgBoxOverride = printLoaderMsg;
    ft2scope_loaderSysReqOverride = printLoaderSysReq;

    if (absModulePath[0] != '\0')
    {
        ELOG("INFO", "loading initial module: %s", absModulePath);
        if (!ft2scope_load_music_sync(absModulePath))
        {
            ELOG("ERROR", "initial module load failed: %s", absModulePath);
            return -5;
        }
        /* ft2-clone's loader auto-starts playback; leave the module stopped in
           edit mode so the user's explicit Play buttons control transport. */
        stopPlaying();
    }
    ELOG("INFO", "engine init complete");
    return 0;
}

void ft2scope_shutdown_engine(void)
{
    if (!engineReady)
        return;

    ELOG("INFO", "engine shutdown");
    if (config.cfg_AutoSave)
        saveConfig(false); /* persist FT2.CFG next to the executable */
    stopPlaying();
    stopVoices();
    closeAudio();
    closeReplayer();
    engineReady = false;
}

void ft2scope_play(void)
{
    ELOG("INFO", "play requested");
    if (!engineReady)
        return;
    lockMixerCallback();
    if (!songPlaying)
        startPlaying(PLAYMODE_SONG, 0);
    else if (musicPaused)
        resumeMusic();
    unlockMixerCallback();
}

void ft2scope_stop(void)
{
    ELOG("INFO", "stop requested");
    if (!engineReady)
        return;
    stopPlaying();
}

void ft2scope_pause(void)
{
    ELOG("INFO", "pause requested");
    if (!engineReady)
        return;
    if (musicPaused)
        resumeMusic();
    else
        pauseMusic();
}

void ft2scope_set_interpolation(uint8_t mode)
{
    if (!engineReady)
        return;
    if (mode >= NUM_INTERPOLATORS)
        mode = INTERPOLATION_DISABLED;
    audioSetInterpolationType(mode);
    ELOG("INFO", "interpolation set to %u", (unsigned)mode);
}

uint8_t ft2scope_get_interpolation(void)
{
    return audio.interpolationType;
}

void ft2scope_set_master_volume(int vol)
{
    if (vol < 0) vol = 0;
    if (vol > 256) vol = 256;
    config.masterVol = (int16_t)vol;
    setAudioAmp(config.boostLevel, config.masterVol, false);
    ELOG("INFO", "master volume set to %d", vol);
}

int ft2scope_get_master_volume(void)
{
    return config.masterVol;
}

/* FT2 audio config: Frequency slides = Amiga / Linear (default). */
void ft2scope_set_linear_periods(bool linear)
{
    setLinearPeriods(linear);
    ELOG("INFO", "frequency slides = %s", linear ? "Linear (default)" : "Amiga");
}

bool ft2scope_get_linear_periods(void)
{
    return audio.linearPeriodsFlag;
}

int ft2scope_get_num_channels(void)
{
    return song.numChannels;
}

int ft2scope_get_order_length(void)
{
    return song.songLength;
}

int ft2scope_get_current_order(void)
{
    return song.songPos;
}

int ft2scope_get_current_row(void)
{
    return song.row;
}

int ft2scope_get_bpm(void)
{
    return song.BPM;
}

int ft2scope_get_speed(void)
{
    return song.speed;
}

const char *ft2scope_get_song_name(void)
{
    return song.name;
}

int ft2scope_is_playing(void)
{
    return songPlaying ? 1 : 0;
}

/* Bitmask of piano keys (notes 0..95) currently sounding for instrument ins.
   Mirrors ft2-clone's drawPiano(): uses replayer sync data while playing and
   live channel state when jamming. */
uint64_t ft2scope_active_piano_keys(int ins)
{
    uint64_t mask = 0;
    if (!engineReady || ins <= 0) return 0;
    if (songPlaying && chSyncEntry != NULL)
    {
        syncedChannel_t *c = chSyncEntry->channels;
        for (int i = 0; i < song.numChannels && i < MAX_CHANNELS; i++, c++)
            if (c->instrNum == ins && c->pianoNoteNum <= 95)
                mask |= (uint64_t)1 << c->pianoNoteNum;
    }
    else
    {
        for (int i = 0; i < song.numChannels && i < MAX_CHANNELS; i++)
        {
            channel_t *c = &channel[i];
            if (c->instrNum == ins && !c->keyOff)
            {
                const int32_t note = getPianoKey(c->finalPeriod, c->finetune, c->relativeNote);
                if (note >= 0 && note <= 95) mask |= (uint64_t)1 << note;
            }
        }
    }
    return mask;
}

int ft2scope_is_paused(void)
{
    return musicPaused ? 1 : 0;
}

void ft2scope_set_channel_mute(int ch, bool mute)
{
    if (ch < 0 || ch >= MAX_CHANNELS)
        return;

    /* This is the same operation as FT2's setChannelMute() in
       scopes/ft2_scopes.c.  channel[ch].mute is the *instrument* mute flag and
       must NOT be touched here: the replayer overwrites it from the instrument
       on every note, and writing it was silently killing unrelated voices.
       Channel mute is editor.channelMuted[] -> channel[].channelOff, plus a
       hard volume/key-off so a voice already sounding stops immediately. */
    if (!audio.locked)
        lockAudio();

    editor.channelMuted[ch] = mute;
    channel_t *c = &channel[ch];
    c->channelOff = mute;
    if (c->channelOff)
    {
        c->efx = 0;
        c->efxData = 0;
        c->realVol = 0;
        c->outVol = 0;
        c->oldVol = 0;
        c->fFinalVol = 0.0f;
        c->outPan = 128;
        c->oldPan = 128;
        c->finalPan = 128;
        c->status = CS_UPDATE_VOL;
        c->keyOff = true;
    }

    if (audio.locked)
        unlockAudio();

    ELOG("INFO", "channel %d %s", ch + 1, mute ? "muted" : "unmuted");
}

bool ft2scope_get_channel_mute(int ch)
{
    if (ch < 0 || ch >= MAX_CHANNELS)
        return true;
    return editor.channelMuted[ch];
}

bool ft2scope_load_module(const char *path)
{
    if (!engineReady || path == NULL)
        return false;
    ELOG("INFO", "loading module: %s", path);
    stopPlaying();
    const bool ok = ft2scope_load_music_sync(path);
    if (ok) stopPlaying(); /* loader auto-plays; stay in edit mode until Play */
    ELOG(ok ? "INFO" : "ERROR", "module load %s: %s", ok ? "succeeded" : "failed", path);
    return ok;
}

int ft2scope_get_sample_count(void)
{
    int n = 0;
    for (int i = 1; i <= 128; i++)
        if (instr[i] != NULL)
            n++;
    return n;
}



/* ------------------------------------------------------------------------ */
/* Playback progress (read-only; the audio path is untouched)               */
/* ------------------------------------------------------------------------ */

double ft2scope_get_playback_seconds(void)
{
    const double frac = (double)song.playbackSecondsFrac56fp / 72057594037927936.0;
    return (double)song.playbackSeconds + frac;
}

double ft2scope_get_total_seconds(void)
{
    if (!engineReady || song.BPM == 0)
        return 0.0;

    int64_t rows = 0;
    for (int i = 0; i < song.songLength; i++)
    {
        const int pat = song.orders[i];
        int r = (pat >= 0 && pat < MAX_PATTERNS) ? patternNumRows[pat] : 64;
        if (r <= 0) r = 64;
        rows += r;
    }

    const double tick = 2.5 / (double)song.BPM;
    return (double)rows * (double)song.speed * tick;
}

float ft2scope_get_progress(void)
{
    const double total = ft2scope_get_total_seconds();
    if (total <= 0.0)
        return 0.0f;
    const double p = ft2scope_get_playback_seconds() / total;
    if (p < 0.0) return 0.0f;
    if (p > 1.0) return 1.0f;
    return (float)p;
}

int ft2scope_get_sample_rate(void)
{
    return (audio.freq != 0) ? (int)audio.freq : 44100;
}

/* ------------------------------------------------------------------------ */
/* FT2 tracker editing API                                                   */
/*                                                                          */
/* These functions expose the *same* in-memory data the replayer uses.  No   */
/* copy is kept on the C++ side, so edits take effect on the very next tick  */
/* (and, when playing, on the very next pattern row) exactly like in FT2.    */
/* ------------------------------------------------------------------------ */

static note_t *trackerNote(int pat, int ch, int row)
{
    if (pat < 0 || pat >= MAX_PATTERNS || ch < 0 || ch >= MAX_CHANNELS ||
        row < 0 || row >= MAX_PATT_LEN)
        return NULL;
    if (pattern[pat] == NULL)
        return NULL;
    return &pattern[pat][row * MAX_CHANNELS + ch];
}

bool ft2scope_ensure_pattern(int pat)
{
    if (!engineReady || pat < 0 || pat >= MAX_PATTERNS)
        return false;
    if (pattern[pat] != NULL)
        return true;
    const bool ok = allocatePattern((uint16_t)pat);
    ELOG(ok ? "INFO" : "ERROR", "allocate pattern %d: %s", pat, ok ? "ok" : "failed");
    return ok;
}

int ft2scope_get_pattern_count(void)
{
    int n = 0;
    for (int i = 0; i < MAX_PATTERNS; i++)
        if (pattern[i] != NULL || patternNumRows[i] != 64)
            n++;
    return n;
}

int ft2scope_get_pattern_rows(int pat)
{
    if (pat < 0 || pat >= MAX_PATTERNS)
        return 64;
    return patternNumRows[pat];
}

void ft2scope_set_pattern_rows(int pat, int rows)
{
    if (!engineReady || pat < 0 || pat >= MAX_PATTERNS)
        return;
    if (rows < 1) rows = 1;
    if (rows > MAX_PATT_LEN) rows = MAX_PATT_LEN;
    if (rows == patternNumRows[pat])
        return;
    setPatternLen((uint16_t)pat, (int16_t)rows);
    setSongModifiedFlag();
    ELOG("INFO", "pattern %d length = %d rows", pat, rows);
}

int ft2scope_get_order_at(int pos)
{
    if (pos < 0 || pos >= MAX_ORDERS)
        return 255;
    return song.orders[pos];
}

void ft2scope_set_order_at(int pos, int pat)
{
    if (!engineReady || pos < 0 || pos >= MAX_ORDERS)
        return;
    lockMixerCallback();
    song.orders[pos] = (uint8_t)pat;
    if (editor.songPos == pos)
        setSongPos((int16_t)pos, -1, DONT_RESET_SONG_TICK);
    unlockMixerCallback();
    setSongModifiedFlag();
    ELOG("INFO", "order %d = pattern %d", pos, pat);
}

int ft2scope_get_loop_start(void)
{
    return song.songLoopStart;
}

void ft2scope_set_loop_start(int pos)
{
    if (!engineReady)
        return;
    if (pos < 0) pos = 0;
    if (pos >= song.songLength) pos = song.songLength - 1;
    if (pos < 0) pos = 0;
    song.songLoopStart = (uint16_t)pos;
    setSongModifiedFlag();
}

void ft2scope_set_order_length(int n)
{
    if (!engineReady)
        return;
    if (n < 1) n = 1;
    if (n > MAX_ORDERS) n = MAX_ORDERS;
    lockMixerCallback();
    song.songLength = (uint16_t)n;
    if (song.songPos >= song.songLength)
        setSongPos((int16_t)(song.songLength - 1), -1, DONT_RESET_SONG_TICK);
    if (song.songLoopStart >= song.songLength)
        song.songLoopStart = song.songLength - 1;
    unlockMixerCallback();
    setSongModifiedFlag();
    ELOG("INFO", "song length = %d", n);
}

void ft2scope_insert_order(int pos)
{
    if (!engineReady || song.songLength >= MAX_ORDERS) return;
    if (pos < 0) pos = 0;
    if (pos > song.songLength) pos = song.songLength;
    lockMixerCallback();
    memmove(&song.orders[pos + 1], &song.orders[pos],
            (size_t)(MAX_ORDERS - pos - 1) * sizeof (song.orders[0]));
    song.orders[pos] = 255;
    song.songLength++;
    if (song.songLoopStart >= song.songLength)
        song.songLoopStart = song.songLength - 1;
    unlockMixerCallback();
    setSongModifiedFlag();
    ELOG("INFO", "inserted order at %d (length %d)", pos, song.songLength);
}

void ft2scope_delete_order(int pos)
{
    if (!engineReady || song.songLength <= 1) return;
    if (pos < 0 || pos >= song.songLength) return;
    lockMixerCallback();
    memmove(&song.orders[pos], &song.orders[pos + 1],
            (size_t)(MAX_ORDERS - pos - 1) * sizeof (song.orders[0]));
    song.orders[MAX_ORDERS - 1] = 255;
    song.songLength--;
    if (song.songPos >= song.songLength)
        setSongPos((int16_t)(song.songLength - 1), -1, DONT_RESET_SONG_TICK);
    if (song.songLoopStart >= song.songLength)
        song.songLoopStart = song.songLength - 1;
    unlockMixerCallback();
    setSongModifiedFlag();
    ELOG("INFO", "deleted order at %d (length %d)", pos, song.songLength);
}

int ft2scope_get_edit_pattern(void)
{
    return editor.editPattern;
}

void ft2scope_set_edit_pattern(int pat)
{
    if (pat < 0 || pat >= MAX_PATTERNS)
        return;
    editor.editPattern = (uint16_t)pat;
}

int ft2scope_get_octave(void)
{
    return editor.curOctave;
}

void ft2scope_set_octave(int oct)
{
    if (oct < 0) oct = 0;
    if (oct > 6) oct = 6; /* FT2 F1..F7 */
    editor.curOctave = (uint8_t)oct;
    ELOG("INFO", "octave = %d", oct);
}

int ft2scope_get_edit_step(void)
{
    return editor.editRowSkip > 0 ? editor.editRowSkip : 1;
}

void ft2scope_set_edit_step(int step)
{
    if (step < 1) step = 1;
    if (step > 16) step = 16;
    editor.editRowSkip = (uint8_t)step;
    ELOG("INFO", "edit step = %d", step);
}

int ft2scope_get_current_instrument(void)
{
    return editor.curInstr;
}

void ft2scope_set_current_instrument(int ins)
{
    if (ins < 0) ins = 0;
    if (ins > 128) ins = 128;
    /* setNewInstr() redraws ft2-clone's internal instrument switcher, which
       requires a video framebuffer. In headless regression tests there is no
       framebuffer, so update the editor state directly there. */
    if (video.frameBuffer != NULL)
        setNewInstr((int16_t)ins);
    else
        editor.curInstr = (uint8_t)ins;
}

int ft2scope_get_note(int pat, int ch, int row, int field)
{
    const note_t *n = trackerNote(pat, ch, row);
    if (n == NULL)
        return 0;
    switch (field)
    {
        case 0: return n->note;
        case 1: return n->instr;
        case 2: return n->vol;
        case 3: return n->efx;
        case 4: return n->efxData;
        default: return 0;
    }
}

void ft2scope_set_note(int pat, int ch, int row, int field, int value)
{
    if (!engineReady || !ft2scope_ensure_pattern(pat))
        return;
    if (ch < 0 || ch >= MAX_CHANNELS || row < 0 || row >= MAX_PATT_LEN)
        return;
    if (value < 0) value = 0;
    switch (field)
    {
        case 0: if (value > 255) value = 255; break;
        case 1: if (value > 255) value = 255; break;
        case 2: if (value > 255) value = 255; break;
        case 3: if (value > 255) value = 255; break;
        case 4: if (value > 255) value = 255; break;
        default: return;
    }
    lockMixerCallback();
    note_t *n = &pattern[pat][row * MAX_CHANNELS + ch];
    switch (field)
    {
        case 0: n->note = (uint8_t)value; break;
        case 1: n->instr = (uint8_t)value; break;
        case 2: n->vol = (uint8_t)value; break;
        case 3: n->efx = (uint8_t)value; break;
        case 4: n->efxData = (uint8_t)value; break;
    }
    unlockMixerCallback();
    setSongModifiedFlag();
}

void ft2scope_clear_note(int pat, int ch, int row)
{
    if (!engineReady || !ft2scope_ensure_pattern(pat))
        return;
    if (ch < 0 || ch >= MAX_CHANNELS || row < 0 || row >= MAX_PATT_LEN)
        return;
    lockMixerCallback();
    memset(&pattern[pat][row * MAX_CHANNELS + ch], 0, sizeof (note_t));
    unlockMixerCallback();
    setSongModifiedFlag();
}

/* Translate a physical key to an FT2 note using the engine's own scancode
   table (Z S X D C V G B H N J M / Q 2 W 3 E R 5 T 6 Y 7 U, CapsLock = off).
   Returns false for keys that are not note keys. */
bool ft2scope_key_to_note(int scancode, int *noteOut)
{
    if (noteOut == NULL || scancode < 0 || scancode > 0xffff)
        return false;
    const int8_t n = scancodeKeyToNote((SDL_Scancode)scancode);
    if (n < 0)
        return false;
    *noteOut = (n == NOTE_OFF) ? 97 : (int)n;
    return true;
}

void ft2scope_preview_note(int ch, int ins, int note)
{
    if (!engineReady || ch < 0 || ch >= MAX_CHANNELS || note <= 0 || note > 96)
        return;
    lockMixerCallback();
    playTone((uint8_t)ch, (uint8_t)ins, (uint8_t)note, 0, 0, 0);
    unlockMixerCallback();
}

void ft2scope_set_bpm(int bpm)
{
    if (!engineReady)
        return;
    if (bpm < 32) bpm = 32;
    if (bpm > 255) bpm = 255;
    lockMixerCallback();
    editor.BPM = song.BPM = (uint16_t)bpm;
    unlockMixerCallback();
    setSongModifiedFlag();
}

void ft2scope_set_speed(int speed)
{
    if (!engineReady)
        return;
    if (speed < 0) speed = 0;
    if (speed > 255) speed = 255;
    lockMixerCallback();
    editor.speed = song.initialSpeed = song.speed = (uint16_t)speed;
    unlockMixerCallback();
    setSongModifiedFlag();
}

int ft2scope_get_global_volume(void)
{
    return song.globalVolume;
}

void ft2scope_set_global_volume(int vol)
{
    if (!engineReady)
        return;
    if (vol < 0) vol = 0;
    if (vol > 64) vol = 64;
    lockMixerCallback();
    editor.globalVolume = song.globalVolume = (int16_t)vol;
    unlockMixerCallback();
    setSongModifiedFlag();
}

int ft2scope_get_instrument_count(void)
{
    int n = 0;
    for (int i = 1; i <= 128; i++)
        if (instr[i] != NULL)
            n++;
    return n;
}

const char *ft2scope_get_instrument_name(int ins)
{
    if (ins < 0 || ins > 128)
        return "";
    return song.instrName[ins];
}

int ft2scope_get_play_mode(void)
{
    return (int)playMode;
}

int ft2scope_is_modified(void)
{
    return song.isModified ? 1 : 0;
}

/* ---- three playback modes + stop (FT2 semantics) ------------------------ */

void ft2scope_play_song_from_start(void)
{
    if (!engineReady)
        return;
    ELOG("INFO", "play song from start");
    lockMixerCallback();
    editor.songPos = 0;
    setSongPos(0, 0, RESET_SONG_TICK);
    /* startPlaying() re-reads editor.songPos, so set it explicitly instead of
       relying on setSongPos()'s "only sync when stopped" behaviour. */
    editor.songPos = 0;
    editor.editPattern = (uint16_t)song.orders[0];
    startPlaying(PLAYMODE_SONG, 0);
    unlockMixerCallback();
}

void ft2scope_play_song_from_cursor(int order, int row)
{
    if (!engineReady)
        return;
    if (order < 0) order = 0;
    if (order >= song.songLength) order = song.songLength - 1;
    if (order < 0) order = 0;
    ELOG("INFO", "play song from order %d row %d", order, row);
    lockMixerCallback();
    editor.songPos = (int16_t)order;
    setSongPos((int16_t)order, (int16_t)row, RESET_SONG_TICK);
    editor.songPos = (int16_t)order;
    editor.editPattern = (uint16_t)song.orders[order];
    editor.row = (uint8_t)row;
    startPlaying(PLAYMODE_SONG, (int16_t)row);
    unlockMixerCallback();
}

void ft2scope_play_pattern_loop(int patternNum, int row)
{
    if (!engineReady)
        return;
    if (patternNum < 0 || patternNum >= MAX_PATTERNS)
        patternNum = 0;
    ELOG("INFO", "play pattern %d loop from row %d", patternNum, row);
    lockMixerCallback();
    /* PLAYMODE_PATT keeps song.pattNum, so select the pattern first. */
    song.pattNum = (int16_t)patternNum;
    song.currNumRows = patternNumRows[patternNum];
    if (row >= song.currNumRows) row = song.currNumRows - 1;
    if (row < 0) row = 0;
    song.row = (int16_t)row;
    editor.row = (uint8_t)row;
    startPlaying(PLAYMODE_PATT, (int16_t)row);
    unlockMixerCallback();
}

/* Project properties: type 0=IT,1=XM,2=S3M,3=MOD. */
static int projectType = 1;
static char projectArtist[64] = "";

int ft2scope_get_project_type(void) { return projectType; }
void ft2scope_set_project_type(int t) { projectType = (t < 0 ? 0 : (t > 3 ? 3 : t)); }
const char *ft2scope_get_project_artist(void) { return projectArtist; }
void ft2scope_set_project_artist(const char *s)
{
    if (!s) { projectArtist[0] = 0; return; }
    strncpy(projectArtist, s, sizeof(projectArtist) - 1);
    projectArtist[sizeof(projectArtist) - 1] = 0;
}

bool ft2scope_save_module(const char *path)
{
    if (!engineReady || path == NULL || path[0] == '\0')
        return false;
    /* On the Linux build UNICHAR is plain char, so no transcoding is needed.
       The explicit buffer also keeps saveXM() from touching editor.tmpFilenameU
       (which the loader threads use). */
    const size_t n = strlen(path);
    UNICHAR *u = (UNICHAR *)malloc((n + 1) * sizeof (UNICHAR));
    if (u == NULL)
        return false;
    memcpy(u, path, n + 1);
    FILE *probe = fopen(path, "wb");
    if (probe == NULL)
    {
        free(u);
        ELOG("ERROR", "cannot open %s for saving", path);
        return false;
    }
    fclose(probe);
    /* ft2-clone natively exports XM and MOD; IT/S3M are saved as XM data. */
    const bool ok = (projectType == 3) ? saveMOD(u) : saveXM(u);
    free(u);
    if (ok)
        removeSongModifiedFlag();
    ELOG(ok ? "INFO" : "ERROR", "save module %s: %s", path, ok ? "ok" : "failed");
    return ok;
}

/* Apply project properties to the currently loaded song (Name, Artist, BPM,
   Speed, channel count).  Does not touch pattern data. */
void ft2scope_set_project_props(int type, int channels, int bpm, int speed,
                                const char *name, const char *artist)
{
    if (!engineReady) return;
    lockMixerCallback();
    projectType = (type < 0 ? 0 : (type > 3 ? 3 : type));
    song.numChannels = (channels < 2 ? 2 : (channels > MAX_CHANNELS ? MAX_CHANNELS : channels));
    song.BPM = (bpm < 32 ? 32 : (bpm > 255 ? 255 : bpm));
    song.speed = (speed < 1 ? 1 : (speed > 31 ? 31 : speed));
    song.initialSpeed = song.speed;
    editor.BPM = song.BPM;
    editor.speed = song.speed;
    if (name) {
        strncpy(song.name, name, sizeof(song.name) - 1);
        song.name[sizeof(song.name) - 1] = 0;
    }
    if (artist) ft2scope_set_project_artist(artist);
    setMixerBPM(song.BPM);
    updateChanNums();
    unlockMixerCallback();
    removeSongModifiedFlag();
    ELOG("INFO", "project props: type=%d ch=%d bpm=%d speed=%d name=%s artist=%s",
         projectType, (int)song.numChannels, (int)song.BPM, (int)song.speed,
         song.name, projectArtist);
}

/* Create a blank new project with the given properties (mirrors zapSong). */
void ft2scope_new_project(int type, int channels, int bpm, int speed,
                          const char *name, const char *artist)
{
    if (!engineReady) return;
    stopPlaying();
    lockMixerCallback();
    song.songLength = 1;
    song.songLoopStart = 0;
    song.BPM = (bpm < 32 ? 32 : (bpm > 255 ? 255 : bpm));
    song.speed = (speed < 1 ? 1 : (speed > 31 ? 31 : speed));
    song.initialSpeed = song.speed;
    song.songPos = 0;
    song.globalVolume = 64;
    song.numChannels = (channels < 2 ? 2 : (channels > MAX_CHANNELS ? MAX_CHANNELS : channels));
    memset(song.name, 0, sizeof(song.name));
    memset(song.orders, 0, sizeof(song.orders));
    freeAllPatterns();
    for (int i = 0; i < MAX_PATTERNS; i++) patternNumRows[i] = 64;
    song.currNumRows = patternNumRows[song.pattNum];
    resetMusic();
    setMixerBPM(song.BPM);
    editor.songPos = song.songPos;
    editor.editPattern = song.pattNum;
    editor.BPM = song.BPM;
    editor.speed = song.speed;
    editor.globalVolume = song.globalVolume;
    editor.tick = 1;
    resetPlaybackTime();
    resetWavRenderer();
    resetChannels();
    clearPattMark();
    projectType = (type < 0 ? 0 : (type > 3 ? 3 : type));
    if (name) {
        strncpy(song.name, name, sizeof(song.name) - 1);
        song.name[sizeof(song.name) - 1] = 0;
    }
    if (artist) ft2scope_set_project_artist(artist);
    updateChanNums();
    unlockMixerCallback();
    removeSongModifiedFlag();
    ELOG("INFO", "new project: type=%d ch=%d bpm=%d speed=%d",
         projectType, (int)song.numChannels, (int)song.BPM, (int)song.speed);
}

/* ------------------------------------------------------------------------ */
/* Full ft2-clone configuration access (all FT2.CFG fields)                  */
/* ------------------------------------------------------------------------ */

void ft2scope_get_ft2cfg(FT2ScopeCfg *out)
{
    if (out != NULL)
        memcpy(out, &config, sizeof (config));
}

void ft2scope_set_ft2cfg(const FT2ScopeCfg *in)
{
    if (in == NULL)
        return;
    lockMixerCallback();
    memcpy(&config, in, sizeof (config));
    memcpy(palTable[11], config.userPal, sizeof (pal16) * 16);
    audioSetInterpolationType(config.interpolation);
    audioSetVolRamp((config.specialFlags & NO_VOLRAMP_FLAG) ? false : true);
    setAudioAmp(config.boostLevel, config.masterVol, !!(config.specialFlags & BITDEPTH_32));
    ui.maxVisibleChannels = (uint8_t)(2 + ((config.ptnMaxChannels + 1) * 2));
    unlockMixerCallback();
    setPalette(palTable[config.cfg_StdPalNum], REDRAW_SCREEN);
    updatePattFontPtrs();
    setMouseShape(config.mouseType);
    ELOG("INFO", "ft2 config applied (freq=%d master=%d interp=%d)",
         (int)config.audioFreq, (int)config.masterVol, (int)config.interpolation);
}

void ft2scope_save_ft2cfg(void)
{
    saveConfig(false);
    ELOG("INFO", "ft2 config saved");
}

void ft2scope_reset_ft2cfg(void)
{
    resetConfigHeadless();
    ELOG("INFO", "ft2 config reset to defaults");
}

void ft2scope_reload_ft2cfg(void)
{
    loadConfig(false);
    ELOG("INFO", "ft2 config reloaded from disk");
}

const char *ft2scope_config_path(void)
{
    if (editor.configFileLocationU == NULL)
        return "";
#ifdef _WIN32
    static char pathUtf8[PATH_MAX * 4];
    int n = WideCharToMultiByte(CP_UTF8, 0, editor.configFileLocationU, -1,
                                pathUtf8, (int)sizeof (pathUtf8), NULL, NULL);
    return (n > 0) ? pathUtf8 : "";
#else
    return (const char *)editor.configFileLocationU;
#endif
}

void ft2scope_rescan_audio_devices(void)
{
    rescanAudioDevices();
}

int ft2scope_audio_device_count(int isInput)
{
    return isInput ? (int)audio.inputDeviceNum : (int)audio.outputDeviceNum;
}

const char *ft2scope_audio_device_name(int isInput, int index)
{
    if (index < 0)
        return "";
    if (isInput)
        return (index < audio.inputDeviceNum && audio.inputDeviceNames[index] != NULL)
            ? audio.inputDeviceNames[index] : "";
    return (index < audio.outputDeviceNum && audio.outputDeviceNames[index] != NULL)
        ? audio.outputDeviceNames[index] : "";
}

int ft2scope_get_audio_device(int isInput)
{
    char *curr = isInput ? audio.currInputDevice : audio.currOutputDevice;
    int n = isInput ? (int)audio.inputDeviceNum : (int)audio.outputDeviceNum;
    char **names = isInput ? audio.inputDeviceNames : audio.outputDeviceNames;
    if (curr == NULL) return 0;
    for (int i = 0; i < n; i++)
        if (names[i] != NULL && strcmp(curr, names[i]) == 0)
            return i;
    return 0;
}

void ft2scope_set_audio_device(int isInput, int index)
{
    int n = isInput ? (int)audio.inputDeviceNum : (int)audio.outputDeviceNum;
    char **names = isInput ? audio.inputDeviceNames : audio.outputDeviceNames;
    if (index < 0 || index >= n || names[index] == NULL)
        return;
    char **curr = isInput ? &audio.currInputDevice : &audio.currOutputDevice;
    if (*curr != NULL && strcmp(*curr, names[index]) == 0)
        return;
    free(*curr);
    *curr = strdup(names[index]);
    if (!setNewAudioSettings())
        ELOG("WARN", "could not switch audio device to %s", names[index]);
    else
        ELOG("INFO", "audio device set to %s", names[index]);
}

/* Audition a single pattern row without starting song transport.
   n->vol is a packed FT2 volume column (0x00 = none, 0x10..0x50 = 0..64),
   NOT a plain 0..64 volume; passing it raw to playTone() silenced notes whose
   volume column was empty (0).  Translate it and apply the effect properly. */
void ft2scope_play_row(int patternNum, int row)
{
    if (!engineReady || patternNum < 0 || patternNum >= MAX_PATTERNS ||
        pattern[patternNum] == NULL)
        return;
    const int rows = patternNumRows[patternNum];
    if (row < 0 || row >= rows)
        return;
    /* Use plain lockAudio(), NOT lockMixerCallback()/unlockMixerCallback():
       unlockMixerCallback() calls stopVoices(), which would immediately kill
       the notes playTone() just triggered. */
    lockAudio();
    for (int ch = 0; ch < song.numChannels && ch < MAX_CHANNELS; ch++)
    {
        const note_t *n = &pattern[patternNum][row * MAX_CHANNELS + ch];
        if (n->note > 0 && n->note <= 96 && n->instr > 0 && n->instr <= MAX_INST &&
            instr[n->instr] != NULL && !editor.channelMuted[ch])
        {
            /* playTone vol: -1 = use sample's own volume, else 0..64. */
            int8_t vol = -1;
            if (n->vol >= 0x10 && n->vol <= 0x50) vol = (int8_t)(n->vol - 0x10);
            playTone((uint8_t)ch, n->instr, n->note, vol, 0, 0);
            channel[ch].efx = n->efx;
            channel[ch].efxData = n->efxData;
        }
    }
    unlockAudio();
    ELOG("INFO", "audition row %02X in pattern %02X", row, patternNum);
}

void ft2scope_apply_audio_settings(void)
{
    if (!engineReady) return;
    setNewAudioSettings();
    ELOG("INFO", "audio settings applied: %d Hz, %s", (int)audio.freq,
         (config.specialFlags & BITDEPTH_32) ? "32-bit" : "16-bit");
}

/* ------------------------------------------------------------------------ */
/* Complete FT2 pattern editing primitives                                  */
/* ------------------------------------------------------------------------ */

#define FT2SCOPE_PATTERN_BYTES (MAX_PATT_LEN * MAX_CHANNELS * sizeof (note_t))
#define FT2SCOPE_UNDO_DEPTH 48

static note_t g_undoBuf[FT2SCOPE_UNDO_DEPTH][MAX_PATT_LEN * MAX_CHANNELS];
static int16_t g_undoRows[FT2SCOPE_UNDO_DEPTH];
static int g_undoPatNum[FT2SCOPE_UNDO_DEPTH];
static note_t g_redoBuf[FT2SCOPE_UNDO_DEPTH][MAX_PATT_LEN * MAX_CHANNELS];
static int16_t g_redoRows[FT2SCOPE_UNDO_DEPTH];
static int g_redoPatNum[FT2SCOPE_UNDO_DEPTH];
static int g_undoTop = 0, g_redoTop = 0;

static note_t g_clipBuf[MAX_PATT_LEN * MAX_CHANNELS];
static int g_clipW = 0, g_clipH = 0, g_clipValid = 0;

static void snapshotPattern(int pat, note_t *dst, int16_t *outRows)
{
    if (pat >= 0 && pat < MAX_PATTERNS && pattern[pat] != NULL)
    {
        memcpy(dst, pattern[pat], FT2SCOPE_PATTERN_BYTES);
        *outRows = patternNumRows[pat];
    }
    else
    {
        memset(dst, 0, FT2SCOPE_PATTERN_BYTES);
        *outRows = 64;
    }
}

static void restorePattern(int pat, const note_t *src, int16_t rows)
{
    if (pat < 0 || pat >= MAX_PATTERNS) return;
    if (!ft2scope_ensure_pattern(pat)) return;
    lockMixerCallback();
    memcpy(pattern[pat], src, FT2SCOPE_PATTERN_BYTES);
    patternNumRows[pat] = rows;
    unlockMixerCallback();
    setSongModifiedFlag();
}

static void undoPushPattern(int pat)
{
    if (!engineReady || pat < 0 || pat >= MAX_PATTERNS) return;
    if (g_undoTop >= FT2SCOPE_UNDO_DEPTH)
    {
        memmove(g_undoBuf[0], g_undoBuf[1],
                (FT2SCOPE_UNDO_DEPTH - 1) * sizeof (g_undoBuf[0]));
        memmove(g_undoRows, g_undoRows + 1,
                (FT2SCOPE_UNDO_DEPTH - 1) * sizeof (g_undoRows[0]));
        memmove(g_undoPatNum, g_undoPatNum + 1,
                (FT2SCOPE_UNDO_DEPTH - 1) * sizeof (g_undoPatNum[0]));
        g_undoTop--;
    }
    snapshotPattern(pat, g_undoBuf[g_undoTop], &g_undoRows[g_undoTop]);
    g_undoPatNum[g_undoTop] = pat;
    g_undoTop++;
    g_redoTop = 0;
}

void ft2scope_undo_push(void)
{
    undoPushPattern(editor.editPattern);
}

void ft2scope_undo_push_ex(int pat)
{
    undoPushPattern(pat);
}

void ft2scope_undo(void)
{
    if (!engineReady || g_undoTop <= 0) return;
    const int pat = g_undoPatNum[g_undoTop - 1];
    if (g_redoTop >= FT2SCOPE_UNDO_DEPTH)
    {
        memmove(g_redoBuf[0], g_redoBuf[1],
                (FT2SCOPE_UNDO_DEPTH - 1) * sizeof (g_redoBuf[0]));
        memmove(g_redoRows, g_redoRows + 1,
                (FT2SCOPE_UNDO_DEPTH - 1) * sizeof (g_redoRows[0]));
        memmove(g_redoPatNum, g_redoPatNum + 1,
                (FT2SCOPE_UNDO_DEPTH - 1) * sizeof (g_redoPatNum[0]));
        g_redoTop--;
    }
    snapshotPattern(pat, g_redoBuf[g_redoTop], &g_redoRows[g_redoTop]);
    g_redoPatNum[g_redoTop] = pat;
    g_redoTop++;
    g_undoTop--;
    restorePattern(pat, g_undoBuf[g_undoTop], g_undoRows[g_undoTop]);
    ELOG("INFO", "undo pattern %d (depth %d)", pat, g_undoTop);
}

void ft2scope_redo(void)
{
    if (!engineReady || g_redoTop <= 0) return;
    const int pat = g_redoPatNum[g_redoTop - 1];
    if (g_undoTop >= FT2SCOPE_UNDO_DEPTH)
    {
        memmove(g_undoBuf[0], g_undoBuf[1],
                (FT2SCOPE_UNDO_DEPTH - 1) * sizeof (g_undoBuf[0]));
        memmove(g_undoRows, g_undoRows + 1,
                (FT2SCOPE_UNDO_DEPTH - 1) * sizeof (g_undoRows[0]));
        memmove(g_undoPatNum, g_undoPatNum + 1,
                (FT2SCOPE_UNDO_DEPTH - 1) * sizeof (g_undoPatNum[0]));
        g_undoTop--;
    }
    snapshotPattern(pat, g_undoBuf[g_undoTop], &g_undoRows[g_undoTop]);
    g_undoPatNum[g_undoTop] = pat;
    g_undoTop++;
    g_redoTop--;
    restorePattern(pat, g_redoBuf[g_redoTop], g_redoRows[g_redoTop]);
    ELOG("INFO", "redo pattern %d (depth %d)", pat, g_redoTop);
}

int ft2scope_can_undo(void) { return g_undoTop; }
int ft2scope_can_redo(void) { return g_redoTop; }

void ft2scope_clear_fields(int pat, int ch, int row, int mask)
{
    note_t *n = trackerNote(pat, ch, row);
    if (n == NULL || mask == 0) return;
    undoPushPattern(pat);
    lockMixerCallback();
    if (mask & FT2_CLEAR_NOTE)    n->note = 0;
    if (mask & FT2_CLEAR_INSTR)   n->instr = 0;
    if (mask & FT2_CLEAR_VOL)     n->vol = 0;
    if (mask & FT2_CLEAR_EFX)     n->efx = 0;
    if (mask & FT2_CLEAR_EFXDATA) n->efxData = 0;
    unlockMixerCallback();
    setSongModifiedFlag();
}

/* Insert an empty slot in one channel, shifting that channel down. */
void ft2scope_insert_note(int pat, int ch, int row)
{
    if (!engineReady || !ft2scope_ensure_pattern(pat)) return;
    const int rows = patternNumRows[pat];
    if (ch < 0 || ch >= MAX_CHANNELS || row < 0 || row >= rows) return;
    undoPushPattern(pat);
    lockMixerCallback();
    for (int r = rows - 1; r > row; r--)
        pattern[pat][r * MAX_CHANNELS + ch] =
            pattern[pat][(r - 1) * MAX_CHANNELS + ch];
    memset(&pattern[pat][row * MAX_CHANNELS + ch], 0, sizeof (note_t));
    unlockMixerCallback();
    setSongModifiedFlag();
}

/* Delete one slot in one channel, shifting that channel up. */
void ft2scope_delete_note(int pat, int ch, int row)
{
    if (!engineReady || !ft2scope_ensure_pattern(pat)) return;
    const int rows = patternNumRows[pat];
    if (ch < 0 || ch >= MAX_CHANNELS || row < 0 || row >= rows) return;
    undoPushPattern(pat);
    lockMixerCallback();
    for (int r = row; r < rows - 1; r++)
        pattern[pat][r * MAX_CHANNELS + ch] =
            pattern[pat][(r + 1) * MAX_CHANNELS + ch];
    memset(&pattern[pat][(rows - 1) * MAX_CHANNELS + ch], 0, sizeof (note_t));
    unlockMixerCallback();
    setSongModifiedFlag();
}

void ft2scope_insert_line(int pat, int row)
{
    if (!engineReady || !ft2scope_ensure_pattern(pat)) return;
    const int rows = patternNumRows[pat];
    if (row < 0 || row >= rows) return;
    const int nch = MIN(MAX_CHANNELS, song.numChannels > 0 ? song.numChannels : MAX_CHANNELS);
    undoPushPattern(pat);
    lockMixerCallback();
    for (int r = rows - 1; r > row; r--)
        memcpy(&pattern[pat][r * MAX_CHANNELS],
               &pattern[pat][(r - 1) * MAX_CHANNELS],
               (size_t)nch * sizeof (note_t));
    memset(&pattern[pat][row * MAX_CHANNELS], 0, (size_t)nch * sizeof (note_t));
    unlockMixerCallback();
    setSongModifiedFlag();
}

void ft2scope_delete_line(int pat, int row)
{
    if (!engineReady || !ft2scope_ensure_pattern(pat)) return;
    const int rows = patternNumRows[pat];
    if (row < 0 || row >= rows) return;
    const int nch = MIN(MAX_CHANNELS, song.numChannels > 0 ? song.numChannels : MAX_CHANNELS);
    undoPushPattern(pat);
    lockMixerCallback();
    for (int r = row; r < rows - 1; r++)
        memcpy(&pattern[pat][r * MAX_CHANNELS],
               &pattern[pat][(r + 1) * MAX_CHANNELS],
               (size_t)nch * sizeof (note_t));
    memset(&pattern[pat][(rows - 1) * MAX_CHANNELS], 0, (size_t)nch * sizeof (note_t));
    unlockMixerCallback();
    setSongModifiedFlag();
}

/* Clipboard operations for track (single channel), whole pattern or block. */
void ft2scope_clipboard(int scope, int action, int pat, int ch, int row,
                        int ch2, int row2)
{
    if (!engineReady || !ft2scope_ensure_pattern(pat)) return;
    const int rows = patternNumRows[pat];
    const int nch = MIN(MAX_CHANNELS, song.numChannels > 0 ? song.numChannels : MAX_CHANNELS);

    int x1 = 0, y1 = 0, w = 1, h = rows;
    if (scope == FT2_CLIP_TRACK)
    {
        x1 = (ch >= 0 && ch < nch) ? ch : 0;
        y1 = 0; w = 1; h = rows;
    }
    else if (scope == FT2_CLIP_PATTERN)
    {
        x1 = 0; y1 = 0; w = nch; h = rows;
    }
    else
    {
        x1 = MIN(ch, ch2); w = ABS(ch2 - ch) + 1;
        y1 = MIN(row, row2); h = ABS(row2 - row) + 1;
        x1 = MAX(0, x1); y1 = MAX(0, y1);
        w = MIN(w, nch - x1); h = MIN(h, rows - y1);
    }
    if (w <= 0 || h <= 0 || w * h > MAX_PATT_LEN * MAX_CHANNELS) return;

    if (action == FT2_CLIP_CUT || action == FT2_CLIP_COPY)
    {
        memset(g_clipBuf, 0, sizeof (g_clipBuf));
        lockMixerCallback();
        for (int r = 0; r < h; r++)
            for (int c = 0; c < w; c++)
                g_clipBuf[r * w + c] =
                    pattern[pat][(y1 + r) * MAX_CHANNELS + (x1 + c)];
        if (action == FT2_CLIP_CUT)
        {
            undoPushPattern(pat);
            for (int r = 0; r < h; r++)
                for (int c = 0; c < w; c++)
                    memset(&pattern[pat][(y1 + r) * MAX_CHANNELS + (x1 + c)],
                           0, sizeof (note_t));
        }
        unlockMixerCallback();
        g_clipW = w; g_clipH = h; g_clipValid = 1;
        if (action == FT2_CLIP_CUT) setSongModifiedFlag();
        ELOG("INFO", "%s %s (w=%d h=%d)", action == FT2_CLIP_CUT ? "cut" : "copy",
             scope == FT2_CLIP_TRACK ? "track" : scope == FT2_CLIP_PATTERN ? "pattern" : "block",
             w, h);
        return;
    }

    /* paste / porous paste */
    if (!g_clipValid) return;
    int dx, dy;
    if (scope == FT2_CLIP_TRACK)       { dx = (ch >= 0 && ch < nch) ? ch : 0; dy = 0; }
    else if (scope == FT2_CLIP_PATTERN){ dx = 0; dy = 0; }
    else                               { dx = ch; dy = row; }
    if (dx < 0 || dy < 0 || dx >= nch || dy >= rows) return;
    undoPushPattern(pat);
    lockMixerCallback();
    for (int r = 0; r < g_clipH && dy + r < rows; r++)
        for (int c = 0; c < g_clipW && dx + c < nch; c++)
        {
            const note_t src = g_clipBuf[r * g_clipW + c];
            if (action == FT2_CLIP_POROUS && src.note == 0) continue;
            pattern[pat][(dy + r) * MAX_CHANNELS + (dx + c)] = src;
        }
    unlockMixerCallback();
    setSongModifiedFlag();
    ELOG("INFO", "%s (dx=%d dy=%d w=%d h=%d)",
         action == FT2_CLIP_POROUS ? "porous paste" : "paste", dx, dy, g_clipW, g_clipH);
}

/* Transpose notes by +-delta semitones; optionally only the current instrument. */
void ft2scope_transpose(int scope, int curInsOnly, int delta, int pat,
                        int ch, int row, int ch2, int row2)
{
    if (!engineReady || !ft2scope_ensure_pattern(pat) || delta == 0) return;
    const int rows = patternNumRows[pat];
    const int nch = MIN(MAX_CHANNELS, song.numChannels > 0 ? song.numChannels : MAX_CHANNELS);
    const int curIns = editor.curInstr;
    int x1 = 0, y1 = 0, w = nch, h = rows;
    if (scope == FT2_CLIP_TRACK) { x1 = MAX(0, MIN(ch, nch - 1)); y1 = 0; w = 1; h = rows; }
    else if (scope == FT2_CLIP_BLOCK)
    {
        x1 = MAX(0, MIN(ch, ch2)); w = ABS(ch2 - ch) + 1;
        y1 = MAX(0, MIN(row, row2)); h = ABS(row2 - row) + 1;
        w = MIN(w, nch - x1); h = MIN(h, rows - y1);
    }
    if (w <= 0 || h <= 0) return;
    undoPushPattern(pat);
    lockMixerCallback();
    for (int r = y1; r < y1 + h; r++)
        for (int c = x1; c < x1 + w; c++)
        {
            note_t *n = &pattern[pat][r * MAX_CHANNELS + c];
            if (n->note < 1 || n->note > 96) continue;
            if (curInsOnly && n->instr != curIns) continue;
            int v = (int)n->note + delta;
            if (v < 1) v = 1;
            if (v > 96) v = 96;
            n->note = (uint8_t)v;
        }
    unlockMixerCallback();
    setSongModifiedFlag();
    ELOG("INFO", "transpose %+d (scope=%d curIns=%d)", delta, scope, curInsOnly);
}

/* Scale volume column by percent (e.g. 50 = halve, 200 = double). */
void ft2scope_scale_volume(int scope, int percent, int pat, int ch, int row,
                           int ch2, int row2)
{
    if (!engineReady || !ft2scope_ensure_pattern(pat) || percent <= 0) return;
    const int rows = patternNumRows[pat];
    const int nch = MIN(MAX_CHANNELS, song.numChannels > 0 ? song.numChannels : MAX_CHANNELS);
    int x1 = 0, y1 = 0, w = nch, h = rows;
    if (scope == FT2_CLIP_TRACK) { x1 = MAX(0, MIN(ch, nch - 1)); y1 = 0; w = 1; h = rows; }
    else if (scope == FT2_CLIP_BLOCK)
    {
        x1 = MAX(0, MIN(ch, ch2)); w = ABS(ch2 - ch) + 1;
        y1 = MAX(0, MIN(row, row2)); h = ABS(row2 - row) + 1;
        w = MIN(w, nch - x1); h = MIN(h, rows - y1);
    }
    if (w <= 0 || h <= 0) return;
    undoPushPattern(pat);
    lockMixerCallback();
    for (int r = y1; r < y1 + h; r++)
        for (int c = x1; c < x1 + w; c++)
        {
            note_t *n = &pattern[pat][r * MAX_CHANNELS + c];
            /* FT2 volume column: 0x10..0x50 = set volume (0..64), other
               nibbles are volume/panning slides, vibrato, tremolo or retrig.
               Only scale the set-volume value; scaling a slide command would
               silently turn it into a different effect. */
            if (n->vol < 0x10 || n->vol > 0x50) continue;
            int v = (int)((long)(n->vol - 0x10) * percent / 100);
            if (v < 0) v = 0;
            if (v > 64) v = 64;
            n->vol = (uint8_t)(0x10 + v);
        }
    unlockMixerCallback();
    setSongModifiedFlag();
    ELOG("INFO", "volume scale %d%% (scope=%d)", percent, scope);
}

/* Interpolate FT2 set-volume values between the first and last non-empty
   volume entry in the selected area ("keyframe" volume ramp, OpenMPT style). */
void ft2scope_interpolate(int scope, int pat, int ch, int row, int ch2, int row2)
{
    if (!engineReady || !ft2scope_ensure_pattern(pat)) return;
    const int rows = patternNumRows[pat];
    const int nch = MIN(MAX_CHANNELS, song.numChannels > 0 ? song.numChannels : MAX_CHANNELS);
    int x1 = 0, y1 = 0, w = nch, h = rows;
    if (scope == FT2_CLIP_TRACK) { x1 = MAX(0, MIN(ch, nch - 1)); y1 = 0; w = 1; h = rows; }
    else if (scope == FT2_CLIP_BLOCK) {
        x1 = MAX(0, MIN(ch, ch2)); w = ABS(ch2 - ch) + 1;
        y1 = MAX(0, MIN(row, row2)); h = ABS(row2 - row) + 1;
        w = MIN(w, nch - x1); h = MIN(h, rows - y1);
    }
    if (w <= 0 || h <= 2) return;
    undoPushPattern(pat);
    lockMixerCallback();
    for (int c = x1; c < x1 + w; c++) {
        int first = -1, last = -1;
        for (int r = y1; r < y1 + h; r++) {
            const uint8_t v = pattern[pat][r * MAX_CHANNELS + c].vol;
            if (v >= 0x10 && v <= 0x50) {
                if (first < 0) first = r;
                last = r;
            }
        }
        if (first < 0 || last <= first) continue;
        const int a = pattern[pat][first * MAX_CHANNELS + c].vol - 0x10;
        const int b = pattern[pat][last * MAX_CHANNELS + c].vol - 0x10;
        const int span = last - first;
        for (int r = first + 1; r < last; r++) {
            const int v = a + (b - a) * (r - first) / span;
            pattern[pat][r * MAX_CHANNELS + c].vol = (uint8_t)(0x10 + CLAMP(v, 0, 64));
        }
    }
    unlockMixerCallback();
    setSongModifiedFlag();
    ELOG("INFO", "interpolate volume (scope=%d)", scope);
}

/* Move a block to a new destination, shifting the original cells out. */
void ft2scope_move_block(int pat, int ch1, int row1, int ch2, int row2,
                         int dstCh, int dstRow)
{
    if (!engineReady || !ft2scope_ensure_pattern(pat)) return;
    const int rows = patternNumRows[pat];
    const int nch = MIN(MAX_CHANNELS, song.numChannels > 0 ? song.numChannels : MAX_CHANNELS);
    const int x1 = MAX(0, MIN(ch1, ch2)), x2 = MIN(nch - 1, MAX(ch1, ch2));
    const int y1 = MAX(0, MIN(row1, row2)), y2 = MIN(rows - 1, MAX(row1, row2));
    const int w = x2 - x1 + 1, h = y2 - y1 + 1;
    if (w <= 0 || h <= 0 || dstCh < 0 || dstCh >= nch || dstRow < 0 || dstRow >= rows) return;
    if (dstCh == x1 && dstRow == y1) return;

    note_t *tmp = (note_t *)malloc((size_t)w * (size_t)h * sizeof (note_t));
    if (!tmp) return;
    undoPushPattern(pat);
    lockMixerCallback();
    for (int r = 0; r < h; r++)
        for (int c = 0; c < w; c++)
            tmp[r * w + c] = pattern[pat][(y1 + r) * MAX_CHANNELS + (x1 + c)];
    for (int r = 0; r < h; r++)
        for (int c = 0; c < w; c++)
            memset(&pattern[pat][(y1 + r) * MAX_CHANNELS + (x1 + c)], 0, sizeof (note_t));
    for (int r = 0; r < h && dstRow + r < rows; r++)
        for (int c = 0; c < w && dstCh + c < nch; c++)
            pattern[pat][(dstRow + r) * MAX_CHANNELS + (dstCh + c)] = tmp[r * w + c];
    unlockMixerCallback();
    free(tmp);
    setSongModifiedFlag();
    ELOG("INFO", "move block %d,%d-%d,%d -> %d,%d", x1, y1, x2, y2, dstCh, dstRow);
}

int ft2scope_get_macro(int idx, int isVol)
{
    if (idx < 0 || idx >= 10) return 0;
    return isVol ? (int)config.volMacro[idx] : (int)config.comMacro[idx];
}

void ft2scope_set_macro(int idx, int isVol, int val)
{
    if (idx < 0 || idx >= 10) return;
    if (isVol) config.volMacro[idx] = (uint16_t)(val & 0xFF);
    else       config.comMacro[idx] = (uint16_t)(val & 0xFFFF);
    ELOG("INFO", "macro %s[%d] = %04X", isVol ? "vol" : "com", idx, val);
}

/* ---- Active FT2 palette & instrument/sample editor API ---------------- */

void ft2scope_get_palette_color(int idx, uint8_t rgb[3])
{
    if (rgb == NULL) return;
    if (idx < 0 || idx >= 16) idx = 0;
    uint32_t c = video.palette[idx] & 0x00FFFFFFu;
    rgb[0] = (uint8_t)((c >> 16) & 255);
    rgb[1] = (uint8_t)((c >> 8) & 255);
    rgb[2] = (uint8_t)(c & 255);
}

static sample_t *editorSample(int ins, int smp)
{
    if (ins < 1 || ins > 128 || smp < 0 || smp >= 16) return NULL;
    if (instr[ins] == NULL) return NULL;
    return &instr[ins]->smp[smp];
}

int ft2scope_get_instrument_num_samples(int ins)
{
    if (ins < 1 || ins > 128 || instr[ins] == NULL) return 0;
    return instr[ins]->numSamples > 16 ? 16 : instr[ins]->numSamples;
}

void ft2scope_get_sample_info(int ins, int smp, char *name, int nameCap,
                              int *volume, int *panning, int *finetune,
                              int *relativeNote, int *length, int *loopStart,
                              int *loopLength, int *flags)
{
    sample_t *s = editorSample(ins, smp);
    if (name && nameCap > 0) {
        strncpy(name, s ? s->name : "", (size_t)(nameCap - 1));
        name[nameCap - 1] = 0;
    }
    if (volume)      *volume = s ? s->volume : 0;
    if (panning)     *panning = s ? s->panning : 128;
    if (finetune)    *finetune = s ? s->finetune : 0;
    if (relativeNote)*relativeNote = s ? s->relativeNote : 0;
    if (length)      *length = s ? s->length : 0;
    if (loopStart)   *loopStart = s ? s->loopStart : 0;
    if (loopLength)  *loopLength = s ? s->loopLength : 0;
    if (flags)       *flags = s ? s->flags : 0;
}

int ft2scope_get_sample_data(int ins, int smp, int16_t *out, int maxFrames)
{
    sample_t *s = editorSample(ins, smp);
    if (!s || !s->dataPtr || !out || s->length <= 0) return 0;
    const int n = (int)s->length < maxFrames ? (int)s->length : maxFrames;
    const bool is16 = (s->flags & SAMPLE_16BIT) != 0;
    if (is16) {
        const int16_t *src = (const int16_t *)s->dataPtr;
        for (int i = 0; i < n; i++) out[i] = src[i];
    } else {
        const int8_t *src = (const int8_t *)s->dataPtr;
        for (int i = 0; i < n; i++) out[i] = (int16_t)(src[i] << 8);
    }
    return n;
}

void ft2scope_set_sample_volume(int ins, int smp, int value)
{
    sample_t *s = editorSample(ins, smp);
    if (!s) return;
    lockMixerCallback();
    s->volume = (uint8_t)CLAMP(value, 0, 64);
    unlockMixerCallback();
    setSongModifiedFlag();
}
void ft2scope_set_sample_panning(int ins, int smp, int value)
{
    sample_t *s = editorSample(ins, smp);
    if (!s) return;
    lockMixerCallback();
    s->panning = (uint8_t)CLAMP(value, 0, 255);
    unlockMixerCallback();
    setSongModifiedFlag();
}
void ft2scope_set_sample_finetune(int ins, int smp, int value)
{
    sample_t *s = editorSample(ins, smp);
    if (!s) return;
    lockMixerCallback();
    s->finetune = (int8_t)CLAMP(value, -128, 127);
    unlockMixerCallback();
    setSongModifiedFlag();
}
void ft2scope_set_sample_relative_note(int ins, int smp, int value)
{
    sample_t *s = editorSample(ins, smp);
    if (!s) return;
    lockMixerCallback();
    s->relativeNote = (int8_t)CLAMP(value, -96, 96);
    unlockMixerCallback();
    setSongModifiedFlag();
}
void ft2scope_set_sample_loop(int ins, int smp, int start, int length, int flags)
{
    sample_t *s = editorSample(ins, smp);
    if (!s) return;
    lockMixerCallback();
    s->loopStart = CLAMP(start, 0, (int)s->length);
    s->loopLength = CLAMP(length, 0, (int)s->length - (int)s->loopStart);
    s->flags = (uint8_t)((s->flags & ~(LOOP_FORWARD | LOOP_PINGPONG)) |
                         (flags & (LOOP_FORWARD | LOOP_PINGPONG)));
    unlockMixerCallback();
    setSongModifiedFlag();
}
void ft2scope_preview_sample(int ins, int smp, int note)
{
    sample_t *s = editorSample(ins, smp);
    if (!s || !engineReady) return;
    if (note < 1 || note > 96) note = 49;
    lockMixerCallback();
    instr[ins]->note2SampleLUT[note - 1] = (uint8_t)smp;
    playTone((uint8_t)editor.curSmpChannel, (uint8_t)ins, (uint8_t)note, 0, 0, 0);
    unlockMixerCallback();
}

void ft2scope_set_sample_name(int ins, int smp, const char *name)
{
    sample_t *s = editorSample(ins, smp);
    if (!s) return;
    strncpy(s->name, name ? name : "", 22);
    s->name[22] = 0;
    setSongModifiedFlag();
}

void ft2scope_set_instrument_name(int ins, const char *name)
{
    if (ins < 1 || ins > 128 || !engineReady) return;
    strncpy(song.instrName[ins], name ? name : "", 22);
    song.instrName[ins][22] = 0;
    setSongModifiedFlag();
}

static uint16_t rd16le(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Load a PCM WAV (8/16-bit, mono/stereo) or raw 8-bit signed PCM into the
   selected instrument/sample slot.  Stereo channels are averaged to mono. */
bool ft2scope_load_sample_file(int ins, int smp, const char *path)
{
    if (!engineReady || ins < 1 || ins > 128 || smp < 0 || smp >= 16 ||
        path == NULL || path[0] == '\0')
        return false;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    const long fileSize = ftell(f);
    rewind(f);
    if (fileSize < 16 || fileSize > 64 * 1024 * 1024) { fclose(f); return false; }
    uint8_t *raw = (uint8_t *)malloc((size_t)fileSize);
    if (!raw) { fclose(f); return false; }
    if (fread(raw, 1, (size_t)fileSize, f) != (size_t)fileSize) {
        free(raw); fclose(f); return false;
    }
    fclose(f);

    bool isWav = (fileSize >= 44 && !memcmp(raw, "RIFF", 4) && !memcmp(raw + 8, "WAVE", 4));
    int channels = 1, bits = 8, rate = 44100;
    const uint8_t *pcm = raw;
    size_t pcmLen = (size_t)fileSize;
    if (isWav) {
        const uint8_t *p = raw + 12;
        const uint8_t *end = raw + fileSize;
        while (p + 8 <= end) {
            const uint32_t ckSize = rd32le(p + 4);
            const uint8_t *data = p + 8;
            if (data + ckSize > end) break;
            if (!memcmp(p, "fmt ", 4) && ckSize >= 16) {
                channels = rd16le(data + 2);
                rate = (int)rd32le(data + 4);
                bits = rd16le(data + 14);
            } else if (!memcmp(p, "data", 4)) {
                pcm = data; pcmLen = ckSize;
            }
            p = data + ckSize + (ckSize & 1);
        }
        if (channels < 1 || channels > 2 || (bits != 8 && bits != 16)) {
            free(raw); return false;
        }
    } else {
        bits = 8; channels = 1;
    }

    const int frameBytes = (bits / 8) * channels;
    const int frames = (int)(pcmLen / (size_t)frameBytes);
    if (frames <= 0 || frames > MAX_SAMPLE_LEN) { free(raw); return false; }
    int16_t *mono = (int16_t *)malloc((size_t)frames * sizeof (int16_t));
    if (!mono) { free(raw); return false; }
    for (int i = 0; i < frames; i++) {
        int sum = 0;
        for (int c = 0; c < channels; c++) {
            const uint8_t *q = pcm + (size_t)i * frameBytes + (size_t)c * (bits / 8);
            int v = (bits == 16) ? (int)(int16_t)rd16le(q) : ((int)q[0] - 128) * 256;
            sum += v;
        }
        mono[i] = (int16_t)(sum / channels);
    }

    /* Derive a short FT2-style name from the filename (without extension). */
    const char *slash = strrchr(path, '/');
#ifdef _WIN32
    const char *bslash = strrchr(path, '\\');
    if (bslash && (!slash || bslash > slash)) slash = bslash;
#endif
    const char *base = slash ? slash + 1 : path;
    char smpName[23] = {0}, insName[23] = {0};
    size_t n = strlen(base);
    const char *dot = strrchr(base, '.');
    if (dot) n = (size_t)(dot - base);
    if (n > 22) n = 22;
    memcpy(smpName, base, n);
    memcpy(insName, base, n);

    if (instr[ins] == NULL) {
        instr[ins] = (instr_t *)calloc(1, sizeof (instr_t));
        if (!instr[ins]) { free(mono); free(raw); return false; }
        instr[ins]->numSamples = 1;
        instr[ins]->midiChannel = 16;
        for (int i = 0; i < 96; i++) instr[ins]->note2SampleLUT[i] = (uint8_t)smp;
    }
    sample_t *s = &instr[ins]->smp[smp];
    lockMixerCallback();
    if (s->origDataPtr && !s->isFixed) free(s->origDataPtr);
    memset(s, 0, sizeof (*s));
    if (!allocateSmpData(s, frames, true)) {
        unlockMixerCallback(); free(mono); free(raw); return false;
    }
    for (int i = 0; i < frames; i++) {
        int16_t v = mono[i];
        memcpy(s->dataPtr + (size_t)i * 2, &v, 2);
    }
    s->length = frames;
    s->flags = SAMPLE_16BIT;
    s->volume = 64;
    s->panning = 128;
    strcpy(s->name, smpName);
    fixSample(s);
    if (instr[ins]->numSamples <= smp) instr[ins]->numSamples = (int16_t)(smp + 1);
    unlockMixerCallback();
    strcpy(song.instrName[ins], insName);
    editor.curInstr = (uint8_t)ins;
    free(mono);
    free(raw);
    setSongModifiedFlag();
    ELOG("INFO", "loaded sample %s -> instr %d slot %d (%d frames, %d Hz)",
         path, ins, smp, frames, rate);
    return true;
}

/* Export the sample as a 16-bit mono PCM WAV file. */
bool ft2scope_save_sample_file(int ins, int smp, const char *path)
{
    sample_t *s = editorSample(ins, smp);
    if (!s || !s->dataPtr || s->length <= 0 || !path || !path[0]) return false;
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    const uint32_t dataBytes = (uint32_t)s->length * 2;
    uint8_t hdr[44] = {0};
    memcpy(hdr, "RIFF", 4);
    hdr[4] = (uint8_t)((36 + dataBytes) & 255);
    hdr[5] = (uint8_t)((36 + dataBytes) >> 8);
    hdr[6] = (uint8_t)((36 + dataBytes) >> 16);
    hdr[7] = (uint8_t)((36 + dataBytes) >> 24);
    memcpy(hdr + 8, "WAVE", 4);
    memcpy(hdr + 12, "fmt ", 4);
    hdr[16] = 16;                 /* PCM chunk size */
    hdr[20] = 1;                  /* PCM */
    hdr[22] = 1;                  /* mono */
    hdr[24] = 0x44, hdr[25] = 0xAC, hdr[26] = 0, hdr[27] = 0; /* 44100 Hz */
    hdr[28] = 0x88, hdr[29] = 0x58, hdr[30] = 0x01, hdr[31] = 0; /* byte rate */
    hdr[32] = 2; hdr[33] = 0;     /* block align */
    hdr[34] = 16; hdr[35] = 0;    /* bits per sample */
    memcpy(hdr + 36, "data", 4);
    memcpy(hdr + 40, &dataBytes, 4);
    fwrite(hdr, 1, sizeof (hdr), f);
    int16_t *data = (int16_t *)malloc((size_t)s->length * sizeof (int16_t));
    if (data) {
        const int n = ft2scope_get_sample_data(ins, smp, data, s->length);
        fwrite(data, 2, (size_t)n, f);
        free(data);
    }
    fclose(f);
    ELOG("INFO", "saved sample instr %d slot %d -> %s", ins, smp, path);
    return true;
}
