/* Meshes. A placed thing is drawn with its graphics object (0x01...) or its setup (0x02..., the parts
   of a creature or a building and where each sits). Each polygon keeps its surface of the game: texture,
   palette, texture corners and whether it is a cut-out. A model with a collision shape stores that first,
   then its drawing polygons; only a model with no drawing polygons at all is shown as its shape. */
#include "ed.h"
#include <GL/gl.h>

enum { BUCKETS = 2048, COLORS = 8192 };

static Mesh *bucket[BUCKETS];

typedef struct { uint32_t id; uint8_t rgb[3]; BOOL used; } ColorSlot;
static ColorSlot color_cache[COLORS];

static uint16_t half(const BYTE *p) { return (uint16_t)(p[0] | p[1] << 8); }

/* The average color of a texture, taking the palette a surface names. */
static void texture_rgb(uint32_t texture, uint32_t palette, uint8_t *rgb)
{
    uint32_t size = 0;
    BYTE *r = dat_get(&ed.portal, texture, &size);
    rgb[0] = rgb[1] = rgb[2] = 128;
    if (!r || size < 16) {
        free(r);
        return;
    }
    uint32_t kind = word(r + 4), w = word(r + 8), h = word(r + 12), pixels = w * h;
    unsigned long sum[3] = {0}, count = 0;
    if (w && h && w <= 1024 && h <= 1024) {
        if (kind == 2 && size >= 20 + pixels) {
            uint32_t pal = palette ? palette : word(r + 16 + pixels), plen = 0;
            BYTE *table = dat_get(&ed.portal, pal, &plen);
            if (table && plen >= 8 + 1024) {
                for (uint32_t i = 0; i < pixels; i += 3) {
                    unsigned n = r[16 + i];
                    if (n < 8 && pixels > 4096)
                        continue;
                    sum[0] += table[8 + n * 4 + 2];
                    sum[1] += table[8 + n * 4 + 1];
                    sum[2] += table[8 + n * 4];
                    ++count;
                }
            }
            free(table);
        } else if ((kind == 3 || kind == 4 || kind == 7) && size >= 16 + pixels * 2) {
            for (uint32_t i = 0; i < pixels; i += 3) {
                unsigned v = half(r + 16 + i * 2);
                if (kind == 4) {
                    if (!(v >> 12))
                        continue;
                    sum[0] += ((v >> 8) & 15) * 17;
                    sum[1] += ((v >> 4) & 15) * 17;
                    sum[2] += (v & 15) * 17;
                } else {
                    sum[0] += (v >> 11) * 255 / 31;
                    sum[1] += ((v >> 5) & 63) * 255 / 63;
                    sum[2] += (v & 31) * 255 / 31;
                }
                ++count;
            }
        } else if (kind == 10 && size >= 16 + pixels * 3) {
            for (uint32_t i = 0; i < pixels; i += 3) {
                sum[0] += r[16 + i];
                sum[1] += r[16 + pixels + i];
                sum[2] += r[16 + 2 * pixels + i];
                ++count;
            }
        }
    }
    if (count)
        for (int c = 0; c < 3; ++c)
            rgb[c] = (uint8_t)(sum[c] / count);
    free(r);
}

static void surface_rgb(uint32_t surface, uint8_t *rgb)
{
    ColorSlot *slot = &color_cache[(surface * 2654435761u) % COLORS];
    if (slot->used && slot->id == surface) {
        memcpy(rgb, slot->rgb, 3);
        return;
    }
    uint32_t size = 0;
    BYTE *s = dat_get(&ed.portal, surface, &size);
    rgb[0] = rgb[1] = rgb[2] = 150;
    if (s && size >= 16) {
        if (word(s + 4) & 6)
            texture_rgb(word(s + 8), word(s + 12), rgb);
        else {
            rgb[0] = s[10];
            rgb[1] = s[9];
            rgb[2] = s[8];
        }
    }
    free(s);
    slot->used = TRUE;
    slot->id = surface;
    memcpy(slot->rgb, rgb, 3);
}

