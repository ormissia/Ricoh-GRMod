/* SPDX-License-Identifier: GPL-2.0-only */
#include <stdint.h>

enum { RECORD = 75, MAGIC = 0x314d4546, FORMAT_135 = 0, FORMAT_120 = 1 };
typedef struct {
    uint32_t magic;
    union {
        struct { uint8_t format, enabled, last[2]; };
        uint32_t selection;
    };
    uint32_t counters[2];
} FilmSettings;

typedef struct {
    FilmSettings *settings;
    uint32_t stock_menu;
} FilmRuntime;

typedef struct {
    FilmRuntime *runtime;
    const uint8_t *rows[2];
    uint32_t count[2];
    const uint8_t *membership;
    const uint16_t *icons[2];
    uint32_t name_base, stock_title;
} FilmMenu;

_Static_assert(sizeof(FilmSettings) == 16 && __builtin_offsetof(FilmSettings, counters) == 8, "settings layout");

#define NATIVE(address, type) ((type)(uintptr_t)(address))
#define STORAGE NATIVE(0x53aaab54, void *(*)(void))
#define EXISTS NATIVE(0x53aa7b9c, int (*)(void *, unsigned))
#define SIZE NATIVE(0x53aa7aec, unsigned (*)(void *, unsigned))
#define READ NATIVE(0x53aa7c48, int (*)(void *, unsigned, unsigned, void *))
#define WRITE NATIVE(0x53aa7d2c, int (*)(void *, unsigned, unsigned, const void *))
#define ALLOC NATIVE(0x53909154, void *(*)(unsigned))
#define FREE NATIVE(0x53909190, void (*)(void *))

static void *store(void) {
    uint8_t *root = STORAGE();
    return root ? *(void **)(root + 8) : 0;
}

static int valid(const FilmMenu *m, unsigned format, unsigned stock) {
    return stock > 0 && stock < 128 && (m->membership[stock] & (1u << format));
}

/* Publish after reading the record so the first menu and capture callers can race without
   reading partially initialized choices or replacing counters already used by a capture. */
static FilmSettings *settings(const FilmMenu *m) {
    FilmSettings *cached = __atomic_load_n(&m->runtime->settings, __ATOMIC_ACQUIRE);
    if (cached) return cached;
    void *ap = store();
    if (!ap) return 0;
    FilmSettings *s = ALLOC(sizeof(*s));
    if (!s) return 0;
    *s = (FilmSettings){.magic = MAGIC};
    if (EXISTS(ap, RECORD) && SIZE(ap, RECORD) == sizeof(*s)) {
        if (!READ(ap, RECORD, sizeof(*s), s)) {
            FREE(s);
            return 0;
        }
        if (s->magic != MAGIC) *s = (FilmSettings){.magic = MAGIC};
    }
    if (s->format > FORMAT_120 || !m->count[s->format]) {
        s->format = FORMAT_135;
        s->enabled = 0;
    }
    if (!valid(m, s->format, s->last[s->format])) s->enabled = 0;
    for (unsigned f = 0; f < 2; ++f) {
        if (!valid(m, f, s->last[f])) s->last[f] = m->count[f] ? m->rows[f][0] : 0;
    }
    if (__atomic_compare_exchange_n(&m->runtime->settings, &cached, s, 0, __ATOMIC_RELEASE, __ATOMIC_ACQUIRE))
        return s;
    FREE(s);
    return cached;
}

uint32_t fm_read(const FilmMenu *m) {
    FilmSettings *s = settings(m);
    if (!s) return 0;
    /* One aligned read for both the format and its confirmed stock. */
    uint32_t selection = __atomic_load_n(&s->selection, __ATOMIC_ACQUIRE);
    unsigned f = selection & 0xff;
    unsigned last = (selection >> (16 + 8 * f)) & 0xff;
    return ((selection >> 8) & 0xff) && valid(m, f, last) ? 2 * last + f : 0;
}

uint32_t *fm_counters(const FilmMenu *m) {
    FilmSettings *s = settings(m);
    return s ? s->counters : 0;
}

unsigned fm_format(const FilmMenu *m) {
    FilmSettings *s = settings(m);
    return s ? s->format : FORMAT_135;
}

/* Menu operations only publish the choice word. The two exposure counters belong to the
   capture pipeline and are copied at save time, never restored by a menu confirmation. */
static void persist(FilmSettings *s) {
    void *ap = store();
    if (!ap) return;
    FilmSettings copy = {.magic = MAGIC};
    copy.selection = __atomic_load_n(&s->selection, __ATOMIC_ACQUIRE);
    for (unsigned i = 0; i < 2; ++i)
        copy.counters[i] = __atomic_load_n(&s->counters[i], __ATOMIC_RELAXED);
    WRITE(ap, RECORD, sizeof(copy), &copy);
}

void fm_save(const FilmMenu *m) {
    FilmSettings *s = __atomic_load_n(&m->runtime->settings, __ATOMIC_ACQUIRE);
    if (s) persist(s);
}

enum { OFF, FORMAT, STOCK };

