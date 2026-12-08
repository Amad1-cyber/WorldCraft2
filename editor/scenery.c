/* Scenery: the trees, bushes, rocks and grass the game grows over the land. The land holds no such
   objects; the client makes them up from each corner's ground type and scenery slot, with a fixed
   pseudo-random recipe. This is that recipe, worked out from the October 1999 client (the random number, where
   each plant sits within its cell, its size and turn, and the slope, road and building rules), so the
   editor shows the same forest the game does. Where the editor differs from the client: the road test
   (a distance rule instead of the client's exact shapes) and building cells (the footprint of each
   building's bounds). */
#include "app.h"

/* ---------- the game's random numbers ---------- */

static uint32_t scramble(uint32_t x, uint32_t y, uint32_t k)
{
    return x * 0xBDE41C43u + y * 0x6C1AC587u + k * 0x8F76D049u + x * y * k * 0xAEEE4011u;
}

static float unit(uint32_t v)
{
    return (float)((double)v * 2.3283064365386963e-10);
}

/* ---------- the scene records ---------- */

typedef struct {
    uint32_t model;
    V3 origin;
    Q4 rot;
    float freq, dispx, dispy, min_scale, max_scale, max_rot, min_slope, max_slope;
    uint32_t align, orient, weenie;
} Desc;

typedef struct SceneRec {
    uint32_t id;
    int n;
    Desc *d;
    struct SceneRec *next;
} SceneRec;

static SceneRec *scenes[64];

static float real(const BYTE *p)
{
    float v;
    memcpy(&v, p, sizeof(v));
    return v;
}

static const SceneRec *scene_rec(uint32_t id)
{
    for (SceneRec *s = scenes[id % 64]; s; s = s->next)
        if (s->id == id)
            return s;
    SceneRec *s = calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    s->id = id;
    s->next = scenes[id % 64];
    scenes[id % 64] = s;
    uint32_t size = 0;
    BYTE *r = dat_get(&ed.portal, id, &size);
    if (r && size >= 8) {
        uint32_t count = word(r + 4);
        if (count <= 256 && size >= 8 + count * 76) {
            s->d = calloc(count ? count : 1, sizeof(Desc));
            if (s->d) {
                s->n = (int)count;
                for (uint32_t k = 0; k < count; ++k) {
                    const BYTE *p = r + 8 + k * 76;
                    Desc *d = &s->d[k];
                    d->model = word(p);
                    d->origin = v3(real(p + 4), real(p + 8), real(p + 12));
                    d->rot = qnorm(q4(real(p + 16), real(p + 20), real(p + 24), real(p + 28)));
                    d->freq = real(p + 32);
                    d->dispx = real(p + 36);
                    d->dispy = real(p + 40);
                    d->min_scale = real(p + 44);
                    d->max_scale = real(p + 48);
                    d->max_rot = real(p + 52);
                    d->min_slope = real(p + 56);
                    d->max_slope = real(p + 60);
                    d->align = word(p + 64);
                    d->orient = word(p + 68);
                    d->weenie = word(p + 72);
                }
            }
        }
    }
    free(r);
    return s;
}

/* ---------- the land under a point ---------- */

/* The triangle of the cell that holds the point (block meters): its unit normal and the height there. */
static BOOL ground_at(const Block *b, int i, int j, float x, float y, V3 *normal, float *z)
{
    V3 sw = v3(i * CELL_METERS, j * CELL_METERS, block_vertex_z(b, i, j));
    V3 se = v3((i + 1) * CELL_METERS, j * CELL_METERS, block_vertex_z(b, i + 1, j));
    V3 nw = v3(i * CELL_METERS, (j + 1) * CELL_METERS, block_vertex_z(b, i, j + 1));
    V3 ne = v3((i + 1) * CELL_METERS, (j + 1) * CELL_METERS, block_vertex_z(b, i + 1, j + 1));
    float u = (x - sw.x) / CELL_METERS, v = (y - sw.y) / CELL_METERS;
    V3 a, p, q;
    if (cell_split(b->x, b->y, i, j) == 0) {
        if (u >= v) { a = sw; p = se; q = ne; }
        else { a = sw; p = ne; q = nw; }
    } else {
        if (u + v <= 1.0f) { a = sw; p = se; q = nw; }
        else { a = ne; p = nw; q = se; }
    }
    V3 n = vnorm(vcross(vsub(p, a), vsub(q, a)));
    if (n.z < 0)
        n = vmul(n, -1.0f);
    *normal = n;
    *z = fabsf(n.z) >= 0.0002f ? a.z - (n.x * (x - a.x) + n.y * (y - a.y)) / n.z : a.z;
    return TRUE;
}

