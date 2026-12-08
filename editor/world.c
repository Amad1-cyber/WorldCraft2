/* The world: reads cell.dat and portal.dat into the editor's own structures and answers questions
   about them (height of the land at a point, the object at an index, the name of a terrain type). */
#include "ed.h"
#include <stdarg.h>

Ed ed;

void ed_log(const char *format, ...)
{
    char line[1024];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    OutputDebugStringA(line);
    OutputDebugStringA("\n");
    if (ed.log_path[0]) {
        FILE *file = fopen(ed.log_path, "ab");
        if (file) {
            fputs(line, file);
            fputc('\n', file);
            fclose(file);
        }
    }
}

/* ---------- rotations ---------- */

Q4 q_from_euler(float yaw, float pitch, float roll)
{
    Q4 z = qaxis(v3(0, 0, 1), RAD(yaw)), y = qaxis(v3(0, 1, 0), RAD(pitch)), x = qaxis(v3(1, 0, 0), RAD(roll));
    return qnorm(qmul(z, qmul(y, x)));
}

void q_to_euler(Q4 q, float *yaw, float *pitch, float *roll)
{
    float sinr = 2.0f * (q.w * q.x + q.y * q.z), cosr = 1.0f - 2.0f * (q.x * q.x + q.y * q.y);
    float sinp = clampf(2.0f * (q.w * q.y - q.z * q.x), -1.0f, 1.0f);
    float siny = 2.0f * (q.w * q.z + q.x * q.y), cosy = 1.0f - 2.0f * (q.y * q.y + q.z * q.z);
    *roll = DEG(atan2f(sinr, cosr));
    *pitch = DEG(asinf(sinp));
    *yaw = DEG(atan2f(siny, cosy));
}

/* ---------- the region record ---------- */

typedef struct { const BYTE *data; uint32_t size, at; } Cursor;

static const BYTE *take(Cursor *c, uint32_t n)
{
    if (n > c->size - c->at)
        return NULL;
    const BYTE *p = c->data + c->at;
    c->at += n;
    return p;
}

static uint16_t half(const BYTE *p) { return (uint16_t)(p[0] | p[1] << 8); }

static float real(const BYTE *p)
{
    float v;
    memcpy(&v, p, sizeof(v));
    return v;
}

/* A string with its length (counting the final zero) in front, padded to four bytes. */
static const char *short_string(Cursor *c)
{
    const BYTE *n = take(c, 2);
    if (!n || !half(n) || half(n) > 255)
        return NULL;
    const BYTE *text = take(c, half(n));
    if (!text || !take(c, (4 - c->at % 4) % 4))
        return NULL;
    return (const char *)text;
}

static BOOL take_count(Cursor *c, uint32_t limit, uint32_t *count)
{
    const BYTE *p = take(c, 4);
    if (!p)
        return FALSE;
    *count = word(p);
    return *count <= limit;
}

/* A name with its length in front, then the position after it. */
static BOOL name_at(const BYTE *r, uint32_t size, uint32_t *at, char *out, size_t cap)
{
    if (*at + 2 > size)
        return FALSE;
    uint32_t n = r[*at] | (uint32_t)r[*at + 1] << 8;
    if (n < 2 || n > 32 || *at + 2 + n > size || r[*at + 1 + n])
        return FALSE;
    snprintf(out, cap, "%s", (const char *)(r + *at + 2));
    *at = (*at + 2 + n + 3) & ~3u;
    return *at <= size;
}

/* Is there a list of terrain types here: a count, then {name, color, 32, 32 scene type numbers}? */
static BOOL terrain_list_at(const BYTE *r, uint32_t size, uint32_t at, Region *g)
{
    uint32_t n = word(r + at), c = at + 4;
    if (n < 10 || n > MAX_TYPES)
        return FALSE;
    for (uint32_t i = 0; i < n; ++i) {
        TerrainType *t = &g->terrain[i];
        if (!name_at(r, size, &c, t->name, sizeof(t->name)) || c + 8 + 32 * 4 > size || word(r + c + 4) != 32)
            return FALSE;
        t->color = word(r + c);
        for (unsigned s = 0; s < 32; ++s) {
            t->scene[s] = word(r + c + 8 + s * 4);
            if (t->scene[s] >= 200)
                return FALSE;
        }
        c += 8 + 32 * 4;
    }
    g->nterrain = (int)n;
    g->terrain_end = c;
    return TRUE;
}

