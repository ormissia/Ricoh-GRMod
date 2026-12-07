// SPDX-License-Identifier: GPL-2.0-only
#include "gr_border.h"
#include <string.h>

enum {
    LEFT_NAMEPLATE = 1, STACKED_NAMEPLATE, WHITE_MAT, WORDMARK_FOOTER,
    TOP_WORDMARK, EXPOSURE_OVERLAY, CHARCOAL_MAT, FESTIVE_OVERLAY,
};

typedef struct { unsigned side, top, bottom; } GrMat;
/* Proportions in 1/100,000 of the original photo's short side. */
static const GrMat mats[GR_BORDER_STYLE_COUNT] = {
    [LEFT_NAMEPLATE-1] = {0, 0, 13658},
    [STACKED_NAMEPLATE-1] = {2517, 2517, 22695},
    [WHITE_MAT-1] = {2517, 2517, 17959},
    [WORDMARK_FOOTER-1] = {0, 0, 13658},
    [TOP_WORDMARK-1] = {2517, 17959, 13246},
    [CHARCOAL_MAT-1] = {2517, 2517, 17959},
};

static int scaled(unsigned short_side, unsigned ratio) {
    return (int)((short_side * ratio + 50000u) / 100000u);
}

static int even_pad(unsigned short_side, unsigned ratio) {
    return (int)((short_side * ratio + 100000u) / 200000u * 2u);
}

/* Transform a viewing-direction rectangle without rotating the source image. */
static FilmRect stored_rect(const GrBorderLayout *l, FilmRect view) {
    int w = l->width, h = l->height;
    switch (l->orientation) {
    case 1: return (FilmRect){w-view.y-view.height, view.x, view.height, view.width};
    case 2: return (FilmRect){w-view.x-view.width, h-view.y-view.height, view.width, view.height};
    case 3: return (FilmRect){view.y, h-view.x-view.width, view.height, view.width};
    default: return view;
    }
}

int gr_border_layout(unsigned style, unsigned orientation, unsigned w, unsigned h, GrBorderLayout *l) {
    if (!style || style > GR_BORDER_STYLE_COUNT || orientation > 3 || !w || (w & 1) || !h)
        return 0;
    unsigned short_side = w < h ? w : h;
    GrMat mat = mats[style - 1];
    int side = even_pad(short_side, mat.side);
    int top = even_pad(short_side, mat.top), bottom = even_pad(short_side, mat.bottom);
    int turned = orientation & 1u;
    int view_w = (turned ? h : w) + 2*side;
    int view_h = (turned ? w : h) + top + bottom;
    *l = (GrBorderLayout){turned ? view_h : view_w, turned ? view_w : view_h, orientation, {0}, {0}};
    l->photo = stored_rect(l, (FilmRect){side, top, view_w-2*side, view_h-top-bottom});
    if (style == EXPOSURE_OVERLAY) {
        int half = scaled(short_side, 22400);
        int top_inset = scaled(short_side, 10650), bottom_inset = scaled(short_side, 2700);
        l->artwork = stored_rect(l, (FilmRect){view_w/2-half, view_h-top_inset, 2*half, top_inset-bottom_inset});
    } else if (style == FESTIVE_OVERLAY) {
        int band = scaled(short_side, 21200);
        l->artwork = stored_rect(l, (FilmRect){0, view_h-band, view_w, band});
    }
    return 1;
}

typedef struct { unsigned offset; uint16_t width, height; } GrMask;
#include "gr_border_art.h"

typedef struct {
    GrFrame422 *frame;
    const GrBorderLayout *layout;
    int width, height;
    unsigned short_side;
} Print;

static int u(const Print *p, unsigned ratio) { return scaled(p->short_side, ratio); }

static void view_at(const GrBorderLayout *l, int x, int y, int *vx, int *vy) {
    switch (l->orientation) {
    case 1: *vx = y; *vy = (int)l->width-1-x; break;
    case 2: *vx = (int)l->width-1-x; *vy = (int)l->height-1-y; break;
    case 3: *vx = (int)l->height-1-y; *vy = x; break;
    default: *vx = x; *vy = y; break;
    }
}

