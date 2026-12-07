// SPDX-License-Identifier: GPL-2.0-only
#include "review_screen.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* GR IV HDF 1.21's ordinary Exif JPEG read job. The three records are in
   THUMB, SCREEN, MAIN order here; playback's published array reorders them. */
typedef struct {
    uint32_t width, height, rect[4], private_geometry[4], bytes;
    uint8_t format[12];
    uint32_t file_offset;
    uint8_t remainder[13], ready, padding[2];
} ReviewImage;
typedef struct {
    uint32_t reserved;
    void *handle;
} OpenPhoto;
typedef struct {
    void *type;
    OpenPhoto *open;
    uint8_t properties[0x14];
    ReviewImage images[3];
} ReviewInfo;
typedef struct ReviewIO ReviewIO;
typedef struct {
    void *reserved_00[4];
    int (*read)(ReviewIO *, void *, void *, uint32_t, void *);
    void *reserved_14;
    int (*seek)(ReviewIO *, void *, uint32_t, int, void *);
    void *reserved_1c;
    void (*tell)(ReviewIO *, void *, uint32_t *, void *);
} ReviewIOMethods;
struct ReviewIO {
    const ReviewIOMethods *methods;
};
typedef struct MakerReader MakerReader;
typedef struct {
    void *reserved[2];
    void *(*parse)(MakerReader *, uint32_t, void *);
    void (*release)(MakerReader *, void *);
} MakerMethods;
struct MakerReader {
    const MakerMethods *methods;
};
typedef struct {
    void *reserved_00[2];
    ReviewInfo *info;
    ReviewIO *io;
    void *reserved_10[2];
    MakerReader *simple;
    void *full, *extractor, *reserved_24[2];
    uint8_t tiff[0x54];
    int32_t mode;
    uint32_t app1_end;
} ExifReader;
_Static_assert(sizeof(void *) == 4 && sizeof(ReviewImage) == 0x4c && offsetof(ReviewImage, file_offset) == 0x38 &&
                   offsetof(ReviewImage, ready) == 0x49 && offsetof(ReviewInfo, images) == 0x1c &&
                   offsetof(ExifReader, tiff) == 0x2c && offsetof(ExifReader, mode) == 0x80,
               "1.21 ExifJpegReader layout");

static uint32_t le16(const uint8_t *p) { return p[0] | ((uint32_t)p[1] << 8); }
static uint32_t be16(const uint8_t *p) { return ((uint32_t)p[0] << 8) | p[1]; }
static uint32_t le32(const uint8_t *p) { return le16(p) | (le16(p + 2) << 16); }

static int read_at(ExifReader *r, uint32_t at, void *buffer, uint32_t n) {
    ReviewIO *io = r->io;
    void *handle = r->info->open->handle;
    return io->methods->seek(io, handle, at, 0, NULL) && io->methods->read(io, handle, buffer, n, NULL);
}

static int film_thumbnail(ExifReader *r) {
    static const uint8_t id[] = "\xff\xd8" GR135_REVIEW_COMMENT;
    const ReviewImage *thumb = &r->info->images[0];
    const ReviewImage *main = &r->info->images[2];
    enum { prefix = sizeof(id) - 1 };
    uint8_t mark[prefix + 8];
    if (!thumb->ready || thumb->width != 160 || thumb->height != 120 || thumb->bytes < sizeof(mark) ||
        thumb->file_offset > r->app1_end || thumb->bytes > r->app1_end - thumb->file_offset ||
        !read_at(r, thumb->file_offset, mark, sizeof(mark)) || memcmp(mark, id, prefix))
        return 0;
    const uint8_t *sizes = mark + prefix;
    uint32_t w = le16(sizes), h = le16(sizes + 2);
    uint32_t fw = le16(sizes + 4), fh = le16(sizes + 6);
    return w && h && fw >= w && fh >= h && (!main->width || main->width == fw) &&
           (!main->height || main->height == fh);
}

/* The camera's APP7 begins with one four-entry "RICOH\0II" IFD. Confirm that
   this same open file can already supply the whole original SCREEN stream.
   This read does not need the main JPEG to have reached the card. */