/* Is there a table of scene types ({sound, count, scene numbers}) from at up to end? */
static BOOL type_table_at(const BYTE *r, uint32_t at, uint32_t end, Region *g)
{
    uint32_t n = word(r + at), c = at + 4;
    if (n < 10 || n >= MAX_SCENE_TYPES)
        return FALSE;
    for (uint32_t i = 0; i < n; ++i) {
        if (c + 8 > end)
            return FALSE;
        uint32_t scenes = word(r + c + 4);
        if (scenes > 64 || c + 8 + scenes * 4 > end)
            return FALSE;
        for (uint32_t s = 0; s < scenes; ++s)
            if (word(r + c + 8 + s * 4) >> 24 != 0x12)
                return FALSE;
        g->scene_type_at[i] = c;
        c += 8 + scenes * 4;
    }
    g->nscene_types = n;
    return c == end;
}

static BOOL region_parse(Region *g, uint32_t id)
{
    uint32_t size = 0;
    BYTE *raw = dat_get(&ed.portal, id, &size);
    if (!raw)
        return FALSE;
    g->raw = raw;
    g->size = size;
    Cursor c = {raw, size, 0};
    const BYTE *header = take(&c, 12);
    if (!header || word(header + 8) != 3 || !short_string(&c))
        return FALSE;
    const BYTE *land = take(&c, 32 + 256 * 4 + 20);
    if (!land)
        return FALSE;
    memcpy(g->table, land + 32, sizeof(g->table));
    g->road_width = real(land + 28);
    if (!(g->road_width > 0.5f && g->road_width < 20.0f))
        g->road_width = 5.0f;
    if (!short_string(&c))
        return FALSE;
    static const uint32_t prefix[] = {8, 0, 4};
    for (int list = 0; list < 3; ++list) {
        uint32_t n;
        if (!take_count(&c, 128, &n))
            return FALSE;
        for (uint32_t i = 0; i < n; ++i)
            if (!take(&c, prefix[list]) || !short_string(&c))
                return FALSE;
    }
    uint32_t groups;
    if (!take(&c, 4) || !take(&c, 16) || !take_count(&c, 96, &groups))
        return FALSE;
    for (uint32_t gi = 0; gi < groups; ++gi) {
        Weather *w = gi < MAX_GROUPS ? &g->weather[gi] : NULL;
        uint32_t chance_at = c.at, objects, bands;
        const BYTE *chance = take(&c, 4);
        const char *name = chance ? short_string(&c) : NULL;
        if (!name || !take_count(&c, 128, &objects))
            return FALSE;
        for (uint32_t i = 0; i < objects; ++i)
            if (!take(&c, 32))
                return FALSE;
        if (!take_count(&c, 128, &bands))
            return FALSE;
        if (w) {
            snprintf(w->name, sizeof(w->name), "%s", name);
            w->chance = real(chance);
            w->chance_at = chance_at;
            w->nbands = (int)min(bands, (uint32_t)MAX_BANDS);
        }
        for (uint32_t i = 0; i < bands; ++i) {
            uint32_t at = c.at, replacements;
            const BYTE *b = take(&c, 44);
            if (!b || !take_count(&c, objects, &replacements))
                return FALSE;
            if (w && i < MAX_BANDS) {
                Band *band = &w->band[i];
                band->at = at;
                band->begin = real(b);
                band->sun = real(b + 4);
                band->heading = real(b + 8);
                band->pitch = real(b + 12);
                band->sun_color = word(b + 16);
                band->ambient = real(b + 20);
                band->ambient_color = word(b + 24);
                band->fog_min = real(b + 28);
                band->fog_max = real(b + 32);
                band->fog_color = word(b + 36);
                band->fog_mode = word(b + 40);
            }
            if (!take(&c, replacements * 24))
                return FALSE;
        }
    }
    g->nweather = (int)min(groups, (uint32_t)MAX_GROUPS);
    /* the scene tables follow somewhere after the sky: find the terrain list, then the types before it */
    uint32_t list = 0;
    for (uint32_t at = c.at; at + 4 <= size && !list; at += 4)
        if (terrain_list_at(raw, size, at, g) && !strcmp(g->terrain[1].name, "Grassland"))
            list = at;
    for (uint32_t at = list ? list - 8 : 0; list && at >= 4; at -= 4)
        if (type_table_at(raw, at, list, g))
            break;
    return list != 0;
}