static unsigned blend(unsigned base, unsigned ink, unsigned alpha) {
    return (base * (255u-alpha) + ink * alpha + 127u) / 255u;
}

static void pair(uint8_t *luma, uint8_t *chroma, GrColor422 ink, unsigned a, unsigned b) {
    luma[0] = blend(luma[0], ink.y, a);
    luma[1] = blend(luma[1], ink.y, b);
    unsigned coverage = (a+b+1)/2;
    chroma[0] = blend(chroma[0], ink.cb, coverage);
    chroma[1] = blend(chroma[1], ink.cr, coverage);
}

static unsigned mask_alpha(const GrBorderLayout *l, const GrMask *m, FilmRect r,
                           unsigned dx, unsigned dy, int x, int y) {
    int vx, vy;
    view_at(l, x, y, &vx, &vy);
    vx -= r.x; vy -= r.y;
    if ((unsigned)vx >= (unsigned)r.width || (unsigned)vy >= (unsigned)r.height)
        return 0;
    unsigned qx = ((2u*vx+1u) * dx) >> 9;
    unsigned qy = ((2u*vy+1u) * dy) >> 9;
    unsigned fx = qx & 255, fy = qy & 255;
    unsigned x0 = qx >> 8, y0 = qy >> 8;
    unsigned x1 = x0 + (x0+1 < m->width), y1 = y0 + (y0+1 < m->height);
    const uint8_t *a = gr_mask_pixels + m->offset + y0*m->width;
    const uint8_t *b = gr_mask_pixels + m->offset + y1*m->width;
    unsigned top = a[x0]*(256-fx)+a[x1]*fx, bottom = b[x0]*(256-fx)+b[x1]*fx;
    return (top*(256-fy)+bottom*fy+32768u) >> 16;
}

static void draw_mask(const Print *p, unsigned mask, FilmRect r, GrColor422 color) {
    if (r.width <= 0 || r.height <= 0)
        return;
    FilmRect area = stored_rect(p->layout, r);
    int x0 = area.x > 0 ? area.x & ~1 : 0, y0 = area.y > 0 ? area.y : 0;
    int x1 = area.x+area.width, y1 = area.y+area.height;
    if (x1 > (int)p->frame->width) x1 = p->frame->width;
    if (y1 > (int)p->frame->height) y1 = p->frame->height;
    const GrMask *m = gr_masks + mask;
    unsigned dx = ((unsigned)(m->width-1) << 16) / (unsigned)r.width;
    unsigned dy = ((unsigned)(m->height-1) << 16) / (unsigned)r.height;
    for (int y = y0; y < y1; ++y) {
        size_t row = (size_t)y * p->frame->stride;
        for (int x = x0; x < x1; x += 2) {
            unsigned a = mask_alpha(p->layout, m, r, dx, dy, x, y);
            unsigned b = mask_alpha(p->layout, m, r, dx, dy, x+1, y);
            if (a || b) pair(p->frame->y + row+x, p->frame->cbcr + row+x, color, a, b);
        }
    }
}

static int mask_width(unsigned mask, int height) {
    return (gr_masks[mask].width * height + gr_masks[mask].height/2) / gr_masks[mask].height;
}

static void centered(const Print *p, unsigned mask, int width, int height, int top, GrColor422 color) {
    draw_mask(p, mask, (FilmRect){(p->width-width)/2, top, width, height}, color);
}

static void centered_label(const Print *p, unsigned mask, unsigned height, int top, GrColor422 color) {
    int h = u(p, height);
    centered(p, mask, mask_width(mask, h), h, top, color);
}

static char *digits(char *out, unsigned n) {
    char reverse[10];
    unsigned i = 0;
    do {
        reverse[i++] = '0' + n%10;
        n /= 10;
    } while (n);
    while (i) *out++ = reverse[--i];
    *out = '\0';
    return out;
}

static char *decimal_tenths(char *out, unsigned n, int keep_zero) {
    out = digits(out, n/10);
    if (n%10 || keep_zero) {
        *out++ = '.';
        *out++ = '0' + n%10;
        *out = '\0';
    }
    return out;
}

