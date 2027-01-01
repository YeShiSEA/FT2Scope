/*
 * tracker_view.h - FT2-style pattern editor drawn on an SDL canvas.
 *
 * The view edits the ft2-clone song directly through tracker_api.h; it does
 * not keep a shadow copy of the pattern data.  All UI chrome (window/menu/
 * toolbar/settings) is native OS widgets; the pattern grid itself is a
 * self-drawn SDL canvas, exactly like FT2 / OpenMPT / MilkyTracker.
 */
#pragma once
#include <cstdint>

#include <SDL2/SDL.h>
#include <algorithm>
#include "tracker_api.h"

namespace FT2Scope {

enum class TrackerAction {
    None,
    Consumed,       // key handled inside the editor (no further UI action)
    PlayStart,      // play song from the beginning
    PlayCursor,     // play song from the selected order/row
    PlayPattern,    // loop the selected pattern
    Stop,
    Save,
    Open,
    ToggleDetach,
    ToggleLog,
    ToggleFollow
};

/* Pure helper: first visible row that puts `row` as close as possible to the
   vertical centre of a `visibleRows`-high viewport.  Clamped at both ends so
   the first/last rows of a pattern simply sit at the top/bottom. */
inline int centeredTopRow(int row, int visibleRows, int totalRows)
{
    const int vis = std::max(1, visibleRows);
    const int total = std::max(1, totalRows);
    return std::clamp(row - (vis - 1) / 2, 0, std::max(0, total - vis));
}

/* Pure state machine for OpenMPT-style "Follow Song".  Keeping it free of
   SDL/engine calls makes the cursor-following rules directly testable. */
class FollowSongController
{
public:
    bool enabled() const { return m_enabled; }

    void setEnabled(bool on)
    {
        if (m_enabled == on) return;
        m_enabled = on;
        reset();
    }

    void reset()
    {
        m_lastOrder = -2;
        m_lastRow = -2;
    }

    bool update(int playMode, int playOrder, int playRow, int editOrder,
                bool patternLoop, int &outOrder, int &outRow)
    {
        outOrder = editOrder;
        outRow = playRow;
        if (!m_enabled || playRow < 0) return false;

        const bool playing = playMode == FT2_PLAY_SONG ||
                             playMode == FT2_PLAY_RECSONG ||
                             playMode == FT2_PLAY_PATT ||
                             playMode == FT2_PLAY_RECPATT;
        if (!playing) { reset(); return false; }

        outOrder = patternLoop ? -1 : playOrder;
        if (outOrder == m_lastOrder && outRow == m_lastRow) return false;
        m_lastOrder = outOrder;
        m_lastRow = outRow;
        return true;
    }

private:
    bool m_enabled = false;
    int m_lastOrder = -2;
    int m_lastRow = -2;
};

struct CanvasInput {
    int mouseX = -1, mouseY = -1;   // canvas-local coordinates
    bool mouseClicked = false;
    bool mouseDoubleClicked = false;
    bool mouseDown = false;         // left button held
    bool mouseDragging = false;     // pointer moved while held
    bool mouseReleased = false;     // left button released this frame
    bool rightClicked = false;
    bool keyShift = false, keyAlt = false, keyCtrl = false;
    int wheel = 0;
    int doubleCh = -1, doubleRow = -1; // output: note cell double-clicked
};

class TrackerView
{
public:
    /* Compute canvas geometry (manager width, scope strip, channel columns)
       before main.cpp aligns the oscilloscope texture to the grid. */
    void layout(int w, int h);
    void draw(SDL_Renderer *ren, int x, int y, int w, int h, CanvasInput &in);
    /* Cached draw into a persistent surface: skips rasterising when all inputs
       affecting pixels are unchanged (outChanged=false, 0 memcpy required). */
    void drawCached(SDL_Surface *cacheSurf, SDL_Renderer *cacheRen, int w, int h,
                    CanvasInput &in, bool &outChanged);

    bool handleKey(const SDL_KeyboardEvent &e, TrackerAction &action);

    void selectOrder(int order);
    void setRow(int row);
    void syncPattern();

    int channel() const { return m_ch; }
    int row() const { return m_row; }
    int order() const { return m_order; }
    int pattern() const { return m_pattern; }
    int octave() const { return ft2scope_get_octave(); }

    bool followSong() const { return m_follow.enabled(); }
    void setFollowSong(bool on);
    void toggleFollowSong() { setFollowSong(!followSong()); }
    void setChannelMuteCallback(void (*cb)(int ch, bool enabled)) { m_onChannelMute = cb; }

