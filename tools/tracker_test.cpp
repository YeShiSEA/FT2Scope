/* tracker_test.cpp - headless regression for the FT2 editing API. */
#include <SDL2/SDL.h>
#include "../src/tracker_api.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

extern "C" {
int  ft2scope_init_engine(const char *);
void ft2scope_shutdown_engine(void);
void ft2scope_stop(void);
int  ft2scope_get_num_channels(void);
int  ft2scope_get_order_length(void);
int  ft2scope_get_current_order(void);
int  ft2scope_get_current_row(void);
int  ft2scope_is_playing(void);
void ft2scope_set_channel_mute(int ch, bool mute);
bool ft2scope_get_channel_mute(int ch);
const char *ft2scope_get_song_name(void);
}

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { \
    printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); failures++; \
} else { printf("ok: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(int argc, char **argv)
{
    if (SDL_Init(SDL_INIT_AUDIO | SDL_INIT_EVENTS | SDL_INIT_VIDEO) != 0)
    {
        printf("FAIL: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    const char *mod = argc > 1 ? argv[1]
        : "/home/sb/keygen/ACME - GetSmile kg (long).xm";
    CHECK(ft2scope_init_engine(mod) == 0, "engine init");

    const int len = ft2scope_get_order_length();
    CHECK(len > 1, "song length = %d", len);

    /* ---- read / write a pattern cell ---------------------------------- */
    const int pat = ft2scope_get_order_at(0);
    CHECK(ft2scope_ensure_pattern(pat), "ensure pattern %d", pat);
    const int nch = ft2scope_get_num_channels();
    const int rows = ft2scope_get_pattern_rows(pat);
    const int oldNote = ft2scope_get_note(pat, 0, 0, FT2_FIELD_NOTE);
    const int oldIns  = ft2scope_get_note(pat, 0, 0, FT2_FIELD_INSTR);
    printf("info: pattern=%d channels=%d rows=%d old note=%d instr=%d\n",
           pat, nch, rows, oldNote, oldIns);

    ft2scope_set_note(pat, 0, 0, FT2_FIELD_NOTE, 49);   /* C-4 */
    ft2scope_set_note(pat, 0, 0, FT2_FIELD_INSTR, 7);
    ft2scope_set_note(pat, 0, 0, FT2_FIELD_VOL, 0x32);
    ft2scope_set_note(pat, 0, 0, FT2_FIELD_EFX, 0xA);
    ft2scope_set_note(pat, 0, 0, FT2_FIELD_EFXDATA, 0x12);
    CHECK(ft2scope_get_note(pat, 0, 0, FT2_FIELD_NOTE) == 49, "note write/read");
    CHECK(ft2scope_get_note(pat, 0, 0, FT2_FIELD_INSTR) == 7, "instr write/read");
    CHECK(ft2scope_get_note(pat, 0, 0, FT2_FIELD_VOL) == 0x32, "volume write/read");
    CHECK(ft2scope_get_note(pat, 0, 0, FT2_FIELD_EFX) == 0xA, "effect write/read");
    CHECK(ft2scope_get_note(pat, 0, 0, FT2_FIELD_EFXDATA) == 0x12, "effect data write/read");

    /* ---- order list --------------------------------------------------- */
    const int oldPat1 = ft2scope_get_order_at(1);
    ft2scope_set_order_at(1, 12);
    CHECK(ft2scope_get_order_at(1) == 12, "order write/read");
    ft2scope_set_order_at(1, oldPat1);
    ft2scope_set_order_length(len - 1);
    CHECK(ft2scope_get_order_length() == len - 1, "song length change");
    ft2scope_set_order_length(len);
    CHECK(ft2scope_get_order_length() == len, "song length restore");

    /* ---- playback modes ----------------------------------------------- */
    ft2scope_play_song_from_cursor(5, 33);
    CHECK(ft2scope_is_playing() && ft2scope_get_current_order() == 5 &&
          ft2scope_get_current_row() == 33, "play from cursor order=5 row=33 "
          "(got order=%d row=%d)", ft2scope_get_current_order(),
          ft2scope_get_current_row());

    ft2scope_play_pattern_loop(pat, 2);
    CHECK(ft2scope_get_play_mode() == FT2_PLAY_PATT && ft2scope_get_current_row() == 2,
          "pattern loop mode=%d row=%d", ft2scope_get_play_mode(),
          ft2scope_get_current_row());

    ft2scope_play_song_from_start();
    CHECK(ft2scope_get_play_mode() == FT2_PLAY_SONG && ft2scope_get_current_order() == 0,
          "play from start (mode=%d order=%d)", ft2scope_get_play_mode(),
          ft2scope_get_current_order());

    /* stop via the old API is still used by the toolbar */
    ft2scope_stop();
    CHECK(ft2scope_get_play_mode() == FT2_PLAY_IDLE, "stop");

    /* ---- FT2 note-key mapping ----------------------------------------- */
    int note = -1;
    const bool got = ft2scope_key_to_note(SDL_SCANCODE_Z, &note); /* Z = C+octave */
    CHECK(got && note == 1 + ft2scope_get_octave() * 12,
          "scancode Z -> note %d (octave %d)", note, ft2scope_get_octave());
    CHECK(!ft2scope_key_to_note(SDL_SCANCODE_A, &note), "scancode A is not a note");

    /* ---- save / reload ------------------------------------------------ */
    const char *out = "/tmp/ft2scope_tracker_test.xm";
    CHECK(ft2scope_save_module(out), "save module to %s", out);
    FILE *f = fopen(out, "rb");
    CHECK(f != nullptr, "saved file exists");
    if (f)
    {
        char hdr[18] = {};
        fread(hdr, 1, 17, f);
        fclose(f);
        CHECK(memcmp(hdr, "Extended Module: ", 17) == 0, "saved file is XM");
    }

    /* ---- channel mute ------------------------------------------------- */
    /* Regression: channel mute used to write channel[].mute (instrument mute)
       instead of editor.channelMuted[], so muting one cell did not silence the
       voice and the last channel could stay silent after "Enable all". */
    for (int ch = 0; ch < nch; ch++)
        ft2scope_set_channel_mute(ch, false);
    for (int ch = 0; ch < nch; ch++)
        CHECK(!ft2scope_get_channel_mute(ch), "enable all unmutes channel %d", ch + 1);
    if (nch > 0)
    {
        ft2scope_set_channel_mute(nch - 1, true);
        CHECK(ft2scope_get_channel_mute(nch - 1), "last channel can be muted");
        for (int ch = 0; ch < nch - 1; ch++)
            CHECK(!ft2scope_get_channel_mute(ch), "muting last channel leaves channel %d on", ch + 1);
        ft2scope_set_channel_mute(nch - 1, false);
        CHECK(!ft2scope_get_channel_mute(nch - 1), "last channel can be re-enabled");
    }


    /* ---- extended FT2 editing primitives ------------------------------ */
    {
        const int tpat = 200; /* scratch pattern outside the order list */
        CHECK(ft2scope_ensure_pattern(tpat), "ensure scratch pattern %d", tpat);
        const int tc = std::min(nch, 4);

        /* clear_fields mask */
        ft2scope_set_note(tpat, 0, 0, FT2_FIELD_NOTE, 49);
        ft2scope_set_note(tpat, 0, 0, FT2_FIELD_INSTR, 3);
        ft2scope_set_note(tpat, 0, 0, FT2_FIELD_VOL, 0x40);
        ft2scope_set_note(tpat, 0, 0, FT2_FIELD_EFX, 0x1);
        ft2scope_set_note(tpat, 0, 0, FT2_FIELD_EFXDATA, 0x23);
        ft2scope_clear_fields(tpat, 0, 0, FT2_CLEAR_EFX | FT2_CLEAR_EFXDATA);
        CHECK(ft2scope_get_note(tpat, 0, 0, FT2_FIELD_NOTE) == 49 &&
              ft2scope_get_note(tpat, 0, 0, FT2_FIELD_EFX) == 0 &&
              ft2scope_get_note(tpat, 0, 0, FT2_FIELD_EFXDATA) == 0,
              "clear_fields efx mask preserves note/instr/vol");

        /* undo / redo */
        ft2scope_undo();
        CHECK(ft2scope_get_note(tpat, 0, 0, FT2_FIELD_EFX) == 0x1 &&
              ft2scope_get_note(tpat, 0, 0, FT2_FIELD_EFXDATA) == 0x23,
              "undo restores cleared effect");
        ft2scope_redo();
        CHECK(ft2scope_get_note(tpat, 0, 0, FT2_FIELD_EFX) == 0,
              "redo re-applies clear");

        /* insert_note / delete_note affect only one channel */
        ft2scope_set_note(tpat, 0, 1, FT2_FIELD_NOTE, 51);
        ft2scope_set_note(tpat, 1, 1, FT2_FIELD_NOTE, 53);
        ft2scope_insert_note(tpat, 0, 0);
        CHECK(ft2scope_get_note(tpat, 0, 0, FT2_FIELD_NOTE) == 0 &&
              ft2scope_get_note(tpat, 0, 1, FT2_FIELD_NOTE) == 49 &&
              ft2scope_get_note(tpat, 0, 2, FT2_FIELD_NOTE) == 51 &&
              ft2scope_get_note(tpat, 1, 1, FT2_FIELD_NOTE) == 53,
              "insert_note shifts only channel 1");
        ft2scope_delete_note(tpat, 0, 0);
        CHECK(ft2scope_get_note(tpat, 0, 0, FT2_FIELD_NOTE) == 49 &&
              ft2scope_get_note(tpat, 0, 1, FT2_FIELD_NOTE) == 51,
              "delete_note shifts channel 1 back");

        /* insert_line / delete_line affect all channels */
        ft2scope_insert_line(tpat, 0);
        CHECK(ft2scope_get_note(tpat, 0, 0, FT2_FIELD_NOTE) == 0 &&
              ft2scope_get_note(tpat, 0, 1, FT2_FIELD_NOTE) == 49 &&
              ft2scope_get_note(tpat, 1, 2, FT2_FIELD_NOTE) == 53,
              "insert_line shifts all channels");
        ft2scope_delete_line(tpat, 0);
        CHECK(ft2scope_get_note(tpat, 0, 0, FT2_FIELD_NOTE) == 49 &&
              ft2scope_get_note(tpat, 1, 1, FT2_FIELD_NOTE) == 53,
              "delete_line shifts all channels back");

        /* clipboard: track copy/paste & block cut/paste */
        ft2scope_clipboard(FT2_CLIP_TRACK, FT2_CLIP_COPY, tpat, 0, 0, 0, 0);
        ft2scope_clipboard(FT2_CLIP_TRACK, FT2_CLIP_PASTE, tpat, 1, 0, 1, 0);
        CHECK(ft2scope_get_note(tpat, 1, 0, FT2_FIELD_NOTE) == 49,
              "track copy/paste copies entire channel");
        ft2scope_clipboard(FT2_CLIP_BLOCK, FT2_CLIP_COPY, tpat, 0, 0, 0, 1);
        ft2scope_clipboard(FT2_CLIP_BLOCK, FT2_CLIP_CUT, tpat, 0, 0, 0, 1);
        CHECK(ft2scope_get_note(tpat, 0, 0, FT2_FIELD_NOTE) == 0 &&
              ft2scope_get_note(tpat, 0, 1, FT2_FIELD_NOTE) == 0,
              "block cut clears source");
        ft2scope_clipboard(FT2_CLIP_BLOCK, FT2_CLIP_PASTE, tpat, 2, 5, 2, 5);
        CHECK(ft2scope_get_note(tpat, 2, 5, FT2_FIELD_NOTE) == 49 &&
              ft2scope_get_note(tpat, 2, 6, FT2_FIELD_NOTE) == 51,
              "block paste restores copied rows");

        /* transpose (all instruments vs current instrument) */
        ft2scope_set_note(tpat, 0, 10, FT2_FIELD_NOTE, 49);
        ft2scope_set_note(tpat, 0, 10, FT2_FIELD_INSTR, 3);
        ft2scope_set_note(tpat, 1, 10, FT2_FIELD_NOTE, 49);
        ft2scope_set_note(tpat, 1, 10, FT2_FIELD_INSTR, 4);
        ft2scope_set_current_instrument(3);
        ft2scope_transpose(FT2_CLIP_PATTERN, 1, 2, tpat, 0, 0, 0, 0);
        CHECK(ft2scope_get_note(tpat, 0, 10, FT2_FIELD_NOTE) == 51 &&
              ft2scope_get_note(tpat, 1, 10, FT2_FIELD_NOTE) == 49,
              "transpose curInstrOnly changes only instrument 3");
        ft2scope_transpose(FT2_CLIP_TRACK, 0, -1, tpat, 0, 0, 0, 0);
        CHECK(ft2scope_get_note(tpat, 0, 10, FT2_FIELD_NOTE) == 50 &&
              ft2scope_get_note(tpat, 0, 0, FT2_FIELD_NOTE) == 0,
              "track transpose ignores empty notes");

        /* volume scaling */
        ft2scope_set_note(tpat, 0, 0, FT2_FIELD_VOL, 0x40); /* set volume 0x30 */
        ft2scope_scale_volume(FT2_CLIP_TRACK, 50, tpat, 0, 0, 0, 0);
        CHECK(ft2scope_get_note(tpat, 0, 0, FT2_FIELD_VOL) == 0x28,
              "volume scale 50%% halves FT2 set-volume 0x30 -> 0x18 (0x28)");
        ft2scope_set_note(tpat, 0, 0, FT2_FIELD_VOL, 0x81); /* fine slide down */
        ft2scope_scale_volume(FT2_CLIP_TRACK, 50, tpat, 0, 0, 0, 0);
        CHECK(ft2scope_get_note(tpat, 0, 0, FT2_FIELD_VOL) == 0x81,
              "volume scale leaves non-volume commands untouched");

        /* macros */
        ft2scope_set_macro(0, 0, 0x0A12);
        ft2scope_set_macro(0, 1, 0x32);
        CHECK(ft2scope_get_macro(0, 0) == 0x0A12 && ft2scope_get_macro(0, 1) == 0x32,
              "command/volume macro write/read");

        /* edit step */
        ft2scope_set_edit_step(3);
        CHECK(ft2scope_get_edit_step() == 3, "edit step set/read");
        ft2scope_set_edit_step(1);

        /* order insert / delete */
        {
            const int oldLen = ft2scope_get_order_length();
            const int oldPat = ft2scope_get_order_at(1);
            ft2scope_insert_order(1);
            CHECK(ft2scope_get_order_length() == oldLen + 1 &&
                  ft2scope_get_order_at(1) == 255, "insert order entry");
            ft2scope_delete_order(1);
            CHECK(ft2scope_get_order_length() == oldLen &&
                  ft2scope_get_order_at(1) == oldPat, "delete order entry");
        }

        /* interpolate volume (keyframe ramp) */
        ft2scope_set_note(tpat, 0, 20, FT2_FIELD_VOL, 0x10);
        ft2scope_set_note(tpat, 0, 24, FT2_FIELD_VOL, 0x50);
        ft2scope_interpolate(FT2_CLIP_BLOCK, tpat, 0, 20, 0, 24);
        CHECK(ft2scope_get_note(tpat, 0, 22, FT2_FIELD_VOL) == 0x30,
              "interpolate volume 0x10..0x50 midpoint = 0x30");

        /* move block */
        ft2scope_set_note(tpat, 1, 30, FT2_FIELD_NOTE, 57);
        ft2scope_set_note(tpat, 1, 31, FT2_FIELD_NOTE, 59);
        ft2scope_move_block(tpat, 1, 30, 1, 31, 2, 40);
        CHECK(ft2scope_get_note(tpat, 1, 30, FT2_FIELD_NOTE) == 0 &&
              ft2scope_get_note(tpat, 2, 40, FT2_FIELD_NOTE) == 57 &&
              ft2scope_get_note(tpat, 2, 41, FT2_FIELD_NOTE) == 59,
              "move block shifts source and writes destination");

        /* sample load / export / naming */
        {
            const char *wav = "/tmp/ft2scope_test_sample.wav";
            FILE *wf = fopen(wav, "wb");
            if (wf) {
                uint8_t hdr[44] = {0};
                memcpy(hdr, "RIFF", 4); hdr[4] = 36 + 16;
                memcpy(hdr + 8, "WAVE", 4); memcpy(hdr + 12, "fmt ", 4);
                hdr[16] = 16; hdr[20] = 1; hdr[22] = 1;
                hdr[24] = 0x44; hdr[25] = 0xAC;
                hdr[28] = 0x88; hdr[29] = 0x58; hdr[30] = 1;
                hdr[32] = 2; hdr[34] = 16;
                memcpy(hdr + 36, "data", 4); hdr[40] = 16;
                int16_t tone[8];
                for (int i = 0; i < 8; i++) tone[i] = (int16_t)(i * 1000 - 3500);
                fwrite(hdr, 1, 44, wf);
                fwrite(tone, 2, 8, wf);
                fclose(wf);
                CHECK(ft2scope_load_sample_file(1, 0, wav),
                      "load PCM WAV into instrument 1 slot 0");
                int len = 0, ls = 0, ll = 0, fl = 0;
                char sname[32] = "";
                ft2scope_get_sample_info(1, 0, sname, sizeof(sname),
                                         nullptr, nullptr, nullptr, nullptr,
                                         &len, &ls, &ll, &fl);
                CHECK(len == 8, "loaded sample length = %d", len);
                ft2scope_set_sample_name(1, 0, "Kick");
                ft2scope_set_instrument_name(1, "Drums");
                ft2scope_get_sample_info(1, 0, sname, sizeof(sname),
                                         nullptr, nullptr, nullptr, nullptr,
                                         nullptr, nullptr, nullptr, nullptr);
                CHECK(strcmp(sname, "Kick") == 0, "sample name set/read");
                CHECK(strcmp(ft2scope_get_instrument_name(1), "Drums") == 0,
                      "instrument name set/read");
                const char *wavOut = "/tmp/ft2scope_test_sample_out.wav";
                CHECK(ft2scope_save_sample_file(1, 0, wavOut), "export sample WAV");
                FILE *chk = fopen(wavOut, "rb");
                if (chk) {
                    char tag[5] = {};
                    fread(tag, 1, 4, chk);
                    fclose(chk);
                    CHECK(strcmp(tag, "RIFF") == 0, "exported WAV header");
                }
            }
        }
        (void)tc;
    }

    /* restore original note so the test does not leave the module dirty */
    ft2scope_set_note(pat, 0, 0, FT2_FIELD_NOTE, oldNote);
    ft2scope_set_note(pat, 0, 0, FT2_FIELD_INSTR, oldIns);
    ft2scope_shutdown_engine();
    SDL_Quit();
    printf("\n%s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
    return failures ? 1 : 0;
}
