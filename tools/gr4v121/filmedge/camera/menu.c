/* SPDX-License-Identifier: GPL-2.0-only */
#include <stdint.h>
#include "gr_border_ids.h"
#include "live_preview.h"

enum { RECORD = 75, MAGIC = 0x314d4546, FORMAT_135 = 0, FORMAT_120 = 1, FORMAT_GR = 2, FORMATS = 3 };
enum { BORDER_OFF, BORDER_ON, BORDER_ON_HIDDEN, BORDER_MODES };
enum { FILM_GATES = GR_FILM_GATE_SHOULDERED + 1 };
typedef struct {
    uint32_t magic;
    uint32_t reserved;
    uint32_t counters[2];
} CounterRecord;

typedef struct {
    void *controller, *root;
    unsigned request, generation;
} FilmLiveView;

typedef union {
    GrLiveFit fit;
    uint32_t words[__builtin_offsetof(GrLiveFit, plane) / sizeof(uint32_t)];
} LiveFitSnapshot;

typedef struct {
    uint32_t request, generation;
    LiveFitSnapshot shown;
    uint32_t last_request, native_size, native_position, native_scale;
    uint32_t position, scale;
    unsigned fitted_lcd;
} FilmDisplay;

typedef struct {
    CounterRecord *counters;
    uint32_t picker; /* 0 for End Screen, otherwise the open format index plus one. */
    FilmLiveView view[2];
    uint32_t apex[3];
    unsigned has_exposure, orientation;
    FilmDisplay display;
    unsigned adj_page;
    unsigned adj_focus; /* Row plus one for the next list rebuild. */
    unsigned gate_override; /* Zero until a gate is confirmed. */
} FilmRuntime;

typedef struct {
    FilmRuntime *runtime;
    const uint8_t *rows[FORMATS];
    uint32_t count[FORMATS];
    const uint8_t *membership;
    const uint16_t *icons[FORMATS];
    uint32_t name_base, format_title_base, gr_name_base;
    const uint16_t *covers;
    uint32_t format_icon_base, gr_icon, mode_title;
    const uint16_t *adj_titles;
    uint32_t back_title, back_icon;
    uint32_t mode_titles[BORDER_MODES], mode_icons[BORDER_MODES];
    uint32_t default_gate, gate_help_title;
    uint32_t gate_titles[FILM_GATES], gate_icons[FILM_GATES];
    uint32_t disabled_gate_icons[FILM_GATES];
} FilmMenu;

typedef struct {
    const FilmMenu *menu;
    unsigned adj_function;
    void (*paint)(const GrLiveBorder *);
    int (*fit)(const GrLiveRequest *);
    const uint16_t (*aspects)[2];
    const volatile uint32_t *look;
    unsigned hlg_style;
    unsigned width, height;
    unsigned (*gate_inset)(const GrLiveFit *, unsigned);
} FilmLiveMenu;

_Static_assert(sizeof(CounterRecord) == 16 && __builtin_offsetof(CounterRecord, counters) == 8, "settings layout");
_Static_assert(__builtin_offsetof(FilmMenu, covers) == 56, "film menu resource pointers");
_Static_assert(__builtin_offsetof(FilmMenu, adj_titles) == 72, "ADJ border titles");
_Static_assert(__builtin_offsetof(FilmMenu, mode_titles) == 84, "border mode titles");
_Static_assert(__builtin_offsetof(FilmMenu, default_gate) == 108, "film gate settings");
_Static_assert(sizeof(FilmRuntime) <= 0x100, "film settings runtime allocation");
_Static_assert((GR_FILM_GATE_MASK & (GR_LIVE_SELECTION | (255u << GR_LIVE_ASPECT_SHIFT) |
                                    (3u << GR_LIVE_ORIENTATION_SHIFT) | GR_LIVE_ADJ)) == 0,
               "film gate must fit live request flags");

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
enum { APPLY_ONLY = 0x10, GR_CURRENT = 0x40, GR_ON = 0x80, GR_STYLE_MASK = 15 };
typedef struct { unsigned format, enabled, last[FORMATS], apply_only; } FilmChoice;

static FilmChoice choice(const FilmMenu *m) {
    uint8_t gr = __atomic_load_n(USER_GR_CHOICE, __ATOMIC_ACQUIRE);
    uint16_t raw = __atomic_load_n(USER_CHOICE, __ATOMIC_ACQUIRE);
    FilmChoice c = {.format = raw >> 15, .enabled = (raw >> 7) & 1u,
                    .last = {raw & 127u, (raw >> 8) & 127u, gr & GR_STYLE_MASK}};
    if ((gr & GR_CURRENT) && valid(m, FORMAT_GR, c.last[FORMAT_GR])) {
        c.format = FORMAT_GR;
        c.enabled = !!(gr & GR_ON);
    }
    if (!m->count[c.format]) {
        c.format = FORMAT_135;
        c.enabled = 0;
    }
    if (!valid(m, c.format, c.last[c.format])) c.enabled = 0;
    c.apply_only = c.enabled && (gr & APPLY_ONLY);
    for (unsigned f = 0; f < FORMATS; ++f)
        if (!valid(m, f, c.last[f])) c.last[f] = m->count[f] ? m->rows[f][0] : 0;
    return c;
}

