/*
 * tracker_api.h - C++ view of the tracker editing API exported by
 * engine_glue.c.  The engine data structures themselves stay private to C.
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>

/* Flags from ft2_config.h (mirrored so the C++ front-end can read/edit
   FT2ScopeCfg without pulling in the C engine headers). */
#define FT2_DONT_SHOW_IMPORT_WARNING_FLAG    64
#define FT2_DONT_SHOW_NOT_YET_APPLIED_WARNING_FLAG   32
#define FT2_NO_VOLRAMP_FLAG                  1
#define FT2_BITDEPTH_16                      2
#define FT2_BITDEPTH_32                      4
#define FT2_BUFFSIZE_512                     8
#define FT2_BUFFSIZE_1024                    16
#define FT2_BUFFSIZE_2048                    32
#define FT2_LINED_SCOPES                     128
#define FT2_HARDWARE_MOUSE                   2
#define FT2_STRETCH_IMAGE                    4
#define FT2_USE_OS_MOUSE_POINTER             8
#define FT2_PRECISE_BPM                      16
#define FT2_WINSIZE_AUTO                     1
#define FT2_WINSIZE_1X                       2
#define FT2_WINSIZE_2X                       4
#define FT2_WINSIZE_3X                       8
#define FT2_WINSIZE_4X                       16
#define FT2_PIXEL_FILTER                     32
#define FT2_FORCE_VSYNC_OFF                  64
#define FT2_START_IN_FULLSCR                 128