void fm_choose(unsigned action, unsigned index, const FilmMenu *m) {
    FilmSettings *s = settings(m);
    if (!s) return;
    uint32_t choice = __atomic_load_n(&s->selection, __ATOMIC_ACQUIRE);
    uint8_t *v = (uint8_t *)&choice;
    if (action == OFF) v[1] = 0;
    else if (action == FORMAT && index < 2 && m->count[index]) v[0] = index;
    else if (action == STOCK && index < m->count[v[0]]) {
        v[2 + v[0]] = m->rows[v[0]][index];
        v[1] = 1;
    } else return;
    __atomic_store_n(&s->selection, choice, __ATOMIC_RELEASE);
}

typedef struct {
    uint8_t base[0x15c];
    void *title, *buttons, *graphic, *list;
} PreviewController;

typedef void (*SetValue)(void *, unsigned);
typedef void (*SetRect)(void *, const int *);
#define LIST_SELECTED NATIVE(0x5359475c, unsigned (*)(void *))
#define LIST_ITEM NATIVE(0x5359468c, void *(*)(void *, unsigned))
#define LIST_SHOWN NATIVE(0x53594dd4, SetValue)
#define LIST_FOCUS NATIVE(0x53595378, SetValue)
#define LIST_MOVE NATIVE(0x535951a8, void (*)(void *, int, unsigned))
#define ITEM_CHECK NATIVE(0x5359e934, SetValue)
#define ITEM_TEXT NATIVE(0x5359e9d4, SetValue)
#define TITLE_SET NATIVE(0x535a2ea4, SetValue)
#define GRAPHIC_ICON NATIVE(0x5359aa2c, SetValue)
#define GRAPHIC_VISIBLE NATIVE(0x535ad6ac, SetValue)
#define GRAPHIC_ALIGN_X NATIVE(0x5359aabc, SetValue)
#define GRAPHIC_ALIGN_Y NATIVE(0x5359aad0, SetValue)

_Static_assert(__builtin_offsetof(FilmRuntime, stock_menu) == 4, "stock controller mode");
_Static_assert(__builtin_offsetof(PreviewController, list) == 0x168, "End Screen widgets");

static void set_rect(void *view, int x, int y, int w, int h) {
    int rect[] = {x, y, w, h};
    (*(SetRect **)view)[0x18 / sizeof(SetRect)](view, rect);
}

/* The same controller also shows the camera's two End Screen rows and any power-off pictures. */
static void preview_layout(PreviewController *c, unsigned stock) {
    /* View's rectangle begins at +0x20. Only restore widgets previously laid out for film. */
    if (!stock && *(const int *)((const uint8_t *)c->graphic + 0x24) != 60) return;
    set_rect(c->graphic, 100, stock ? 60 : 80, 520, stock ? 120 : 200);
    set_rect(c->list, 0, stock ? 180 : 300, 720, stock ? 240 : 120);
    GRAPHIC_ALIGN_X(c->graphic, stock);
    GRAPHIC_ALIGN_Y(c->graphic, stock);
    GRAPHIC_VISIBLE(c->graphic, 1);
}

void fm_preview_restore(PreviewController *c) {
    preview_layout(c, 0);
}

static unsigned remembered_row(const FilmMenu *m, unsigned format) {
    FilmSettings *s = settings(m);
    if (s) for (unsigned row = 0; row < m->count[format]; ++row)
        if (m->rows[format][row] == s->last[format]) return row;
    return 0;
}

void fm_preview_refresh(PreviewController *c, const FilmMenu *m) {
    unsigned f = fm_format(m), count = m->count[f], chosen = remembered_row(m, f);
    preview_layout(c, 1);
    TITLE_SET(c->title, m->stock_title);
    LIST_SHOWN(c->list, count);
    for (unsigned row = 0; row < count; ++row) {
        void *item = LIST_ITEM(c->list, row);
        ITEM_CHECK(item, row == chosen);
        ITEM_TEXT(item, m->name_base + m->rows[f][row]);
    }
    if (count) LIST_FOCUS(c->list, chosen);
}

void fm_preview_footer(PreviewController *c, const FilmMenu *m) {
    unsigned f = fm_format(m), row = LIST_SELECTED(c->list);
    if (row < m->count[f]) GRAPHIC_ICON(c->graphic, m->icons[f][row]);
    GRAPHIC_VISIBLE(c->graphic, row < m->count[f]);
}

unsigned fm_preview_confirm(PreviewController *c, const FilmMenu *m) {
    unsigned f = fm_format(m), row = LIST_SELECTED(c->list);
    if (row >= m->count[f]) return 0;
    unsigned previous = remembered_row(m, f);
    fm_choose(STOCK, row, m);
    ITEM_CHECK(LIST_ITEM(c->list, previous), 0);
    ITEM_CHECK(LIST_ITEM(c->list, row), 1);
    return 1;
}

void fm_preview_down(PreviewController *c, unsigned repeat, const FilmMenu *m) {
    unsigned count = m->count[fm_format(m)];
    if (count && (!repeat || LIST_SELECTED(c->list) < count - 1))
        LIST_MOVE(c->list, 1, 1);
}
