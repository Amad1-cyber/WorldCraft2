/* Ground textures: the game's own terrain tiles, detail textures and blend masks, read from portal.dat
   and turned into OpenGL textures; plus the multitexture entry points the blending needs. */
#include "app.h"
#include <GL/gl.h>
#include <GL/glu.h>

#define GL_TEXTURE0_ 0x84C0
#define GL_TEXTURE_MAX_ANISOTROPY 0x84FE
#define GL_MAX_TEXTURE_MAX_ANISOTROPY 0x84FF
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif

typedef void (APIENTRY *ActiveTextureFn)(unsigned);
typedef void (APIENTRY *MultiTexCoordFn)(unsigned, float, float);
static ActiveTextureFn active_texture_fn;
static MultiTexCoordFn multi_texcoord_fn;
static float max_anisotropy;
BOOL gl_multitexture_ok;

void gl_active_unit(int unit)
{
    if (active_texture_fn)
        active_texture_fn(GL_TEXTURE0_ + (unsigned)unit);
}

void gl_texcoord_unit(int unit, float s, float t)
{
    if (multi_texcoord_fn)
        multi_texcoord_fn(GL_TEXTURE0_ + (unsigned)unit, s, t);
}

void terrain_gl_init(void)
{
    active_texture_fn = (ActiveTextureFn)wglGetProcAddress("glActiveTexture");
    multi_texcoord_fn = (MultiTexCoordFn)wglGetProcAddress("glMultiTexCoord2f");
    if (!active_texture_fn)
        active_texture_fn = (ActiveTextureFn)wglGetProcAddress("glActiveTextureARB");
    if (!multi_texcoord_fn)
        multi_texcoord_fn = (MultiTexCoordFn)wglGetProcAddress("glMultiTexCoord2fARB");
    gl_multitexture_ok = active_texture_fn && multi_texcoord_fn;
    const char *ext = (const char *)glGetString(GL_EXTENSIONS);
    if (ext && strstr(ext, "GL_EXT_texture_filter_anisotropic"))
        glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &max_anisotropy);
    ed_log("opengl: %s, %s, multitexture %s, anisotropy %.0fx", (const char *)glGetString(GL_RENDERER), (const char *)glGetString(GL_VERSION),
           gl_multitexture_ok ? "yes" : "no", max_anisotropy);
}

/* ---------- decoding ---------- */

static uint16_t half(const BYTE *p) { return (uint16_t)(p[0] | p[1] << 8); }

/* RGBA pixels (4 bytes each), or one byte per pixel for a mask. NULL when the format is not known. */
static BYTE *decode(uint32_t id, uint32_t palette_id, BOOL clip, int *w, int *h, BOOL *mask)
{
    uint32_t size = 0;
    BYTE *r = dat_get(&ed.portal, id, &size);
    *mask = FALSE;
    if (!r || size < 20) {
        free(r);
        return NULL;
    }
    uint32_t kind = word(r + 4), width = word(r + 8), height = word(r + 12), count = width * height;
    if (!width || !height || width > 1024 || height > 1024) {
        free(r);
        return NULL;
    }
    *w = (int)width;
    *h = (int)height;
    const BYTE *body = r + 16;
    BYTE *out = NULL;
    if (kind == 11 && size >= 16 + count) {
        out = malloc(count);
        if (out)
            memcpy(out, body, count);
        *mask = TRUE;
        free(r);
        return out;
    }
    out = malloc((size_t)count * 4);
    if (!out) {
        free(r);
        return NULL;
    }
    BOOL ok = FALSE;
    if (kind == 2 && size >= 20 + count) {
        uint32_t pal_id = palette_id ? palette_id : word(r + 16 + count), plen = 0;
        BYTE *table = dat_get(&ed.portal, pal_id, &plen);
        if (table && plen >= 8 + 1024) {
            for (uint32_t i = 0; i < count; ++i) {
                const BYTE *e = table + 8 + body[i] * 4;
                out[i * 4] = e[2];
                out[i * 4 + 1] = e[1];
                out[i * 4 + 2] = e[0];
                out[i * 4 + 3] = clip && body[i] < 8 ? 0 : 255;
            }
            ok = TRUE;
        }
        free(table);
    } else if ((kind == 3 || kind == 4 || kind == 7) && size >= 16 + count * 2) {
        for (uint32_t i = 0; i < count; ++i) {
            unsigned v = half(body + i * 2);
            out[i * 4 + 3] = 255;
            if (kind == 4) {
                out[i * 4] = (BYTE)(((v >> 8) & 15) * 17);
                out[i * 4 + 1] = (BYTE)(((v >> 4) & 15) * 17);
                out[i * 4 + 2] = (BYTE)((v & 15) * 17);
                out[i * 4 + 3] = (BYTE)((v >> 12) * 17);
            } else {
                out[i * 4] = (BYTE)((v >> 11) * 255 / 31);
                out[i * 4 + 1] = (BYTE)(((v >> 5) & 63) * 255 / 63);
                out[i * 4 + 2] = (BYTE)((v & 31) * 255 / 31);
            }
        }
        ok = TRUE;
    } else if (kind == 10 && size >= 16 + count * 3) {
        for (uint32_t i = 0; i < count; ++i) {
            out[i * 4] = body[i];
            out[i * 4 + 1] = body[count + i];
            out[i * 4 + 2] = body[count * 2 + i];
            out[i * 4 + 3] = 255;
        }
        ok = TRUE;
    }
    free(r);
    if (!ok) {
        free(out);
        return NULL;
    }
    return out;
}