/* Is the point on a road? Within the road width of a road corner, or of the line between two. */
static BOOL on_road(const Block *b, int i, int j, float x, float y)
{
    static const int dx[4] = {0, 1, 1, 0}, dy[4] = {0, 0, 1, 1}; /* SW SE NE NW */
    BOOL road[4];
    int count = 0;
    for (int k = 0; k < 4; ++k) {
        road[k] = (b->terrain[(i + dx[k]) * 9 + j + dy[k]] & 3) != 0;
        count += road[k];
    }
    if (!count)
        return FALSE;
    if (count == 4)
        return TRUE;
    float w = ed.region.road_width > 0 ? ed.region.road_width : 5.0f, w2 = w * w;
    for (int k = 0; k < 4; ++k) {
        if (!road[k])
            continue;
        float cx = (i + dx[k]) * CELL_METERS, cy = (j + dy[k]) * CELL_METERS;
        if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= w2)
            return TRUE;
        int n = (k + 1) % 4;
        if (!road[n])
            continue;
        /* the road runs along the edge between the two corners */
        float ex = (i + dx[n]) * CELL_METERS, ey = (j + dy[n]) * CELL_METERS;
        float vx = ex - cx, vy = ey - cy, len2 = vx * vx + vy * vy;
        float t = clampf(((x - cx) * vx + (y - cy) * vy) / len2, 0, 1);
        float px = cx + vx * t - x, py = cy + vy * t - y;
        if (px * px + py * py <= w2)
            return TRUE;
    }
    return FALSE;
}

/* ---------- one landblock ---------- */

typedef struct { uint32_t model; float x, y, z, scale; Q4 rot; } Plant;

static void mark_building_cells(const Block *b, BOOL blocked[8][8])
{
    int *list;
    int n = objects_in_block(b->x, b->y, &list);
    for (int k = 0; k < n; ++k) {
        const Obj *o = &ed.obj[list[k]];
        V3 lo, hi;
        if (o->source != SRC_BUILDING || !view_mesh_bounds(o, &lo, &hi))
            continue;
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        for (int c = 0; c < 8; ++c) {
            V3 corner = v3(c & 1 ? hi.x : lo.x, c & 2 ? hi.y : lo.y, c & 4 ? hi.z : lo.z);
            V3 w = vadd(o->pos, qrot(o->rot, vmul(corner, o->scale > 0.01f ? o->scale : 1.0f)));
            x0 = fminf(x0, w.x);
            x1 = fmaxf(x1, w.x);
            y0 = fminf(y0, w.y);
            y1 = fmaxf(y1, w.y);
        }
        for (int i = (int)floorf(x0 / CELL_METERS); i <= (int)floorf(x1 / CELL_METERS); ++i)
            for (int j = (int)floorf(y0 / CELL_METERS); j <= (int)floorf(y1 / CELL_METERS); ++j)
                if (i >= 0 && i < 8 && j >= 0 && j < 8)
                    blocked[i][j] = TRUE;
    }
}

