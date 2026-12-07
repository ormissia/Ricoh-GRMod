/* SPDX-License-Identifier: GPL-2.0-only */
#include <stdint.h>
#include "gr_border_ids.h"

enum { RECORD = 75, MAGIC = 0x314d4546, FORMAT_135 = 0, FORMAT_GR = 2, FORMATS = 3 };
typedef struct {
    uint32_t magic;
    uint32_t reserved;
    uint32_t counters[2];
} CounterRecord;

typedef struct {
    CounterRecord *counters;
    uint32_t picker; /* 0 for End Screen, otherwise the open format index plus one. */
} FilmRuntime;

typedef struct {
    FilmRuntime *runtime;
    const uint8_t *rows[FORMATS];
    uint32_t count[FORMATS];
    const uint8_t *membership;
    const uint16_t *icons[FORMATS];
    uint32_t name_base, format_title_base, gr_name_base, off_title;
} FilmMenu;

_Static_assert(sizeof(CounterRecord) == 16 && __builtin_offsetof(CounterRecord, counters) == 8, "settings layout");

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
    if (format == FORMAT_GR) return stock > 0 && stock <= m->count[format];
    return stock > 0 && stock < 128 && (m->membership[stock] & (1u << format));
}

/* These two alignment bytes of the native 0xB44-byte UserData record travel with BOX and dial saves. */
#define USER_CHOICE ((uint16_t *)(uintptr_t)(0x550832a8u + 4 + 0xd6))
/* +0x9af is the unused byte after the Handheld Night switch, also copied by BOX and U1–U3. */
#define USER_GR_CHOICE ((uint8_t *)(uintptr_t)(0x550832a8u + 4 + 0x9af))
enum { GR_CURRENT = 0x40, GR_ON = 0x80, GR_STYLE_MASK = 15 };
typedef struct { unsigned format, enabled, last[FORMATS]; } FilmChoice;

static FilmChoice choice(const FilmMenu *m) {
    uint8_t gr = __atomic_load_n(USER_GR_CHOICE, __ATOMIC_ACQUIRE);
    uint16_t raw = __atomic_load_n(USER_CHOICE, __ATOMIC_ACQUIRE);
    FilmChoice c = {raw >> 15, (raw >> 7) & 1u, {raw & 127u, (raw >> 8) & 127u, gr & GR_STYLE_MASK}};
    if ((gr & GR_CURRENT) && valid(m, FORMAT_GR, c.last[FORMAT_GR])) {
        c.format = FORMAT_GR;
        c.enabled = !!(gr & GR_ON);
    }
    if (!m->count[c.format]) {
        c.format = FORMAT_135;
        c.enabled = 0;
    }
    if (!valid(m, c.format, c.last[c.format])) c.enabled = 0;
    for (unsigned f = 0; f < FORMATS; ++f)
        if (!valid(m, f, c.last[f])) c.last[f] = m->count[f] ? m->rows[f][0] : 0;
    return c;
}

uint32_t fm_read(const FilmMenu *m) {
    FilmChoice c = choice(m);
    if (!c.enabled) return 0;
    return c.format == FORMAT_GR ? GR_BORDER_SELECTION+c.last[c.format] : 2*c.last[c.format]+c.format;
}

static unsigned stock_title(const FilmMenu *m, unsigned format, unsigned stock) {
    return (format == FORMAT_GR ? m->gr_name_base : m->name_base) + stock;
}

unsigned fm_title(const FilmMenu *m) {
    FilmChoice c = choice(m);
    return c.enabled ? stock_title(m, c.format, c.last[c.format]) : m->off_title;
}

unsigned fm_format(const FilmMenu *m) {
    return choice(m).format;
}

uint32_t *fm_counters(const FilmMenu *m) {
    CounterRecord *saved = __atomic_load_n(&m->runtime->counters, __ATOMIC_ACQUIRE);
    if (saved) return saved->counters;
    void *ap = store();
    if (!ap) return 0;
    CounterRecord *s = ALLOC(sizeof(*s));
    if (!s) return 0;
    *s = (CounterRecord){.magic = MAGIC};
    if (EXISTS(ap, RECORD) && SIZE(ap, RECORD) == sizeof(*s)) {
        if (!READ(ap, RECORD, sizeof(*s), s)) {
            FREE(s);
            return 0;
        }
        if (s->magic != MAGIC) *s = (CounterRecord){.magic = MAGIC};
    }
    if (__atomic_compare_exchange_n(&m->runtime->counters, &saved, s, 0, __ATOMIC_RELEASE, __ATOMIC_ACQUIRE))
        return s->counters;
    FREE(s);
    return saved->counters;
}