static void exposure_values(const GrBorderExposure *e, char text[3][20]) {
    memcpy(text[0], "f/", 2);
    decimal_tenths(text[0]+2, e->aperture_tenths, 1);
    unsigned n = e->shutter_num, d = e->shutter_den;
    char *end;
    if (n < d) {
        memcpy(text[1], "1/", 2);
        end = digits(text[1]+2, (d+n/2)/n);
    } else {
        end = decimal_tenths(text[1], (unsigned)(((uint64_t)n*10+d/2)/d), 0);
    }
    *end++ = 's'; *end = '\0';
    digits(text[2], e->iso);
}

static unsigned char_mask(char ch) {
    if (ch >= '0' && ch <= '9') return GR_MASK_0 + ch-'0';
    if (ch == 'f') return GR_MASK_F;
    if (ch == 's') return GR_MASK_S;
    return ch == '/' ? GR_MASK_SLASH : GR_MASK_DOT;
}

static int number_width(const char *value, int h) {
    int w = 0;
    for (; *value; ++value) w += mask_width(char_mask(*value), h);
    return w;
}

static void exposure_line(const Print *p, const GrBorderExposure *e, int center_y, int overlay) {
    if (!e->aperture_tenths || !e->shutter_num || !e->shutter_den || !e->iso)
        return;
    char values[3][20];
    exposure_values(e, values);
    static const uint8_t labels[] = {GR_MASK_APERTURE, GR_MASK_SHUTTER, GR_MASK_ISO};
    int h = u(p, 1750), gap = u(p, overlay ? 455 : 700), bar = overlay ? u(p, 95) : 0;
    int room = u(p, overlay ? 42300 : 41800), needed = 0;
    for (unsigned i = 0; i < 3; ++i)
        needed += mask_width(labels[i], h) + gap + (overlay ? gap+bar : 0) + number_width(values[i], h);
    /* The longest Bulb/ISO labels still fit the same overlay window. */
    int minimum_space = u(p, 800);
    if (needed+2*minimum_space > room) {
        h = h*(room-2*minimum_space)/needed;
        needed = 0;
        for (unsigned i = 0; i < 3; ++i)
            needed += mask_width(labels[i], h) + gap + (overlay ? gap+bar : 0) + number_width(values[i], h);
    }
    int inter = (room-needed)/2;
    int x = (p->width-needed-2*inter)/2, y = center_y-h/2;
    GrColor422 label = overlay ? gr422_color(214, 215, 217) : gr422_color(125, 125, 125);
    GrColor422 value = overlay ? gr422_color(255,255,255) : gr422_color(13,13,13);
    for (unsigned i = 0; i < 3; ++i) {
        int w = mask_width(labels[i], h);
        draw_mask(p, labels[i], (FilmRect){x,y,w,h}, label);
        x += w+gap;
        if (overlay) {
            draw_mask(p, GR_MASK_BAR, (FilmRect){x,y,bar,h}, label);
            x += bar+gap;
        }
        for (const char *ch = values[i]; *ch; ++ch) {
            unsigned mask = char_mask(*ch);
            w = mask_width(mask, h);
            draw_mask(p, mask, (FilmRect){x,y,w,h}, value);
            x += w;
        }
        x += inter;
    }
}

static void fade_bottom(const Print *p) {
    FilmRect r = p->layout->artwork;
    int height = u(p, 21200), start = p->height-height;
    unsigned step = height ? (149u << 16) / (unsigned)height : 0;
    GrColor422 black = gr422_color(0,0,0);
    for (int y = r.y; y < r.y+r.height; ++y) {
        uint8_t *luma = p->frame->y + (size_t)y*p->frame->stride;
        uint8_t *chroma = p->frame->cbcr + (size_t)y*p->frame->stride;
        int first = r.x & ~1, vx, vy;
        view_at(p->layout, first,y,&vx,&vy);
        int direction = p->layout->orientation == 1 ? -1 : (p->layout->orientation == 3 ? 1 : 0);
        for (int x = first; x < r.x+r.width; x += 2, vy += 2*direction) {
            int next = vy + direction;
            unsigned a = vy > start ? ((vy-start)*step) >> 16 : 0;
            unsigned b = next > start ? ((next-start)*step) >> 16 : 0;
            pair(luma+x, chroma+x, black, a, b);
        }
    }
}

