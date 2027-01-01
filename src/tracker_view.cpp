/*
 * tracker_view.cpp - FT2-style pattern manager and pattern editor.
 *
 * Everything drawn here is driven directly by ft2-clone's song/editor state.
 * Editing changes the same note_t cells the replayer reads, so a note typed
 * while stopped is audible the instant playback starts at that row.
 */
#include "tracker_view.h"
#include "bitmap_font.h"
#include "applog.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

extern "C" {
int  ft2scope_get_num_channels(void);
int  ft2scope_get_order_length(void);
int  ft2scope_get_current_order(void);
int  ft2scope_get_current_row(void);
int  ft2scope_get_bpm(void);
int  ft2scope_get_speed(void);
void ft2scope_set_channel_mute(int ch, bool mute);
bool ft2scope_get_channel_mute(int ch);
void ft2scope_get_ft2cfg(FT2ScopeCfg *out);
void ft2scope_get_palette_color(int idx, uint8_t rgb[3]);
}

namespace FT2Scope {
namespace {

constexpr int kMgrW = 250;
constexpr int kMaxTrackerChannels = 32;
constexpr int kRowH = 15;
constexpr int kHeadH = 19;
constexpr int kGutterW = 34;
constexpr int kCellW = 112;
constexpr int kFieldW[FT2_FIELD_COUNT] = {36, 20, 20, 14, 22};

/* FT2 palette colours for the pattern editor, refreshed from the active
   FT2.CFG palette preset / user palette so the Layout appearance settings
   take effect live on the canvas. */
struct EditorPalette {
    uint32_t bg, bgAlt, patText, blkMark, blkText, desktop, fore, head;
    bool lineLight, hexRows, showZero, showVol, chNumbers, stretch;
    int lineStep, font;
    int rowH, cellW, fieldW[FT2_FIELD_COUNT];
    int fieldCount;
};
static uint32_t palRgb(int idx)
{
    uint8_t rgb[3] = {0, 0, 0};
    ft2scope_get_palette_color(idx, rgb);
    return ((uint32_t)rgb[0] << 16) | ((uint32_t)rgb[1] << 8) | rgb[2];
}
static uint32_t dim(uint32_t c, int factor)
{
    int r = ((c >> 16) & 255) * factor / 256;
    int g = ((c >> 8) & 255) * factor / 256;
    int b = (c & 255) * factor / 256;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
}
static EditorPalette readEditorPalette()
{
    FT2ScopeCfg ucfg;
    ft2scope_get_ft2cfg(&ucfg);
    EditorPalette p;
    uint32_t desk = palRgb(4), forgr = palRgb(5), bck = palRgb(0), patt = palRgb(1);
    p.bg = dim(bck, 210);
    /* Keep the editor dark & readable across all 12 FT2 presets. */
    if (((p.bg >> 16) & 255) + ((p.bg >> 8) & 255) + (p.bg & 255) > 330)
        p.bg = 0x0B1020;
    p.bgAlt = dim(desk, 170);
    p.patText = patt;
    if (((p.patText >> 16) & 255) + ((p.patText >> 8) & 255) + (p.patText & 255) < 210)
        p.patText = 0xDCE4F5;
    p.blkMark = dim(palRgb(2), 210);
    p.blkText = palRgb(3);
    p.desktop = desk;
    p.fore = forgr;
    p.head = dim(desk, 130);
    p.lineLight = ucfg.ptnLineLight != 0;
    p.hexRows = ucfg.ptnHex != 0;
    p.showZero = ucfg.ptnInstrZero != 0;
    p.showVol = ucfg.ptnShowVolColumn != 0;
    p.chNumbers = ucfg.ptnChnNumbers != 0;
    p.stretch = ucfg.ptnStretch != 0;
    p.lineStep = std::max(1, (int)ucfg.ptnLineLightStep);
    p.font = ucfg.ptnFont;
    p.rowH = p.stretch ? 20 : kRowH;
    p.fieldCount = p.showVol ? FT2_FIELD_COUNT : (FT2_FIELD_COUNT - 1);
    int fieldW[FT2_FIELD_COUNT] = {kFieldW[0], kFieldW[1], kFieldW[2], kFieldW[3], kFieldW[4]};
    p.cellW = 0;
    for (int i = 0; i < p.fieldCount; i++) { p.fieldW[i] = fieldW[i]; p.cellW += fieldW[i]; }
    return p;
}

const char *kNoteNames[12] = {
    "C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-"
};
const char kHex[] = "0123456789ABCDEF";

/* Pre-built strings: the grid draws up to 1200 cells per frame, so no
   per-cell allocation is allowed on the hot path. */
struct TextTable
{
    char note[98][5];
    char hex[256][3];
    TextTable()
    {
        for (int i = 0; i < 98; i++)
            snprintf(note[i], sizeof (note[i]), "???");
        snprintf(note[0], sizeof (note[0]), "...");
        snprintf(note[97], sizeof (note[97]), "===");
        for (int n = 1; n <= 96; n++)
            snprintf(note[n], sizeof (note[n]), "%s%02d",
                     kNoteNames[(n - 1) % 12], (n - 1) / 12);
        for (int v = 0; v < 256; v++)
        {
            hex[v][0] = kHex[(v >> 4) & 15];
            hex[v][1] = kHex[v & 15];
            hex[v][2] = 0;
        }
    }
};
const TextTable kText;

const char *noteText(int n)
{
    if (n < 0 || n > 97) return "???";
    return kText.note[n];
}

const char *hexText(int v, bool allowZero)
{
    if (v == 0 && !allowZero) return "..";
    return kText.hex[v & 255];
}

int hexDigit(SDL_Keycode k)
{
    if (k >= SDLK_0 && k <= SDLK_9) return k - SDLK_0;
    if (k >= SDLK_a && k <= SDLK_f) return k - SDLK_a + 10;
    return -1;
}

} // namespace

void TrackerView::selectOrder(int order)
{
    const int len = std::max(1, ft2scope_get_order_length());
    m_order = std::clamp(order, 0, len - 1);
    syncPattern();
}

void TrackerView::syncPattern()
{
    const int pat = ft2scope_get_order_at(m_order);
    m_pattern = std::clamp(pat, 0, 255);
    ft2scope_ensure_pattern(m_pattern);
    ft2scope_set_edit_pattern(m_pattern);
    const int rows = ft2scope_get_pattern_rows(m_pattern);
    m_row = std::clamp(m_row, 0, rows - 1);
    ensureVisible();
}

void TrackerView::setRow(int row)
{
    const int rows = ft2scope_get_pattern_rows(m_pattern);
    m_row = std::clamp(row, 0, rows - 1);
    ensureVisible();
}

void TrackerView::setFollowSong(bool on)
{
    if (m_follow.enabled() == on) return;
    m_follow.setEnabled(on);
    AppLog::add("tracker", "INFO", "follow song = %s", on ? "on" : "off");
}

void TrackerView::followPlayback()
{
    const int mode = ft2scope_get_play_mode();
    const int len = std::max(1, ft2scope_get_order_length());
    const int playOrder = std::clamp(ft2scope_get_current_order(), 0, len - 1);
    const bool patternLoop = (mode == FT2_PLAY_PATT || mode == FT2_PLAY_RECPATT);

    int newOrder = m_order, newRow = m_row;
    if (!m_follow.update(mode, playOrder, ft2scope_get_current_row(), m_order,
                         patternLoop, newOrder, newRow))
        return;

    if (newOrder >= 0 && newOrder != m_order)
    {
        m_order = newOrder;
        syncPattern();
        AppLog::add("tracker", "DEBUG", "follow song: order %d (pattern %d)",
                    m_order, m_pattern);
    }
    if (newRow != m_row)
    {
        const int rows = std::max(1, ft2scope_get_pattern_rows(m_pattern));
        m_row = std::clamp(newRow, 0, rows - 1);
        /* Follow keeps the green play row centred instead of letting it stick
           to the top/bottom edge of the pattern grid. */
        centerRow(m_row);
        AppLog::add("tracker", "DEBUG", "follow song: row %02X (order %02X, top %d)",
                    m_row & 255, m_order & 255, m_topRow);
    }
}

void TrackerView::centerRow(int row)
{
    const int rows = std::max(1, ft2scope_get_pattern_rows(m_pattern));
    const int visibleRows = std::max(4, m_gridRowsVisible);
    m_topRow = centeredTopRow(row, visibleRows, rows);
}

void TrackerView::ensureVisible()
{
    const int visibleRows = std::max(4, m_gridRowsVisible);
    if (m_row < m_topRow) m_topRow = m_row;
    if (m_row >= m_topRow + visibleRows) m_topRow = m_row - visibleRows + 1;
    const int nch = std::max(1, ft2scope_get_num_channels());
    const int visibleCh = std::max(1, m_gridChVisible);
    if (m_ch < m_chScroll) m_chScroll = m_ch;
    if (m_ch >= m_chScroll + visibleCh) m_chScroll = m_ch - visibleCh + 1;
    m_chScroll = std::clamp(m_chScroll, 0, std::max(0, nch - visibleCh));
}

void TrackerView::moveRow(int delta, bool wrap)
{
    const int rows = ft2scope_get_pattern_rows(m_pattern);
    if (wrap)
        m_row = (m_row + delta + rows) % rows;
    else
        m_row = std::clamp(m_row + delta, 0, rows - 1);
    m_nibble = 0;
    ensureVisible();
}

void TrackerView::moveField(int delta)
{
    int f = m_field + delta;
    if (f < 0)
    {
        f = FT2_FIELD_COUNT - 1;
        moveChannel(-1);
    }
    else if (f >= FT2_FIELD_COUNT)
    {
        f = 0;
        moveChannel(1);
    }
    m_field = f;
    m_nibble = 0;
}

void TrackerView::moveChannel(int delta)
{
    const int nch = std::max(1, ft2scope_get_num_channels());
    m_ch = std::clamp(m_ch + delta, 0, nch - 1);
    m_field = FT2_FIELD_NOTE;
    m_nibble = 0;
    ensureVisible();
}

int TrackerView::editStep() const { return ft2scope_get_edit_step(); }

void TrackerView::enterNote(int note)
{
    if (note > 96) return;
    ft2scope_undo_push_ex(m_pattern);
    ft2scope_set_note(m_pattern, m_ch, m_row, FT2_FIELD_NOTE, note);
    AppLog::add("tracker", "DEBUG", "note %d -> ch=%d row=%d pat=%d",
                note, m_ch + 1, m_row, m_pattern);
    const int ins = ft2scope_get_current_instrument();
    if (note > 0 && note < 97 && ins > 0 && ft2scope_get_play_mode() == FT2_PLAY_IDLE)
        ft2scope_preview_note(m_ch, ins, note);
    moveRow(editStep(), true);
}

void TrackerView::enterHex(int digit)
{
    if (m_field == FT2_FIELD_NOTE)
        return;
    const int old = ft2scope_get_note(m_pattern, m_ch, m_row, m_field);
    int val = old;
    bool advance = false;
    if (m_field == FT2_FIELD_EFX)             // one hex character
    {
        val = digit;
        advance = true;
    }
    else if (m_nibble == 0)                   // high nibble first
    {
        val = (digit << 4) | (old & 0x0F);
        m_nibble = 1;
    }
    else
    {
        val = (old & 0xF0) | digit;
        m_nibble = 0;
        advance = true;
    }
    ft2scope_undo_push_ex(m_pattern);
    ft2scope_set_note(m_pattern, m_ch, m_row, m_field, val);
    AppLog::add("tracker", "DEBUG", "hex field=%d value=%02X -> ch=%d row=%d pat=%d",
                m_field, val, m_ch + 1, m_row, m_pattern);
    if (advance)
        moveRow(editStep(), true);
}

void TrackerView::clearCell()
{
    ft2scope_undo_push_ex(m_pattern);
    ft2scope_clear_note(m_pattern, m_ch, m_row);
    m_nibble = 0;
}

void TrackerView::insertRow(bool insert)
{
    if (insert) ft2scope_insert_line(m_pattern, m_row);
    else        ft2scope_delete_line(m_pattern, m_row);
    AppLog::add("tracker", "INFO", "%s row %d in pattern %d",
                insert ? "insert" : "delete", m_row, m_pattern);
}

void TrackerView::markReset()
{
    m_markActive = false;
    m_dragMove = false;
    m_markX1 = m_markX2 = m_ch;
    m_markY1 = m_markY2 = m_row;
    m_anchorCh = m_ch;
    m_anchorRow = m_row;
}

void TrackerView::markBlock(int ch, int row, int ch2, int row2)
{
    m_markActive = true;
    m_markX1 = std::min(ch, ch2);
    m_markX2 = std::max(ch, ch2);
    m_markY1 = std::min(row, row2);
    m_markY2 = std::max(row, row2);
    m_markX1 = std::clamp(m_markX1, 0, std::max(0, ft2scope_get_num_channels() - 1));
    m_markX2 = std::clamp(m_markX2, 0, std::max(0, ft2scope_get_num_channels() - 1));
    const int rows = std::max(1, ft2scope_get_pattern_rows(m_pattern));
    m_markY1 = std::clamp(m_markY1, 0, rows - 1);
    m_markY2 = std::clamp(m_markY2, 0, rows - 1);
}

void TrackerView::markExtend(int dch, int drow)
{
    if (!m_markActive)
    {
        m_markX1 = m_markX2 = m_ch;
        m_markY1 = m_markY2 = m_row;
        m_markActive = true;
    }
    const int nch = std::max(1, ft2scope_get_num_channels());
    const int rows = std::max(1, ft2scope_get_pattern_rows(m_pattern));
    m_markX2 = std::clamp(m_markX2 + dch, 0, nch - 1);
    m_markY2 = std::clamp(m_markY2 + drow, 0, rows - 1);
    m_ch = m_markX2;
    m_row = m_markY2;
    ensureVisible();
}

void TrackerView::clipOrTranspose(int scope, int action, int curInsOnly, int delta)
{
    if (scope == FT2_CLIP_BLOCK && !m_markActive)
        markBlock(m_ch, m_row, m_ch, m_row);
    const int x2 = (scope == FT2_CLIP_BLOCK) ? m_markX2 : m_ch;
    const int y2 = (scope == FT2_CLIP_BLOCK) ? m_markY2 : m_row;
    const int x1 = (scope == FT2_CLIP_BLOCK) ? m_markX1 : m_ch;
    const int y1 = (scope == FT2_CLIP_BLOCK) ? m_markY1 : 0;
    if (action >= 0)
        ft2scope_clipboard(scope, action, m_pattern, x1, y1, x2, y2);
    if (delta != 0)
        ft2scope_transpose(scope, curInsOnly, delta, m_pattern, x1, y1, x2, y2);
    if (action == FT2_CLIP_CUT) markReset();
}

void TrackerView::jumpToChannel(int ch)
{
    const int nch = std::max(1, ft2scope_get_num_channels());
    m_ch = std::clamp(ch, 0, nch - 1);
    m_field = FT2_FIELD_NOTE;
    m_nibble = 0;
    ensureVisible();
}

void TrackerView::jumpFraction(int idx)
{
    const int rows = std::max(1, ft2scope_get_pattern_rows(m_pattern));
    const int pos = m_ptnJumpPos[idx] >= 0 ? m_ptnJumpPos[idx] : (rows * idx / 4);
    m_row = std::clamp(pos, 0, rows - 1);
    m_nibble = 0;
    ensureVisible();
}

bool TrackerView::handleKey(const SDL_KeyboardEvent &e, TrackerAction &action)
{
    action = TrackerAction::None;

    const SDL_Keycode k = e.keysym.sym;
    const Uint16 mod = e.keysym.mod;
    const bool shift = (mod & KMOD_SHIFT) != 0;
    const bool ctrl = (mod & (KMOD_LCTRL | KMOD_RCTRL)) != 0;
    const bool alt = (mod & (KMOD_LALT | KMOD_RALT)) != 0;
    const SDL_Scancode sc = e.keysym.scancode;
    const int len = std::max(1, ft2scope_get_order_length());

    /* ---- FT2 transport keys -------------------------------------------
       Right Ctrl       : play song from current order/row
       Shift+Right Ctrl : play song from the beginning
       Right Alt        : play current pattern (loop)
       Space / Esc      : stop
       Ctrl+Enter       : play from cursor, Shift+Enter: play pattern      */
    if (sc == SDL_SCANCODE_RCTRL) { action = shift ? TrackerAction::PlayStart : TrackerAction::PlayCursor; return true; }
    if (sc == SDL_SCANCODE_RALT && !ctrl) { action = TrackerAction::PlayPattern; return true; }
    if (k == SDLK_SPACE || k == SDLK_ESCAPE) { action = TrackerAction::Stop; return true; }
    if (ctrl && !alt && !shift && k == SDLK_RETURN) { action = TrackerAction::PlayCursor; return true; }
    if (shift && !ctrl && !alt && k == SDLK_RETURN) { action = TrackerAction::PlayPattern; return true; }

    /* ---- global shortcuts & undo/redo --------------------------------- */
    if (ctrl && alt)
    {
        if (k == SDLK_z) { ft2scope_undo(); return true; }
        if (k == SDLK_y) { ft2scope_redo(); return true; }
        if (k == SDLK_a) { menuSelectAll(); return true; }
        if (k == SDLK_UP)    { menuMoveBlock(0, -1); return true; }
        if (k == SDLK_DOWN)  { menuMoveBlock(0, +1); return true; }
        if (k == SDLK_LEFT)  { menuMoveBlock(-1, 0); return true; }
        if (k == SDLK_RIGHT) { menuMoveBlock(+1, 0); return true; }
    }
    if (shift && ctrl && !alt && k == SDLK_m) { menuInvertMutes(); return true; }
    if (shift && !ctrl && !alt && k == SDLK_m) { menuMuteChannel(m_ch, !ft2scope_get_channel_mute(m_ch)); return true; }
    if (shift && !ctrl && !alt && k == SDLK_u) { menuUnmuteAll(); return true; }
    if (shift && !ctrl && !alt && k == SDLK_i) { menuInterpolate(); return true; }
    if (ctrl && !alt && !shift)
    {
        if (k == SDLK_s) { action = TrackerAction::Save; return true; }
        if (k == SDLK_o) { action = TrackerAction::Open; return true; }
        if (k == SDLK_d) { action = TrackerAction::ToggleDetach; return true; }
        if (k == SDLK_l) { action = TrackerAction::ToggleLog; return true; }
        if (k == SDLK_f) { toggleFollowSong(); action = TrackerAction::ToggleFollow; return true; }
        if (k == SDLK_z) { ft2scope_undo(); return true; }
        if (k == SDLK_y) { ft2scope_redo(); return true; }
        if (k == SDLK_v) { ft2scope_scale_volume(FT2_CLIP_PATTERN, 75, m_pattern, 0, 0, 0, 0); return true; }
        if (k == SDLK_LEFT || k == SDLK_RIGHT)   // change current pattern number
        {
            const int pat = std::clamp(m_pattern + (k == SDLK_RIGHT ? 1 : -1), 0, 255);
            ft2scope_ensure_pattern(pat);
            m_pattern = pat;
            ft2scope_set_edit_pattern(pat);
            for (int o = 0; o < len; o++)
                if (ft2scope_get_order_at(o) == pat) { m_order = o; break; }
            return true;
        }
    }

    /* ---- F1..F8: octave / cut-copy-paste / transpose ------------------
       Modifiers select the scope: none=octave, Shift=track, Ctrl=pattern,
       Alt=block.  F1/F2 transpose all instruments, F7/F8 current instr.,
       F3/F4/F5 cut/copy/paste, F6 porous paste.                          */
    if (k >= SDLK_F1 && k <= SDLK_F8)
    {
        int scope = -1, clip = -1, curIns = 0, delta = 0;
        if (!shift && !ctrl && !alt)
        {
            ft2scope_set_octave(k - SDLK_F1);
            return true;
        }
        if (shift && !ctrl && !alt) scope = FT2_CLIP_TRACK;
        else if (ctrl && !shift && !alt) scope = FT2_CLIP_PATTERN;
        else if (alt && !shift && !ctrl) scope = FT2_CLIP_BLOCK;
        if (scope >= 0)
        {
            switch (k)
            {
                case SDLK_F1: delta = -1; break;
                case SDLK_F2: delta = +1; break;
                case SDLK_F3: clip = FT2_CLIP_CUT; break;
                case SDLK_F4: clip = FT2_CLIP_COPY; break;
                case SDLK_F5: clip = FT2_CLIP_PASTE; break;
                case SDLK_F6: clip = FT2_CLIP_POROUS; break;
                case SDLK_F7: curIns = 1; delta = -1; break;
                case SDLK_F8: curIns = 1; delta = +1; break;
            }
            clipOrTranspose(scope, clip, curIns, delta);
            return true;
        }
    }

    /* ---- F9..F12: pattern quarter jumps + order list editing ---------- */
    if (k >= SDLK_F9 && k <= SDLK_F12)
    {
        const int idx = k - SDLK_F9;
        const int rows = std::max(1, ft2scope_get_pattern_rows(m_pattern));
        auto jumpPos = [&]() {
            return m_ptnJumpPos[idx] >= 0 ? m_ptnJumpPos[idx] : (rows * idx / 4);
        };
        if (shift && alt) { m_ptnJumpPos[idx] = m_row; return true; }
        if (shift && !ctrl && !alt) { setRow(jumpPos()); action = TrackerAction::PlayPattern; return true; }
        if (ctrl && !shift && !alt) {
            if (idx == 0) {
                ft2scope_delete_order(m_order);
                m_order = std::clamp(m_order, 0, std::max(0, ft2scope_get_order_length() - 1));
                syncPattern();
            } else if (idx == 1) {
                ft2scope_insert_order(m_order);
                syncPattern();
            } else if (idx == 2 || idx == 3) {
                const int pat = std::clamp((int)ft2scope_get_order_at(m_order) +
                                           (idx == 3 ? 1 : -1), 0, 255);
                ft2scope_ensure_pattern(pat);
                ft2scope_set_order_at(m_order, pat);
                syncPattern();
            }
            return true;
        }
        if (!shift && !ctrl && !alt) jumpFraction(idx);
        return true;
    }

    /* ---- Alt + letter: jump to channel 0..15 (FT2 native) ------------- */
    if (alt && !ctrl)
    {
        static const struct { SDL_Keycode key; int ch; } chKeys[] = {
            {SDLK_q,0},{SDLK_w,1},{SDLK_e,2},{SDLK_r,3},{SDLK_t,4},{SDLK_y,5},
            {SDLK_u,6},{SDLK_i,7},{SDLK_a,8},{SDLK_s,9},{SDLK_d,10},{SDLK_f,11},
            {SDLK_g,12},{SDLK_h,13},{SDLK_j,14},{SDLK_k,15}
        };
        if (!shift)
        {
            for (const auto &ck : chKeys)
                if (k == ck.key) { jumpToChannel(ck.ch); return true; }
        }
        if (k == SDLK_v && !shift)
        {
            const int x2 = m_markActive ? m_markX2 : m_ch;
            const int y2 = m_markActive ? m_markY2 : m_row;
            const int x1 = m_markActive ? m_markX1 : m_ch;
            const int y1 = m_markActive ? m_markY1 : m_row;
            ft2scope_scale_volume(FT2_CLIP_BLOCK, 75, m_pattern, x1, y1, x2, y2);
            return true;
        }
        /* Alt+1..0 write command/volume macro; Shift+Alt+1..0 reads it. */
        if (k >= SDLK_1 && k <= SDLK_9 || k == SDLK_0)
        {
            const int idx = (k == SDLK_0) ? 9 : (k - SDLK_1);
            if (shift)
            {
                ft2scope_undo_push_ex(m_pattern);
                const int com = ft2scope_get_macro(idx, 0);
                ft2scope_set_note(m_pattern, m_ch, m_row, FT2_FIELD_EFX, (com >> 8) & 0xF);
                ft2scope_set_note(m_pattern, m_ch, m_row, FT2_FIELD_EFXDATA, com & 0xFF);
                ft2scope_set_note(m_pattern, m_ch, m_row, FT2_FIELD_VOL, ft2scope_get_macro(idx, 1));
            }
            else
            {
                const int com = (ft2scope_get_note(m_pattern, m_ch, m_row, FT2_FIELD_EFX) << 8) |
                                 ft2scope_get_note(m_pattern, m_ch, m_row, FT2_FIELD_EFXDATA);
                ft2scope_set_macro(idx, 0, com);
                ft2scope_set_macro(idx, 1, ft2scope_get_note(m_pattern, m_ch, m_row, FT2_FIELD_VOL));
            }
            return true;
        }
        /* Alt+arrows mark a block */
        if (k == SDLK_UP) { markExtend(0, -1); action = TrackerAction::Consumed; return true; }
        if (k == SDLK_DOWN) { markExtend(0, +1); action = TrackerAction::Consumed; return true; }
        if (k == SDLK_LEFT) { markExtend(-1, 0); action = TrackerAction::Consumed; return true; }
        if (k == SDLK_RIGHT) { markExtend(+1, 0); action = TrackerAction::Consumed; return true; }
    }

    /* ---- Shift modifiers: instrument / song position / delete / scale - */
    if (shift && !ctrl && !alt)
    {
        if (k == SDLK_UP || k == SDLK_DOWN)
        {
            ft2scope_set_current_instrument(std::clamp(
                ft2scope_get_current_instrument() + (k == SDLK_DOWN ? 1 : -1), 0, 128));
            return true;
        }
        if (k == SDLK_LEFT || k == SDLK_RIGHT)
        {
            m_order = std::clamp(m_order + (k == SDLK_RIGHT ? 1 : -1), 0, len - 1);
            syncPattern();
            return true;
        }
        if (k == SDLK_TAB) { moveChannel(-1); action = TrackerAction::Consumed; return true; }
        if (k == SDLK_INSERT) { insertRow(true); action = TrackerAction::Consumed; return true; }
        if (k == SDLK_BACKSPACE) { insertRow(false); action = TrackerAction::Consumed; return true; }
        if (k == SDLK_DELETE)
        {
            ft2scope_clear_fields(m_pattern, m_ch, m_row,
                FT2_CLEAR_NOTE | FT2_CLEAR_INSTR | FT2_CLEAR_VOL |
                FT2_CLEAR_EFX | FT2_CLEAR_EFXDATA);
            action = TrackerAction::Consumed;
            return true;
        }
        if (k == SDLK_v)
        {
            ft2scope_scale_volume(FT2_CLIP_TRACK, 75, m_pattern, m_ch, 0, m_ch, 0);
            return true;
        }
    }

    /* ---- Numpad selects instrument bank ------------------------------- */
    if (k >= SDLK_KP_0 && k <= SDLK_KP_9)
    {
        const int base = (ft2scope_get_current_instrument() / 10) * 10;
        int ins = base + (k - SDLK_KP_0);
        if (ins == 0) ins = 10;
        ft2scope_set_current_instrument(std::clamp(ins, 0, 128));
        return true;
    }
    if (k == SDLK_LEFTBRACKET || k == SDLK_RIGHTBRACKET)
    {
        ft2scope_set_current_instrument(std::clamp(ft2scope_get_current_instrument() +
            (k == SDLK_RIGHTBRACKET ? 1 : -1), 0, 128));
        return true;
    }

    /* ---- navigation --------------------------------------------------- */
    if (k == SDLK_UP) { moveRow(-1, true); action = TrackerAction::Consumed; return true; }
    if (k == SDLK_DOWN) { moveRow(1, true); action = TrackerAction::Consumed; return true; }
    if (k == SDLK_PAGEUP) { moveRow(-16, false); action = TrackerAction::Consumed; return true; }
    if (k == SDLK_PAGEDOWN) { moveRow(16, false); action = TrackerAction::Consumed; return true; }
    if (k == SDLK_HOME) { setRow(0); action = TrackerAction::Consumed; return true; }
    if (k == SDLK_END)
    {
        setRow(ft2scope_get_pattern_rows(m_pattern) - 1);
        action = TrackerAction::Consumed;
        return true;
    }
    if (k == SDLK_LEFT) { moveField(-1); action = TrackerAction::Consumed; return true; }
    if (k == SDLK_RIGHT) { moveField(1); action = TrackerAction::Consumed; return true; }
    if (k == SDLK_TAB) { moveChannel(shift ? -1 : 1); action = TrackerAction::Consumed; return true; }

    /* ---- insert / delete / clear (FT2 semantics) ---------------------- */
    if (k == SDLK_INSERT) { ft2scope_insert_note(m_pattern, m_ch, m_row); action = TrackerAction::Consumed; return true; }
    if (k == SDLK_DELETE)
    {
        int mask = 0;
        if (alt)       mask = FT2_CLEAR_EFX | FT2_CLEAR_EFXDATA;
        else if (ctrl) mask = FT2_CLEAR_VOL | FT2_CLEAR_EFX | FT2_CLEAR_EFXDATA;
        else if (shift) mask = FT2_CLEAR_NOTE | FT2_CLEAR_INSTR | FT2_CLEAR_VOL |
                               FT2_CLEAR_EFX | FT2_CLEAR_EFXDATA;
        else if (m_field == FT2_FIELD_NOTE)    mask = FT2_CLEAR_NOTE | FT2_CLEAR_INSTR;
        else if (m_field == FT2_FIELD_INSTR)   mask = FT2_CLEAR_INSTR;
        else if (m_field == FT2_FIELD_VOL)     mask = FT2_CLEAR_VOL;
        else                                   mask = FT2_CLEAR_EFX | FT2_CLEAR_EFXDATA;
        ft2scope_clear_fields(m_pattern, m_ch, m_row, mask);
        action = TrackerAction::Consumed;
        return true;
    }
    if (k == SDLK_BACKSPACE) { ft2scope_delete_note(m_pattern, m_ch, m_row); action = TrackerAction::Consumed; return true; }

    /* ---- note entry & hex digits -------------------------------------- */
    if (m_field == FT2_FIELD_NOTE)
    {
        int note = 0;
        if (ft2scope_key_to_note((int)sc, &note))
        {
            enterNote(note);
            action = TrackerAction::Consumed;
            return true;
        }
    }
    const int digit = hexDigit(k);
    if (digit >= 0 && m_field != FT2_FIELD_NOTE)
    {
        enterHex(digit);
        action = TrackerAction::Consumed;
        return true;
    }
    return false;
}

void TrackerView::nudgeChannelMute(int ch) const
{
    const bool enable = ft2scope_get_channel_mute(ch);
    if (m_onChannelMute) m_onChannelMute(ch, enable);
    else ft2scope_set_channel_mute(ch, !enable);
    AppLog::add("tracker", "INFO", "channel %d %s (header click)", ch + 1,
                enable ? "unmuted" : "muted");
}

/* ---- SDL self-drawn canvas rendering ---------------------------------- */
static inline void fillRect(SDL_Renderer *r, int x, int y, int w, int h, uint32_t rgb)
{
    SDL_SetRenderDrawColor(r, (rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, 255);
    SDL_Rect q = { x, y, w, h };
    SDL_RenderFillRect(r, &q);
}
static inline void drawLine(SDL_Renderer *r, int x1, int y1, int x2, int y2, uint32_t rgb)
{
    SDL_SetRenderDrawColor(r, (rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, 255);
    SDL_RenderDrawLine(r, x1, y1, x2, y2);
}
static inline bool inBox(int px, int py, int x, int y, int w, int h)
{
    return px >= x && px < x + w && py >= y && py < y + h;
}
static void miniButton(SDL_Renderer *r, int x, int y, int w, int h,
                       const char *label, const CanvasInput &in, bool &clicked)
{
    clicked = in.mouseClicked && inBox(in.mouseX, in.mouseY, x, y, w, h);
    fillRect(r, x, y, w, h, clicked ? 0x8CA8D8 : 0xC8D0DC);
    drawLine(r, x, y, x + w - 1, y, 0xFFFFFF);
    drawLine(r, x, y, x, y + h - 1, 0xFFFFFF);
    drawLine(r, x, y + h - 1, x + w, y + h - 1, 0x606878);
    drawLine(r, x + w - 1, y, x + w - 1, y + h, 0x606878);
    FT2Scope::drawBitmapText(r, x + (w - 6) / 2, y + (h - 7) / 2, label, 0x101820);
}

void TrackerView::drawPatternManager(SDL_Renderer *ren, int x, int y, int w, int h,
                                     const CanvasInput &in)
{
    const EditorPalette pm = readEditorPalette();
    fillRect(ren, x, y, w, h, pm.bg);
    drawLine(ren, x, y, x + w - 1, y, 0x80A0D0);
    drawLine(ren, x, y + h - 1, x + w - 1, y + h - 1, 0x406080);
    drawLine(ren, x, y, x, y + h - 1, 0x80A0D0);
    drawLine(ren, x + w - 1, y, x + w - 1, y + h - 1, 0x406080);

    const int tx = x + 6, ty = y + 4;
    FT2Scope::drawBitmapText(ren, tx + 2, ty, "Pattern manager", pm.patText);
    FT2Scope::drawBitmapText(ren, tx + 2, ty + 15, " #   Ptn Len", 0x8080A0);

    const int len = std::max(1, ft2scope_get_order_length());
    const int listTop = 31;
    const int kCtrlH = 168;
    const int listH = std::max(1, h - 31 - kCtrlH);
    const int visible = listH / 13;
    m_mgrScroll = std::clamp(m_mgrScroll, 0, std::max(0, len - visible));
    const int playOrder = ft2scope_get_current_order();
    const int pmode = ft2scope_get_play_mode();
    const bool playing = (pmode == FT2_PLAY_SONG || pmode == FT2_PLAY_RECSONG ||
                          pmode == FT2_PLAY_PATT || pmode == FT2_PLAY_RECPATT);

    for (int i = 0; i < visible && i + m_mgrScroll < len; i++) {
        const int o = i + m_mgrScroll;
        const int ry = y + listTop + i * 13;
        const int pat = ft2scope_get_order_at(o);
        const bool sel = (o == m_order);
        if (sel) fillRect(ren, tx, ry, w - 8, 12, 0x2A5AA8);
        else if (playing && o == playOrder) fillRect(ren, tx, ry, w - 8, 12, 0x185C20);
        char buf[40];
        snprintf(buf, sizeof (buf), "%02X   %02X  %02X", o & 255, pat & 255,
                 ft2scope_get_pattern_rows(pat));
        FT2Scope::drawBitmapText(ren, tx + 2, ry + 2, buf,
                                 sel ? 0xFFFFFF : 0xBEC8DC);
        if (in.mouseClicked && inBox(in.mouseX, in.mouseY, tx, ry, w - 8, 12)) {
            selectOrder(o);
            AppLog::add("tracker", "INFO", "selected order %d (pattern %d)", o, m_pattern);
        }
    }
    if (in.wheel != 0 && inBox(in.mouseX, in.mouseY, x, y, w, h))
        m_mgrScroll = std::clamp(m_mgrScroll - in.wheel, 0, std::max(0, len - visible));

    /* ---- lower control block (FT2 position-editor pushbuttons) -------- */
    const int cy = y + h - kCtrlH;
    drawLine(ren, x + 3, cy - 3, x + w - 3, cy - 3, 0x505078);

    struct NumRow {
        const char *label;
        int value;
        void (*setter)(int);
    };
    NumRow rows[] = {
        {"Songlen", ft2scope_get_order_length(), ft2scope_set_order_length},
        {"Restart", ft2scope_get_loop_start(),  ft2scope_set_loop_start},
        {"BPM",     ft2scope_get_bpm(),         ft2scope_set_bpm},
        {"Speed",   ft2scope_get_speed(),       ft2scope_set_speed},
        {"Follow",  m_follow.enabled() ? 1 : 0, nullptr},
        {"Patt",    m_pattern,                  nullptr},
        {"Len",     ft2scope_get_pattern_rows(m_pattern), nullptr},
        {"Octave",  ft2scope_get_octave(),      ft2scope_set_octave},
        {"Step",    editStep(),                 ft2scope_set_edit_step}
    };
    for (int i = 0; i < 9; i++) {
        const int ry = cy + 4 + i * 18;
        char buf[64];
        if (i == 4)
            snprintf(buf, sizeof (buf), "%-8s %s", rows[i].label,
                     m_follow.enabled() ? "ON " : "OFF");
        else
            snprintf(buf, sizeof (buf), "%-8s %3d", rows[i].label, rows[i].value);
        FT2Scope::drawBitmapText(ren, tx + 4, ry + 4, buf, 0xC8D2E6);

        bool cMinus = false, cPlus = false;
        miniButton(ren, x + w - 42, ry, 16, 15, "-", in, cMinus);
        miniButton(ren, x + w - 22, ry, 16, 15, "+", in, cPlus);
        if (i == 4) { if (cMinus || cPlus) setFollowSong(cPlus); continue; }
        if (i == 5) {
            if (cMinus || cPlus) {
                const int pat = std::clamp(m_pattern + (cPlus ? 1 : -1), 0, 255);
                ft2scope_ensure_pattern(pat);
                m_pattern = pat;
                ft2scope_set_edit_pattern(pat);
                for (int o = 0; o < len; o++)
                    if (ft2scope_get_order_at(o) == pat) { m_order = o; break; }
                AppLog::add("tracker", "INFO", "edit pattern = %d", pat);
            }
            continue;
        }
        if (i == 6) {
            if (cMinus || cPlus)
                ft2scope_set_pattern_rows(m_pattern, rows[i].value + (cPlus ? 1 : -1));
            continue;
        }
        if (cMinus || cPlus) rows[i].setter(rows[i].value + (cPlus ? 1 : -1));
    }
}

bool TrackerView::cellAt(int x, int y, int &ch, int &row) const
{
    if (x < m_gridOriginX || y < m_gridOriginY || m_gridCellW <= 0 || m_gridRowH <= 0)
        return false;
    const int c = (x - m_gridOriginX) / m_gridCellW;
    const int r = (y - m_gridOriginY) / m_gridRowH;
    if (c < 0 || c >= m_gridVisCh || r < 0 || r >= m_gridVisRows)
        return false;
    const int nch = std::max(1, ft2scope_get_num_channels());
    const int rows = std::max(1, ft2scope_get_pattern_rows(m_pattern));
    const int gch = c + m_chScroll;
    const int grow = m_gridBaseRow + r;
    if (gch >= nch || grow < 0 || grow >= rows) return false;
    ch = gch;
    row = grow;
    return true;
}

void TrackerView::drawGrid(SDL_Renderer *ren, int x, int y, int w, int h,
                           CanvasInput &in)
{
    const EditorPalette pal = readEditorPalette();
    const int rowH = m_rowH, cellW = m_cellW, headH = kHeadH, gutterW = kGutterW;
    fillRect(ren, x, y, w, h, pal.bg);
    const int ix = x + 2, iy = y + 2;
    const int iw = w - 4, ih = h - 4;

    const int nch = std::max(1, ft2scope_get_num_channels());
    const int rows = ft2scope_get_pattern_rows(m_pattern);
    const int visCh = m_gridChVisible;
    const int visRows = m_gridRowsVisible;
    m_chScroll = std::clamp(m_chScroll, 0, std::max(0, nch - visCh));
    m_topRow = std::clamp(m_topRow, 0, std::max(0, rows - visRows));

    auto cellX = [&](int c) { return ix + gutterW + c * cellW; };
    auto cellWFor = [&](int c) { return cellW + (c == visCh - 1 ? m_lastCellExtra : 0); };
    auto fieldWFor = [&](int c, int f) {
        const int total = std::max(1, pal.cellW);
        return std::max(6, (int)((long)pal.fieldW[f] * cellWFor(c) / total));
    };

    const int x0 = ix, y0 = iy;
    const int headY = y0 + headH;
    fillRect(ren, x0, y0, iw - 2, headH, pal.head);
    FT2Scope::drawBitmapText(ren, x0 + 4, y0 + 6, "Row", 0x9CA8C4);

    for (int c = 0; c < visCh; c++) {
        const int ch = c + m_chScroll;
        const int cx = cellX(c);
        const int cw = cellWFor(c);
        char buf[16];
        snprintf(buf, sizeof(buf), pal.chNumbers ? "%d" : "%02d", ch + 1);
        const bool muted = ch < nch && ft2scope_get_channel_mute(ch);
        FT2Scope::drawBitmapText(ren, cx + 4, y0 + 6, buf,
                                 muted ? 0xC83C3C : 0xBED2FF);
        if (in.mouseClicked && inBox(in.mouseX, in.mouseY, cx, y0, cw - 1, headH) && ch < nch)
            nudgeChannelMute(ch);
        drawLine(ren, cx - 1, y0, cx - 1, y + h - 4, 0x3C3C5A);
    }
    drawLine(ren, x0, headY - 1, x0 + iw - 2, headY - 1, 0x5A5A82);

    const int pmode = ft2scope_get_play_mode();
    const bool playing = (pmode == FT2_PLAY_SONG || pmode == FT2_PLAY_RECSONG ||
                          pmode == FT2_PLAY_PATT || pmode == FT2_PLAY_RECPATT);
    const int playRow = ft2scope_get_current_row();
    const int playOrd = ft2scope_get_current_order();
    const bool playHere = playing && (ft2scope_get_play_mode() == FT2_PLAY_PATT || playOrd == m_order);

    /* FT2 pins the green play row to the vertical middle of the grid. */
    const int midR = visRows / 2;
    const int baseRow = playHere ? (playRow - midR) : m_topRow;
    /* Cache exact geometry for hit-testing outside the render path
       (Note Properties / quick edit on click). */
    m_gridOriginX = ix + gutterW;
    m_gridOriginY = headY;
    m_gridBaseRow = baseRow;
    m_gridCellW = cellW;
    m_gridRowH = rowH;
    m_gridVisCh = visCh;
    m_gridVisRows = visRows;

    for (int r = 0; r < visRows; r++) {
        const int row = baseRow + r;
        if (row < 0 || row >= rows) continue;
        const int ry = headY + r * rowH;
        const bool greenRow = playHere && r == midR;
        if (greenRow) fillRect(ren, x0, ry, iw - 2, rowH, 0x145820);
        else if (pal.lineLight && (row % pal.lineStep) == 0)
            fillRect(ren, x0, ry, iw - 2, rowH, pal.bgAlt);
        if (row == m_row && row != (playHere ? playRow : -1))
            fillRect(ren, x0, ry, iw - 2, rowH, 0x1C2048);
        char rn[8];
        snprintf(rn, sizeof(rn), pal.hexRows ? "%02X" : "%02d", row & 255);
        FT2Scope::drawBitmapText(ren, x0 + 4, ry + 4, rn,
            greenRow ? 0x82FF82 : (row == m_row ? 0xFFFF5A : 0x6E7896));

        for (int c = 0; c < visCh; c++) {
            const int ch = c + m_chScroll;
            const int cx = cellX(c);
            const int cw = cellWFor(c);
            const bool cur = (row == m_row && ch == m_ch);
            const bool inMark = m_markActive && ch >= m_markX1 && ch <= m_markX2 &&
                                row >= m_markY1 && row <= m_markY2;
            if (inMark) fillRect(ren, cx, ry, cw - 1, rowH, pal.blkMark);
            int fx = 0;
            for (int f = 0; f < pal.fieldCount; f++) {
                const int fw = fieldWFor(c, f);
                const int v = ft2scope_get_note(m_pattern, ch, row, f);
                const char *txt;
                uint32_t col;
                switch (f) {
                    case FT2_FIELD_NOTE:  txt = noteText(v); col = pal.patText; break;
                    case FT2_FIELD_INSTR: txt = (v == 0 && !pal.showZero) ? ".." : hexText(v, true); col = 0xFFE15A; break;
                    case FT2_FIELD_VOL:   txt = hexText(v, false); col = 0x78E1FF; break;
                    case FT2_FIELD_EFX:   txt = v ? (kText.hex[v & 15] + 1) : "."; col = 0xFF82DC; break;
                    default:              txt = hexText(v, false); col = 0xFF966E; break;
                }
                if (cur && f == m_field && f < pal.fieldCount)
                    fillRect(ren, cx + fx, ry, fw, rowH, 0x2A5AA8);
                FT2Scope::drawBitmapText(ren, cx + fx + 2, ry + 4, txt,
                    (cur && f == m_field) ? (inMark ? pal.blkText : 0xFFFFFF) : col);
                fx += fw;
            }
            if (in.mouseClicked && inBox(in.mouseX, in.mouseY, cx, ry, cw - 1, rowH)) {
                if (in.keyCtrl && m_markActive) {
                    m_dragMove = true; /* Ctrl+drag moves the marked block */
                } else if (in.keyAlt || in.keyShift) {
                    m_anchorCh = ch; m_anchorRow = row;
                    markBlock(ch, row, ch, row);
                    m_ch = ch; m_row = row;
                } else {
                    const int rel = in.mouseX - cx;
                    int nf = 0, acc = 0;
                    for (int f = 0; f < pal.fieldCount; f++) {
                        const int fw = fieldWFor(c, f);
                        if (rel < acc + fw) { nf = f; break; }
                        acc += fw;
                    }
                    m_row = row; m_ch = ch; m_field = nf; m_nibble = 0;
                    m_anchorCh = ch; m_anchorRow = row;
                    markReset();
                    ensureVisible();
                    AppLog::add("tracker", "DEBUG", "cursor ch=%d row=%d field=%d", ch + 1, row, nf);
                }
            }
            if (in.mouseDoubleClicked && inBox(in.mouseX, in.mouseY, cx, ry, cw - 1, rowH)) {
                in.doubleCh = ch;
                in.doubleRow = row;
                m_row = row; m_ch = ch;
            }
        }
        drawLine(ren, x0 + gutterW, ry + rowH - 1, x0 + iw - 2, ry + rowH - 1, 0x101024);
    }

    /* Map a pointer position inside the grid to a (channel, row) cell. */
    auto hoverCell = [&](int &chOut, int &rowOut) -> bool {
        if (!inBox(in.mouseX, in.mouseY, x0 + gutterW, headY,
                   iw - gutterW - 2, ih - headH))
            return false;
        const int mx = in.mouseX - (x0 + gutterW);
        int c = 0, acc = 0;
        for (; c < visCh; c++) {
            if (mx < acc + cellWFor(c)) break;
            acc += cellWFor(c);
        }
        if (c >= visCh) c = visCh - 1;
        const int r = (in.mouseY - headY) / rowH + baseRow;
        chOut = c + m_chScroll;
        rowOut = r;
        return chOut >= 0 && chOut < nch && rowOut >= 0 && rowOut < rows;
    };

    /* Row-number gutter: click/drag selects whole rows (OpenMPT style). */
    if ((in.mouseClicked || (in.mouseDown && in.mouseDragging)) &&
        inBox(in.mouseX, in.mouseY, x0, headY, gutterW, ih - headH)) {
        const int row = (in.mouseY - headY) / rowH + baseRow;
        if (row >= 0 && row < rows) {
            m_anchorRow = row;
            markBlock(0, row, nch - 1, row);
            m_row = row;
        }
    }
    /* Drag selection / Ctrl+drag block move. */
    int hoverCh = -1, hoverRow = -1;
    if (in.mouseDown && in.mouseDragging && hoverCell(hoverCh, hoverRow)) {
        if (m_dragMove) {
            m_ch = hoverCh; m_row = hoverRow;
        } else {
            m_ch = hoverCh; m_row = hoverRow;
            markBlock(m_anchorCh, m_anchorRow, hoverCh, hoverRow);
        }
    }
    if (in.mouseReleased && m_dragMove) {
        m_dragMove = false;
        if (hoverCell(hoverCh, hoverRow) && m_markActive) {
            ft2scope_move_block(m_pattern, m_markX1, m_markY1, m_markX2, m_markY2,
                                hoverCh, hoverRow);
            markBlock(hoverCh, hoverRow,
                      hoverCh + (m_markX2 - m_markX1), hoverRow + (m_markY2 - m_markY1));
            m_ch = hoverCh; m_row = hoverRow;
            AppLog::add("tracker", "INFO", "drag-moved block to ch=%d row=%d", hoverCh + 1, hoverRow);
        }
    }
    /* Wheel: rows; Shift+wheel: channels. */
    if (in.wheel != 0 && inBox(in.mouseX, in.mouseY, x, y, w, h)) {
        if (in.keyShift) m_chScroll = std::clamp(m_chScroll + in.wheel, 0, std::max(0, nch - visCh));
        else if (!playHere) m_topRow = std::clamp(m_topRow + in.wheel, 0, std::max(0, rows - visRows));
    }
    /* Horizontal channel scrollbar. */
    if (nch > visCh) {
        const int sy = y + h - 11;
        const int sx = x0 + gutterW, sw = iw - gutterW - 2;
        fillRect(ren, sx, sy, sw, 9, 0x303050);
        const int thumbW = std::max(24, sw * visCh / nch);
        const int thumbX = sx + (sw - thumbW) * m_chScroll / std::max(1, nch - visCh);
        fillRect(ren, thumbX, sy, thumbW, 9, 0x8898C0);
        if (in.mouseClicked && inBox(in.mouseX, in.mouseY, sx, sy, sw, 9)) {
            if (in.mouseX < thumbX) m_chScroll = std::max(0, m_chScroll - visCh);
            else if (in.mouseX > thumbX + thumbW)
                m_chScroll = std::clamp(m_chScroll + visCh, 0, nch - visCh);
        }
    }
}

void TrackerView::layout(int w, int h)
{
    if (w < 80 || h < 60) return;
    const EditorPalette pal = readEditorPalette();
    m_rowH = pal.rowH;
    m_mgrW = std::min(250.0f, std::max(150.0f, w * 0.26f));
    const int gridX = (int)m_mgrW + 4;
    const int gridW = std::max(64, w - gridX);
    /* FT2 places the two-row oscilloscope framework directly above the
       pattern columns (81px of 400px in original FT2; ~2 x 38px cells).
       When the scope is detached, the pattern grid takes the full height. */
    m_scopeH = m_detachedScope ? 0 : std::clamp((int)(h * 0.24f), 76, 160);
    m_splitY = m_scopeH ? (m_scopeH + 4) : 0;
    const int gridH = std::max(48, h - m_splitY);

    const int iw = gridW - 4;
    const int ih = gridH - 4;
    const int availW = std::max(40, iw - kGutterW - 2);
    m_gridRowsVisible = std::max(1, (ih - kHeadH - 16) / m_rowH);

    static const int kMaxChans[4] = {4, 6, 8, 12};
    FT2ScopeCfg ucfg;
    ft2scope_get_ft2cfg(&ucfg);
    const int maxCh = kMaxChans[std::clamp((int)ucfg.ptnMaxChannels, 0, 3)];
    const int nch = std::max(1, ft2scope_get_num_channels());
    int vis = std::max(1, (availW + kCellW - 1) / kCellW);
    vis = std::min(vis, std::min(maxCh, nch));
    vis = std::clamp(vis, 1, kMaxTrackerChannels);
    m_cellW = availW / vis;
    m_lastCellExtra = availW - m_cellW * vis;
    m_gridChVisible = vis;
    m_chScroll = std::clamp(m_chScroll, 0, std::max(0, nch - vis));
    const int rows = std::max(1, ft2scope_get_pattern_rows(m_pattern));
    m_topRow = std::clamp(m_topRow, 0, std::max(0, rows - m_gridRowsVisible));
}

static inline uint64_t tMix(uint64_t h, uint64_t v)
{
    h ^= (v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2));
    return h;
}

void TrackerView::drawCached(SDL_Surface *cacheSurf, SDL_Renderer *cacheRen, int w, int h,
                             CanvasInput &in, bool &outChanged)
{
    outChanged = false;
    if (cacheSurf && cacheRen && w >= 80 && h >= 60) {
        layout(w, h);
        followPlayback();
    }
    if (!cacheSurf || !cacheRen || w < 80 || h < 60) {
        draw(cacheRen, 0, 0, w, h, in);
        outChanged = true;
        return;
    }
    const EditorPalette pal = readEditorPalette();
    uint64_t k = 0xcbf29ce484222325ULL;
    k = tMix(k, (uint64_t)w); k = tMix(k, (uint64_t)h);
    k = tMix(k, (uint64_t)in.mouseX); k = tMix(k, (uint64_t)in.mouseY);
    const int ints[] = { m_order, m_pattern, m_row, m_ch, m_field, m_nibble,
        m_topRow, m_chScroll, m_mgrScroll, (int)m_mgrW, m_cellW, m_lastCellExtra,
        m_scopeH, m_splitY, (int)m_detachedScope, m_rowH, m_gridRowsVisible,
        m_gridChVisible, (int)m_markActive, m_markX1, m_markY1, m_markX2, m_markY2,
        m_anchorCh, m_anchorRow, (int)m_dragMove, m_ptnJumpPos[0], m_ptnJumpPos[1],
        m_ptnJumpPos[2], m_ptnJumpPos[3], ft2scope_get_num_channels(),
        ft2scope_get_current_row(), ft2scope_get_play_mode() ? 1 : 0, ft2scope_get_current_instrument() };
    for (int v : ints) k = tMix(k, (uint64_t)v);
    k = tMix(k, (uint64_t)ft2scope_get_bpm() | ((uint64_t)ft2scope_get_speed() << 32));
    const uint8_t *pb = reinterpret_cast<const uint8_t *>(&pal);
    for (size_t i = 0; i < sizeof(pal); i++) k = tMix(k, (uint64_t)pb[i]);
    uint32_t muteBits = 0;
    for (int c = 0; c < 32; c++)
        if (ft2scope_get_channel_mute(c)) muteBits |= (1u << c);
    k = tMix(k, muteBits);

    const int nch = std::max(1, std::min(32, ft2scope_get_num_channels()));
    const int rows = ft2scope_get_pattern_rows(m_pattern);
    const int r0 = std::clamp(m_topRow - 2, 0, std::max(0, rows - 1));
    const int r1 = std::min(rows, r0 + m_gridRowsVisible + 6);
    const int c0 = std::clamp(m_chScroll, 0, nch - 1);
    const int c1 = std::min(nch, c0 + m_gridChVisible + 1);
    for (int r = r0; r < r1; r++) {
        for (int c = c0; c < c1; c++) {
            for (int f = 0; f < 5; f++)
                k = tMix(k, (uint64_t)ft2scope_get_note(m_pattern, c, r, f));
        }
    }

    if (m_drawCacheValid && m_drawCacheKey == k && m_drawCacheW == w && m_drawCacheH == h) {
        /* Caller keeps overlaying the fresh scope static layer on top, so
           the cached tracker pixels outside the scope strip are untouched. */
        return;
    }
    draw(cacheRen, 0, 0, w, h, in);
    m_drawCacheKey = k;
    m_drawCacheW = w;
    m_drawCacheH = h;
    m_drawCacheValid = true;
    outChanged = true;
}

void TrackerView::draw(SDL_Renderer *ren, int x, int y, int w, int h, CanvasInput &in)
{
    if (w < 80 || h < 60) return;
    layout(w, h);
    followPlayback();
    drawPatternManager(ren, x, y, (int)m_mgrW, h, in);
    /* Divider between the FT2 oscilloscope strip and the pattern grid. */
    if (m_scopeH > 0)
        drawLine(ren, x + (int)m_mgrW + 2, y + m_splitY - 2,
                 x + w - 2, y + m_splitY - 2, 0x5A6A94);
    drawGrid(ren, x + (int)m_mgrW + 4, y + m_splitY,
             w - (int)m_mgrW - 4, h - m_splitY, in);
}

void TrackerView::menuVolumeScale(int scope, int percent)
{
    int x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    if (scope == FT2_CLIP_TRACK) { x1 = x2 = m_ch; y1 = y2 = 0; }
    else if (scope == FT2_CLIP_BLOCK) {
        if (!m_markActive) markBlock(m_ch, m_row, m_ch, m_row);
        x1 = m_markX1; y1 = m_markY1; x2 = m_markX2; y2 = m_markY2;
    }
    ft2scope_scale_volume(scope, percent, m_pattern, x1, y1, x2, y2);
}

void TrackerView::menuSelectAll()
{
    const int nch = std::max(1, ft2scope_get_num_channels());
    const int rows = std::max(1, ft2scope_get_pattern_rows(m_pattern));
    markBlock(0, 0, nch - 1, rows - 1);
    AppLog::add("tracker", "INFO", "selected entire pattern %d", m_pattern);
}

void TrackerView::menuMoveBlock(int dch, int drow)
{
    if (!m_markActive) return;
    const int nch = std::max(1, ft2scope_get_num_channels());
    const int rows = std::max(1, ft2scope_get_pattern_rows(m_pattern));
    const int dstCh = std::clamp(m_markX1 + dch, 0, nch - 1);
    const int dstRow = std::clamp(m_markY1 + drow, 0, rows - 1);
    if (dstCh == m_markX1 && dstRow == m_markY1) return;
    ft2scope_move_block(m_pattern, m_markX1, m_markY1, m_markX2, m_markY2, dstCh, dstRow);
    const int w = m_markX2 - m_markX1, h = m_markY2 - m_markY1;
    markBlock(dstCh, dstRow, std::min(nch - 1, dstCh + w), std::min(rows - 1, dstRow + h));
}

void TrackerView::menuInterpolate()
{
    if (m_markActive)
        ft2scope_interpolate(FT2_CLIP_BLOCK, m_pattern, m_markX1, m_markY1, m_markX2, m_markY2);
    else
        ft2scope_interpolate(FT2_CLIP_TRACK, m_pattern, m_ch, 0, m_ch, 0);
}

void TrackerView::menuSetEditStep(int step)
{
    ft2scope_set_edit_step(step);
    AppLog::add("tracker", "INFO", "edit step = %d", editStep());
}

void TrackerView::menuMuteChannel(int ch, bool mute)
{
    if (ch < 0 || ch >= std::max(1, ft2scope_get_num_channels())) return;
    if (m_onChannelMute) m_onChannelMute(ch, !mute);
    else ft2scope_set_channel_mute(ch, mute);
    AppLog::add("tracker", "INFO", "channel %d %s", ch + 1, mute ? "muted" : "unmuted");
}

void TrackerView::menuInvertMutes()
{
    const int nch = std::clamp(ft2scope_get_num_channels(), 0, kMaxTrackerChannels);
    for (int ch = 0; ch < nch; ch++)
        menuMuteChannel(ch, !ft2scope_get_channel_mute(ch));
}

void TrackerView::menuUnmuteAll()
{
    const int nch = std::clamp(ft2scope_get_num_channels(), 0, kMaxTrackerChannels);
    for (int ch = 0; ch < nch; ch++)
        menuMuteChannel(ch, false);
}

} // namespace FT2Scope