#ifdef __cplusplus
extern "C" {
#endif
int  ft2scope_get_num_channels(void);
bool ft2scope_ensure_pattern(int pat);
int  ft2scope_get_pattern_count(void);
int  ft2scope_get_pattern_rows(int pat);
void ft2scope_set_pattern_rows(int pat, int rows);
int  ft2scope_get_order_at(int pos);
void ft2scope_set_order_at(int pos, int pat);
int  ft2scope_get_loop_start(void);
void ft2scope_set_loop_start(int pos);
void ft2scope_set_order_length(int n);
int  ft2scope_get_edit_pattern(void);
void ft2scope_set_edit_pattern(int pat);
int  ft2scope_get_octave(void);
void ft2scope_set_octave(int oct);
int  ft2scope_get_current_instrument(void);
void ft2scope_set_current_instrument(int ins);
int  ft2scope_get_note(int pat, int ch, int row, int field);
void ft2scope_set_note(int pat, int ch, int row, int field, int value);
void ft2scope_clear_note(int pat, int ch, int row);
bool ft2scope_key_to_note(int scancode, int *noteOut);
void ft2scope_preview_note(int ch, int ins, int note);
void ft2scope_set_bpm(int bpm);
void ft2scope_set_speed(int speed);
int  ft2scope_get_global_volume(void);
void ft2scope_set_global_volume(int vol);
int  ft2scope_get_instrument_count(void);
const char *ft2scope_get_instrument_name(int ins);
int  ft2scope_get_play_mode(void);
int  ft2scope_is_modified(void);
void ft2scope_play_song_from_start(void);
void ft2scope_play_song_from_cursor(int order, int row);
void ft2scope_play_pattern_loop(int patternNum, int row);
void ft2scope_play_row(int patternNum, int row);
bool ft2scope_save_module(const char *path);

/* Complete ft2-clone FT2.CFG mirror (1736 bytes, packed exactly like config_t
   in ft2_config.h).  Exposing the whole struct guarantees that every ft2-clone
   setting can be read, edited and saved without losing any field. */
#pragma pack(push, 1)
typedef struct FT2ScopeHighScore {
    uint8_t nameLen;
    char name[22];
    int32_t score;
    uint8_t level;
} FT2ScopeHighScore;

typedef struct FT2ScopePal16 {
    uint8_t r, g, b;
} FT2ScopePal16;

typedef struct FT2ScopeCfg {
    char cfgID[35];
    uint16_t version;
    uint32_t audioFreq;
    int16_t utEnhet, masterVol, inputVol, inputDev;
    uint8_t interpolation, internMode, stereoMode;
    uint8_t specialFlags2;
    uint8_t dontShowAgainFlags;
    int16_t inEnhet, sbPort, sbDMA, sbHiDMA, sbInt, sbOutFilter;
    uint8_t true16Bit, ptnStretch, ptnHex, ptnInstrZero, ptnFrmWrk, ptnLineLight, ptnShowVolColumn, ptnChnNumbers;
    int16_t ptnLineLightStep, ptnFont, ptnAcc;
    FT2ScopePal16 userPal[16];
    uint16_t comMacro[10], volMacro[10];
    uint8_t multiRec, multiKeyJazz, multiEdit, multiRecChn[32], recRelease, recQuant;
    int16_t recQuantRes;
    uint8_t recTrueInsert;
    int16_t recMIDIChn;
    uint8_t recMIDIAllChn, recMIDITransp;
    int16_t recMIDITranspVal;
    uint8_t recMIDIVelocity, recMIDIAftert;
    int16_t recMIDIVolSens;
    uint8_t ptnAlternativeLayout, smpCutToBuffer, ptnCutToBuffer, killNotesOnStopPlay;
    uint8_t specialFlags;
    uint8_t windowFlags;
    uint8_t modulesPathLen;
    char modulesPath[80];
    uint8_t instrPathLen;
    char instrPath[80];
    uint8_t samplesPathLen;
    char samplesPath[80];
    uint8_t patternsPathLen;
    char patternsPath[80];
    uint8_t tracksPathLen;
    char tracksPath[80];
    uint8_t id_FastLogo, id_TritonProd;
    int16_t cfg_StdPalNum;
    uint8_t cfg_AutoSave;
    int16_t smpEd_SampleNote;
    FT2ScopeHighScore NI_HighScore[10];
    int16_t NI_NumPlayers, NI_Speed;
    uint8_t NI_Surround, NI_Grid, NI_Wrap;
    int32_t NI_HighScoreChecksum;
    int16_t mouseType, mouseAnimType, mouseSpeed, keyLayout, boostLevel, stdEnvPoints[6][2][12][2];
    uint16_t stdVolEnvLength[6], stdVolEnvSustain[6], stdVolEnvLoopStart[6], stdVolEnvLoopEnd[6];
    uint16_t stdPanEnvLength[6], stdPanEnvSustain[6], stdPanEnvLoopStart[6], stdPanEnvLoopEnd[6];
    uint16_t stdFadeout[6], stdVibRate[6], stdVibDepth[6], stdVibSweep[6], stdVibType[6];
    uint16_t stdVolEnvFlags[6], stdPanEnvFlags[6];
    int16_t antStars, ptnMaxChannels;
    uint16_t sampleRates[16];
    uint8_t cfg_OverwriteWarning;
    int16_t cfg_SortPriority, cfg_DPMIMemLimit;
    uint8_t cfg_DPMIMemLimitEnabled;
    uint8_t audioInputFreq;
} FT2ScopeCfg;
#pragma pack(pop)

void ft2scope_get_ft2cfg(FT2ScopeCfg *out);
void ft2scope_set_ft2cfg(const FT2ScopeCfg *in); /* copies + applies live effects */
void ft2scope_save_ft2cfg(void);
void ft2scope_reset_ft2cfg(void);
void ft2scope_reload_ft2cfg(void);
const char *ft2scope_config_path(void);
void ft2scope_rescan_audio_devices(void);
int  ft2scope_audio_device_count(int isInput);
const char *ft2scope_audio_device_name(int isInput, int index);
int  ft2scope_get_audio_device(int isInput);
void ft2scope_set_audio_device(int isInput, int index);
void ft2scope_apply_audio_settings(void);

/* ---- Extended FT2 pattern editing ------------------------------------ */
enum {
    FT2_CLIP_TRACK = 0,
    FT2_CLIP_PATTERN = 1,
    FT2_CLIP_BLOCK = 2
};
enum {
    FT2_CLIP_CUT = 0,
    FT2_CLIP_COPY = 1,
    FT2_CLIP_PASTE = 2,
    FT2_CLIP_POROUS = 3
};
enum {
    FT2_CLEAR_NOTE = 1,
    FT2_CLEAR_INSTR = 2,
    FT2_CLEAR_VOL = 4,
    FT2_CLEAR_EFX = 8,
    FT2_CLEAR_EFXDATA = 16
};
void ft2scope_clear_fields(int pat, int ch, int row, int mask);
void ft2scope_insert_note(int pat, int ch, int row);
void ft2scope_delete_note(int pat, int ch, int row);
void ft2scope_insert_line(int pat, int row);
void ft2scope_delete_line(int pat, int row);
void ft2scope_clipboard(int scope, int action, int pat, int ch, int row,
                        int ch2, int row2);
void ft2scope_transpose(int scope, int curInsOnly, int delta, int pat,
                        int ch, int row, int ch2, int row2);
void ft2scope_scale_volume(int scope, int percent, int pat, int ch, int row,
                           int ch2, int row2);
void ft2scope_undo_push(void);
void ft2scope_undo(void);
void ft2scope_redo(void);
int  ft2scope_can_undo(void);
int  ft2scope_can_redo(void);
int  ft2scope_get_macro(int idx, int isVol);
void ft2scope_set_macro(int idx, int isVol, int val);
int  ft2scope_get_edit_step(void);
void ft2scope_set_edit_step(int step);
void ft2scope_undo_push_ex(int pat);
void ft2scope_insert_order(int pos);
void ft2scope_delete_order(int pos);
void ft2scope_interpolate(int scope, int pat, int ch, int row, int ch2, int row2);
void ft2scope_move_block(int pat, int ch1, int row1, int ch2, int row2,
                         int dstCh, int dstRow);

/* Active FT2 palette entry (0..15) as 8-bit RGB, from video.palette. */
void ft2scope_get_palette_color(int idx, uint8_t rgb[3]);
/* Instrument / sample editor access */
int  ft2scope_get_instrument_num_samples(int ins);
void ft2scope_get_sample_info(int ins, int smp, char *name, int nameCap,
                              int *volume, int *panning, int *finetune,
                              int *relativeNote, int *length, int *loopStart,
                              int *loopLength, int *flags);
int  ft2scope_get_sample_data(int ins, int smp, int16_t *out, int maxFrames);
void ft2scope_set_sample_volume(int ins, int smp, int value);
void ft2scope_set_sample_panning(int ins, int smp, int value);
void ft2scope_set_sample_finetune(int ins, int smp, int value);
void ft2scope_set_sample_relative_note(int ins, int smp, int value);
void ft2scope_set_sample_loop(int ins, int smp, int start, int length, int flags);
void ft2scope_preview_sample(int ins, int smp, int note);
bool ft2scope_load_sample_file(int ins, int smp, const char *path);
bool ft2scope_save_sample_file(int ins, int smp, const char *path);
void ft2scope_set_sample_name(int ins, int smp, const char *name);
void ft2scope_set_instrument_name(int ins, const char *name);
#ifdef __cplusplus
}
#endif

/* Field indices inside a note_t cell (FT2 column order). */
enum {
    FT2_FIELD_NOTE = 0,
    FT2_FIELD_INSTR = 1,
    FT2_FIELD_VOL = 2,
    FT2_FIELD_EFX = 3,
    FT2_FIELD_EFXDATA = 4,
    FT2_FIELD_COUNT = 5
};

/* playMode values returned by ft2scope_get_play_mode(). */
enum {
    FT2_PLAY_IDLE = 0,
    FT2_PLAY_EDIT = 1,
    FT2_PLAY_SONG = 2,
    FT2_PLAY_PATT = 3,
    FT2_PLAY_RECSONG = 4,
    FT2_PLAY_RECPATT = 5
};