/* The ground texture tables sit right after the list of ground types: a flag, the size of a merged
   tile, then the corner, side and road blend masks, then a texture, tiling and detail texture for
   each ground type (and the road, as type 32). */
static BOOL ground_parse(const Region *g, Ground *out)
{
    memset(out, 0, sizeof(*out));
    if (!g->raw || !g->terrain_end)
        return FALSE;
    Cursor c = {g->raw, g->size, g->terrain_end};
    const BYTE *p = take(&c, 8);
    if (!p || word(p) != 0)
        return FALSE;
    out->base_size = word(p + 4);
    AlphaMap *lists[3] = {out->corner, out->side, out->road};
    int *counts[3] = {&out->ncorner, &out->nside, &out->nroad};
    for (int l = 0; l < 3; ++l) {
        uint32_t n;
        if (!take_count(&c, 8, &n))
            return FALSE;
        for (uint32_t i = 0; i < n; ++i) {
            const BYTE *e = take(&c, 8);
            if (!e || word(e + 4) >> 24 != 5)
                return FALSE;
            lists[l][i].code = word(e);
            lists[l][i].tex = word(e + 4);
        }
        *counts[l] = (int)n;
    }
    uint32_t n;
    if (!take_count(&c, 48, &n))
        return FALSE;
    for (uint32_t i = 0; i < n; ++i) {
        const BYTE *e = take(&c, 44);
        if (!e || word(e + 4) >> 24 != 5)
            return FALSE;
        GroundDesc *d = &out->desc[i];
        d->type = word(e);
        d->tex = word(e + 4);
        d->tiling = word(e + 8);
        d->max_bright = word(e + 12);
        d->min_bright = word(e + 16);
        d->max_sat = word(e + 20);
        d->min_sat = word(e + 24);
        d->max_hue = word(e + 28);
        d->min_hue = word(e + 32);
        d->detail_tiling = word(e + 36);
        d->detail_tex = word(e + 40);
    }
    out->ndesc = (int)n;
    out->ok = out->ncorner > 0 && out->nside > 0 && out->ndesc > 20;
    return out->ok;
}

const GroundDesc *ground_desc(int type)
{
    for (int i = 0; i < ed.ground.ndesc; ++i)
        if ((int)ed.ground.desc[i].type == type)
            return &ed.ground.desc[i];
    return NULL;
}

void region_dword_set(uint32_t at, uint32_t value)
{
    if (ed.region.raw && at + 4 <= ed.region.size)
        put_word(ed.region.raw + at, value);
}

/* ---------- land ---------- */

float table_height(int index)
{
    return ed.region.table[index < 0 ? 0 : index > 255 ? 255 : index];
}

/* The height number whose height is nearest z (the table rises steadily). */
int table_index(float z)
{
    int lo = 0, hi = 255;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (ed.region.table[mid] < z)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo > 0 && fabsf(ed.region.table[lo - 1] - z) <= fabsf(ed.region.table[lo] - z))
        --lo;
    return lo;
}

Block *block_find(int bx, int by)
{
    if (bx < 0 || by < 0 || bx > 255 || by > 255 || !ed.at)
        return NULL;
    return ed.at[(bx << 8) | by];
}

