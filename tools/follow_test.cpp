/* follow_test.cpp - headless regression for the Follow Song state machine.
   Only the pure FollowSongController from tracker_view.h is exercised, so no
   ImGui or audio backend is needed. */
#include "../src/tracker_view.h"
#include <cstdio>

using FT2Scope::FollowSongController;

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { \
    printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); failures++; \
} else { printf("ok: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main()
{
    FollowSongController f;
    int order = -1, row = -1;

    CHECK(!f.enabled(), "follow starts disabled");
    CHECK(!f.update(FT2_PLAY_SONG, 3, 7, 0, false, order, row),
          "disabled controller ignores playback");

    f.setEnabled(true);
    CHECK(f.update(FT2_PLAY_SONG, 3, 7, 0, false, order, row) &&
          order == 3 && row == 7, "first enabled frame jumps to order %d row %d",
          order, row);
    CHECK(!f.update(FT2_PLAY_SONG, 3, 7, 3, false, order, row),
          "same play position does not re-scroll");
    CHECK(f.update(FT2_PLAY_SONG, 3, 8, 3, false, order, row) && row == 8,
          "row advance follows (%d)", row);
    CHECK(f.update(FT2_PLAY_SONG, 4, 2, 3, false, order, row) &&
          order == 4 && row == 2, "order advance follows order=%d row=%d",
          order, row);

    CHECK(f.update(FT2_PLAY_PATT, 9, 5, 4, true, order, row) &&
          order == -1 && row == 5, "pattern loop keeps edit order (order=%d)", order);
    CHECK(!f.update(FT2_PLAY_PATT, 9, 5, 4, true, order, row),
          "pattern loop does not re-scroll on identical row");

    CHECK(!f.update(FT2_PLAY_IDLE, 4, 2, 4, false, order, row),
          "stopped playback is ignored");
    CHECK(f.update(FT2_PLAY_SONG, 4, 2, 4, false, order, row),
          "restart after stop jumps even on the same row");
    CHECK(!f.update(FT2_PLAY_EDIT, 4, 3, 4, false, order, row),
          "edit mode does not follow");
    CHECK(!f.update(FT2_PLAY_SONG, 4, -1, 4, false, order, row),
          "negative row is ignored");

    f.setEnabled(false);
    f.setEnabled(true);
    CHECK(f.update(FT2_PLAY_SONG, 4, 3, 4, false, order, row),
          "disable/enable resets and re-syncs");

    /* Follow centres the green play row in the visible pattern area. */
    CHECK(FT2Scope::centeredTopRow(30, 24, 64) == 19,
          "row 30 in 24-row viewport -> top 19 (row at centre)");
    CHECK(FT2Scope::centeredTopRow(2, 24, 64) == 0,
          "near first row clamps top to 0");
    CHECK(FT2Scope::centeredTopRow(62, 24, 64) == 40,
          "near last row clamps top to 40");
    CHECK(FT2Scope::centeredTopRow(3, 64, 16) == 0,
          "viewport taller than pattern clamps top to 0");

    printf("\n%s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
    return failures ? 1 : 0;
}
