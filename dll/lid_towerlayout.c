/*
 * lid-towerlayout.dll for Let It Die - a plugin for the LiD Plugin Loader,
 * for the Tower Layout mod. It changes game code in memory only.
 *
 * The Tower of Barbs has five layouts: A, B, C, D and 4HMA (the one with the
 * Four Forcemen floors). The game's built-in offline server does not read the
 * schedule in masters.db (master_area_template_term) for them: it takes
 * today's weekday (a game day turns at 10:00 UTC) and picks the layout in
 * code, with a switch on the weekday:
 *
 *     Sun 4HMA, Mon D, Tue C, Wed 4HMA, Thu B, Fri A, Sat C
 *
 * The switch starts with `lea eax,[rsi-1]` (esi = the weekday, 0 = Sunday),
 * `cmp eax,5`, `ja Sunday`, then a jump table for Monday to Saturday. The
 * plugin puts `push N / pop rax` in place of the lea (the same 3 bytes), so
 * the switch always takes the weekday whose layout the mod chose. Nothing
 * else changes: each game day still has its own term, so a new day still
 * starts the way the game starts it (on a 4HMA day the Forcemen reset).
 *
 * The mod writes the choice to master_const_int LID_TOWER_LAYOUT:
 *     1 = A, 2 = B, 3 = C, 4 = D, 5 = 4HMA. No row (or 0) = the game's own week.
 *
 * 0.1.0: the layout the mod chose, from the game's start.
 * 0.2.0: F7 in the game changes it: Four Forcemen, A, B, C, D, the game's own
 *        day, and round again. The switch only runs when the Waiting Room
 *        starts (the game's StartHub request - loading into it, or coming back
 *        from the tower), so:
 *          - in the Waiting Room, once the player has control and no menu or
 *            request is open, the plugin sends that same StartHub request
 *            again (as the game does on a plain load into the Waiting Room),
 *            so the new layout is there at once, and drops the pause map's
 *            saved copy of the old one so the map shows the new one;
 *          - in the tower, the next return to the Waiting Room takes it.
 *        A line on the HUD says which layout it is. The key is [settings] key
 *        in lid-towerlayout.ini (7 = F7, 0 = no key). The game starts each
 *        time on the mod's own choice again.
 * 0.2.1: lid-towerlayout.ini is read again a quarter of a second after a change, so the
 *        LiD HUD plugin's layout mode (F8) can place the line with the game
 *        running.
 *
 * Safety rules:
 *   - The switch is found by its exact bytes, exactly once, or nothing
 *     changes (the log says so). The same for every piece of engine code the
 *     key needs: without them the mod's choice still works, the key does not.
 *   - Changed in the game: 3 bytes, and one import slot (GetForegroundWindow,
 *     once a frame) plus the HUD status panel's drawing slot for the key.
 *   - Every pointer is checked before it is read.
 *   - masters.db is opened read-only. No network, no registry. It writes only
 *     lid-towerlayout.log and lid-towerlayout.ini next to itself.
 *   - Delete lid-towerlayout.dll and the game is stock again.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include "sqlite3.h"
#include "version.h"

/* ------------------------------------------------------------------ log */

static wchar_t g_log_path[MAX_PATH];
static wchar_t g_ini_path[MAX_PATH];
static int g_log_started;
static LARGE_INTEGER g_t0, g_freq;
static unsigned g_frame;

static double now_ms(void)
{
    LARGE_INTEGER t;

    if (!g_freq.QuadPart)
        return 0;
    QueryPerformanceCounter(&t);
    return (double)(t.QuadPart - g_t0.QuadPart) * 1000.0 / (double)g_freq.QuadPart;
}

static void log_line(const char *fmt, ...)
{
    char msg[1024];
    SYSTEMTIME t;
    va_list ap;
    int n;
    HANDLE f;
    DWORD written;

    if (!g_log_path[0])
        return;
    GetLocalTime(&t);
    n = snprintf(msg, sizeof msg, "%02u:%02u:%02u  ", t.wHour, t.wMinute, t.wSecond);
    va_start(ap, fmt);
    n += vsnprintf(msg + n, sizeof msg - n - 2, fmt, ap);
    va_end(ap);
    if (n > (int)sizeof msg - 3)
        n = (int)sizeof msg - 3;
    msg[n++] = '\r';
    msg[n++] = '\n';

    /* a fresh log each time the game starts */
    f = CreateFileW(g_log_path, g_log_started ? FILE_APPEND_DATA : GENERIC_WRITE,
                    FILE_SHARE_READ, NULL, g_log_started ? OPEN_ALWAYS : CREATE_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return;
    g_log_started = 1;
    WriteFile(f, msg, (DWORD)n, &written, NULL);
    CloseHandle(f);
}

/* ------------------------------------------------------------ helpers */

struct span {
    unsigned char *start;
    size_t size;
};

static int section(unsigned char *base, const char *name, struct span *out)
{
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)base;
    IMAGE_NT_HEADERS64 *nt;
    IMAGE_SECTION_HEADER *sec;
    WORD i;

    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        return 0;
    nt = (IMAGE_NT_HEADERS64 *)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return 0;
    sec = IMAGE_FIRST_SECTION(nt);
    for (i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++) {
        if (strncmp((const char *)sec->Name, name, IMAGE_SIZEOF_SHORT_NAME) == 0) {
            out->start = base + sec->VirtualAddress;
            out->size = sec->Misc.VirtualSize;
            return 1;
        }
    }
    return 0;
}

static int inside(struct span s, const void *p, size_t n)
{
    const unsigned char *b = p;
    return b >= s.start && n <= s.size && b - s.start <= (ptrdiff_t)(s.size - n);
}