static Block *block_new(int bx, int by)
{
    if (ed.nblocks == ed.cap_blocks) {
        /* blocks are referenced by pointer from the index, so reserve once and never move them */
        return NULL;
    }
    Block *b = &ed.blocks[ed.nblocks++];
    memset(b, 0, sizeof(*b));
    b->x = (uint8_t)bx;
    b->y = (uint8_t)by;
    b->id = (uint16_t)((bx << 8) | by);
    b->stale = TRUE;
    ed.at[b->id] = b;
    return b;
}

Block *block_create(int bx, int by, int terrain_type, int height_index)
{
    if (block_find(bx, by))
        return NULL;
    Block *b = block_new(bx, by);
    if (!b)
        return NULL;
    b->created = TRUE;
    b->flags = 0;
    b->raw_size = 252;
    put_word(b->raw, ((uint32_t)bx << 24) | ((uint32_t)by << 16) | 0xffffu);
    for (int i = 0; i < VERTS; ++i) {
        b->height[i] = (uint8_t)height_index;
        b->terrain[i] = (uint16_t)(terrain_type << 2);
    }
    memcpy(b->sh_height, b->height, VERTS);
    memcpy(b->sh_terrain, b->terrain, sizeof(b->terrain));
    return b;
}

static BOOL block_load(uint32_t id)
{
    uint32_t size = 0;
    BYTE *r = dat_get(&ed.cell, id, &size);
    if (!r)
        return FALSE;
    BOOL ok = size >= 252 && size <= sizeof(((Block *)0)->raw);
    Block *b = ok ? block_new(id >> 24, (id >> 16) & 0xff) : NULL;
    if (b) {
        b->flags = word(r + 4);
        memcpy(b->terrain, r + 8, sizeof(b->terrain));
        memcpy(b->height, r + 8 + 162, VERTS);
        memcpy(b->raw, r, size);
        b->raw_size = size;
        memcpy(b->sh_height, b->height, VERTS);
        memcpy(b->sh_terrain, b->terrain, sizeof(b->terrain));
    }
    free(r);
    return b != NULL;
}

/* Which way a cell's two triangles are cut. The game decides it for each cell from a number made out of
   the cell's place in the world (as the October 1999 client does): below one half the diagonal runs from the
   south-east corner to the north-west one (1 here), otherwise from the south-west to the north-east (0). */
int cell_split(int bx, int by, int cx, int cy)
{
    uint32_t x = (uint32_t)(bx * 8 + cx), y = (uint32_t)(by * 8 + cy);
    uint32_t v = x * y * 214614067u + y * 1813693831u - x * 1109124029u - 1369149221u;
    return v < 0x80000000u ? 1 : 0;
}

float block_vertex_z(const Block *b, int i, int j)
{
    return table_height(b->height[i * 9 + j]);
}

BOOL terrain_sample(float gx, float gy, float *z)
{
    int bx = (int)floorf(gx / BLOCK_METERS), by = (int)floorf(gy / BLOCK_METERS);
    Block *b = block_find(bx, by);
    if (!b)
        return FALSE;
    float lx = gx - bx * BLOCK_METERS, ly = gy - by * BLOCK_METERS;
    int cx = (int)clampf(lx / CELL_METERS, 0, 7.999f), cy = (int)clampf(ly / CELL_METERS, 0, 7.999f);
    float u = lx / CELL_METERS - cx, v = ly / CELL_METERS - cy;
    float sw = block_vertex_z(b, cx, cy), se = block_vertex_z(b, cx + 1, cy);
    float nw = block_vertex_z(b, cx, cy + 1), ne = block_vertex_z(b, cx + 1, cy + 1);
    if (cell_split(bx, by, cx, cy) == 0)
        *z = u >= v ? sw + u * (se - sw) + v * (ne - se) : sw + v * (nw - sw) + u * (ne - nw);
    else
        *z = u + v <= 1.0f ? sw + u * (se - sw) + v * (nw - sw) : ne + (1 - u) * (nw - ne) + (1 - v) * (se - ne);
    return TRUE;
}