void fm_save(const FilmMenu *m) {
    CounterRecord *s = __atomic_load_n(&m->runtime->counters, __ATOMIC_ACQUIRE);
    if (!s) return;
    void *ap = store();
    if (!ap) return;
    CounterRecord copy = {.magic = MAGIC};
    for (unsigned i = 0; i < 2; ++i)
        copy.counters[i] = __atomic_load_n(&s->counters[i], __ATOMIC_RELAXED);
    WRITE(ap, RECORD, sizeof(copy), &copy);
}

static void write_choice(FilmChoice c) {
    uint8_t gr = c.last[FORMAT_GR];
    if (c.format == FORMAT_GR) {
        __atomic_store_n(USER_GR_CHOICE, gr | GR_CURRENT | (c.enabled ? GR_ON : 0), __ATOMIC_RELEASE);
        return;
    }
    /* Publish the film choice before the GR flag stops masking it. */
    uint16_t raw = c.last[0] | (c.enabled << 7) | (c.last[1] << 8) | (c.format << 15);
    __atomic_store_n(USER_CHOICE, raw, __ATOMIC_RELEASE);
    __atomic_store_n(USER_GR_CHOICE, gr, __ATOMIC_RELEASE);
}

void fm_disable(const FilmMenu *m) {
    FilmChoice c = choice(m);
    c.enabled = 0;
    write_choice(c);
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

_Static_assert(__builtin_offsetof(FilmRuntime, picker) == 4, "stock controller mode");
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

static unsigned picker_format(const FilmMenu *m) {
    return m->runtime->picker - 1;
}

static unsigned remembered_row(const FilmMenu *m, unsigned format, unsigned stock) {
    for (unsigned row = 0; row < m->count[format]; ++row)
        if (m->rows[format][row] == stock) return row;
    return 0;
}

void fm_preview_refresh(PreviewController *c, const FilmMenu *m) {
    FilmChoice selected = choice(m);
    unsigned f = picker_format(m), count = m->count[f], chosen = remembered_row(m, f, selected.last[f]);
    preview_layout(c, 1);
    TITLE_SET(c->title, m->format_title_base + f);
    LIST_SHOWN(c->list, count);
    for (unsigned row = 0; row < count; ++row) {
        void *item = LIST_ITEM(c->list, row);
        ITEM_CHECK(item, selected.enabled && selected.format == f && row == chosen);
        ITEM_TEXT(item, stock_title(m, f, m->rows[f][row]));
    }
    if (count) LIST_FOCUS(c->list, chosen);
}

void fm_preview_footer(PreviewController *c, const FilmMenu *m) {
    unsigned f = picker_format(m), row = LIST_SELECTED(c->list);
    if (row < m->count[f]) GRAPHIC_ICON(c->graphic, m->icons[f][row]);
    GRAPHIC_VISIBLE(c->graphic, row < m->count[f]);
}

unsigned fm_preview_confirm(PreviewController *c, const FilmMenu *m) {
    unsigned f = picker_format(m), row = LIST_SELECTED(c->list);
    if (row >= m->count[f]) return 0;
    FilmChoice selected = choice(m);
    unsigned previous = remembered_row(m, f, selected.last[f]);
    selected.format = f;
    selected.last[f] = m->rows[f][row];
    selected.enabled = 1;
    write_choice(selected);
    ITEM_CHECK(LIST_ITEM(c->list, previous), 0);
    ITEM_CHECK(LIST_ITEM(c->list, row), 1);
    return 1;
}

void fm_preview_down(PreviewController *c, unsigned repeat, const FilmMenu *m) {
    unsigned count = m->count[picker_format(m)];
    if (count && (!repeat || LIST_SELECTED(c->list) < count - 1))
        LIST_MOVE(c->list, 1, 1);
}