enum { MOST_BATCHES = 96, MOST_VERTS = 8192 };

typedef struct {
    float *pos, *nrm, *uv;
    uint8_t *col;
    uint16_t *which;    /* the batch of each triangle */
    int n, cap;
    Batch batch[MOST_BATCHES];
    int nbatch;
    BOOL hull;
    V3 bmin, bmax;
} Builder;

static void builder_free(Builder *b)
{
    free(b->pos);
    free(b->nrm);
    free(b->uv);
    free(b->col);
    free(b->which);
}

static BOOL emit(Builder *b, V3 p, V3 n, const float *uv, const uint8_t *rgb)
{
    if (b->n == b->cap) {
        int cap = b->cap ? b->cap * 2 : 768;
        float *pos = realloc(b->pos, (size_t)cap * 3 * sizeof(float));
        if (pos)
            b->pos = pos;
        float *nrm = realloc(b->nrm, (size_t)cap * 3 * sizeof(float));
        if (nrm)
            b->nrm = nrm;
        float *tc = realloc(b->uv, (size_t)cap * 2 * sizeof(float));
        if (tc)
            b->uv = tc;
        uint8_t *col = realloc(b->col, (size_t)cap * 3);
        if (col)
            b->col = col;
        uint16_t *which = realloc(b->which, (size_t)(cap / 3 + 1) * sizeof(uint16_t));
        if (which)
            b->which = which;
        if (!pos || !nrm || !tc || !col || !which)
            return FALSE;
        b->cap = cap;
    }
    memcpy(b->pos + b->n * 3, &p, 12);
    memcpy(b->nrm + b->n * 3, &n, 12);
    memcpy(b->uv + b->n * 2, uv, 8);
    memcpy(b->col + b->n * 3, rgb, 3);
    ++b->n;
    b->bmin = v3(min(b->bmin.x, p.x), min(b->bmin.y, p.y), min(b->bmin.z, p.z));
    b->bmax = v3(max(b->bmax.x, p.x), max(b->bmax.y, p.y), max(b->bmax.z, p.z));
    return TRUE;
}

/* What a surface of the game draws with. FALSE for a see-through placeholder the game never shows
   (surfaces marked translucent with a translucency of 1, such as the fillers of doorways). */
static BOOL surface_look(uint32_t surface, Batch *out)
{
    memset(out, 0, sizeof(*out));
    surface_rgb(surface, out->rgb);
    uint32_t size = 0;
    BYTE *s = dat_get(&ed.portal, surface, &size);
    BOOL visible = TRUE;
    if (s && size >= 16) {
        uint32_t type = word(s + 4);
        BOOL textured = (type & 6) != 0;
        if (textured) {
            out->tex = word(s + 8);
            out->pal = word(s + 12);
            out->clip = (type & 4) != 0;
        }
        uint32_t at = textured ? 16 : 12;
        if ((type & 0x10) && size >= at + 4) {
            float translucency;
            memcpy(&translucency, s + at, 4);
            visible = translucency < 0.99f;
        }
    }
    free(s);
    return visible;
}

static int batch_of(Builder *b, const Batch *look)
{
    for (int i = 0; i < b->nbatch; ++i)
        if (b->batch[i].tex == look->tex && b->batch[i].pal == look->pal && b->batch[i].clip == look->clip &&
            (look->tex || !memcmp(b->batch[i].rgb, look->rgb, 3)))
            return i;
    if (b->nbatch == MOST_BATCHES)
        return 0;
    b->batch[b->nbatch] = *look;
    return b->nbatch++;
}

/* One polygon list: a count, then {number, corners, stippling, sides, surfaces, vertex numbers, texture
   corner numbers}. TRUE when it reads as one; end receives the position after it. */