V3 terrain_normal(float gx, float gy)
{
    float a, b, c, d;
    if (!terrain_sample(gx - 1.0f, gy, &a) || !terrain_sample(gx + 1.0f, gy, &b) ||
        !terrain_sample(gx, gy - 1.0f, &c) || !terrain_sample(gx, gy + 1.0f, &d))
        return v3(0, 0, 1);
    return vnorm(v3(a - b, c - d, 2.0f));
}

int vertex_owners(int gx, int gy, Block **out, int *index)
{
    int n = 0;
    for (int bx = gx / 8 - (gx % 8 == 0 ? 1 : 0); bx <= gx / 8; ++bx) {
        for (int by = gy / 8 - (gy % 8 == 0 ? 1 : 0); by <= gy / 8; ++by) {
            Block *b = block_find(bx, by);
            int i = gx - bx * 8, j = gy - by * 8;
            if (b && i >= 0 && i <= 8 && j >= 0 && j <= 8 && n < 4) {
                out[n] = b;
                index[n++] = i * 9 + j;
            }
        }
    }
    return n;
}

const char *terrain_name(int type)
{
    return type >= 0 && type < ed.region.nterrain ? ed.region.terrain[type].name : "?";
}

int terrain_type_of(const Block *b, int i)
{
    return (b->terrain[i] >> 2) & 31;
}

/* ---------- objects ---------- */

Obj *obj_add(const Obj *o)
{
    if (ed.nobj == ed.cap_obj) {
        int cap = ed.cap_obj ? ed.cap_obj * 2 : 4096;
        Obj *grown = realloc(ed.obj, (size_t)cap * sizeof(Obj));
        Obj *shadow = realloc(ed.shadow, (size_t)cap * sizeof(Obj));
        if (!grown || !shadow)
            return NULL;
        ed.obj = grown;
        ed.shadow = shadow;
        ed.cap_obj = cap;
    }
    ed.obj[ed.nobj] = *o;
    return &ed.obj[ed.nobj++];
}

V3 obj_world(const Obj *o)
{
    return v3((o->block >> 8) * BLOCK_METERS + o->pos.x, (o->block & 0xff) * BLOCK_METERS + o->pos.y, o->pos.z);
}

void obj_set_world(Obj *o, V3 w)
{
    int bx = (int)clampf(floorf(w.x / BLOCK_METERS), 0, 255), by = (int)clampf(floorf(w.y / BLOCK_METERS), 0, 255);
    o->block = (uint16_t)((bx << 8) | by);
    o->pos = v3(w.x - bx * BLOCK_METERS, w.y - by * BLOCK_METERS, w.z);
}

static int weenie_order(const void *a, const void *b)
{
    uint32_t x = ((const Weenie *)a)->id, y = ((const Weenie *)b)->id;
    return x < y ? -1 : x > y;
}

const Weenie *weenie_find(uint32_t id)
{
    Weenie key = {.id = id};
    return ed.weenie ? bsearch(&key, ed.weenie, (size_t)ed.nweenie, sizeof(Weenie), weenie_order) : NULL;
}

void weenies_sort(void)
{
    qsort(ed.weenie, (size_t)ed.nweenie, sizeof(Weenie), weenie_order);
}

/* ---------- static objects and buildings ---------- */

static void info_object(const Info *info, const BYTE *r, uint32_t at, uint8_t source, uint16_t slot)
{
    Obj o = {0};
    o.model = word(r + at);
    o.block = info->block;
    o.cell = 0xffff;
    memcpy(&o.pos, r + at + 4, 12);
    o.rot = q4(real(r + at + 16), real(r + at + 20), real(r + at + 24), real(r + at + 28));
    o.scale = 1.0f;
    o.source = source;
    o.slot = slot;
    o.guid = ((uint32_t)info->block << 16) | (source << 12) | slot;
    snprintf(o.name, sizeof(o.name), "%s %08x", source == SRC_BUILDING ? "building" : "static", o.model);
    obj_add(&o);
}