static int completed_screen(ExifReader *r) {
    uint8_t dir[66], head[384], tail[2];
    uint32_t offset = r->app1_end;
    if (offset < 16 || offset > 0x10004 || !read_at(r, offset, dir, sizeof(dir)) || dir[0] != 0xff ||
        dir[1] != 0xe7 || memcmp(dir + 4, "RICOH\0II", 8) || le16(dir + 12) != 4 || le32(dir + 62) != 0)
        return 0;
    const uint8_t *size = dir + 14, *length = size + 12, *start = length + 12, *rect = start + 12;
    if (le32(size) != 0x00030002 || le32(size + 4) != 2 || le16(size + 8) != 720 || le16(size + 10) != 480 ||
        le32(length) != 0x00040003 || le32(length + 4) != 1 || le32(start) != 0x00040004 ||
        le32(start + 4) != 1 || le32(rect) != 0x0001003e || le32(rect + 4) != 4 ||
        (uint32_t)rect[8] + rect[9] >= 480 || (uint32_t)rect[10] + rect[11] >= 720)
        return 0;
    uint32_t end = be16(dir + 2) + 2, rel = le32(start + 8), n = le32(length + 8);
    if (end < sizeof(dir) || rel < sizeof(dir) - 4 || rel > end - 4 || n < sizeof(head) + 2 || n > end - 4 - rel)
        return 0;
    uint32_t first = offset + 4 + rel;
    if (!read_at(r, first, head, sizeof(head)) || head[0] != 0xff || head[1] != 0xd8 ||
        !read_at(r, first + n - 2, tail, 2) || tail[0] != 0xff || tail[1] != 0xd9)
        return 0;
    for (uint32_t i = 2; i + 11 <= sizeof(head) && head[i] == 0xff;) {
        uint32_t len = be16(head + i + 2);
        if (len < 2)
            return 0;
        if (head[i + 1] == 0xc0)
            return len >= 11 && head[i + 4] == 8 && be16(head + i + 5) == 480 && be16(head + i + 7) == 720 &&
                   head[i + 9] == 3;
        if (len > sizeof(head) - i - 2)
            return 0;
        i += 2 + len;
    }
    return 0;
}

/* An APP7 JPEG can already end in EOI while the main image is being written.
   Check the outer JPEG's own SOF/SOS before trusting the size from the open file. */
static int completed_main(ExifReader *r) {
    const ReviewImage *main = &r->info->images[2];
    uint32_t at = main->file_offset, end = at + main->bytes;
    uint8_t bytes[9];
    if (!main->ready || !main->width || !main->height || main->bytes < 32 || end < at ||
        !read_at(r, at, bytes, 2) || be16(bytes) != 0xffd8 ||
        !read_at(r, end - 2, bytes, 2) || be16(bytes) != 0xffd9)
        return 0;
    int dimensions = 0;
    for (at += 2; end - at >= sizeof(bytes);) {
        if (!read_at(r, at, bytes, sizeof(bytes)) || bytes[0] != 0xff)
            return 0;
        uint32_t size = be16(bytes + 2) + 2;
        if (size < 4 || size > end - at)
            return 0;
        if (bytes[1] == 0xc0)
            dimensions = size >= sizeof(bytes) && bytes[4] == 8 &&
                         be16(bytes + 5) == main->height && be16(bytes + 7) == main->width;
        if (bytes[1] == 0xda)
            return dimensions && end - at > size + 2;
        at += size;
    }
    return 0;
}

void gr135_review_screen(void *reader, Gr135FirstFrame *probe) {
    ExifReader *r = reader;
    void (*factory_scan)(ExifReader *) = (void (*)(ExifReader *))0x53820330;
    int (*extract)(void *, void *, ReviewInfo *) = (int (*)(void *, void *, ReviewInfo *))0x53822810;
    int (*publish)(ExifReader *) = (int (*)(ExifReader *))0x538202b4;
    factory_scan(r);
    if (r->mode != -3 && r->mode != -4)
        return;
    int checking_main = probe && __atomic_load_n(&probe->probe_open, __ATOMIC_ACQUIRE) == r->info->open;
    if (!checking_main && r->info->images[1].ready)
        return;
    uint32_t original = UINT32_MAX;
    r->io->methods->tell(r->io, r->info->open->handle, &original, NULL);
    if (original == UINT32_MAX)
        return;
    int framed = film_thumbnail(r);
    if (checking_main && framed && completed_main(r))
        probe->main_complete = 1;
    if (!r->info->images[1].ready && framed && completed_screen(r)) {
        MakerReader *simple = r->simple;
        void *directory = simple->methods->parse(simple, r->app1_end - 8, r->tiff);
        if (directory) {
            if (extract(r->extractor, directory, r->info))
                publish(r);
            simple->methods->release(simple, directory);
        }
    }
    r->io->methods->seek(r->io, r->info->open->handle, original, 0, NULL);
}
