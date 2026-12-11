/* The plugin's search, run on the real BrgGame-Steam.exe (mapped as a file,
 * nothing runs). The switch must be found exactly once, and the jump table it
 * uses must give each of the mod's choices the layout the plugin says it does:
 * the case each choice lands on is followed to the layout text it sets.
 * Only run by `build.py --exe PATH`: the game is not part of this repository. */
#define LID_TOWERLAYOUT_NO_DLLMAIN
#include "../dll/lid_towerlayout.c"

#include <stdio.h>

static int fails;

static void check(int ok, const char *what)
{
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    fails += !ok;
}

static int32_t rd32_(const unsigned char *p)
{
    int32_t v;
    memcpy(&v, p, 4);
    return v;
}

/* The layout text a case of the switch sets: lea rcx,[rbx+20h] / lea rdx,text. */
static const wchar_t *case_text(unsigned char *switch_start, int index)
{
    unsigned char *img = switch_start + 26 + rd32_(switch_start + 22);         /* lea rdx,[rip+X] */
    int32_t table = rd32_(switch_start + 29);                                   /* [rdx+rax*4+T] */
    unsigned char *target = img + rd32_(img + table + 4 * index);
    if (memcmp(target, "\x48\x8D\x4B\x20\x48\x8D\x15", 7) != 0)
        return NULL;
    return (const wchar_t *)(target + 11 + rd32_(target + 7));
}

int main(int argc, char **argv)
{
    static const wchar_t *expect[] = {NULL, L"A", L"B", L"C", L"D", L"4HMA"};
    struct pieces pc;
    unsigned char *base, *start, code[3];
    HMODULE m;
    int layout;
    char what[160];

    if (argc < 2) { puts("usage: realexe PATH-TO-BrgGame-Steam.exe"); return 2; }
    m = LoadLibraryExA(argv[1], NULL, LOAD_LIBRARY_AS_IMAGE_RESOURCE | LOAD_LIBRARY_AS_DATAFILE);
    if (!m) { printf("could not map %s (error %lu)\n", argv[1], GetLastError()); return 2; }
    base = (unsigned char *)((ULONG_PTR)m & ~(ULONG_PTR)3);

    find_pieces(base, &pc);
    /* where it is in game build 5.0.5.0 (1.92) */
    printf("tower layout switch %-7s game+0x%llX (1.92: game+0x114AD93, 1.94: game+0x11450B3)\n",
           pc.lea ? "found" : "MISSING", pc.lea ? (unsigned long long)(pc.lea - base) : 0ULL);
    if (!pc.lea) {
        puts("\n1 FAILED");
        return 1;
    }
    start = pc.lea - SWITCH_AT;
    for (layout = LAYOUT_A; layout <= LAYOUT_4HMA; layout++) {
        const wchar_t *got;
        int index;
        replacement(layout, code);
        index = (int8_t)code[1];        /* what eax holds at `cmp eax,5` */
        got = (index >= 0 && index <= 5) ? case_text(start, index) : NULL;
        snprintf(what, sizeof what, "layout %s: case %d of the game's switch sets \"%ls\"",
                 layout_name(layout), index + 1, got ? got : L"(not a layout case)");
        check(got && wcscmp(got, expect[layout]) == 0, what);
    }
    /* what the key needs: the engine, the frame loop and the HUD's text drawing */
    check(engine_ok(&pc), "the engine pieces the key needs (world, names, functions, frame loop, lists)");
    {
        struct draw_pieces dr;
        find_draw_pieces(&pc, &dr);
        snprintf(what, sizeof what, "the HUD's text code (text 0x%X, shadow 0x%X, width 0x%X, panel 0x%X)",
                 dr.vt_text, dr.vt_shadow_keep, dr.vt_text_width, dr.vt_status_render);
        check(draw_pieces_ok(&dr), what);
    }
    printf(fails ? "\n%d FAILED\n" : "\nall found\n", fails);
    return fails != 0;
}