static BOOL info_load(uint32_t id)
{
    uint32_t size = 0;
    BYTE *r = dat_get(&ed.cell, id, &size);
    if (!r || ed.ninfo >= ed.cap_info || size < 16) {
        free(r);
        return FALSE;
    }
    Info *info = &ed.info[ed.ninfo];
    memset(info, 0, sizeof(*info));
    info->block = (uint16_t)(id >> 16);
    info->cells = word(r + 4);
    info->nobjects = word(r + 8);
    info->raw = r;
    info->size = size;
    uint32_t at = 12 + info->nobjects * 32;
    BOOL ok = info->nobjects <= 4096 && at + 4 <= size;
    uint32_t n = ok ? half(r + at) : 0;
    at += 4;
    for (uint32_t i = 0; ok && i < n && i < MAX_BUILDINGS; ++i) {
        uint32_t start = at;
        ok = at + 40 <= size;
        uint32_t portals = ok ? word(r + at + 36) : 0;
        at += 40;
        for (uint32_t p = 0; ok && p < portals && p < 64; ++p) {
            ok = at + 8 <= size;
            if (ok)
                at += 8 + ((2u * half(r + at + 6) + 3) & ~3u);
            ok = ok && at <= size;
        }
        info->building[info->nbuildings].at = start;
        info->building[info->nbuildings++].size = at - start;
    }
    if (!ok || n > MAX_BUILDINGS) {
        ed_log("landblock %04x info: layout not understood, left as it is", info->block);
        free(r);
        info->raw = NULL;
        return FALSE;
    }
    info->tail_at = at;
    ++ed.ninfo;
    for (uint32_t i = 0; i < info->nobjects; ++i)
        info_object(info, r, 12 + i * 32, SRC_STATIC, (uint16_t)i);
    for (int i = 0; i < info->nbuildings; ++i)
        info_object(info, r, info->building[i].at, SRC_BUILDING, (uint16_t)i);
    return TRUE;
}

/* ---------- loading everything ---------- */

static BOOL load_dat(Dat *dat, const wchar_t *path, const char *what)
{
    if (!dat_load(dat, path)) {
        ed_log("could not read the %s at %ls", what, path);
        return FALSE;
    }
    return TRUE;
}