static BOOL polygon_list(const BYTE *r, uint32_t size, uint32_t p, uint32_t ns, uint32_t nv, const uint32_t *vat, uint32_t *end)
{
    if (p + 4 > size)
        return FALSE;
    uint32_t n = word(r + p), at = p + 4;
    if (!n || n > 4096)
        return FALSE;
    for (uint32_t i = 0; i < n; ++i) {
        if (at + 12 > size || half(r + at) != i)
            return FALSE;
        unsigned k = r[at + 2], st = r[at + 3];
        uint32_t sides = word(r + at + 4);
        int surface = (int16_t)half(r + at + 8);
        at += 12;
        if (k < 3 || k > 16 || sides > 2 || surface >= (int)ns || at + k * 2 > size)
            return FALSE;
        uint16_t idx[16];
        for (unsigned j = 0; j < k; ++j) {
            idx[j] = half(r + at + j * 2);
            if (idx[j] >= nv)
                return FALSE;
        }
        at += k * 2;
        if (!(st & 4)) {
            if (at + k > size)
                return FALSE;
            for (unsigned j = 0; j < k; ++j)
                if (r[at + j] >= half(r + vat[idx[j]] + 2))
                    return FALSE;
            at += k;
        }
        if (sides == 2 && !(st & 8))
            at += k;
        at = (at + 3) & ~3u;
        if (at > size)
            return FALSE;
    }
    *end = at;
    return TRUE;
}

/* The tree that orders a model's polygons starts right after its drawing polygons. */
static BOOL tree_follows(const BYTE *r, uint32_t size, uint32_t at)
{
    if (at + 4 > size)
        return FALSE;
    uint32_t tag = word(r + at);
    return tag == 0x4c454146u /* LEAF */ || tag == 0x504f5254u /* PORT */ || tag >> 24 == 'B';
}