static unsigned choice_id(unsigned format, unsigned stock) {
    return format == FORMAT_GR ? GR_BORDER_SELECTION + stock : 2 * stock + format;
}

static unsigned choice_format(unsigned value) {
    return value >= GR_BORDER_SELECTION ? FORMAT_GR : value & 1;
}

static unsigned choice_stock(unsigned value) {
    return value >= GR_BORDER_SELECTION ? value - GR_BORDER_SELECTION : value >> 1;
}

static unsigned active_choice(FilmChoice c) {
    return c.enabled ? choice_id(c.format, c.last[c.format]) : 0;
}

uint32_t fm_read(const FilmMenu *m) {
    return active_choice(choice(m));
}

static unsigned stock_title(const FilmMenu *m, unsigned format, unsigned stock) {
    return (format == FORMAT_GR ? m->gr_name_base : m->name_base) + stock;
}

static unsigned format_icon(const FilmMenu *m, unsigned format) {
    return format == FORMAT_GR ? m->gr_icon : m->format_icon_base + format;
}

unsigned fm_format(const FilmMenu *m) {
    return choice(m).format;
}

static CounterRecord *counter_record(const FilmMenu *m) {
    CounterRecord *saved = __atomic_load_n(&m->runtime->counters, __ATOMIC_ACQUIRE);
    if (saved) return saved;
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
        return s;
    FREE(s);
    return saved;
}

uint32_t *fm_counters(const FilmMenu *m) {
    CounterRecord *s = counter_record(m);
    return s ? s->counters : 0;
}

static int has_film(const FilmMenu *m) {
    return m->count[FORMAT_135] || m->count[FORMAT_120];
}

static unsigned film_gate(const FilmMenu *m) {
    unsigned encoded = __atomic_load_n(&m->runtime->gate_override, __ATOMIC_ACQUIRE);
    if (!encoded) {
        const CounterRecord *s = counter_record(m);
        encoded = s ? s->reserved : 0;
    }
    return encoded && encoded <= FILM_GATES ? encoded - 1 : m->default_gate;
}

uint32_t fm_capture_choice(const FilmMenu *m) {
    unsigned value = fm_read(m);
    if (value && value < GR_BORDER_SELECTION) value |= film_gate(m) << GR_FILM_GATE_SHIFT;
    return value;
}

void fm_gate_set(const FilmMenu *m, unsigned gate) {
    if (gate < FILM_GATES && fm_format(m) != FORMAT_GR)
        __atomic_store_n(&m->runtime->gate_override, gate + 1, __ATOMIC_RELEASE);
}

static unsigned gate_icon(const FilmMenu *m) {
    return (fm_format(m) == FORMAT_GR ? m->disabled_gate_icons : m->gate_icons)[film_gate(m)];
}

unsigned fm_gate_current(const FilmMenu *m, unsigned gate) {
    return film_gate(m) == gate;
}

void fm_save(const FilmMenu *m) {
    CounterRecord *s = __atomic_load_n(&m->runtime->counters, __ATOMIC_ACQUIRE);
    if (!s && __atomic_load_n(&m->runtime->gate_override, __ATOMIC_ACQUIRE)) s = counter_record(m);
    if (!s) return;
    void *ap = store();
    if (!ap) return;
    unsigned gate = __atomic_load_n(&m->runtime->gate_override, __ATOMIC_ACQUIRE);
    CounterRecord copy = {.magic = MAGIC, .reserved = gate ? gate : s->reserved};
    for (unsigned i = 0; i < 2; ++i)
        copy.counters[i] = __atomic_load_n(&s->counters[i], __ATOMIC_RELAXED);
    WRITE(ap, RECORD, sizeof(copy), &copy);
}

static void write_choice(FilmChoice c) {
    uint8_t gr = c.last[FORMAT_GR] | (c.apply_only ? APPLY_ONLY : 0);
    if (c.format == FORMAT_GR) {
        __atomic_store_n(USER_GR_CHOICE, gr | GR_CURRENT | (c.enabled ? GR_ON : 0), __ATOMIC_RELEASE);
        return;
    }
    /* Publish the film choice before the GR flag stops masking it. */
    uint16_t raw = c.last[0] | (c.enabled << 7) | (c.last[1] << 8) | (c.format << 15);
    __atomic_store_n(USER_CHOICE, raw, __ATOMIC_RELEASE);
    __atomic_store_n(USER_GR_CHOICE, gr, __ATOMIC_RELEASE);
}

static unsigned border_mode(FilmChoice c) {
    if (!c.enabled) return BORDER_OFF;
    return c.apply_only ? BORDER_ON_HIDDEN : BORDER_ON;
}

static unsigned chosen_format(FilmChoice c) {
    return c.last[c.format] ? c.format : FORMAT_GR;
}

void fm_mode_set(const FilmMenu *m, unsigned mode) {
    if (mode >= BORDER_MODES) return;
    FilmChoice c = choice(m);
    c.enabled = mode != BORDER_OFF;
    c.apply_only = mode == BORDER_ON_HIDDEN;
    if (c.enabled) c.format = chosen_format(c);
    write_choice(c);
}

unsigned fm_mode_current(const FilmMenu *m, unsigned mode) {
    return border_mode(choice(m)) == mode;
}

static void select_stock(FilmChoice selected, unsigned format, unsigned stock) {
    selected.format = format;
    selected.last[format] = stock;
    write_choice(selected);
}