BOOL world_load(void)
{
    ed.at = calloc(65536, sizeof(Block *));
    if (!ed.at)
        return FALSE;
    ed.have_cell = load_dat(&ed.cell, ed.cell_path, "cell.dat");
    ed.have_portal = load_dat(&ed.portal, ed.portal_path, "portal.dat");
    /* what the files looked like when they were read: an update refuses to run if they have changed since */
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (GetFileAttributesExW(ed.cell_path, GetFileExInfoStandard, &fa)) {
        ed.cell_time = fa.ftLastWriteTime;
        ed.cell_size = fa.nFileSizeLow;
    }
    if (GetFileAttributesExW(ed.portal_path, GetFileExInfoStandard, &fa)) {
        ed.portal_time = fa.ftLastWriteTime;
        ed.portal_size = fa.nFileSizeLow;
    }
    ed.region_id = 0x130f0000u;
    if (!ed.have_cell || !ed.have_portal || !region_parse(&ed.region, 0x130f0000u)) {
        ed_log("the region record was not understood");
        return FALSE;
    }
    region_parse(&ed.region_soft, 0x13000000u);
    if (!ground_parse(&ed.region, &ed.ground))
        ed_log("the ground texture tables were not understood: terrain will be drawn in flat colors");
    else
        ed_log("ground textures: %d types, %d corner masks, %d side masks, %d road masks, tile size %u", ed.ground.ndesc, ed.ground.ncorner,
               ed.ground.nside, ed.ground.nroad, ed.ground.base_size);
    uint32_t *ids = NULL, count = 0, lands = 0, infos = 0;
    if (!dat_ids(&ed.cell, 0, 0xffffffffu, &ids, &count))
        return FALSE;
    for (uint32_t i = 0; i < count; ++i) {
        lands += (ids[i] & 0xffff) == 0xffff;
        infos += (ids[i] & 0xffff) == 0xfffe;
        if (i && ids[i] <= ids[i - 1])
            ed.damaged = TRUE;
    }
    if (ed.damaged)
        ed_log("cell.dat is damaged: its directory is out of order. Restore it from editor\\backups before changing anything.");
    /* room for every landblock in the file and for new ones the editor adds */
    ed.cap_blocks = (int)lands + 256;
    ed.blocks = calloc((size_t)ed.cap_blocks, sizeof(Block));
    ed.cap_info = (int)infos + 64;
    ed.info = calloc((size_t)ed.cap_info, sizeof(Info));
    if (!ed.blocks || !ed.info)
        return FALSE;
    for (uint32_t i = 0; i < count; ++i)
        if ((ids[i] & 0xffff) == 0xffff)
            block_load(ids[i]);
    for (uint32_t i = 0; i < count; ++i)
        if ((ids[i] & 0xffff) == 0xfffe)
            info_load(ids[i]);
    ed_log("cell.dat: %u records, %u landblocks, %u static object records", count, lands, infos);
    free(ids);
    for (int i = 0; i < ed.nobj; ++i)
        ed.obj[i].flags = 0;
    ed.nlayers = 6;
    static const char *const names[] = {"Default", "Terrain props", "Buildings", "Placed objects", "Markers", "Spawn cells"};
    static const uint32_t colors[] = {0xd0d0d0, 0x80d060, 0xe0a050, 0x60b0e0, 0xe0d050, 0xe06060};
    for (int i = 0; i < 6; ++i) {
        snprintf(ed.layer_name[i], sizeof(ed.layer_name[i]), "%s", names[i]);
        ed.layer_color[i] = colors[i];
        ed.layer_visible[i] = TRUE;
    }
    for (int i = 0; i < ed.nobj; ++i)
        ed.obj[i].layer = ed.obj[i].source == SRC_BUILDING ? 2 : ed.obj[i].source == SRC_STATIC ? 1 : 0;
    ed.have_db = db_ready();
    ed_log("world chosen: %s (database port %d, schema %s, %s)", ed.world_label, ed.db_port, ed.world_db, ed.have_db ? "reachable" : "not reachable");
    if (ed.have_db) {
        db_load_weenies();
        db_load_instances();
    }
    if (ed.have_db)
        db_load_encounters();
    for (int i = 0; i < ed.nobj; ++i) {
        if (ed.obj[i].source == SRC_DB)
            ed.obj[i].layer = 3;
        if (ed.obj[i].source == SRC_ENC) {
            ed.obj[i].layer = 5;
            /* a spawn cell sits on the ground */
            float z = 0;
            V3 w = obj_world(&ed.obj[i]);
            if (terrain_sample(w.x, w.y, &z))
                ed.obj[i].pos.z = z;
        }
    }
    ed.layer_visible[5] = FALSE;
    if (ed.nobj) {
        ed.base = malloc((size_t)ed.nobj * sizeof(Obj));
        if (ed.base)
            memcpy(ed.base, ed.obj, (size_t)ed.nobj * sizeof(Obj));
        memcpy(ed.shadow, ed.obj, (size_t)ed.nobj * sizeof(Obj));
    }
    ed.nshadow = ed.nbase = ed.nobj;
    ed.region_base = malloc(ed.region.size);
    if (ed.region_base) {
        memcpy(ed.region_base, ed.region.raw, ed.region.size);
        ed.region_base_size = ed.region.size;
    }
    ed_log("world: %d landblocks, %d static records, %d objects, %d object classes, %d terrain types, %d weather groups",
           ed.nblocks, ed.ninfo, ed.nobj, ed.nweenie, ed.region.nterrain, ed.region.nweather);
    return TRUE;
}

void world_free(void)
{
    mesh_free_all();
    free(ed.at);
    free(ed.blocks);
    free(ed.obj);
    free(ed.shadow);
    free(ed.base);
    free(ed.region_base);
    free(ed.weenie);
    free(ed.region.raw);
    free(ed.region_soft.raw);
    for (int i = 0; i < ed.ninfo; ++i)
        free(ed.info[i].raw);
    free(ed.info);
    if (ed.have_cell)
        dat_free(&ed.cell);
    if (ed.have_portal)
        dat_free(&ed.portal);
    memset(&ed, 0, sizeof(ed));
}