/* Memory that can be read: committed, not a guard page, not no-access. */
static int readable(const void *p, size_t n)
{
    MEMORY_BASIC_INFORMATION mbi;
    const unsigned char *a = p, *end = a + n;

    if ((ULONG_PTR)a < 0x10000 || n == 0 || end < a)
        return 0;
    while (a < end) {
        if (!VirtualQuery(a, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT || !mbi.Protect ||
            (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
            return 0;
        a = (const unsigned char *)mbi.BaseAddress + mbi.RegionSize;
    }
    return 1;
}

static int32_t rd32(const unsigned char *p)
{
    int32_t v;
    memcpy(&v, p, 4);
    return v;
}

/* A byte pattern like "48 8B 0D ?? ?? ?? ?? E8", found exactly once in `s`. */
static unsigned char *find_once(struct span s, const char *pattern)
{
    unsigned char bytes[160], mask[160];
    int n = 0, first = -1, k;
    const char *c = pattern;
    unsigned char *p, *end, *hit = NULL;

    while (*c && n < (int)sizeof bytes) {
        while (*c == ' ')
            c++;
        if (!*c)
            break;
        if (c[0] == '?') {
            mask[n] = 0;
            bytes[n] = 0;
        } else {
            unsigned v = 0;
            sscanf(c, "%2x", &v);
            mask[n] = 1;
            bytes[n] = (unsigned char)v;
            if (first < 0)
                first = n;
        }
        n++;
        c += 2;
    }
    if (first < 0 || (size_t)n > s.size)
        return NULL;
    end = s.start + s.size - n;
    for (p = s.start + first; p <= end + first; p++) {
        p = memchr(p, bytes[first], (size_t)(end + first - p) + 1);
        if (!p)
            break;
        for (k = 0; k < n; k++)
            if (mask[k] && p[k - first] != bytes[k])
                break;
        if (k == n) {
            if (hit)
                return NULL;        /* twice: not the code we know */
            hit = p - first;
        }
    }
    return hit;
}

static int write_code(unsigned char *at, const void *bytes, size_t n)
{
    DWORD old;
    if (!VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    memcpy(at, bytes, n);
    VirtualProtect(at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, n);
    return 1;
}

/* ------------------------------------------------------ the layouts */

/* The mod's numbers, and the weekday (0 = Sunday) the game gives each one. */
#define LAYOUT_OWN  0       /* the game's own week */
#define LAYOUT_A    1
#define LAYOUT_B    2
#define LAYOUT_C    3
#define LAYOUT_D    4
#define LAYOUT_4HMA 5

static const char *layout_name(int layout)
{
    static const char *names[] = {"the game's own week", "A", "B", "C", "D", "4HMA (Four Forcemen)"};
    return layout >= 0 && layout <= LAYOUT_4HMA ? names[layout] : "?";
}

/* The weekday whose layout this is: Fri A, Thu B, Tue C, Mon D, Wed 4HMA. */
static int weekday_for(int layout)
{
    switch (layout) {
    case LAYOUT_A:    return 5;
    case LAYOUT_B:    return 4;
    case LAYOUT_C:    return 2;
    case LAYOUT_D:    return 1;
    case LAYOUT_4HMA: return 3;
    default:          return -1;
    }
}

/* What goes in place of `lea eax,[rsi-1]`: push (weekday - 1) / pop rax. */
static void replacement(int layout, unsigned char out[3])
{
    out[0] = 0x6A;                                          /* push imm8 */
    out[1] = (unsigned char)(int8_t)(weekday_for(layout) - 1);
    out[2] = 0x58;                                          /* pop rax */
}

/* What F7 goes to from `layout`: Four Forcemen, A, B, C, D, the game's own day, round again. */
static int next_layout(int layout)
{
    static const int order[] = {LAYOUT_4HMA, LAYOUT_A, LAYOUT_B, LAYOUT_C, LAYOUT_D, LAYOUT_OWN};
    int i, n = (int)(sizeof order / sizeof order[0]);

    for (i = 0; i < n; i++)
        if (order[i] == layout)
            return order[(i + 1) % n];
    return LAYOUT_4HMA;
}

/* The game's weekday now (0 = Sunday): the UTC date 10 hours ago, as the game counts a day. */
static int game_weekday(void)
{
    FILETIME ft;
    ULARGE_INTEGER t;
    SYSTEMTIME st;

    GetSystemTimeAsFileTime(&ft);
    t.LowPart = ft.dwLowDateTime;
    t.HighPart = ft.dwHighDateTime;
    t.QuadPart -= 10ull * 3600 * 10000000;
    ft.dwLowDateTime = t.LowPart;
    ft.dwHighDateTime = t.HighPart;
    FileTimeToSystemTime(&ft, &st);
    return st.wDayOfWeek;
}

/* The game's own week, by weekday (0 = Sunday). */
static int layout_of_weekday(int weekday)
{
    static const int week[7] = {LAYOUT_4HMA, LAYOUT_D, LAYOUT_C, LAYOUT_4HMA, LAYOUT_B, LAYOUT_A, LAYOUT_C};
    return weekday >= 0 && weekday < 7 ? week[weekday] : LAYOUT_4HMA;
}

/* The HUD's words for a layout: "Four Forcemen", "Layout A", "the game's own day (Thursday: Layout B)". */
static void layout_label(int layout, wchar_t *out, int size)
{
    static const wchar_t *const day[7] = {L"Sunday", L"Monday", L"Tuesday", L"Wednesday", L"Thursday",
                                          L"Friday", L"Saturday"};
    static const wchar_t *const word[] = {L"", L"Layout A", L"Layout B", L"Layout C", L"Layout D",
                                          L"Four Forcemen"};
    int today;

    if (layout >= LAYOUT_A && layout <= LAYOUT_4HMA) {
        lstrcpynW(out, word[layout], size);
        return;
    }
    today = game_weekday();
    swprintf(out, size, L"the game's own day (%ls: %ls)", day[today], word[layout_of_weekday(today)]);
}

/* ------------------------------------------------------- the game's code */

/* In the function that works out today's term and layout: call (the weekday)
 * / lea eax,[rsi-1] / cmp eax,5 / ja Sunday / cdqe / lea rdx,image /
 * mov ecx,[rdx+rax*4+table] / add rcx,rdx / jmp rcx / lea rcx,[rbx+20h]
 * (the layout text, Monday's case). */
static const char SWITCH_PATTERN[] =
    "E8 ?? ?? ?? ?? 8D 46 FF 83 F8 05 0F 87 ?? ?? ?? ?? 48 98 48 8D 15 ?? ?? ?? ?? "
    "8B 8C 82 ?? ?? ?? ?? 48 03 CA FF E1 48 8D 4B 20";
#define SWITCH_AT 5         /* the lea */
static const unsigned char STOCK_LEA[3] = {0x8D, 0x46, 0xFF};

struct pieces {
    unsigned char *base;
    struct span text, rdata, data;
    unsigned char *lea;             /* the 3 bytes the plugin changes */

    /* only for the key */
    void **gworld;                  /* the engine's current world */
    void *fname, *find_function;    /* FName::FName, UObject::FindFunction */
    unsigned char *frame_call;      /* the main loop's GetForegroundWindow call */
    void **frame_import;            /* ... and its import slot */
    void *names;                    /* the engine's list of names (TArray of entries) */
    void *objects;                  /* the engine's list of all objects (TArray) */
};

static struct pieces g_pc;

/* Find everything, without changing anything. `base` is the game's exe in
 * memory (the tests pass a mapped copy instead). */
static void find_pieces(unsigned char *base, struct pieces *pc)
{
    unsigned char *p;

    memset(pc, 0, sizeof *pc);
    pc->base = base;
    if (!section(base, ".text", &pc->text))
        return;
    p = find_once(pc->text, SWITCH_PATTERN);
    if (p && memcmp(p + SWITCH_AT, STOCK_LEA, sizeof STOCK_LEA) == 0)
        pc->lea = p + SWITCH_AT;

    if (!section(base, ".rdata", &pc->rdata) || !section(base, ".data", &pc->data))
        return;
    p = find_once(pc->text, "48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 49 89 86 40 02 00 00 4C 89 B0 7C 02 00 00 49 8B");
    if (p)
        pc->gworld = (void **)(p + 7 + rd32(p + 3));
    pc->fname = find_once(pc->text, "40 53 48 83 EC 30 45 8B C8 45 33 C0 48 8B D9 C7 44 24 20 01 00 00 00 E8 ?? ?? ?? ??");
    pc->find_function = find_once(pc->text,
        "48 89 5C 24 18 48 89 6C 24 20 48 89 54 24 10 56 57 41 56 48 83 EC 30 48 8B 71 20 33");
    p = find_once(pc->text, "FF 15 ?? ?? ?? ?? 48 8B C8 48 8D 94 24 A8 00 00 00 FF 15 ?? ?? ?? ??");
    if (p) {
        pc->frame_call = p;
        pc->frame_import = (void **)(p + 6 + rd32(p + 2));
    }
    /* mov rax, [names]; mov rdx, [rax+rdi*8] - reading a name's entry */
    p = find_once(pc->text, "48 8B 05 ?? ?? ?? ?? 48 8B 14 F8 48 83");
    if (p)
        pc->names = p + 7 + rd32(p + 3);
    /* mov rax, [objects]; lea r8, [...]; movsxd - walking the object list */
    p = find_once(pc->text, "48 8B 05 ?? ?? ?? ?? 4C 8D 05 ?? ?? ?? ?? 48 63");
    if (p)
        pc->objects = p + 7 + rd32(p + 3);
}

static int engine_ok(const struct pieces *pc)
{
    return pc->gworld && pc->fname && pc->find_function && pc->frame_import && pc->names && pc->objects;
}

/* ------------------------------------------------------- the setting */

static char g_db_path[MAX_PATH * 3];

/* masters.db, two folders above the exe (Binaries\Win64). */
static int db_path(void)
{
    wchar_t exe[MAX_PATH], path[MAX_PATH], *slash;
    DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);

    if (n == 0 || n >= MAX_PATH)
        return 0;
    slash = wcsrchr(exe, L'\\');
    if (!slash || (size_t)(slash - exe) + 40 >= MAX_PATH)
        return 0;
    wcscpy(slash + 1, L"..\\..\\BrgGame\\Content\\masters.db");
    if (!GetFullPathNameW(exe, MAX_PATH, path, NULL))
        return 0;
    return WideCharToMultiByte(CP_UTF8, 0, path, -1, g_db_path, sizeof g_db_path, NULL, NULL) > 0;
}

/* master_const_int LID_TOWER_LAYOUT, 1 to 5, or 0 when it is not there or
 * not one of those. */
static int read_layout(void)
{
    sqlite3 *db = NULL;
    sqlite3_stmt *st = NULL;
    int layout = 0;

    if (!g_db_path[0] && !db_path()) {
        log_line("could not work out where masters.db is");
        return 0;
    }
    if (sqlite3_open_v2(g_db_path, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) {
        log_line("could not open %s (%s)", g_db_path, db ? sqlite3_errmsg(db) : "out of memory");
        sqlite3_close(db);
        return 0;
    }
    sqlite3_busy_timeout(db, 2000);
    if (sqlite3_prepare_v2(db, "SELECT value FROM master_const_int WHERE id = 'LID_TOWER_LAYOUT'",
                           -1, &st, NULL) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW)
            layout = sqlite3_column_int(st, 0);
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
    if (layout < 0 || layout > LAYOUT_4HMA)
        layout = 0;
    return layout;
}

/* The layout in the game's code now. */
static int g_layout = LAYOUT_OWN;

/* Put `layout` in the switch: its push/pop, or the game's own lea back for its own week. */
static int set_layout(int layout)
{
    unsigned char code[3];

    if (!g_pc.lea)
        return 0;
    if (layout == LAYOUT_OWN)
        memcpy(code, STOCK_LEA, sizeof code);
    else
        replacement(layout, code);
    if (!write_code(g_pc.lea, code, sizeof code))
        return 0;
    g_layout = layout;
    return 1;
}

/* ------------------------------------------------- the engine's objects */

/* Unreal Engine 3 object layout in this game (64-bit). */
#define OBJ_NAME        0x48    /* UObject: name (FName index, then its number) */
#define OBJ_CLASS       0x50    /* UObject: class */
#define FIELD_NEXT      0x60    /* UField: next field of the same struct */
#define STRUCT_SUPER    0x78    /* UStruct: parent */
#define STRUCT_FIELDS   0x80    /* UStruct: first field */
#define STRUCT_SIZE     0x88    /* UStruct: size of its properties */
#define PROP_OFFSET     0x94    /* UProperty: offset in the object */
#define PROP_INNER      0xB0    /* UStructProperty: its struct */
#define FUNC_PARMS      0xE2    /* UFunction: size of its parameters */
#define VT_PROCESS_EVENT 0x218  /* UObject function table: ProcessEvent */
#define NAME_TEXT       0x14    /* a name's entry: its text */
#define NAME_WIDE       0x08    /* ... its flags: bit 1 = the text is UTF-16 */

typedef void (*fname_fn)(uint64_t *self, const wchar_t *name, int find);
typedef void *(*find_function_fn)(void *obj, uint64_t name, int global);
typedef void (*process_event_fn)(void *obj, void *func, void *parms, void *result);

struct fstring {
    const wchar_t *data;
    int32_t count, max;
};

struct ptr_array {
    void **data;
    int32_t count, max;
};

static uint32_t name_index(const wchar_t *name)
{
    static struct { const wchar_t *name; uint32_t index; } cache[96];
    static int n;
    uint64_t out = 0;
    int i;

    for (i = 0; i < n; i++)
        if (cache[i].name == name)
            return cache[i].index;
    ((fname_fn)g_pc.fname)(&out, name, 0);  /* find only: never adds a name */
    if (out && n < (int)(sizeof cache / sizeof cache[0])) {
        cache[n].name = name;
        cache[n].index = (uint32_t)out;
        n++;
    }
    return (uint32_t)out;
}

/* The engine's name list is the one we know: name 0 is "None". */
static int check_names(void)
{
    struct ptr_array *names = g_pc.names;
    unsigned char *e;

    if (!readable(names, 16) || !names->data || names->count < 1000 || !readable(names->data, 8))
        return 0;
    e = names->data[0];
    if (!e || !readable(e, NAME_TEXT + 10))
        return 0;
    return (e[NAME_WIDE] & 1) ? wcscmp((const wchar_t *)(e + NAME_TEXT), L"None") == 0
                              : strcmp((const char *)(e + NAME_TEXT), "None") == 0;
}

static unsigned char *class_of(void *obj)
{
    return obj && readable(obj, 0x60) ? *(unsigned char **)((unsigned char *)obj + OBJ_CLASS) : NULL;
}

/* A field of a struct or class (or of its parents), by name. */
static unsigned char *field_of(unsigned char *strct, const wchar_t *name)
{
    static struct { unsigned char *strct; uint32_t name; unsigned char *field; } cache[256];
    uint32_t idx, h, i;
    unsigned char *s, *f;

    if (!strct || !(idx = name_index(name)))
        return NULL;
    h = ((uint32_t)((ULONG_PTR)strct >> 4) * 433u) ^ idx;
    for (i = 0; i < 8; i++) {
        uint32_t k = (h + i) & 255;
        if (cache[k].strct == strct && cache[k].name == idx)
            return cache[k].field;
        if (!cache[k].strct)
            break;
    }
    f = NULL;
    for (s = strct; s && readable(s, 0x100); s = *(unsigned char **)(s + STRUCT_SUPER)) {
        for (f = *(unsigned char **)(s + STRUCT_FIELDS); f && readable(f, 0xB8);
             f = *(unsigned char **)(f + FIELD_NEXT))
            if (*(uint32_t *)(f + OBJ_NAME) == idx)
                goto found;
        f = NULL;
    }
found:
    for (i = 0; i < 8; i++) {
        uint32_t k = (h + i) & 255;
        if (!cache[k].strct || i == 7) {
            cache[k].strct = strct;
            cache[k].name = idx;
            cache[k].field = f;
            break;
        }
    }
    return f;
}

static uint32_t offset_of(unsigned char *field)
{
    return *(uint32_t *)(field + PROP_OFFSET);
}

/* Where a property of an object is, or NULL. */
static void *value_at(void *obj, const wchar_t *name, size_t size)
{
    unsigned char *f = field_of(class_of(obj), name), *p;

    if (!f)
        return NULL;
    p = (unsigned char *)obj + offset_of(f);
    return readable(p, size) ? p : NULL;
}

/* An object property's value: another object, or NULL. */
static void *object_at(void *obj, const wchar_t *name)
{
    void **p = value_at(obj, name, 8);
    void *o = p ? *p : NULL;
    return o && readable(o, 0x60) ? o : NULL;
}

/* A bool property's bit in its word. */
static int bool_bit(unsigned char *field)
{
    int i;
    for (i = PROP_OFFSET + 4; i < 0xD5; i += 4) {
        uint32_t m = *(uint32_t *)(field + i);
        if (m && !(m & (m - 1)))
            return (int)m;
    }
    return 0;
}

/* A bool property: 1, 0, or -1 when it cannot be read. */
static int get_bool(void *obj, const wchar_t *name)
{
    unsigned char *f = field_of(class_of(obj), name);
    uint32_t bit = f ? (uint32_t)bool_bit(f) : 0, *p;

    if (!bit || !(p = value_at(obj, name, 4)))
        return -1;
    return (*p & bit) != 0;
}

/* A TArray property's element count, or -1. */
static int array_count(void *obj, const wchar_t *name)
{
    unsigned char *a = value_at(obj, name, 16);     /* data pointer, count, max */
    return a ? *(int32_t *)(a + 8) : -1;
}

/* Call a script function of `obj` with `in` as its parameters; `out` gets them
 * back after the call. 0 on success. */
static int call_function(void *obj, const wchar_t *name, const void *in, unsigned in_size,
                         void *out, unsigned out_size)
{
    unsigned char parms[0x400];
    uint32_t idx = name_index(name);
    unsigned char *fn;
    unsigned size;

    if (!idx || !obj)
        return -1;
    fn = ((find_function_fn)g_pc.find_function)(obj, idx, 0);
    if (!fn || !readable(fn, 0x100))
        return -1;
    size = *(uint16_t *)(fn + FUNC_PARMS);
    if (*(uint16_t *)(fn + STRUCT_SIZE) > size)
        size = *(uint16_t *)(fn + STRUCT_SIZE);
    if (in_size > *(uint16_t *)(fn + FUNC_PARMS) || size > sizeof parms)
        return -1;
    memset(parms, 0, size);
    if (in && in_size)
        memcpy(parms, in, in_size);
    (*(process_event_fn *)(*(unsigned char **)obj + VT_PROCESS_EVENT))(obj, fn, parms, NULL);
    if (out && out_size)
        memcpy(out, parms, out_size < size ? out_size : size);
    return 0;
}

/* Call a script function with every parameter left empty (zeros: empty strings and lists, 0,
 * none). Parameters up to 2 KB. */
static int call_empty(void *obj, const wchar_t *name)
{
    unsigned char parms[0x800];
    uint32_t idx = name_index(name);
    unsigned char *fn;

    if (!idx || !obj)
        return -1;
    fn = ((find_function_fn)g_pc.find_function)(obj, idx, 0);
    if (!fn || !readable(fn, 0x100) || *(uint16_t *)(fn + FUNC_PARMS) > sizeof parms)
        return -1;
    memset(parms, 0, sizeof parms);
    (*(process_event_fn *)(*(unsigned char **)obj + VT_PROCESS_EVENT))(obj, fn, parms, NULL);
    return 0;
}

/* Call a script function that returns an int or a bool; -1 if it cannot. */
static int call_returning(void *obj, const wchar_t *name, const void *in, unsigned in_size)
{
    unsigned char parms[64], *fn, *ret;
    uint32_t idx = name_index(name);
    int v;

    if (!obj || !idx)
        return -1;
    fn = ((find_function_fn)g_pc.find_function)(obj, idx, 0);
    if (!fn || !readable(fn, 0x100) || !(ret = field_of(fn, L"ReturnValue")) || offset_of(ret) > 60)
        return -1;
    memset(parms, 0, sizeof parms);
    if (in_size)
        memcpy(parms, in, in_size);
    if (call_function(obj, name, parms, in_size, parms, sizeof parms) != 0)
        return -1;
    memcpy(&v, parms + offset_of(ret), 4);
    return v;
}

static void *world_info(void)
{
    unsigned char *world, *level;
    void **actors;

    if (!readable(g_pc.gworld, 8) || !(world = *g_pc.gworld) || !readable(world, 0x100))
        return NULL;
    level = *(unsigned char **)(world + 0x80);
    if (!level || !readable(level, 0x68))
        return NULL;
    actors = *(void ***)(level + 0x60);
    if (!actors || !readable(actors, 8) || !actors[0] || !readable(actors[0], 0x60))
        return NULL;
    return actors[0];       /* actor 0 is the WorldInfo */
}

/* ------------------------------------------------------- on-screen text */

/* One line on the HUD, drawn the way the LiD HUD plugin draws its proven text:
 * right after the player status panel draws itself (its RenderProcess, through
 * its function table), in the HUD's own font, against one of the HUD's images,
 * on the HUD's 3840 x 2160 layout. Positions are in 1920 x 1080. */

#define UI_SCALE 2

struct draw_pieces {
    LONG_PTR delta;             /* where the exe is minus where it was built for */
    int vt_text, vt_shadow_keep, vt_text_width;     /* the font renderer's slots */
    int vt_status_render;       /* the player status panel's RenderProcess */
};
static struct draw_pieces g_dr;

/* A native function's code, from the exe's table of (name, function) pairs. */
static unsigned char *native_named(const struct pieces *pc, const struct draw_pieces *dr, const char *name)
{
    size_t n = strlen(name) + 1;
    unsigned char *s = pc->rdata.start, *end = pc->rdata.start + pc->rdata.size;

    while (s && s + n <= end) {
        s = memchr(s, name[0], (size_t)(end - s));
        if (!s || s + n > end)
            break;
        if (memcmp(s, name, n) == 0 && (s == pc->rdata.start || s[-1] == 0)) {
            ULONG_PTR want = (ULONG_PTR)s - dr->delta;  /* as the table stores it */
            unsigned char *q = pc->data.start + ((8 - ((ULONG_PTR)pc->data.start & 7)) & 7);

            for (; q + 16 <= pc->data.start + pc->data.size; q += 8) {
                ULONG_PTR a, f;
                memcpy(&a, q, 8);
                if (a != want)
                    continue;
                memcpy(&f, q + 8, 8);
                f += dr->delta;
                if (inside(pc->text, (void *)f, 1))
                    return (unsigned char *)f;
            }
        }
        s++;
    }
    return NULL;
}

/* The start of the function `p` is in, from the exe's own table of functions (.pdata). */
static void *function_start(const struct pieces *pc, const void *p)
{
    IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)(pc->base + ((IMAGE_DOS_HEADER *)pc->base)->e_lfanew);
    IMAGE_DATA_DIRECTORY *dir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    RUNTIME_FUNCTION *table = (RUNTIME_FUNCTION *)(pc->base + dir->VirtualAddress), *rf = NULL;
    size_t lo = 0, hi = dir->Size / sizeof *table;
    DWORD rva;
    int hops;

    if ((const unsigned char *)p < pc->base || !dir->Size ||
        (ULONG_PTR)((const unsigned char *)p - pc->base) >= nt->OptionalHeader.SizeOfImage)
        return NULL;
    rva = (DWORD)((const unsigned char *)p - pc->base);
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (rva < table[mid].BeginAddress) {
            hi = mid;
        } else if (rva >= table[mid].EndAddress) {
            lo = mid + 1;
        } else {
            rf = &table[mid];
            break;
        }
    }
    if (!rf)
        return NULL;
    for (hops = 0; hops < 8; hops++) {      /* a function split in parts chains back to its first */
        unsigned char *unwind = pc->base + rf->UnwindData;
        if (!(unwind[0] & (UNW_FLAG_CHAININFO << 3)))
            break;
        rf = (RUNTIME_FUNCTION *)(unwind + 4 + ((unwind[2] + 1u) & ~1u) * 2);
    }
    return pc->base + rf->BeginAddress;
}

/* The function-table slot a native wrapper calls: its last `call [reg+N]` before its end. */
static int wrapper_slot(const struct pieces *pc, const struct draw_pieces *dr, const char *name)
{
    unsigned char *f = native_named(pc, dr, name);
    int i, slot = 0;

    if (!f || !inside(pc->text, f, 0x402))
        return 0;
    for (i = 0; i < 0x400; i++) {
        if (f[i] == 0xC3) {
            if (f[i + 1] == 0xCC || function_start(pc, f + i + 1) == f + i + 1)
                break;
        } else if (f[i] == 0xFF && f[i + 1] != 0x94 && (f[i + 1] & 0xF8) == 0x90) {
            int32_t d = rd32(f + i + 2);
            if (d >= 0x100 && d < 0x2000)
                slot = d;
        }
    }
    return slot;
}

static void find_draw_pieces(const struct pieces *pc, struct draw_pieces *dr)
{
    IMAGE_NT_HEADERS64 *nt;

    memset(dr, 0, sizeof *dr);
    if (!pc->base || !pc->text.start || !pc->rdata.start || !pc->data.start)
        return;
    nt = (IMAGE_NT_HEADERS64 *)(pc->base + ((IMAGE_DOS_HEADER *)pc->base)->e_lfanew);
    dr->delta = (LONG_PTR)pc->base - (LONG_PTR)nt->OptionalHeader.ImageBase;
    dr->vt_text = wrapper_slot(pc, dr, "UBrgUIFontRenderexecDrawText_UseImgPos");
    dr->vt_shadow_keep = wrapper_slot(pc, dr, "UBrgUIFontRenderexecDrawShadowText_UseImgPos_KeepColor");
    dr->vt_text_width = wrapper_slot(pc, dr, "UBrgUIFontRenderexecGetDrawTextWidthWithFontState");
    dr->vt_status_render = wrapper_slot(pc, dr, "UBrgUIHUD_PlayerStatusexecRenderProcess");
}

static int draw_pieces_ok(const struct draw_pieces *dr)
{
    return dr->vt_text && dr->vt_shadow_keep && dr->vt_text_width && dr->vt_status_render;
}

typedef void (*draw_text_fn)(void *font, void *state, void *image, struct fstring *text, int unused,
                             float x, float y, int a, int b);
typedef void (*text_width_fn)(void *font, void *state, struct fstring *text, float *w, float *h);
typedef void (*status_render_fn)(void *panel, void *hud);

static void *g_status, *g_font, *g_hud;     /* this frame's player status panel, font renderer, HUD */

/* The HUD's own text state (font, size), without the panel's own moves, at `size_percent`. */
static uint32_t text_state(unsigned char *state, int size_percent)
{
    static const wchar_t *zeroed[3] = {L"mAddX", L"mAddY", L"mRot"};
    unsigned char *f_state, *def, *f_sx, *f_sy, *f_font, *f;
    uint32_t size;
    int i;

    if (!g_status || !g_font)
        return 0;
    f_state = field_of(class_of(g_status), L"mFont2");
    if (!f_state || !(def = *(unsigned char **)(f_state + PROP_INNER)) || !readable(def, 0x100))
        return 0;
    size = *(uint32_t *)(def + STRUCT_SIZE);
    f_sx = field_of(def, L"mScaleX");
    f_sy = field_of(def, L"mScaleY");
    f_font = field_of(def, L"mFont");
    if (size - 1 > 255 || !f_sx || !f_sy || !f_font ||
        !readable((unsigned char *)g_status + offset_of(f_state), size))
        return 0;
    memcpy(state, (unsigned char *)g_status + offset_of(f_state), size);
    if (!*(void **)(state + offset_of(f_font)))
        return 0;
    for (i = 0; i < 3; i++)
        if ((f = field_of(def, zeroed[i])))
            *(float *)(state + offset_of(f)) = 0;
    *(float *)(state + offset_of(f_sx)) *= size_percent / 100.0f;
    *(float *)(state + offset_of(f_sy)) *= size_percent / 100.0f;
    return size;
}

/* A filled box (1920 x 1080 pixels) by the HUD's own Draw_Box; its draw colours put back after. */
static void draw_box(float x1, float y1, float x2, float y2, int alpha)
{
    unsigned char *colours, keep[16];
    float *linear, keep_linear[16], v[4];
    int i;

    if (!g_hud || !(colours = value_at(g_hud, L"mDrawColor", 16)) ||
        !(linear = value_at(g_hud, L"mDrawLinearColor", 64)))
        return;
    memcpy(keep, colours, 16);
    memcpy(keep_linear, linear, 64);
    for (i = 0; i < 4; i++) {
        colours[i * 4] = colours[i * 4 + 1] = colours[i * 4 + 2] = 0;
        colours[i * 4 + 3] = (unsigned char)alpha;
        linear[i * 4] = linear[i * 4 + 1] = linear[i * 4 + 2] = 0;
        linear[i * 4 + 3] = alpha / 255.0f;
    }
    v[0] = x1 * UI_SCALE;
    v[1] = y1 * UI_SCALE;
    v[2] = x2 * UI_SCALE;
    v[3] = y2 * UI_SCALE;
    call_function(g_hud, L"Draw_Box", v, sizeof v, NULL, 0);
    memcpy(colours, keep, 16);
    memcpy(linear, keep_linear, 64);
}

/* One line of text centred on (x, y) in 1920 x 1080 pixels, `size_percent` of the HUD's text
 * size, in `rgb`, with the HUD's shadow and a dark box behind it. */
static void draw_line(const wchar_t *text, float x, float y, int size_percent, unsigned rgb, int box)
{
    static wchar_t buf[200];
    unsigned char state[256], *colour[4], keep[4], *shadow_a;
    void *image;
    struct fstring str;
    float w = 0, h = 0;
    int *pos_x, *pos_y, i;

    if (!g_status || !g_font || !g_hud || !text[0] || !draw_pieces_ok(&g_dr))
        return;
    image = object_at(g_hud, L"mWhiteImage");
    if (!(pos_x = value_at(image, L"mPosX", 4)) || !(pos_y = value_at(image, L"mPosY", 4)))
        return;
    if (!text_state(state, size_percent))
        return;
    lstrcpynW(buf, text, 200);
    str.data = buf;
    str.count = str.max = lstrlenW(buf) + 1;
    ((text_width_fn)(*(void ***)g_font)[g_dr.vt_text_width / 8])(g_font, state, &str, &w, &h);
    if (!(w > 0 && w < 8000))
        w = 0;
    x = x * UI_SCALE - w * 0.5f;
    y *= UI_SCALE;
    if (box > 0 && w > 0) {
        float pad = 6.0f * size_percent / 100, tall = 30.0f * size_percent / 100;
        draw_box(x / UI_SCALE - pad, y / UI_SCALE - 2, (x + w) / UI_SCALE + pad, y / UI_SCALE - 2 + tall, box);
    }
    colour[0] = value_at(g_font, L"mColorR", 1);
    colour[1] = value_at(g_font, L"mColorG", 1);
    colour[2] = value_at(g_font, L"mColorB", 1);
    colour[3] = value_at(g_font, L"mColorA", 1);
    shadow_a = value_at(g_font, L"mShadowColorA", 1);
    for (i = 0; i < 4; i++)
        if (!colour[i])
            return;
    for (i = 0; i < 4; i++)
        keep[i] = *colour[i];
    *colour[0] = (unsigned char)(rgb >> 16);
    *colour[1] = (unsigned char)(rgb >> 8);
    *colour[2] = (unsigned char)rgb;
    *colour[3] = 255;
    if (shadow_a && *shadow_a)
        ((draw_text_fn)(*(void ***)g_font)[g_dr.vt_shadow_keep / 8])(g_font, state, image, &str, 0,
                                                                     x - *pos_x, y - *pos_y, 0, 0);
    else
        ((draw_text_fn)(*(void ***)g_font)[g_dr.vt_text / 8])(g_font, state, image, &str, 0,
                                                              x - *pos_x, y - *pos_y, 0, 0);
    for (i = 0; i < 4; i++)
        *colour[i] = keep[i];
}

/* ------------------------------------------------------------- the key */

static void *g_info, *g_game, *g_ui, *g_stage, *g_pawn;
static DWORD g_game_thread;

/* [settings] in lid-towerlayout.ini: the key (F1-F12 by number, 0 = none) and where the line goes. */
static struct {
    UINT key;
    int x, y, size;
} g_set = {VK_F7, 960, 120, 110};

static double g_notice_until;   /* the HUD line shows until then */
static double g_refresh_at;     /* >0: send StartHub once this time has passed and it is safe */
static double g_cache_at;       /* >0: StartHub went at this time; drop the pause map's copy once answered */
static int g_refreshed;         /* the line says the layout is in */
static int g_changes;

static FILETIME g_ini_time;

/* The settings file changed since it was last read (the HUD's layout mode writes x, y and size
 * here, and anyone may edit it with the game running). */
static int ini_changed(void)
{
    WIN32_FILE_ATTRIBUTE_DATA a;

    if (!g_ini_path[0] || !GetFileAttributesExW(g_ini_path, GetFileExInfoStandard, &a))
        return 0;
    if (CompareFileTime(&a.ftLastWriteTime, &g_ini_time) == 0)
        return 0;
    g_ini_time = a.ftLastWriteTime;
    return 1;
}

static void read_settings(void)
{
    int n;

    if (!g_ini_path[0])
        return;
    if (GetFileAttributesW(g_ini_path) == INVALID_FILE_ATTRIBUTES)
        WritePrivateProfileStringW(L"settings", L"key", L"7", g_ini_path);  /* say it is there */
    n = (int)GetPrivateProfileIntW(L"settings", L"key", 7, g_ini_path);
    g_set.key = n >= 1 && n <= 12 ? (UINT)(VK_F1 + n - 1) : 0;
    g_set.x = (int)GetPrivateProfileIntW(L"settings", L"x", 960, g_ini_path);
    g_set.y = (int)GetPrivateProfileIntW(L"settings", L"y", 120, g_ini_path);
    g_set.size = (int)GetPrivateProfileIntW(L"settings", L"size", 110, g_ini_path);
    if (g_set.size < 50 || g_set.size > 300)
        g_set.size = 110;
}

/* The player's controller says it takes input: the game's own "has control" test. */
static int has_control(void)
{
    void *pc = g_pawn ? object_at(g_pawn, L"Controller") : NULL;
    return pc ? call_returning(pc, L"IsInputEnable", NULL, 0) == 1 : 0;
}

/* The offline server's queue is empty: no request in flight or waiting. */
static int network_idle(void *nm)
{
    return nm && get_bool(nm, L"mRequesting") == 0 && array_count(nm, L"mPendingRequests") == 0 &&
           array_count(nm, L"mWaitingResponses") == 0;
}

static void on_key(int in_hub)
{
    wchar_t from[64], to[64];
    int next = next_layout(g_layout);

    layout_label(g_layout, from, 64);
    layout_label(next, to, 64);
    if (!set_layout(next)) {
        log_line("key  could not change the tower layout switch");
        return;
    }
    g_changes++;
    g_refreshed = 0;
    g_notice_until = now_ms() + 6000;
    g_refresh_at = now_ms() + 1500;     /* after the last of several presses */
    log_line("key  change %d: %ls -> %ls (layout %s), %s", g_changes, from, to, layout_name(next),
             in_hub == 1 ? "in the Waiting Room: it comes in once nothing else is going on"
                         : "in the tower: the next return to the Waiting Room takes it");
}

/* The new layout comes in with the StartHub request. In the Waiting Room the plugin sends it
 * (once the player has control, no menu is open, the Waiting Room has finished loading and no
 * other request is on its way); in the tower, arriving in the Waiting Room sends it anyway. */
static void refresh(int in_hub)
{
    static int was = -1;
    void *nm = g_game ? object_at(g_game, L"mNetworkManager") : NULL;
    uint32_t no_options = 0;
    double t = now_ms();

    if (g_refresh_at > 0 && in_hub == 1 && was == 0) {
        g_refresh_at = 0;           /* a normal arrival: the game's own StartHub took it */
        g_refreshed = 1;
        g_notice_until = t + 5000;
        g_cache_at = t;
        log_line("hub  back in the Waiting Room: the game took the layout");
    }
    if (in_hub == 0 || in_hub == 1)
        was = in_hub;

    if (g_refresh_at > 0 && in_hub == 1 && t >= g_refresh_at && has_control() &&
        call_returning(g_ui, L"CheckMenuOpen", &no_options, 4) == 0 &&
        get_bool(g_ui, L"mbIsOnMemoryResource_Hub_Loading") != 1 && network_idle(nm)) {
        g_refresh_at = 0;
        if (call_empty(nm, L"RequestStarthub") != 0) {
            log_line("hub  could not send StartHub - the layout comes in on the next return to the Waiting Room");
            return;
        }
        g_refreshed = 1;
        g_cache_at = t;
        g_notice_until = t + 5000;
        log_line("hub  StartHub sent, so the game takes the layout now");
    }

    /* The pause map keeps its own copy of the layout until it closes; once the answer is in, drop
     * it (StageManager.DeleteCacheAreaTemplate, what closing the map does) so it opens on the new one. */
    if (g_cache_at > 0 && t - g_cache_at >= 300 && (network_idle(nm) || t - g_cache_at > 15000)) {
        void *map = g_ui ? object_at(g_ui, L"mPauseMap") : NULL;
        g_cache_at = 0;
        if (!(map && get_bool(map, L"mbNowVisible") == 1) && call_empty(g_stage, L"DeleteCacheAreaTemplate") == 0)
            log_line("hub  the pause map's copy of the layout dropped - it opens on the new one");
    }
}

static void key_frame(HWND front)
{
    static int key_was;
    DWORD pid = 0;
    int down, in_hub;

    if (!g_stage || !g_ui)
        return;
    in_hub = call_returning(g_stage, L"IsInHub", NULL, 0);
    if (g_set.key) {
        if (front)
            GetWindowThreadProcessId(front, &pid);
        down = pid == GetCurrentProcessId() && (GetAsyncKeyState((int)g_set.key) & 0x8000);
        if (down && !key_was)
            on_key(in_hub);
        key_was = down;
    }
    refresh(in_hub);
}

static void draw_notice(void)
{
    wchar_t name[64], text[160];
    int shown;

    if (now_ms() > g_notice_until || !g_ui)
        return;
    shown = call_returning(g_ui, L"CheckVisibleHUD", NULL, 0);
    if (shown <= 0 || !(shown & 1))
        return;
    layout_label(g_layout, name, 64);
    swprintf(text, 160, L"Tower layout: %ls%ls", name,
             g_refreshed ? L" - in" : g_refresh_at > 0 ? L" - coming in" : L"");
    draw_line(text, (float)g_set.x, (float)g_set.y, g_set.size, 0xFFFFFF, 150);
}

/* ------------------------------------------------- drawing after the panel */

static void *g_status_table;
static status_render_fn g_status_original;
static int g_draw_on;

static void status_render_hook(void *panel, void *hud)
{
    if (g_status_original)
        g_status_original(panel, hud);
    if (GetCurrentThreadId() == g_game_thread)
        draw_notice();
}

/* Point the player status panel's RenderProcess slot at the plugin (once; the panel's class
 * keeps one function table). Another plugin's hook already there is kept and called. */
static void hook_status(void *panel)
{
    void **table = panel ? *(void ***)panel : NULL, **entry;
    static int failed;
    DWORD old;

    if (!g_draw_on || !table || g_status_table || !readable(table, (size_t)g_dr.vt_status_render + 8))
        return;
    entry = (void **)((unsigned char *)table + g_dr.vt_status_render);
    if (*entry == (void *)status_render_hook || !readable(*entry, 1) ||
        !VirtualProtect(entry, 8, PAGE_READWRITE, &old)) {
        if (!failed++)
            log_line("draw  could not hook the HUD's drawing - the layout line is not shown");
        return;
    }
    g_status_original = (status_render_fn)*entry;
    g_status_table = table;
    *entry = (void *)status_render_hook;
    VirtualProtect(entry, 8, old, &old);
    log_line("draw  the HUD's player status drawing is hooked%s",
             inside(g_pc.text, (void *)g_status_original, 1) ? "" : " (after another plugin's hook)");
}

/* ----------------------------------------------------------- each frame */

static void on_frame(HWND front)
{
    static int ready;

    g_frame++;
    if (!ready) {
        ready = 1;
        g_game_thread = GetCurrentThreadId();
        if (!check_names()) {
            log_line("key  the engine's name list does not look as expected - the key is off");
            ready = -1;
            return;
        }
        read_settings();
        ini_changed();      /* note the file's time: only a later change is read again */
        find_draw_pieces(&g_pc, &g_dr);
        g_draw_on = draw_pieces_ok(&g_dr);
        if (!g_draw_on)
            log_line("draw  the HUD's text code was not found - the key works, the layout line is not shown");
        if (g_set.key)
            log_line("key  F%d changes the tower layout", (int)(g_set.key - VK_F1 + 1));
        else
            log_line("key  no key set ([settings] key in lid-towerlayout.ini)");
    }
    if (ready < 0)
        return;
    {
        static double next_check;
        if (now_ms() >= next_check) {
            next_check = now_ms() + 250;
            if (ini_changed()) {
                read_settings();
                log_line("settings  read again: F%d, the line at %d,%d, size %d%%",
                         g_set.key ? (int)(g_set.key - VK_F1 + 1) : 0, g_set.x, g_set.y, g_set.size);
            }
        }
    }
    g_info = world_info();
    g_game = object_at(g_info, L"Game");
    g_ui = object_at(g_game, L"mUIManager");
    g_stage = object_at(g_game, L"mStageManager");
    g_pawn = object_at(object_at(g_ui, L"mPlayerCommonPawn"), L"mPawn");
    if (g_draw_on && g_ui) {
        g_status = object_at(g_ui, L"mPlayerStatus");
        g_font = object_at(g_ui, L"mFontRender");
        g_hud = object_at(g_ui, L"mHUD");
        if (g_status)
            hook_status(g_status);
    }
    key_frame(front);
}

typedef HWND (WINAPI *foreground_fn)(void);
static foreground_fn g_real_foreground;

/* Stands in for GetForegroundWindow. The game's main loop calls it once a
 * frame; that call - and only that one - also runs the plugin's frame work. */
static HWND WINAPI foreground_hook(void)
{
    HWND h = g_real_foreground();
    void **sp = __builtin_frame_address(0);
    void *want = g_pc.frame_call + 6;
    int i;

    if (__builtin_return_address(0) == want) {
        on_frame(h);
    } else if (readable(sp, 64 * 8)) {
        /* called through another plugin's hook of the same function */
        for (i = 0; i < 64; i++)
            if (sp[i] == want) {
                on_frame(h);
                break;
            }
    }
    return h;
}

static void hook_frame(void)
{
    DWORD old;

    if (!engine_ok(&g_pc)) {
        log_line("key  the engine code the key needs was not found (world %d, names %d, functions %d, "
                 "frame %d, name list %d, object list %d) - the key is off, the layout still works",
                 g_pc.gworld != NULL, g_pc.fname != NULL, g_pc.find_function != NULL,
                 g_pc.frame_import != NULL, g_pc.names != NULL, g_pc.objects != NULL);
        return;
    }
    if (!readable(g_pc.frame_import, 8) || !*g_pc.frame_import ||
        !VirtualProtect(g_pc.frame_import, 8, PAGE_READWRITE, &old)) {
        log_line("key  could not hook the frame loop - the key is off, the layout still works");
        return;
    }
    g_real_foreground = (foreground_fn)*g_pc.frame_import;
    *g_pc.frame_import = (void *)foreground_hook;
    VirtualProtect(g_pc.frame_import, 8, old, &old);
}

/* ------------------------------------------------------------ patch */

static void patch_game(void)
{
    unsigned char *base = (unsigned char *)GetModuleHandleW(NULL);
    int layout;

    find_pieces(base, &g_pc);
    if (!g_pc.lea) {
        log_line("the tower layout switch was not found exactly once - nothing changed, the game keeps "
                 "its own week. A game update may have moved it.");
        return;
    }
    layout = read_layout();
    if (layout == LAYOUT_OWN) {
        log_line("LID_TOWER_LAYOUT is 0 or not in masters.db - the game keeps its own week to begin with");
    } else if (!set_layout(layout)) {
        log_line("could not change the tower layout switch - nothing changed");
        return;
    } else {
        log_line("layout: ready - every game day uses layout %s (game+0x%llX)", layout_name(layout),
                 (unsigned long long)(g_pc.lea - base));
    }
    hook_frame();
}

/* ---------------------------------------------------------------- start */

static int running_in_the_game(void)
{
    wchar_t exe[MAX_PATH];
    const wchar_t *name;
    DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);

    if (n == 0 || n >= MAX_PATH)
        return 0;
    name = wcsrchr(exe, L'\\');
    name = name ? name + 1 : exe;
    return _wcsicmp(name, L"BrgGame-Steam.exe") == 0;
}

static void own_paths(HINSTANCE inst)
{
    wchar_t *slash;
    DWORD n = GetModuleFileNameW(inst, g_log_path, MAX_PATH);

    slash = (n && n < MAX_PATH - 24) ? wcsrchr(g_log_path, L'\\') : NULL;
    if (!slash) {
        g_log_path[0] = 0;
        return;
    }
    wcscpy(g_ini_path, g_log_path);
    wcscpy(g_ini_path + (slash - g_log_path) + 1, L"lid-towerlayout.ini");
    wcscpy(slash + 1, L"lid-towerlayout.log");
}

#ifndef LID_TOWERLAYOUT_NO_DLLMAIN
BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        own_paths(inst);
        if (!running_in_the_game())
            return TRUE;    /* some other program - change nothing */
        QueryPerformanceFrequency(&g_freq);
        QueryPerformanceCounter(&g_t0);
        log_line("LiD Tower Layout lid-towerlayout.dll " LID_DLL_VERSION " loaded");
        patch_game();
    }
    return TRUE;
}
#endif