static void generate(Block *b)
{
    free(b->scenery);
    b->scenery = NULL;
    b->nscenery = 0;
    if (!ed.region.raw || !ed.region.nscene_types)
        return;
    BOOL blocked[8][8] = {{FALSE}};
    mark_building_cells(b, blocked);
    int cap = 256, n = 0;
    Plant *out = malloc((size_t)cap * sizeof(Plant));
    if (!out)
        return;
    for (int i = 0; i < 8; ++i) {
        for (int j = 0; j < 8; ++j) {
            if (blocked[i][j])
                continue;
            uint16_t word16 = b->terrain[i * 9 + j];
            int type = (word16 >> 2) & 31, slot = (word16 >> 11) & 31;
            if (type >= ed.region.nterrain)
                continue;
            uint32_t st = ed.region.terrain[type].scene[slot];
            if (st >= ed.region.nscene_types)
                continue;
            const BYTE *rec = ed.region.raw + ed.region.scene_type_at[st];
            uint32_t count = word(rec + 4);
            if (!count || count > 64)
                continue;
            uint32_t X = (uint32_t)(b->x * 8 + i), Y = (uint32_t)(b->y * 8 + j);
            uint32_t pick = 0;
            if (count > 1) {
                uint32_t h = X * Y * 0x2A7F2B89u - X * 0x421BE3BDu + Y * 0x6C1AC587u + 0x7F8CDA01u;
                pick = (uint32_t)floor((double)unit(h) * count);
                if (pick >= count)
                    pick = 0;
            }
            const SceneRec *scene = scene_rec(word(rec + 8 + pick * 4));
            if (!scene || !scene->n)
                continue;
            uint32_t XY = X * Y;
            uint32_t step = XY * 0x5111BFEFu + 0x70892FB7u;
            uint32_t freq_base = 0x0B283FA1u - XY * 0x12A1D1D7u;
            uint32_t scale_base = XY * 0x74D54B9Fu - 0x55EC1E19u;
            float quadrant = unit(scramble(X, Y, 0xE7EBu));
            for (int k = 0; k < scene->n; ++k) {
                const Desc *d = &scene->d[k];
                uint32_t chance = X * 0xBDE41C43u - (freq_base + (uint32_t)k * step) + Y * 0x6C1AC587u;
                if (!(unit(chance) < d->freq) || d->weenie)
                    continue;
                /* where in the cell */
                float px = d->origin.x, py = d->origin.y;
                if (d->dispx > 0)
                    px = unit(scramble(X, Y, (uint32_t)k + 45773u)) * d->dispx + d->origin.x;
                if (d->dispy > 0)
                    py = unit(scramble(X, Y, (uint32_t)k + 72719u)) * d->dispy + d->origin.y;
                float fx, fy;
                if (quadrant < 0.25f) { fx = px; fy = py; }
                else if (quadrant < 0.5f) { fx = -py; fy = px; }
                else if (quadrant < 0.75f) { fx = -px; fy = -py; }
                else { fx = py; fy = -px; }
                fx += i * CELL_METERS;
                fy += j * CELL_METERS;
                if (fx < 0 || fy < 0 || fx >= BLOCK_METERS || fy >= BLOCK_METERS)
                    continue;
                int ci = min((int)(fx / CELL_METERS), 7), cj = min((int)(fy / CELL_METERS), 7);
                if (on_road(b, ci, cj, fx, fy))
                    continue;
                V3 normal;
                float z;
                ground_at(b, ci, cj, fx, fy, &normal, &z);
                if (normal.z < d->min_slope || normal.z > d->max_slope)
                    continue;
                /* size: log-uniform between the two limits */
                float scale = d->max_scale;
                if (d->min_scale != d->max_scale && d->min_scale > 0) {
                    uint32_t sr = X * 0xBDE41C43u - (scale_base + (uint32_t)k * step) + Y * 0x6C1AC587u;
                    scale = d->min_scale * powf(d->max_scale / d->min_scale, unit(sr));
                }
                /* turn */
                float heading = 0;
                if (d->align)
                    heading = DEG(atan2f(normal.x, normal.y));
                else if (d->max_rot > 0)
                    heading = unit(scramble(X, Y, (uint32_t)k + 63127u)) * d->max_rot;
                Q4 yaw = qaxis(v3(0, 0, 1), -RAD(heading));
                if (n == cap) {
                    cap *= 2;
                    Plant *grown = realloc(out, (size_t)cap * sizeof(Plant));
                    if (!grown)
                        goto done;
                    out = grown;
                }
                out[n++] = (Plant){d->model, fx, fy, z, scale, qnorm(qmul(yaw, d->rot))};
            }
        }
    }
done:
    b->scenery = out;
    b->nscenery = n;
}

/* The block's scenery, made the first time it is asked for. */
const void *scenery_get(Block *b, int *count)
{
    if (!b->scenery)
        generate(b);
    *count = b->nscenery;
    return b->scenery;
}

void scenery_forget(Block *b)
{
    free(b->scenery);
    b->scenery = NULL;
    b->nscenery = 0;
}

/* What the plants of a block look like once placed: for the view and the self-test. */
void scenery_item(const void *list, int i, uint32_t *model, V3 *local, float *scale, Q4 *rot)
{
    const Plant *p = (const Plant *)list + i;
    *model = p->model;
    *local = v3(p->x, p->y, p->z);
    *scale = p->scale;
    *rot = p->rot;
}

void scenery_free_all(void)
{
    for (int i = 0; i < 64; ++i)
        for (SceneRec *s = scenes[i], *next; s; s = next) {
            next = s->next;
            free(s->d);
            free(s);
        }
    memset(scenes, 0, sizeof(scenes));
}

/* For the self-test: what a scene type holds. */
void scenery_dump(uint32_t st)
{
    if (st >= ed.region.nscene_types)
        return;
    const BYTE *rec = ed.region.raw + ed.region.scene_type_at[st];
    uint32_t count = word(rec + 4);
    for (uint32_t s = 0; s < count && s < 8; ++s) {
        uint32_t id = word(rec + 8 + s * 4);
        const SceneRec *scene = scene_rec(id);
        ed_log("scene type %u, scene %08x: %d objects", st, id, scene ? scene->n : -1);
        for (int k = 0; scene && k < scene->n && k < 24; ++k) {
            const Desc *d = &scene->d[k];
            ed_log("    model %08x freq %.3f displace %.1f,%.1f scale %.2f-%.2f rot %.0f slope %.2f-%.2f align %u weenie %u origin %.1f,%.1f,%.1f", d->model,
                   d->freq, d->dispx, d->dispy, d->min_scale, d->max_scale, d->max_rot, d->min_slope, d->max_slope, d->align, d->weenie, d->origin.x,
                   d->origin.y, d->origin.z);
        }
    }
}