static void nameplate(const Print *p, int band, int centered_plate) {
    GrColor422 ink = gr422_color(13,13,13), gray = gr422_color(125,125,125);
    int m = u(p, centered_plate ? 4782 : 4598);
    int mark_w = mask_width(GR_MASK_MARK, m);
    if (centered_plate) {
        centered(p, GR_MASK_MARK, mark_w, m, band+u(p,3935), ink);
        centered_label(p, GR_MASK_MODEL, 1922, band+u(p,11965), ink);
        centered_label(p, GR_MASK_LENS, 1647, band+u(p,16221), gray);
    } else {
        int text_h = u(p,1853), lens_h = u(p,1579), x = u(p,3780);
        draw_mask(p, GR_MASK_MODEL, (FilmRect){x,band+u(p,3935),mask_width(GR_MASK_MODEL,text_h),text_h}, ink);
        draw_mask(p, GR_MASK_LENS, (FilmRect){x,band+u(p,8053),mask_width(GR_MASK_LENS,lens_h),lens_h}, gray);
        draw_mask(p, GR_MASK_MARK, (FilmRect){p->width-u(p,4410)-mark_w,(band+p->height-m)/2,mark_w,m}, ink);
    }
}

static void wordmark(const Print *p, int center_y, unsigned height, unsigned width, GrColor422 color) {
    int h = u(p, height);
    centered(p, GR_MASK_WORDMARK, u(p,width), h, center_y-h/2, color);
}

int gr_border_draw(unsigned style, const GrBorderLayout *l, const GrBorderExposure *e,
                   const GrFrame422 *src, GrFrame422 *dst) {
    if (!style || style > GR_BORDER_STYLE_COUNT || dst->width != l->width || dst->height != l->height ||
        !gr422_matte(src, dst, l->photo, style == CHARCOAL_MAT ? gr422_color(29,29,29) : gr422_color(255,255,255)))
        return 0;
    int turned = l->orientation & 1;
    Print p = {dst, l, turned ? l->height : l->width, turned ? l->width : l->height,
               src->width < src->height ? src->width : src->height};
    int top = even_pad(p.short_side, mats[style-1].top);
    int band = p.height-even_pad(p.short_side, mats[style-1].bottom);
    GrColor422 ink = gr422_color(13,13,13), gold = gr422_color(255,238,194);
    switch (style) {
    case LEFT_NAMEPLATE:
    case STACKED_NAMEPLATE:
        nameplate(&p, band, style == STACKED_NAMEPLATE);
        break;
    case WHITE_MAT:
    case WORDMARK_FOOTER:
    case CHARCOAL_MAT:
        wordmark(&p, (band+p.height)/2, style == WORDMARK_FOOTER ? 2151 : 2196,
                 style == WORDMARK_FOOTER ? 27156 : 28186, style == CHARCOAL_MAT ? gr422_color(160,121,90) : ink);
        break;
    case TOP_WORDMARK:
        wordmark(&p, top/2, 2219, 28186, ink);
        exposure_line(&p, e, band+u(&p,6784), 0);
        break;
    case EXPOSURE_OVERLAY:
        centered_label(&p, GR_MASK_MARK, 3111, p.height-u(&p,10592), gr422_color(255,255,255));
        exposure_line(&p, e, p.height-u(&p,3775), 1);
        break;
    case FESTIVE_OVERLAY:
        fade_bottom(&p);
        centered(&p, GR_MASK_TREE, u(&p,12900), u(&p,17700), p.height-u(&p,18800), gr422_color(239,190,119));
        centered(&p, GR_MASK_GREETING, u(&p,23564), u(&p,1441), p.height-u(&p,13200), gold);
        wordmark(&p, p.height-u(&p,7780), 2379, 31229, gold);
        break;
    }
    return 1;
}
