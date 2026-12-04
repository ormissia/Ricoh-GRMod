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
    FilmSettings **slot;
    const uint8_t *rows[2];
    uint32_t count[2];
    const uint8_t *membership;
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
    FilmSettings *cached = __atomic_load_n(m->slot, __ATOMIC_ACQUIRE);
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
    if (__atomic_compare_exchange_n(m->slot, &cached, s, 0, __ATOMIC_RELEASE, __ATOMIC_ACQUIRE))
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

unsigned fm_stock_count(const FilmMenu *m) {
    return m->count[fm_format(m)];
}

unsigned fm_stock_at(unsigned index, const FilmMenu *m) {
    unsigned f = fm_format(m);
    return index < m->count[f] ? m->rows[f][index] : 0;
}

unsigned fm_remembered(const FilmMenu *m) {
    FilmSettings *s = settings(m);
    return s ? s->last[s->format] : m->rows[FORMAT_135][0];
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
    FilmSettings *s = __atomic_load_n(m->slot, __ATOMIC_ACQUIRE);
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