    /* Menu-driven editing commands (same primitives as keyboard shortcuts). */
    void menuUndo() { ft2scope_undo(); }
    void menuRedo() { ft2scope_redo(); }
    void menuClipboard(int scope, int action) { clipOrTranspose(scope, action, 0, 0); }
    void menuTranspose(int scope, int curInsOnly, int delta) { clipOrTranspose(scope, -1, curInsOnly, delta); }
    void menuVolumeScale(int scope, int percent);
    void menuInsertNote() { ft2scope_insert_note(m_pattern, m_ch, m_row); }
    void menuInsertLine() { insertRow(true); }
    void menuDeleteNote() { ft2scope_delete_note(m_pattern, m_ch, m_row); }
    void menuDeleteLine() { insertRow(false); }
    void menuClearCell() { clearCell(); }
    void menuSelectAll();
    void menuMoveBlock(int dch, int drow);
    void menuInterpolate();
    void menuSetEditStep(int step);
    void menuMuteChannel(int ch, bool mute);
    void menuInvertMutes();
    void menuUnmuteAll();

    void setDetachedScope(bool on) { m_detachedScope = on; }
    bool detachedScope() const { return m_detachedScope; }
    /* Map a canvas-local pointer to a (channel,row) cell in the pattern grid.
       Returns false outside the grid. */
    bool cellAt(int x, int y, int &ch, int &row) const;
    float managerWidth() const { return m_mgrW; }
    int gridLeft() const { return (int)m_mgrW + 4; }
    int scopeStripHeight() const { return m_scopeH; }
    int scopeSplitY() const { return m_splitY; }
    int scopeStartX() const { return gridLeft() + 2 + kGutterW; }
    int gutterWidth() const { return kGutterW; }
    int cellWidth() const { return m_cellW; }
    int lastCellExtra() const { return m_lastCellExtra; }
    int channelScroll() const { return m_chScroll; }
    int visibleChannels() const { return m_gridChVisible; }
    int editStep() const;

private:
    static constexpr int kGutterW = 34;
    void drawPatternManager(SDL_Renderer *ren, int x, int y, int w, int h, const CanvasInput &in);
    void drawGrid(SDL_Renderer *ren, int x, int y, int w, int h, CanvasInput &in);
    void followPlayback();
    void centerRow(int row);
    void ensureVisible();
    void moveRow(int delta, bool wrap);
    void moveField(int delta);
    void moveChannel(int delta);
    void enterNote(int note);
    void enterHex(int digit);
    void clearCell();
    void insertRow(bool insert);
    void nudgeChannelMute(int ch) const;

    void markReset();
    void markExtend(int dch, int drow);
    void markBlock(int ch, int row, int ch2, int row2);
    void clipOrTranspose(int scope, int action, int curInsOnly, int delta);
    void jumpToChannel(int ch);
    void jumpFraction(int idx);

    int m_order = 0;
    int m_pattern = 0;
    int m_row = 0;
    int m_ch = 0;
    int m_field = FT2_FIELD_NOTE;
    int m_nibble = 0;
    int m_topRow = 0;
    int m_chScroll = 0;
    int m_mgrScroll = 0;
    float m_mgrW = 250.0f;
    int m_cellW = 112;
    int m_lastCellExtra = 0;
    int m_scopeH = 120;
    int m_splitY = 124;
    bool m_detachedScope = false;
    /* Cached pattern-grid geometry from the last drawGrid() for hit-testing. */
    int m_gridOriginX = 0, m_gridOriginY = 0, m_gridBaseRow = 0;
    int m_gridCellW = 112, m_gridRowH = 15, m_gridVisCh = 8, m_gridVisRows = 24;
    int m_rowH = 15;
    int m_gridRowsVisible = 24;
    int m_gridChVisible = 8;
    bool m_markActive = false;
    int  m_markX1 = 0, m_markY1 = 0;
    int  m_markX2 = 0, m_markY2 = 0;
    int  m_anchorCh = 0, m_anchorRow = 0; // selection / drag anchor
    bool m_dragMove = false;              // Ctrl+drag block move in progress
    int  m_ptnJumpPos[4] = {-1, -1, -1, -1}; /* -1 = quarter of pattern length */
    FollowSongController m_follow;
    uint64_t m_drawCacheKey = 0;
    int m_drawCacheW = 0, m_drawCacheH = 0;
    bool m_drawCacheValid = false;
    void (*m_onChannelMute)(int ch, bool enabled) = nullptr;
};

} // namespace FT2Scope
