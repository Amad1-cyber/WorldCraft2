/* A world of your own: a rectangle of land of the size asked for, in the middle of an empty sea, with its
   own place for new characters to appear. It is written into copies of cell.dat (every landblock; the old
   objects and buildings emptied) and portal.dat (the start areas of character creation). */
#include "app.h"

enum { WORLD_BLOCKS = 255 };            /* the game's world is 255 x 255 landblocks */
#define CHARGEN 0x0E000002u             /* the character-creation record of portal.dat */

/* ---------- noise ---------- */

static uint32_t mix(int x, int y, uint32_t seed)
{
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

static float chance(int x, int y, uint32_t seed)
{
    return (float)(mix(x, y, seed) >> 8) / 16777216.0f;
}

static float ease(float t)
{
    t = clampf(t, 0, 1);
    return t * t * (3.0f - 2.0f * t);
}

static float noise(float x, float y, uint32_t seed)
{
    int xi = (int)floorf(x), yi = (int)floorf(y);
    float u = ease(x - xi), v = ease(y - yi);
    return lerpf(lerpf(chance(xi, yi, seed), chance(xi + 1, yi, seed), u),
                 lerpf(chance(xi, yi + 1, seed), chance(xi + 1, yi + 1, seed), u), v);
}

/* several sizes of noise on top of each other, 0 to 1 */
static float layered(float x, float y, uint32_t seed, int octaves)
{
    float sum = 0, total = 0, weight = 1.0f;
    for (int i = 0; i < octaves; ++i) {
        sum += noise(x, y, seed + (uint32_t)i * 101u) * weight;
        total += weight;
        weight *= 0.5f;
        x *= 2.03f;
        y *= 2.03f;
    }
    return sum / total;
}

/* ---------- the shape of the land ---------- */

void land_area(const LandPlan *p, int *x0, int *y0, int *x1, int *y1)
{
    int bx = (WORLD_BLOCKS - p->width) / 2, by = (WORLD_BLOCKS - p->length) / 2;
    *x0 = bx * 8;
    *y0 = by * 8;
    *x1 = (bx + p->width) * 8;
    *y1 = (by + p->length) * 8;
}

/* The height of a vertex (a corner of a 24 m cell) in the game's height steps of 2 m, 0 at the sea,
   before the start is levelled. inland says how far in from the coast it is: 0 sea, 1 away from the shore. */
static float shape_height(const LandPlan *p, int vx, int vy, float *inland)
{
    int x0, y0, x1, y1;
    land_area(p, &x0, &y0, &x1, &y1);
    *inland = 0;
    int edge = min(min(vx - x0, x1 - vx), min(vy - y0, y1 - vy));
    if (edge <= 0)
        return 0;
    float beach = clampf((float)min(p->width, p->length), 2.0f, 11.0f);   /* cells from sea to inland */
    float wander = (layered(vx / 11.0f, vy / 11.0f, p->seed + 11, 3) - 0.45f) * beach * 1.6f;
    float t = clampf((edge - wander) / beach, 0, 1);
    float land;
    if (p->shape == LAND_FLAT) {
        land = 6;
    } else if (p->shape == LAND_ISLAND) {
        float nx = (vx - (x0 + x1) * 0.5f) / ((x1 - x0) * 0.5f), ny = (vy - (y0 + y1) * 0.5f) / ((y1 - y0) * 0.5f);
        float r = sqrtf(nx * nx + ny * ny) + (layered(vx / 15.0f, vy / 15.0f, p->seed + 5, 4) - 0.5f) * 0.7f;
        t = fminf(t, clampf((0.92f - r) / 0.2f, 0, 1));
        land = 4 + clampf(1 - r, 0, 1) * 18 + layered(vx / 22.0f, vy / 22.0f, p->seed, 4) * 12;
    } else if (p->shape == LAND_MOUNTAINS) {
        float ridge = 1 - fabsf(layered(vx / 46.0f, vy / 46.0f, p->seed, 4) * 2 - 1);
        land = 8 + ridge * ridge * ridge * ridge * 100 + layered(vx / 12.0f, vy / 12.0f, p->seed + 3, 3) * 8;
    } else {
        land = fmaxf(3.0f, 4 + (layered(vx / 30.0f, vy / 30.0f, p->seed, 4) - 0.25f) * 55);
    }
    *inland = ease(t);
    return *inland * land;
}

/* The final height: a level spot is made around the start, so nobody appears on a slope. */
static int vertex_height(const LandPlan *p, int vx, int vy, float *inland)
{
    float h = shape_height(p, vx, vy, inland);
    float sx = p->start_x / CELL_METERS, sy = p->start_y / CELL_METERS;
    float d = hypotf(vx - sx, vy - sy);
    if (h > 0 && d < 6) {
        float other, level = shape_height(p, (int)(sx + 0.5f), (int)(sy + 0.5f), &other);
        if (level >= 2)
            h = lerpf(level, h, ease((d - 2) / 4));
    }
    int step = (int)(h + 0.5f);
    return step < 0 ? 0 : step > 255 ? 255 : step;
}

/* New characters need dry land: all four corners of the cell well above the sea. */
BOOL land_start_ok(const LandPlan *p, float x, float y)
{
    int cx = (int)floorf(x / CELL_METERS), cy = (int)floorf(y / CELL_METERS);
    float inland;
    for (int i = 0; i <= 1; ++i)
        for (int j = 0; j <= 1; ++j)
            if (shape_height(p, cx + i, cy + j, &inland) < 2)
                return FALSE;
    return TRUE;
}

/* The dry cell nearest the middle. */
BOOL land_default_start(LandPlan *p)
{
    int x0, y0, x1, y1;
    land_area(p, &x0, &y0, &x1, &y1);
    int cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, most = max(x1 - x0, y1 - y0) / 2 + 1;
    for (int ring = 0; ring <= most; ++ring)
        for (int i = -ring; i <= ring; ++i) {
            const int at[4][2] = {{i, -ring}, {i, ring}, {-ring, i}, {ring, i}};
            for (int k = 0; k < 4; ++k) {
                float x = (cx + at[k][0]) * CELL_METERS + 12, y = (cy + at[k][1]) * CELL_METERS + 12;
                if (land_start_ok(p, x, y)) {
                    p->start_x = x;
                    p->start_y = y;
                    return TRUE;
                }
            }
        }
    return FALSE;
}

/* The height at any point, cut into triangles the way the game cuts each cell. */
float land_height_at(const LandPlan *p, float x, float y)
{
    int gx = (int)floorf(x / CELL_METERS), gy = (int)floorf(y / CELL_METERS);
    float u = x / CELL_METERS - gx, v = y / CELL_METERS - gy, inland;
    float sw = table_height(vertex_height(p, gx, gy, &inland)), se = table_height(vertex_height(p, gx + 1, gy, &inland));
    float nw = table_height(vertex_height(p, gx, gy + 1, &inland)), ne = table_height(vertex_height(p, gx + 1, gy + 1, &inland));
    if (cell_split(gx / 8, gy / 8, gx % 8, gy % 8) == 0)
        return u >= v ? sw + u * (se - sw) + v * (ne - se) : sw + v * (nw - sw) + u * (ne - nw);
    return u + v <= 1.0f ? sw + u * (se - sw) + v * (nw - sw) : ne + (1 - u) * (nw - ne) + (1 - v) * (se - ne);
}

/* ---------- the ground ---------- */

typedef struct {
    int deep, shallow, sand, rocksand, grass, lush, patchy, forest, dirt, rock, semi, snow, ice;
} Types;

static int type_named(const char *name, int fallback)
{
    for (int i = 0; i < ed.region.nterrain; ++i)
        if (!_stricmp(ed.region.terrain[i].name, name))
            return i;
    return fallback;
}

static Types types_find(void)
{
    Types t;
    t.deep = type_named("WaterDeepSea", 20);
    t.shallow = type_named("WaterShallowSea", 18);
    t.sand = type_named("sand-yellow", 10);
    t.rocksand = type_named("sand-rockStrewn", 12);
    t.grass = type_named("Grassland", 1);
    t.lush = type_named("LushGrass", 3);
    t.patchy = type_named("PatchyGrassland", 9);
    t.forest = type_named("forestfloor", 21);
    t.dirt = type_named("PatchyDirt", 8);
    t.rock = type_named("BarrenRock", 0);
    t.semi = type_named("SemiBarrenRock", 14);
    t.snow = type_named("Snow", 15);
    t.ice = type_named("Ice", 2);
    return t;
}

/* Dry ground: beach by the sea, rock and snow high up in the mountains, otherwise the kind chosen. */
static int vertex_ground(const LandPlan *p, const Types *t, int vx, int vy, int h, float inland, float slope)
{
    if (h <= 2 && inland < 0.999f)
        return t->sand;
    float n = layered(vx / 9.0f, vy / 9.0f, p->seed + 21, 3), f = layered(vx / 14.0f, vy / 14.0f, p->seed + 31, 3);
    if (p->shape == LAND_MOUNTAINS) {
        if (h > 62)
            return t->snow;
        if (h > 40 || slope > 0.55f)
            return t->rock;
        if (h > 30)
            return t->semi;
    }
    switch (p->ground) {
    case GROUND_LUSH: return f > 0.57f ? t->forest : n < 0.4f ? t->grass : t->lush;
    case GROUND_DESERT: return n > 0.62f ? t->rocksand : n < 0.34f ? t->dirt : t->sand;
    case GROUND_SNOW: return n > 0.62f ? t->ice : f > 0.62f ? t->semi : t->snow;
    default: return f > 0.65f ? t->forest : n > 0.58f ? t->lush : n < 0.36f ? t->patchy : t->grass;
    }
}

/* How often each ground type of the real world uses each plant setting, so a new world grows alike. */
static void slot_counts(const Dat *cell, uint32_t counts[32][32])
{
    memset(counts, 0, sizeof(uint32_t) * 32 * 32);
    for (int bx = 0; bx < WORLD_BLOCKS; ++bx)
        for (int by = 0; by < WORLD_BLOCKS; ++by) {
            uint32_t size = 0;
            BYTE *r = dat_get(cell, ((uint32_t)bx << 24) | ((uint32_t)by << 16) | 0xffffu, &size);
            if (r && size >= 252)
                for (int v = 0; v < VERTS; ++v) {
                    unsigned w = r[8 + v * 2] | r[9 + v * 2] << 8;
                    ++counts[(w >> 2) & 31][w >> 11];
                }
            free(r);
        }
}

static int pick_slot(const uint32_t counts[32], float u)
{
    uint64_t total = 0, sum = 0;
    for (int s = 0; s < 32; ++s)
        total += counts[s];
    uint64_t at = (uint64_t)(u * (float)total);
    for (int s = 0; s < 32; ++s) {
        sum += counts[s];
        if (at < sum)
            return s;
    }
    return 0;
}

/* A plant setting that grows nothing, for the spot new characters appear on. */
static int bare_slot(int type)
{
    for (int s = 0; s < 32; ++s) {
        uint32_t st = ed.region.terrain[type].scene[s];
        if (st >= ed.region.nscene_types || !word(ed.region.raw + ed.region.scene_type_at[st] + 4))
            return s;
    }
    return 0;
}

/* ---------- writing the world ---------- */

typedef struct {
    int x0, y0, nx, ny;     /* the land's vertices and one ring of sea around them */
    uint8_t *height;
    uint16_t *ground;       /* the terrain word of each: type and plant setting */
} Grid;

static BOOL grid_build(const LandPlan *p, const Dat *cell, Grid *grid)
{
    int x0, y0, x1, y1;
    land_area(p, &x0, &y0, &x1, &y1);
    grid->x0 = x0 - 1;
    grid->y0 = y0 - 1;
    grid->nx = x1 - x0 + 3;
    grid->ny = y1 - y0 + 3;
    size_t n = (size_t)grid->nx * (size_t)grid->ny;
    grid->height = malloc(n);
    grid->ground = malloc(n * sizeof(uint16_t));
    float *inland = malloc(n * sizeof(float));
    uint32_t (*counts)[32] = malloc(32 * sizeof(*counts));
    if (!grid->height || !grid->ground || !inland || !counts) {
        free(inland);
        free(counts);
        return FALSE;
    }
    for (int i = 0; i < grid->nx; ++i)
        for (int j = 0; j < grid->ny; ++j)
            grid->height[i * grid->ny + j] = (uint8_t)vertex_height(p, grid->x0 + i, grid->y0 + j, &inland[i * grid->ny + j]);
    Types t = types_find();
    slot_counts(cell, counts);
    float sx = p->start_x / CELL_METERS, sy = p->start_y / CELL_METERS;
    for (int i = 0; i < grid->nx; ++i)
        for (int j = 0; j < grid->ny; ++j) {
            size_t k = (size_t)i * grid->ny + j;
            int h = grid->height[k], vx = grid->x0 + i, vy = grid->y0 + j, type, slot = 0;
            if (!h) {
                /* shallow water along the coast, deep sea beyond it */
                BOOL coast = FALSE;
                for (int di = -1; di <= 1; ++di)
                    for (int dj = -1; dj <= 1; ++dj)
                        if (i + di >= 0 && j + dj >= 0 && i + di < grid->nx && j + dj < grid->ny &&
                            grid->height[(size_t)(i + di) * grid->ny + j + dj])
                            coast = TRUE;
                type = coast ? t.shallow : t.deep;
            } else {
                int dx = grid->height[(size_t)min(i + 1, grid->nx - 1) * grid->ny + j] - grid->height[(size_t)max(i - 1, 0) * grid->ny + j];
                int dy = grid->height[(size_t)i * grid->ny + min(j + 1, grid->ny - 1)] - grid->height[(size_t)i * grid->ny + max(j - 1, 0)];
                type = vertex_ground(p, &t, vx, vy, h, inland[k], max(abs(dx), abs(dy)) * 2.0f / 48.0f);
                float from = hypotf(vx - sx, vy - sy);      /* cells from the start: keep a clearing */
                if (from < 5.5f && type == t.forest)
                    type = p->ground == GROUND_LUSH ? t.lush : t.grass;
                float u = layered(vx / 6.0f, vy / 6.0f, p->seed + 41, 2) * 3.7f + chance(vx, vy, p->seed + 43) * 0.3f;
                slot = from <= 3.5f ? bare_slot(type) : pick_slot(counts[type], u - floorf(u));
            }
            grid->ground[k] = (uint16_t)(type << 2 | slot << 11);
        }
    free(inland);
    free(counts);
    return TRUE;
}

/* Every landblock of the world is written anew: the land where the plan has it, deep sea everywhere else,
   with no objects or buildings. before is the archive as it was, for the plant settings and the list of
   object records. */
BOOL land_write_cells(const LandPlan *p, Dat *cell, const Dat *before, WriteList *list)
{
    Grid grid = {0};
    if (!grid_build(p, before, &grid)) {
        free(grid.height);
        free(grid.ground);
        return FALSE;
    }
    uint16_t sea = (uint16_t)(type_named("WaterDeepSea", 20) << 2);
    BOOL ok = TRUE;
    for (int bx = 0; ok && bx < WORLD_BLOCKS; ++bx)
        for (int by = 0; ok && by < WORLD_BLOCKS; ++by) {
            uint32_t id = ((uint32_t)bx << 24) | ((uint32_t)by << 16) | 0xffffu;
            BYTE r[252] = {0};
            put_word(r, id);        /* the second word stays 0: the landblock has no object record */
            for (int i = 0; i < 9; ++i)
                for (int j = 0; j < 9; ++j) {
                    int gx = bx * 8 + i - grid.x0, gy = by * 8 + j - grid.y0, v = i * 9 + j;
                    BOOL in = gx >= 0 && gy >= 0 && gx < grid.nx && gy < grid.ny;
                    uint16_t w = in ? grid.ground[(size_t)gx * grid.ny + gy] : sea;
                    r[8 + v * 2] = (BYTE)w;
                    r[9 + v * 2] = (BYTE)(w >> 8);
                    r[8 + 162 + v] = in ? grid.height[(size_t)gx * grid.ny + gy] : 0;
                }
            ok = put_record(cell, list, id, r, sizeof(r));
        }
    /* the old world's objects and buildings go with it: each record of them is emptied */
    uint32_t *ids = NULL, count = 0;
    ok = ok && dat_ids(before, 0, 0xffffffffu, &ids, &count);
    for (uint32_t k = 0; ok && k < count; ++k)
        if ((ids[k] & 0xffff) == 0xfffe) {
            BYTE empty[16] = {0};
            put_word(empty, ids[k]);
            ok = put_record(cell, list, ids[k], empty, sizeof(empty));
        }
    free(ids);
    free(grid.height);
    free(grid.ground);
    return ok;
}

/* ---------- where new characters appear ---------- */

/* The character-creation record: after 36 bytes, a list of start areas, each a name and a list of positions
   (cell, x, y, z and a rotation of four numbers). New characters appear at an area's first position. */
static BOOL each_position(BYTE *r, uint32_t size, void (*visit)(BYTE *position, void *context), void *context)
{
    if (size < 40)
        return FALSE;
    uint32_t at = 36, areas = word(r + at);
    at += 4;
    if (!areas || areas > 64)
        return FALSE;
    for (uint32_t a = 0; a < areas; ++a) {
        if (at + 4 > size)
            return FALSE;
        uint32_t len = word(r + at);
        at += 4;
        if (len > 64)
            return FALSE;
        at += (len + 3) & ~3u;
        if (at + 4 > size)
            return FALSE;
        uint32_t n = word(r + at);
        at += 4;
        if (!n || n > 16 || at + n * 32 > size)
            return FALSE;
        for (uint32_t k = 0; k < n; ++k, at += 32)
            visit(r + at, context);
    }
    return TRUE;
}

typedef struct {
    uint32_t cell;
    float v[7];
} Spot;

static void put_spot(BYTE *position, void *context)
{
    const Spot *s = context;
    put_word(position, s->cell);
    memcpy(position + 4, s->v, sizeof(s->v));
}

static void first_spot(BYTE *position, void *context)
{
    Spot *s = context;
    if (!s->cell) {
        s->cell = word(position);
        memcpy(s->v, position + 4, sizeof(s->v));
    }
}

/* Every start area leads to the same place, whichever town a new player picks. */
BOOL land_write_start(Dat *portal, WriteList *list, float x, float y, float z)
{
    int gx = (int)floorf(x / CELL_METERS), gy = (int)floorf(y / CELL_METERS);
    Spot s = {0};
    s.cell = ((uint32_t)(gx / 8) << 24) | ((uint32_t)(gy / 8) << 16) | (uint32_t)((gx % 8) * 8 + gy % 8 + 1);
    s.v[0] = x - (gx / 8) * BLOCK_METERS;
    s.v[1] = y - (gy / 8) * BLOCK_METERS;
    s.v[2] = z;
    s.v[3] = 1.0f;      /* facing north */
    uint32_t size = 0;
    BYTE *r = dat_get(portal, CHARGEN, &size);
    BOOL ok = r && each_position(r, size, put_spot, &s) && put_record(portal, list, CHARGEN, r, size);
    free(r);
    return ok;
}

BOOL land_read_start(const Dat *portal, float *x, float *y, float *z)
{
    Spot s = {0};
    uint32_t size = 0;
    BYTE *r = dat_get(portal, CHARGEN, &size);
    BOOL ok = r && each_position(r, size, first_spot, &s);
    free(r);
    if (!ok)
        return FALSE;
    *x = (s.cell >> 24) * BLOCK_METERS + s.v[0];
    *y = ((s.cell >> 16) & 0xff) * BLOCK_METERS + s.v[1];
    *z = s.v[2];
    return TRUE;
}

/* ---------- the picture of it ---------- */

void land_preview(const LandPlan *p, uint32_t *out, int w, int h)
{
    int x0, y0, x1, y1;
    land_area(p, &x0, &y0, &x1, &y1);
    /* the land fills the picture along its longer side, with a little sea around it */
    float span = (float)max(x1 - x0, y1 - y0) * 1.08f, cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
    Types t = types_find();
    for (int py = 0; py < h; ++py)
        for (int px = 0; px < w; ++px) {
            float vx = cx + ((px + 0.5f) / w - 0.5f) * span, vy = cy - ((py + 0.5f) / h - 0.5f) * span;
            int ix = (int)floorf(vx), iy = (int)floorf(vy);
            float inland, other, rgb[3] = {0.11f, 0.23f, 0.38f};
            int step = vertex_height(p, ix, iy, &inland);
            if (step) {
                int east = vertex_height(p, ix + 1, iy, &other), north = vertex_height(p, ix, iy + 1, &other);
                int type = vertex_ground(p, &t, ix, iy, step, inland, max(abs(east - step), abs(north - step)) * 2.0f / 24.0f);
                terrain_rgb(type, rgb);
                float shade = clampf(1.0f + (east - step) * 0.07f + (step - north) * 0.07f + step * 0.002f, 0.6f, 1.45f);
                for (int c = 0; c < 3; ++c)
                    rgb[c] = clampf(rgb[c] * shade, 0, 1);
            }
            out[py * w + px] = ((uint32_t)(rgb[0] * 255) << 16) | ((uint32_t)(rgb[1] * 255) << 8) | (uint32_t)(rgb[2] * 255);
        }
}