/* ---------- the cache ---------- */

typedef struct Tex {
    uint32_t id, pal;
    int kind;
    unsigned gl;
    int w, h;
    float avg[3];
    BOOL ok;
    struct Tex *next;
} Tex;

static Tex *cache[128];

/* kind: 0 ground color, 1 blend mask, 2 ground detail, 3 on a model, 4 on a model with cut-outs */
static const Tex *tex_load(uint32_t id, int kind, uint32_t palette_id)
{
    for (Tex *t = cache[id % 128]; t; t = t->next)
        if (t->id == id && t->kind == kind && t->pal == palette_id)
            return t;
    Tex *t = calloc(1, sizeof(*t));
    if (!t)
        return NULL;
    t->id = id;
    t->pal = palette_id;
    t->kind = kind;
    t->next = cache[id % 128];
    cache[id % 128] = t;
    BOOL mask;
    int w, h;
    BYTE *pixels = decode(id, palette_id, kind == 4, &w, &h, &mask);
    if (!pixels)
        return t;
    t->w = w;
    t->h = h;
    if (!mask) {
        double sum[3] = {0, 0, 0};
        for (int i = 0; i < w * h; ++i)
            for (int c = 0; c < 3; ++c)
                sum[c] += pixels[i * 4 + c];
        for (int c = 0; c < 3; ++c)
            t->avg[c] = (float)(sum[c] / (w * h) / 255.0);
    }
    if (!mask && kind == 4) {
        /* give the see-through pixels the color of the others, so shrinking the texture leaves no dark edges */
        double sum[3] = {0, 0, 0};
        int solid = 0;
        for (int i = 0; i < w * h; ++i)
            if (pixels[i * 4 + 3] > 127) {
                for (int c = 0; c < 3; ++c)
                    sum[c] += pixels[i * 4 + c];
                ++solid;
            }
        for (int i = 0; solid && i < w * h; ++i)
            if (pixels[i * 4 + 3] <= 127)
                for (int c = 0; c < 3; ++c)
                    pixels[i * 4 + c] = (BYTE)(sum[c] / solid);
    }
    glGenTextures(1, &t->gl);
    glBindTexture(GL_TEXTURE_2D, t->gl);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, kind == 1 ? GL_CLAMP_TO_EDGE : GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, kind == 1 ? GL_CLAMP_TO_EDGE : GL_REPEAT);
    if (max_anisotropy > 1.0f)
        glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY, fminf(max_anisotropy, 8.0f));
    if (mask)
        gluBuild2DMipmaps(GL_TEXTURE_2D, GL_ALPHA, w, h, GL_ALPHA, GL_UNSIGNED_BYTE, pixels);
    else
        gluBuild2DMipmaps(GL_TEXTURE_2D, GL_RGBA, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    t->ok = TRUE;
    free(pixels);
    return t;
}

/* kind: 0 a color texture, 1 a blend mask, 2 a detail texture. Returns the OpenGL name, or 0. */
unsigned ground_tex(uint32_t id, int kind)
{
    const Tex *t = id ? tex_load(id, kind, 0) : NULL;
    return t && t->ok ? t->gl : 0;
}

/* The average color of a ground type's texture, for far terrain and flat views. */
BOOL ground_avg(int type, float *rgb)
{
    const GroundDesc *d = ground_desc(type);
    const Tex *t = d ? tex_load(d->tex, 0, 0) : NULL;
    if (!t || !t->ok)
        return FALSE;
    memcpy(rgb, t->avg, 3 * sizeof(float));
    return TRUE;
}

/* A model's texture with the palette its surface names. */
unsigned model_texture(uint32_t id, uint32_t palette_id, BOOL clip)
{
    const Tex *t = id ? tex_load(id, clip ? 4 : 3, palette_id) : NULL;
    return t && t->ok ? t->gl : 0;
}

void ground_tex_free(void)
{
    for (int i = 0; i < 128; ++i)
        for (Tex *t = cache[i], *next; t; t = next) {
            next = t->next;
            if (t->gl)
                glDeleteTextures(1, &t->gl);
            free(t);
        }
    memset(cache, 0, sizeof(cache));
}
