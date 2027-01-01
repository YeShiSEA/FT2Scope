/* Regression test for the adaptive oscilloscope grid layout.
   Build: g++ -std=c++17 -Isrc grid_test.cpp -o build/grid_test && ./build/grid_test */

#include <cstdio>
#include <algorithm>
#include "scope_view.h"

using namespace FT2Scope;

static int failures = 0;
static void check(bool ok, const char *what)
{
    if (!ok) { std::printf("FAIL: %s\n", what); ++failures; }
}

int main()
{
    // The old code used a fixed ceil(sqrt(8)) = 3 columns (3+3+2) regardless
    // of window size. The new layout must follow the render aspect ratio.
    const int wide   = scopeGridColumns(8, 1600, 500);
    const int normal = scopeGridColumns(8, 900, 600);
    const int tall   = scopeGridColumns(8, 600, 1000);

    std::printf("8ch  1600x500 -> %d cols\n", wide);
    std::printf("8ch   900x600 -> %d cols\n", normal);
    std::printf("8ch   600x1000 -> %d cols\n", tall);

    check(wide > normal, "wide/short window must use more columns than normal");
    check(normal > tall, "narrow/tall window must use fewer columns than normal");
    check(normal == 4,   "8ch at 900x600 should be 4 columns (was fixed 3)");
    check(wide == 6,     "8ch at 1600x500 should be 6 columns");
    check(tall == 2,     "8ch at 600x1000 should be 2 columns");

    // Invariants across channel counts and window sizes.
    const int sizes[][2] = {{320,240},{480,320},{900,600},{1200,760},{1600,500},{600,1000}};
    for (int n : {1, 2, 4, 6, 8, 12, 16, 32})
        for (auto &s : sizes)
        {
            const int c = scopeGridColumns(n, s[0], s[1]);
            const int r = (n + c - 1) / c;
            check(c >= 1 && c <= std::max(1, n), "columns within [1,channels]");
            check(r >= 1 && (long)c * r >= n, "rows cover every channel");
            // No cell should be absurdly thin (choose the most square option).
            const float cellW = (float)s[0] / c;
            const float cellH = (float)s[1] / r;
            check(cellW > 4.0f && cellH > 4.0f, "cells remain drawable");
        }

    // Degenerate inputs are clamped, never divide by zero or exceed channels.
    check(scopeGridColumns(0, 0, 0) == 1, "zero channels/size clamp to 1 column");
    check(scopeGridColumns(1, 100, 100) == 1, "single channel is 1 column");

    // Click-to-mute must use exactly the same geometry as the renderer. The
    // old UI used ceil(sqrt(n)) and could mute channel 8 when cell 1 was
    // clicked. Verify every cell centre maps back to its own channel.
    for (auto &s : sizes)
    {
        const int w = s[0], h = s[1], n = 8;
        const int cols = scopeGridColumns(n, w, h);
        const int rows = (n + cols - 1) / cols;
        const int cellH = h / rows;
        for (int ch = 0; ch < n; ch++)
        {
            const int row = ch / cols, col = ch % cols;
            const int inRow = std::min(cols, n - row * cols);
            const int rowCellW = (w - (inRow - 1)) / inRow;
            const int px = col * (rowCellW + 1) + rowCellW / 2;
            const int py = row * cellH + cellH / 2;
            check(scopeCellAt(px, py, w, h, n) == ch,
                  "cell centre maps to the channel drawn there");
        }
    }
    check(scopeCellAt(10, 10, 1600, 500, 8) == 0,
          "first cell of a wide 8-channel scope is channel 1");

    // FT2 two-row oscilloscope framework (ft2_scopes.c / scopeLenTab):
    // every channel occupies one cell in two rows, cells tile the full width
    // with no trailing blank area, and hit-testing maps back to the same ch.
    for (int n : {2, 4, 6, 8, 12, 16, 24, 32})
        for (auto &s : sizes)
        {
            const int w = s[0], h = s[1];
            const int chansPerRow = (n + 1) / 2;
            for (int ch = 0; ch < n; ch++)
            {
                int x0, y0, x1, y1;
                const bool ok = ft2ScopeCellRect(ch, n, w, h, x0, y0, x1, y1, true);
                check(ok, "FT2 scope cell rect valid");
                if (!ok) continue;
                check(x0 >= 0 && x1 < w && y0 >= 0 && y1 < h,
                      "FT2 scope cell within bounds");
                check((ch < chansPerRow ? y0 < h / 2 : y0 >= h / 2),
                      "FT2 channel placed in its correct row");
                const int cx = (x0 + x1) / 2, cy = (y0 + y1) / 2;
                check(ft2ScopeCellAt(cx, cy, n, w, h, true) == ch,
                      "FT2 cell centre maps back to its channel");
            }
            // Last cell of each row reaches the right edge (no trailing blank).
            int x0, y0, x1, y1;
            ft2ScopeCellRect(chansPerRow - 1, n, w, h, x0, y0, x1, y1, true);
            check(x1 == w - 1, "FT2 scope row fills full width");
            ft2ScopeCellRect(n - 1, n, w, h, x0, y0, x1, y1, true);
            check(x1 == w - 1, "FT2 second scope row fills full width");
        }

    std::printf("\n%s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
    return failures ? 1 : 0;
}