static unsigned remembered_row(const FilmMenu *m, unsigned format, unsigned stock) {
    for (unsigned row = 0; row < m->count[format]; ++row)
        if (m->rows[format][row] == stock) return row;
    return 0;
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
#define ITEM_ICON_TEXT NATIVE(0x5359eae4, void (*)(void *, unsigned, unsigned))
#define ADJ_ITEM_ICON NATIVE(0x535a198c, SetValue)
#define ADJ_ITEM_TEXT NATIVE(0x535a1a60, SetValue)
#define ADJ_REFRESH NATIVE(0x531c0f08, void (*)(void *))
#define TITLE_SET NATIVE(0x535a2ea4, SetValue)
#define GRAPHIC_ICON NATIVE(0x5359aa2c, SetValue)
#define VIEW_VISIBLE NATIVE(0x535ad6ac, SetValue)
#define GRAPHIC_ALIGN_X NATIVE(0x5359aabc, SetValue)
#define GRAPHIC_ALIGN_Y NATIVE(0x5359aad0, SetValue)
#define ROW_TEXT NATIVE(0x53596f7c, void (*)(void *, unsigned, unsigned))
#define TOP_TITLE NATIVE(0x5359ddb4, SetValue)
#define TOP_ICON NATIVE(0x5359e01c, SetValue)
#define TOP_ICON_PAIR NATIVE(0x5359e104, void (*)(void *, unsigned, unsigned))
#define SUB_ICON NATIVE(0x535a6d7c, SetValue)

_Static_assert(__builtin_offsetof(FilmRuntime, picker) == 4, "stock controller mode");
_Static_assert(__builtin_offsetof(PreviewController, list) == 0x168, "End Screen widgets");

enum { ADJ_MODE_PAGE = FORMATS + 1, ADJ_GATE_PAGE };
enum { ADJ_BACK = GR_BORDER_SELECTION + GR_STYLE_MASK + 1, ADJ_MODE, ADJ_MODE_CHOICE,
       ADJ_GATE = ADJ_MODE_CHOICE + BORDER_MODES, ADJ_GATE_CHOICE, ADJ_FORMAT = ADJ_GATE_CHOICE + FILM_GATES };

static unsigned adj_choice(const FilmMenu *m, unsigned row) {
    unsigned page = m->runtime->adj_page;
    if (page) {
        if (!row) return ADJ_BACK;
        --row;
        if (page == ADJ_MODE_PAGE) return row < BORDER_MODES ? ADJ_MODE_CHOICE + row : UINT32_MAX;
        if (page == ADJ_GATE_PAGE) return row < FILM_GATES ? ADJ_GATE_CHOICE + row : UINT32_MAX;
        unsigned format = page - 1;
        return row < m->count[format] ? choice_id(format, m->rows[format][row]) : UINT32_MAX;
    }
    if (!row) return ADJ_MODE;
    --row;
    if (has_film(m)) {
        if (!row) return ADJ_GATE;
        --row;
    }
    for (unsigned format = 0; format < FORMATS; ++format) {
        if (!m->count[format]) continue;
        if (!row) return ADJ_FORMAT + format;
        --row;
    }
    return UINT32_MAX;
}

unsigned fm_adj_count(const FilmMenu *m) {
    unsigned page = m->runtime->adj_page;
    if (page == ADJ_MODE_PAGE) return 1 + BORDER_MODES;
    if (page == ADJ_GATE_PAGE) return 1 + FILM_GATES;
    if (page) return 1 + m->count[page - 1];
    return 1 + has_film(m) + !!m->count[FORMAT_135] + !!m->count[FORMAT_120] + !!m->count[FORMAT_GR];
}

static unsigned adj_default_choice(const FilmMenu *m, FilmChoice c) {
    unsigned page = m->runtime->adj_page;
    if (page == ADJ_MODE_PAGE) return ADJ_MODE_CHOICE + border_mode(c);
    if (page == ADJ_GATE_PAGE) return ADJ_GATE_CHOICE + film_gate(m);
    if (page) {
        unsigned format = page - 1;
        return choice_id(format, c.last[format]);
    }
    return c.enabled ? ADJ_FORMAT + c.format : ADJ_MODE;
}

unsigned fm_adj_current(const FilmMenu *m, unsigned row) {
    FilmChoice c = choice(m);
    unsigned page = m->runtime->adj_page;
    if (page && page <= FORMATS && c.format != page - 1) return 0;
    return adj_choice(m, row) == adj_default_choice(m, c);
}

static unsigned adj_row(const FilmMenu *m, unsigned value) {
    unsigned rows = fm_adj_count(m);
    for (unsigned row = 0; row < rows; ++row)
        if (adj_choice(m, row) == value) return row;
    return 0;
}

static void *adj_list(void *controller) {
    return *(void **)((uint8_t *)controller + 0x1f8);
}

static unsigned adj_focused(void *controller, const FilmMenu *m) {
    void *list = adj_list(controller);
    return list ? adj_choice(m, LIST_SELECTED(list)) : UINT32_MAX;
}

void fm_adj_text(void *controller, unsigned row, const FilmMenu *m) {
    unsigned value = adj_choice(m, row);
    if (value == UINT32_MAX) return;
    unsigned title;
    if (value >= ADJ_FORMAT) title = m->format_title_base + value - ADJ_FORMAT;
    else if (value >= ADJ_GATE_CHOICE) title = m->gate_titles[value - ADJ_GATE_CHOICE];
    else if (value == ADJ_GATE) title = m->gate_help_title;
    else if (value >= ADJ_MODE_CHOICE) title = m->mode_titles[value - ADJ_MODE_CHOICE];
    else if (value == ADJ_MODE) title = m->mode_title;
    else if (value == ADJ_BACK) title = m->back_title;
    else title = m->adj_titles[value];
    ROW_TEXT(*(void **)((uint8_t *)controller + 0x160), title, 0);
}

void fm_adj_draw(void *controller, unsigned row, const FilmMenu *m) {
    unsigned value = adj_choice(m, row);
    if (value == UINT32_MAX) return;
    unsigned icon;
    if (value >= ADJ_FORMAT) icon = format_icon(m, value - ADJ_FORMAT);
    else if (value >= ADJ_GATE_CHOICE) icon = m->gate_icons[value - ADJ_GATE_CHOICE];
    else if (value == ADJ_GATE) icon = gate_icon(m);
    else if (value >= ADJ_MODE_CHOICE) icon = m->mode_icons[value - ADJ_MODE_CHOICE];
    else if (value == ADJ_MODE) icon = m->mode_icons[border_mode(choice(m))];
    else if (value == ADJ_BACK) icon = m->back_icon;
    else icon = m->covers[value];
    void *item = LIST_ITEM(adj_list(controller), row);
    ADJ_ITEM_TEXT(item, 0);
    ADJ_ITEM_ICON(item, icon);
}

static void adj_refresh(void *controller, unsigned row, const FilmMenu *m) {
    m->runtime->adj_focus = row + 1;
    ADJ_REFRESH(controller);
}

void fm_adj_reset(const FilmMenu *m) {
    m->runtime->adj_page = 0;
    m->runtime->adj_focus = adj_row(m, adj_default_choice(m, choice(m))) + 1;
}

unsigned fm_adj_restore_focus(void *controller, const FilmMenu *m) {
    unsigned focus = m->runtime->adj_focus;
    if (!focus) return 0;
    m->runtime->adj_focus = 0;
    LIST_FOCUS(adj_list(controller), focus - 1);
    return 1;
}

unsigned fm_adj_confirm(void *controller, const FilmMenu *m) {
    unsigned value = adj_focused(controller, m);
    if (value == UINT32_MAX) return 0;
    if (value == ADJ_GATE && fm_format(m) == FORMAT_GR) return 1;
    if (value == ADJ_MODE || value == ADJ_GATE || value >= ADJ_FORMAT) {
        m->runtime->adj_page = value == ADJ_MODE ? ADJ_MODE_PAGE : value == ADJ_GATE ? ADJ_GATE_PAGE : value - ADJ_FORMAT + 1;
        adj_refresh(controller, adj_row(m, adj_default_choice(m, choice(m))), m);
        return 1;
    }
    if (value == ADJ_BACK) {
        unsigned page = m->runtime->adj_page;
        unsigned parent = page == ADJ_MODE_PAGE ? ADJ_MODE : page == ADJ_GATE_PAGE ? ADJ_GATE : ADJ_FORMAT + page - 1;
        m->runtime->adj_page = 0;
        adj_refresh(controller, adj_row(m, parent), m);
        return 1;
    }
    if (value >= ADJ_GATE_CHOICE)
        fm_gate_set(m, value - ADJ_GATE_CHOICE);
    else if (value >= ADJ_MODE_CHOICE)
        fm_mode_set(m, value - ADJ_MODE_CHOICE);
    else
        select_stock(choice(m), choice_format(value), choice_stock(value));
    return 0;
}

#define LIVE_SETTING_ROOT NATIVE(0x53750a58, void **(*)(void))
#define LIVE_IS_MOVIE NATIVE(0x5377d748, int (*)(const void *))
#define LIVE_ASPECT NATIVE(0x5377e5f0, unsigned (*)(const void *))
#define LIVE_DIRECTION NATIVE(0x5377be40, unsigned (*)(const void *))
#define LIVE_ADJ_FUNCTION NATIVE(0x531bf0c0, unsigned (*)(const void *, unsigned))
#define LIVE_INVALIDATE NATIVE(0x535ad5f4, void (*)(void *))
#define LCD_VTABLE 0x5407a2e0u
#define LCD_SYNC NATIVE(0x5392b544, unsigned (*)(void *))
#define LCD_POSITION NATIVE(0x539c7ac0, void (*)(void *, unsigned, unsigned))
#define SCREEN_ADJ 0x02000000u

typedef void (*LcdScaleSetter)(void *, unsigned, unsigned, unsigned, int);
#define LCD_SCALE_X NATIVE(0x539c7378, LcdScaleSetter)
#define LCD_SCALE_Y NATIVE(0x539c753c, LcdScaleSetter)

static unsigned live_screen(void) {
    return *(const volatile uint32_t *)(uintptr_t)0x55088534;
}

static int shooting_view(unsigned screen) {
    return screen == 0x08000000 || screen == 0x08000002 || screen == 0x08000003;
}

static int live_scene(void) {
    const volatile uint32_t *initialized = (const volatile uint32_t *)(uintptr_t)0x55083240;
    const volatile uint8_t *capture = (const volatile uint8_t *)(uintptr_t)0x55083138;
    return !(*initialized & 1) || !capture[0x25];
}

static int display_scope(uint32_t request) {
    unsigned screen = live_screen();
    return (request & GR_LIVE_ADJ ? screen == SCREEN_ADJ : shooting_view(screen)) && live_scene();
}

static unsigned read_fit(const FilmDisplay *display, LiveFitSnapshot *target) {
    unsigned generation = __atomic_load_n(&display->generation, __ATOMIC_ACQUIRE);
    if (generation & 1) return 0;
    for (unsigned i = 0; i < sizeof(target->words) / sizeof(*target->words); ++i)
        target->words[i] = __atomic_load_n(display->shown.words + i, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (generation != __atomic_load_n(&display->generation, __ATOMIC_RELAXED))
        return 0;
    return target->fit.request;
}

static void publish_fit(FilmDisplay *display, const LiveFitSnapshot *snapshot) {
    unsigned count = sizeof(snapshot->words) / sizeof(*snapshot->words);
    unsigned i = 0;
    while (i < count && snapshot->words[i] == display->shown.words[i]) ++i;
    if (i == count) return;
    unsigned generation = __atomic_fetch_add(&display->generation, 1, __ATOMIC_ACQ_REL);
    for (; i < count; ++i)
        __atomic_store_n(display->shown.words + i, snapshot->words[i], __ATOMIC_RELAXED);
    __atomic_store_n(&display->generation, generation + 2, __ATOMIC_RELEASE);
}

static int reconcile_lcd(uint8_t *device, const FilmLiveMenu *live, uint8_t *plane_driver) {
    const uintptr_t *vtable = *(const uintptr_t **)device;
    if ((uintptr_t)vtable != LCD_VTABLE) return 0;
    FilmDisplay *display = &live->menu->runtime->display;
    uint32_t request = __atomic_load_n(&display->request, __ATOMIC_ACQUIRE);
    if (request && !display_scope(request)) request = 0;

    unsigned direct = device[0xaa];
    const uint8_t *input = direct <= 1 ? *(const uint8_t **)(device + (direct ? 0xac : 0x70)) : 0;
    if (!input || !input[1] || (input[0x20] != 1 && input[0x20] != 2)) {
        /* The AF direct-draw handover can have no descriptor for one LCD pass. */
        if (display->shown.fit.request && display->shown.fit.request != request) {
            LiveFitSnapshot cleared;
            for (unsigned i = 0; i < sizeof(cleared.words) / sizeof(*cleared.words); ++i) cleared.words[i] = 0;
            publish_fit(display, &cleared);
            display->last_request = 0;
        }
        if (plane_driver) {
            display->native_size = 0;
            display->scale = 0;
        }
        return 0;
    }
    unsigned sw = *(const uint16_t *)(input + 0x26), sh = *(const uint16_t *)(input + 0x28);
    unsigned x = *(const uint16_t *)(input + 0x2a), y = *(const uint16_t *)(input + 0x2c);
    unsigned nx = input[0x2e], dx = input[0x2f], ny = input[0x30], dy = input[0x31];
    uint32_t size = sw | (sh << 16), pos = x | (y << 16);
    uint32_t scaling = nx | (dx << 8) | (ny << 16) | (dy << 24);
    if (!plane_driver && request == display->last_request && size == display->native_size &&
        pos == display->native_position && scaling == display->native_scale &&
        (request || !display->fitted_lcd))
        return 0;

    LiveFitSnapshot snapshot;
    for (unsigned i = 0; i < sizeof(snapshot.words) / sizeof(*snapshot.words); ++i) snapshot.words[i] = 0;
    if (request && sw >= 128 && sh >= 16 && nx && dx && ny && dy) {
        unsigned aspect = (request >> GR_LIVE_ASPECT_SHIFT) & 255;
        GrLiveRequest fit = {.original = {x, y, sw, sh, nx, dx, ny, dy},
                             .screen_width = live->width, .screen_height = live->height,
                             .selection = request & GR_LIVE_SELECTION,
                             .orientation = (request >> GR_LIVE_ORIENTATION_SHIFT) & 3,
                             .aspect_width = live->aspects[aspect][0], .aspect_height = live->aspects[aspect][1],
                             .result = &snapshot.fit,
                             .previous = display->shown.fit.request == request ? &display->shown.fit : 0,
                             .gate = (request & GR_FILM_GATE_MASK) >> GR_FILM_GATE_SHIFT};
        if (live->fit(&fit)) snapshot.fit.request = request;
    }
    const GrLivePlane *fitted = &snapshot.fit.plane;
    if (snapshot.fit.request) {
        x = fitted->x; y = fitted->y;
        nx = fitted->horizontal_num; dx = fitted->horizontal_den;
        ny = fitted->vertical_num; dy = fitted->vertical_den;
    }
    unsigned new_position = x | (y << 16), new_scale = nx | (dx << 8) | (ny << 16) | (dy << 24);
    int moved = new_position != display->position || new_scale != display->scale;
    if (plane_driver ? snapshot.fit.request != 0 : moved && (snapshot.fit.request || display->fitted_lcd)) {
        if (!plane_driver) {
            void *(*drivers)(void *) = (void *(*)(void *))vtable[0xb8 / 4];
            uint8_t *base = drivers(device);
            if (!base) return 0;
            LCD_SYNC(device);
            plane_driver = base + 0x14;
        }
        LCD_POSITION(plane_driver, x, y);
        LCD_SCALE_X(plane_driver, dx, nx, 0, 0);
        LCD_SCALE_Y(plane_driver, dy, ny, 0, 0);
    }
    display->position = new_position;
    display->scale = new_scale;
    display->fitted_lcd = new_position != pos || new_scale != scaling;
    display->last_request = request;
    display->native_size = size;
    display->native_position = pos;
    display->native_scale = scaling;
    if (snapshot.fit.request || display->shown.fit.request)
        publish_fit(display, &snapshot);
    return snapshot.fit.request != 0;
}

void fm_live_video(uint8_t *device, const FilmLiveMenu *live) {
    reconcile_lcd(device, live, 0);
}

int fm_live_configure(uint8_t *driver, uint8_t *device, const FilmLiveMenu *live) {
    return reconcile_lcd(device, live, driver);
}

static int live_exposure(FilmRuntime *runtime, const uint8_t *controller) {
    const uint8_t *model = *(const uint8_t *const *)(controller + 0x4ec);
    unsigned was_ready = runtime->has_exposure;
    runtime->has_exposure = 0;
    if (!model) return was_ready;
    uint32_t av = *(const uint32_t *)(model + 0x0c);
    uint32_t tv = *(const uint32_t *)(model + 0x508);
    uint32_t sv = *(const uint32_t *)(model + 0x510);
    if ((av & 0x7f800000) == 0x7f800000 || (tv & 0x7f800000) == 0x7f800000 ||
        (sv & 0x7f800000) == 0x7f800000)
        return was_ready;
    int changed = !was_ready || runtime->apex[0] != av || runtime->apex[1] != tv || runtime->apex[2] != sv;
    runtime->apex[0] = av;
    runtime->apex[1] = tv;
    runtime->apex[2] = sv;
    runtime->has_exposure = 1;
    return changed;
}

void fm_live_update(void *controller, const FilmLiveMenu *live, unsigned adj) {
    const FilmMenu *m = live->menu;
    FilmRuntime *runtime = m->runtime;
    FilmLiveView *view = runtime->view + adj;
    uint8_t *c = controller, *root = *(uint8_t **)(c + 0x15c);
    const uint8_t *capture = LIVE_SETTING_ROOT()[1];
    const volatile uint8_t *current = (const volatile uint8_t *)(uintptr_t)0x550832a8;
    unsigned selection = 0, aspect = 0, orientation = 0, gate = FILM_GATES;
    if (root && capture && live_scene() && !LIVE_IS_MOVIE(capture) && !current[0x46f] && !current[0x47a] &&
        (!live->look || (*live->look & 0x100ffu) != (0x10000u | live->hlg_style))) {
        FilmChoice selected = choice(m);
        if (!selected.apply_only) selection = active_choice(selected);
        if (adj && LIVE_ADJ_FUNCTION(c, c[0x1fc]) == live->adj_function) {
            unsigned focus = adj_focused(c, m);
            if (focus < ADJ_BACK) selection = focus;
            if (focus >= ADJ_MODE_CHOICE && focus < ADJ_GATE) {
                unsigned format = chosen_format(selected);
                selection = focus == ADJ_MODE_CHOICE + BORDER_ON ? choice_id(format, selected.last[format]) : 0;
            }
            if (focus >= ADJ_GATE_CHOICE && focus < ADJ_FORMAT &&
                selected.format < FORMAT_GR && selected.last[selected.format]) {
                selection = choice_id(selected.format, selected.last[selected.format]);
                gate = focus - ADJ_GATE_CHOICE;
            }
        }
        if (selection) {
            aspect = LIVE_ASPECT(capture);
            if (aspect > 255 || !live->aspects[aspect][0])
                selection = aspect = 0;
            if (selection >= GR_BORDER_SELECTION) {
                unsigned direction = LIVE_DIRECTION(capture);
                /* Lens-up, lens-down and unknown states have no new roll direction. */
                if (direction < 4) runtime->orientation = direction;
                orientation = runtime->orientation;
            }
        }
    }
    uint32_t request = selection ? selection | (aspect << GR_LIVE_ASPECT_SHIFT) |
                                     (orientation << GR_LIVE_ORIENTATION_SHIFT) | (adj ? GR_LIVE_ADJ : 0) : 0;
    if (selection && selection < GR_BORDER_SELECTION)
        request |= (gate == FILM_GATES ? film_gate(m) : gate) << GR_FILM_GATE_SHIFT;
    __atomic_store_n(&runtime->display.request, request, __ATOMIC_RELEASE);
    unsigned generation = __atomic_load_n(&runtime->display.generation, __ATOMIC_ACQUIRE);
    int layout_changed = !(generation & 1) && generation != view->generation;
    /* The native per-loop refresh recomputes the visible AF boxes and grid together. */
    if (layout_changed && !adj && root)
        c[0x2dc] = 1;
    int exposure_changed = !adj && live_exposure(runtime, c);
    int needs_exposure = selection == GR_BORDER_SELECTION + 5 || selection == GR_BORDER_SELECTION + 6;
    int changed = view->request != request || layout_changed ||
                  view->root != root || view->controller != controller || (exposure_changed && needs_exposure);
    if (root && changed && (view->request || request || layout_changed))
        LIVE_INVALIDATE(root);
    view->controller = controller;
    view->root = root;
    view->request = request;
    if (layout_changed) view->generation = generation;
}

void fm_live_prepare(uint8_t *root, const FilmLiveMenu *live) {
    const FilmLiveView *views = live->menu->runtime->view;
    if (((root == views[0].root && views[0].request) || (root == views[1].root && views[1].request)) && root[0xa2])
        root[0xa0] = 1;
}

static unsigned visible_fit(const FilmLiveMenu *live, LiveFitSnapshot *result) {
    const FilmDisplay *display = &live->menu->runtime->display;
    unsigned request = read_fit(display, result);
    return request && request == __atomic_load_n(&display->request, __ATOMIC_ACQUIRE) && display_scope(request) ? request : 0;
}

unsigned fm_live_active(const FilmLiveMenu *live) {
    LiveFitSnapshot snapshot;
    return visible_fit(live, &snapshot) != 0;
}

void fm_live_project(unsigned rect[4], const FilmLiveMenu *live) {
    LiveFitSnapshot snapshot;
    if (!shooting_view(live_screen()) || !visible_fit(live, &snapshot)) return;
    const GrLiveRect *viewport = &snapshot.fit.viewport;
    rect[0] = viewport->width;
    rect[1] = viewport->height;
    rect[2] = viewport->x;
    rect[3] = viewport->y;
}

int fm_live_touch(int32_t point[2], const FilmLiveMenu *live, unsigned begin) {
    LiveFitSnapshot snapshot;
    if (!shooting_view(live_screen()) || !visible_fit(live, &snapshot)) return 1;
    const GrLiveRect *aperture = &snapshot.fit.aperture, *native = &snapshot.fit.native;
    int x = point[0] - (int)aperture->x, y = point[1] - (int)aperture->y;
    if (begin && ((unsigned)x >= aperture->width || (unsigned)y >= aperture->height)) return 0;
    if (begin && (snapshot.fit.request & GR_FILM_GATE_MASK)) {
        unsigned inset = live->gate_inset(&snapshot.fit, y);
        if (inset && (unsigned)x >= inset && (unsigned)x < aperture->width - inset) return 0;
    }
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if ((unsigned)x >= aperture->width) x = aperture->width - 1;
    if ((unsigned)y >= aperture->height) y = aperture->height - 1;
    point[0] = native->x + ((x * snapshot.fit.inverse_x) >> 16);
    point[1] = native->y + ((y * snapshot.fit.inverse_y) >> 16);
    return 1;
}

void fm_live_draw(uint8_t *root, const uint8_t *surface, const void *controller, const FilmLiveMenu *live) {
    const FilmRuntime *runtime = live->menu->runtime;
    const FilmLiveView *view = runtime->view;
    if (view->root != root || view->controller != controller) ++view;
    if (view->root != root || view->controller != controller || !surface || surface[2] != 5 || !root[0x9e])
        return;
    LiveFitSnapshot snapshot;
    unsigned request = visible_fit(live, &snapshot);
    if (!request)
        return;
    const int32_t *clip = (const int32_t *)(root + 0x64);
    unsigned stride = *(const uint16_t *)(surface + 0x18);
    unsigned rows = *(const uint16_t *)(surface + 0x1a);
    uint32_t *pixels = *(uint32_t *const *)(surface + 8);
    if (!pixels || clip[0] < 0 || clip[1] < 0 || clip[2] <= 0 || clip[3] <= 0 ||
        (unsigned)clip[0] + clip[2] > stride || (unsigned)clip[1] + clip[3] > rows)
        return;
    const GrLiveRect *frame = &snapshot.fit.frame, *aperture = &snapshot.fit.aperture;
    unsigned left = clip[0], top = clip[1], right = left + clip[2], bottom = top + clip[3];
    if (frame->x < left || frame->y < top || frame->x + frame->width > right || frame->y + frame->height > bottom)
        return;
    for (unsigned y = top; y < bottom; ++y) {
        uint32_t *row = pixels + y * stride;
        int outside = y < frame->y || y >= frame->y + frame->height;
        unsigned first = outside ? right : frame->x;
        unsigned last = outside ? right : frame->x + frame->width;
        for (unsigned x = left; x < first; ++x) row[x] = 0xff000000;
        for (unsigned x = last; x < right; ++x) row[x] = 0xff000000;
        if (y >= aperture->y && y < aperture->y + aperture->height)
            for (unsigned x = aperture->x; x < aperture->x + aperture->width; ++x) row[x] = 0;
    }
    GrLiveBorder guide;
    guide.pixels = pixels + frame->y * stride + frame->x;
    guide.photo_width = aperture->width;
    guide.photo_height = aperture->height;
    guide.stride = stride;
    guide.selection = request & GR_LIVE_SELECTION;
    guide.orientation = (request >> GR_LIVE_ORIENTATION_SHIFT) & 3;
    guide.apex[0] = runtime->apex[0];
    guide.apex[1] = runtime->apex[1];
    guide.apex[2] = runtime->apex[2];
    guide.has_exposure = runtime->has_exposure;
    guide.gate = (request & GR_FILM_GATE_MASK) >> GR_FILM_GATE_SHIFT;
    live->paint(&guide);
}

static void set_rect(void *view, int x, int y, int w, int h) {
    int rect[] = {x, y, w, h};
    (*(SetRect **)view)[0x18 / sizeof(SetRect)](view, rect);
}

static void *row_child(void *row, unsigned offset) {
    return *(void **)((uint8_t *)row + offset);
}

static void row_title(void *row, unsigned title, int x, int width) {
    /* The original title stays at its native position for other rows reusing this widget. */
    VIEW_VISIBLE(row_child(row, 0xec), 0);
    void *label = row_child(row, 0xfc);
    set_rect(label, x, 10, width, 40);
    ROW_TEXT(label, title, 0);
    VIEW_VISIBLE(label, 1);
}

void fm_top_draw(void *row, const FilmMenu *m) {
    const FilmChoice selected = choice(m);
    TOP_TITLE(row, m->name_base);
    unsigned cover = m->covers[active_choice(selected)];
    if (selected.enabled) TOP_ICON_PAIR(row, format_icon(m, selected.format), cover);
    else TOP_ICON(row, cover);
}

void fm_sub_draw(void *row, const FilmMenu *m, unsigned format) {
    const FilmChoice selected = choice(m);
    void *logo = row_child(row, 0xf4);
    set_rect(logo, 10, 10, 44, 40);
    GRAPHIC_ICON(logo, format_icon(m, format));
    VIEW_VISIBLE(logo, 1);
    row_title(row, m->format_title_base + format, 64, 400);
    if (selected.format == format)
        SUB_ICON(row, m->covers[choice_id(format, selected.last[format])]);
}

void fm_mode_icon(void *row, const FilmMenu *m) {
    SUB_ICON(row, m->mode_icons[border_mode(choice(m))]);
}

void fm_mode_draw(void *item, unsigned mode, const FilmMenu *m) {
    if (mode < BORDER_MODES) ITEM_ICON_TEXT(item, m->mode_icons[mode], m->mode_titles[mode]);
}

void fm_gate_icon(void *row, const FilmMenu *m) {
    SUB_ICON(row, gate_icon(m));
}

void fm_gate_draw(void *item, unsigned gate, const FilmMenu *m) {
    if (gate < FILM_GATES) ITEM_ICON_TEXT(item, m->gate_icons[gate], m->gate_titles[gate]);
}

/* The same controller also shows the camera's two End Screen rows and any power-off pictures. */
static void preview_layout(PreviewController *c, unsigned stock) {
    /* View's rectangle begins at +0x20. Only restore widgets previously laid out for film. */
    if (!stock && *(const int *)((const uint8_t *)c->graphic + 0x24) != 60) return;
    set_rect(c->graphic, 100, stock ? 60 : 80, 520, stock ? 120 : 200);
    set_rect(c->list, 0, stock ? 180 : 300, 720, stock ? 240 : 120);
    GRAPHIC_ALIGN_X(c->graphic, stock);
    GRAPHIC_ALIGN_Y(c->graphic, stock);
    VIEW_VISIBLE(c->graphic, 1);
}

void fm_preview_restore(PreviewController *c) {
    preview_layout(c, 0);
}

static unsigned picker_format(const FilmMenu *m) {
    return m->runtime->picker - 1;
}

void fm_preview_refresh(PreviewController *c, const FilmMenu *m) {
    FilmChoice selected = choice(m);
    unsigned f = picker_format(m), count = m->count[f], chosen = remembered_row(m, f, selected.last[f]);
    preview_layout(c, 1);
    TITLE_SET(c->title, m->format_title_base + f);
    LIST_SHOWN(c->list, count);
    for (unsigned row = 0; row < count; ++row) {
        void *item = LIST_ITEM(c->list, row);
        unsigned stock = m->rows[f][row];
        ITEM_CHECK(item, selected.format == f && row == chosen);
        ITEM_ICON_TEXT(item, m->covers[choice_id(f, stock)], stock_title(m, f, stock));
    }
    if (count) LIST_FOCUS(c->list, chosen);
}

void fm_preview_footer(PreviewController *c, const FilmMenu *m) {
    unsigned f = picker_format(m), row = LIST_SELECTED(c->list);
    if (row < m->count[f]) GRAPHIC_ICON(c->graphic, m->icons[f][row]);
    VIEW_VISIBLE(c->graphic, row < m->count[f]);
}

unsigned fm_preview_confirm(PreviewController *c, const FilmMenu *m) {
    unsigned f = picker_format(m), row = LIST_SELECTED(c->list);
    if (row >= m->count[f]) return 0;
    FilmChoice selected = choice(m);
    unsigned previous = remembered_row(m, f, selected.last[f]);
    select_stock(selected, f, m->rows[f][row]);
    ITEM_CHECK(LIST_ITEM(c->list, previous), 0);
    ITEM_CHECK(LIST_ITEM(c->list, row), 1);
    return 1;
}

void fm_preview_down(PreviewController *c, unsigned repeat, const FilmMenu *m) {
    unsigned count = m->count[picker_format(m)];
    if (count && (!repeat || LIST_SELECTED(c->list) < count - 1))
        LIST_MOVE(c->list, 1, 1);
}
