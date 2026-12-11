/* The plugin's own logic, without the game: the setting it reads from a test
 * masters.db, and the bytes it writes for each choice.
 *
 * build.py makes the test masters.db next to this exe (BrgGame\Content two
 * folders up, as in the game) with master_const_int LID_TOWER_LAYOUT = 5. */
#define LID_TOWERLAYOUT_NO_DLLMAIN
#include "../dll/lid_towerlayout.c"

#include <stdio.h>

static int fails;

static void check(int ok, const char *what)
{
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    fails += !ok;
}

static void set_db(const char *sql)
{
    sqlite3 *db;
    if (sqlite3_open_v2(g_db_path, &db, SQLITE_OPEN_READWRITE, NULL) == SQLITE_OK) {
        sqlite3_exec(db, sql, NULL, NULL, NULL);
        sqlite3_close(db);
    }
}

/* The game's switch, as in 1.92: the weekday's layout, Sunday the default. */
static const char *game_switch(int eax)
{
    static const char *cases[] = {"D", "C", "4HMA", "B", "A", "C"};    /* Mon..Sat */
    return (unsigned)eax > 5 ? "4HMA" : cases[eax];
}

int main(void)
{
    static const char *expect[] = {NULL, "A", "B", "C", "D", "4HMA"};
    unsigned char code[3];
    int layout;

    /* the setting */
    check(read_layout() == LAYOUT_4HMA, "LID_TOWER_LAYOUT is read from masters.db");
    set_db("UPDATE master_const_int SET value = 9 WHERE id = 'LID_TOWER_LAYOUT'");
    check(read_layout() == 0, "a number that is no layout: the game's own week");
    set_db("UPDATE master_const_int SET value = -1 WHERE id = 'LID_TOWER_LAYOUT'");
    check(read_layout() == 0, "a negative number: the game's own week");
    set_db("DELETE FROM master_const_int WHERE id = 'LID_TOWER_LAYOUT'");
    check(read_layout() == 0, "no row: the game's own week");

    /* the bytes: push imm8 / pop rax, and each choice lands on its layout */
    for (layout = LAYOUT_A; layout <= LAYOUT_4HMA; layout++) {
        char what[96];
        replacement(layout, code);
        snprintf(what, sizeof what, "layout %s: push %d / pop rax, the switch gives %s",
                 layout_name(layout), (int8_t)code[1], game_switch((int8_t)code[1]));
        check(code[0] == 0x6A && code[2] == 0x58 && strcmp(game_switch((int8_t)code[1]), expect[layout]) == 0,
              what);
    }
    check(sizeof STOCK_LEA == 3, "the replacement is the size of the game's lea");

    /* the pattern is well formed (a typo would make find_once miss) */
    check(strlen(SWITCH_PATTERN) == 42 * 3 - 1, "the switch pattern is 42 bytes");
    check(memcmp(SWITCH_PATTERN + SWITCH_AT * 3, "8D 46 FF", 8) == 0, "the lea is where SWITCH_AT says");

    /* F7: Four Forcemen, A, B, C, D, the game's own day, round again */
    {
        int seen = LAYOUT_4HMA, steps;
        static const int want[] = {LAYOUT_A, LAYOUT_B, LAYOUT_C, LAYOUT_D, LAYOUT_OWN, LAYOUT_4HMA};
        for (steps = 0; steps < 6; steps++) {
            char what[64];
            seen = next_layout(seen);
            snprintf(what, sizeof what, "F7 press %d goes to %s", steps + 1, layout_name(seen));
            check(seen == want[steps], what);
        }
        check(next_layout(42) == LAYOUT_4HMA, "F7 from something unknown: Four Forcemen");
    }
    /* the game's own week, as the HUD names it */
    {
        static const int week[7] = {LAYOUT_4HMA, LAYOUT_D, LAYOUT_C, LAYOUT_4HMA, LAYOUT_B, LAYOUT_A, LAYOUT_C};
        int d;
        for (d = 0; d < 7; d++) {
            unsigned char lea[3];
            replacement(layout_of_weekday(d), lea);
            check(layout_of_weekday(d) == week[d] && strcmp(game_switch((int8_t)lea[1]), expect[week[d]]) == 0,
                  "a weekday's own layout is the one the game's switch gives it");
        }
    }
    {
        wchar_t label[64];
        layout_label(LAYOUT_4HMA, label, 64);
        check(wcscmp(label, L"Four Forcemen") == 0, "the HUD names the Four Forcemen layout");
        layout_label(LAYOUT_OWN, label, 64);
        check(wcsncmp(label, L"the game's own day (", 20) == 0, "the HUD names the game's own day");
    }

    printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails != 0;
}