/* Add a graphics object, turned and moved. FALSE when it could not be read. */
static BOOL gfx_add(Builder *mb, uint32_t id, V3 offset, Q4 turn)
{
    uint32_t size = 0;
    BYTE *r = dat_get(&ed.portal, id, &size);
    uint32_t *vat = NULL;
    if (!r || size < 24 || word(r) != id)
        goto fail;
    uint32_t flags = word(r + 4), ns = word(r + 8), at = 12 + ns * 4;
    if (ns > 256 || at + 8 > size || word(r + at) != 1)
        goto fail;
    uint32_t nv = word(r + at + 4);
    at += 8;
    vat = nv && nv <= MOST_VERTS ? malloc(nv * sizeof(uint32_t)) : NULL;
    if (!vat)
        goto fail;
    for (uint32_t i = 0; i < nv; ++i) {
        if (at + 28 > size || at + 28 + 8 * (uint32_t)half(r + at + 2) > size)
            goto fail;
        vat[i] = at;
        at += 28 + 8 * half(r + at + 2);
    }
    /* where the polygons to draw are */
    uint32_t list = 0, end = 0;
    BOOL hull = FALSE;
    if (!(flags & 1)) {
        list = at + 12; /* after the point the model is sorted by */
        if (!polygon_list(r, size, list, ns, nv, vat, &end))
            goto fail;
    } else {
        uint32_t shape_end = 0;
        if (!polygon_list(r, size, at, ns > 0 ? ns : 256, nv, vat, &shape_end))
            shape_end = at;
        if (flags & 2)
            for (uint32_t p = shape_end; p + 16 < size && !list; p += 4)
                if (polygon_list(r, size, p, ns, nv, vat, &end) && tree_follows(r, size, end))
                    list = p;
        if (!list) {
            list = at;
            hull = TRUE;
        }
    }
    if (list + 4 > size)
        goto fail;
    uint32_t np = word(r + list);
    at = list + 4;
    for (uint32_t i = 0; i < np && at + 12 <= size; ++i) {
        unsigned k = r[at + 2], st = r[at + 3];
        uint32_t sides = word(r + at + 4);
        int surface = (int16_t)half(r + at + 8);
        at += 12;
        if (k < 3 || k > 16 || at + k * 2 > size)
            break;
        uint16_t idx[16];
        BOOL good = TRUE;
        for (unsigned j = 0; j < k; ++j) {
            idx[j] = half(r + at + j * 2);
            good = good && idx[j] < nv;
        }
        at += k * 2;
        uint32_t corners = 0;
        if (!(st & 4)) {
            corners = at;
            at += k;
        }
        if (sides == 2 && !(st & 8))
            at += k;
        at = (at + 3) & ~3u;
        if (!good || at > size + 3)
            continue;
        Batch look = {0};
        look.rgb[0] = 120;
        look.rgb[1] = 132;
        look.rgb[2] = 150;
        if (!hull && surface >= 0 && (uint32_t)surface < ns && !surface_look(word(r + 12 + (unsigned)surface * 4), &look))
            continue;
        if (!corners)
            look.tex = look.pal = 0, look.clip = 0;
        int batch = batch_of(mb, &look);
        V3 pos[16], nrm[16];
        float uv[16][2];
        for (unsigned j = 0; j < k; ++j) {
            const BYTE *v = r + vat[idx[j]];
            V3 p, n;
            memcpy(&p, v + 4, 12);
            memcpy(&n, v + 16, 12);
            pos[j] = vadd(qrot(turn, p), offset);
            nrm[j] = vnorm(qrot(turn, n));
            uv[j][0] = uv[j][1] = 0;
            if (corners && r[corners + j] < half(v + 2))
                memcpy(uv[j], v + 28 + 8 * r[corners + j], 8);
        }
        for (unsigned j = 1; j + 1 < k; ++j) {
            unsigned c[3] = {0, j, j + 1};
            V3 face = vnorm(vcross(vsub(pos[j], pos[0]), vsub(pos[j + 1], pos[0])));
            if (mb->n / 3 >= 20000)
                break;
            for (int q = 0; q < 3; ++q) {
                V3 n = vlen(nrm[c[q]]) > 0.5f && vlen(nrm[c[q]]) < 1.5f ? nrm[c[q]] : face;
                if (!emit(mb, pos[c[q]], n, uv[c[q]], look.rgb))
                    goto fail;
            }
            mb->which[mb->n / 3 - 1] = (uint16_t)batch;
        }
    }
    mb->hull = mb->hull || hull;
    free(vat);
    free(r);
    return TRUE;
fail:
    free(vat);
    free(r);
    return FALSE;
}

/* The triangles, put in the order of their batches. */
static BOOL group_by_batch(Builder *b, Mesh *m)
{
    int tris = b->n / 3, at = 0;
    m->pos = malloc((size_t)b->n * 3 * sizeof(float));
    m->nrm = malloc((size_t)b->n * 3 * sizeof(float));
    m->uv = malloc((size_t)b->n * 2 * sizeof(float));
    m->col = malloc((size_t)b->n * 3);
    m->batch = malloc((size_t)(b->nbatch ? b->nbatch : 1) * sizeof(Batch));
    if (!m->pos || !m->nrm || !m->uv || !m->col || !m->batch)
        return FALSE;
    for (int k = 0; k < b->nbatch; ++k) {
        Batch *out = &m->batch[m->nbatch];
        *out = b->batch[k];
        out->first = at;
        for (int t = 0; t < tris; ++t) {
            if (b->which[t] != k)
                continue;
            memcpy(m->pos + at * 3, b->pos + t * 9, 9 * sizeof(float));
            memcpy(m->nrm + at * 3, b->nrm + t * 9, 9 * sizeof(float));
            memcpy(m->uv + at * 2, b->uv + t * 6, 6 * sizeof(float));
            memcpy(m->col + at * 3, b->col + t * 9, 9);
            at += 3;
        }
        out->count = at - out->first;
        if (out->count)
            ++m->nbatch;
    }
    m->nvert = at;
    return at > 0;
}

/* The placement of each part is stored among other things: look for a run of unit turns. */
static BOOL part_frames(const BYTE *r, uint32_t size, uint32_t parts, V3 *at, Q4 *turn)
{
    for (uint32_t start = 12 + parts * 4; start + parts * 28 <= size; start += 4) {
        BOOL good = TRUE;
        for (uint32_t i = 0; good && i < parts; ++i) {
            float f[7];
            memcpy(f, r + start + i * 28, 28);
            float len = sqrtf(f[3] * f[3] + f[4] * f[4] + f[5] * f[5] + f[6] * f[6]);
            good = len > 0.999f && len < 1.001f && fabsf(f[0]) < 200 && fabsf(f[1]) < 200 && fabsf(f[2]) < 200;
        }
        if (good) {
            for (uint32_t i = 0; i < parts; ++i) {
                float f[7];
                memcpy(f, r + start + i * 28, 28);
                at[i] = v3(f[0], f[1], f[2]);
                turn[i] = q4(f[3], f[4], f[5], f[6]);
            }
            return TRUE;
        }
    }
    return FALSE;
}

static BOOL setup_add(Builder *mb, uint32_t id)
{
    uint32_t size = 0;
    BYTE *r = dat_get(&ed.portal, id, &size);
    if (!r || size < 16)
        return free(r), FALSE;
    uint32_t parts = word(r + 8);
    BOOL ok = parts >= 1 && parts <= 64 && 12 + parts * 4 <= size;
    V3 at[64];
    Q4 turn[64];
    if (ok && !part_frames(r, size, parts, at, turn))
        for (uint32_t i = 0; i < parts; ++i) {
            at[i] = v3(0, 0, 0);
            turn[i] = q4(1, 0, 0, 0);
        }
    BOOL any = FALSE;
    for (uint32_t i = 0; ok && i < parts; ++i)
        any |= gfx_add(mb, word(r + 12 + i * 4), at[i], turn[i]);
    free(r);
    return any;
}

Mesh *mesh_get(uint32_t id)
{
    for (Mesh *m = bucket[id % BUCKETS]; m; m = m->next)
        if (m->id == id)
            return m->bad ? NULL : m;
    Mesh *m = calloc(1, sizeof(*m));
    Builder *b = calloc(1, sizeof(*b));
    if (!m || !b) {
        free(m);
        free(b);
        return NULL;
    }
    b->bmin = v3(1e30f, 1e30f, 1e30f);
    b->bmax = v3(-1e30f, -1e30f, -1e30f);
    BOOL ok = id >> 24 == 1 ? gfx_add(b, id, v3(0, 0, 0), q4(1, 0, 0, 0)) : id >> 24 == 2 ? setup_add(b, id) : FALSE;
    m->id = id;
    m->next = bucket[id % BUCKETS];
    bucket[id % BUCKETS] = m;
    ok = ok && b->n && group_by_batch(b, m);
    m->hull = b->hull;
    m->bmin = b->bmin;
    m->bmax = b->bmax;
    m->bad = !ok;
    builder_free(b);
    free(b);
    return ok ? m : NULL;
}

void mesh_free_all(void)
{
    for (int i = 0; i < BUCKETS; ++i) {
        for (Mesh *m = bucket[i], *next; m; m = next) {
            next = m->next;
            /* only a mesh that was drawn has lists, so there is an OpenGL window whenever these run */
            if (m->list)
                glDeleteLists(m->list, 1);
            if (m->list_flat)
                glDeleteLists(m->list_flat, 1);
            if (m->list_plain)
                glDeleteLists(m->list_plain, 1);
            free(m->pos);
            free(m->nrm);
            free(m->uv);
            free(m->col);
            free(m->batch);
            free(m);
        }
        bucket[i] = NULL;
    }
    memset(color_cache, 0, sizeof(color_cache));
}
