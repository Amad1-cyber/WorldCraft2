/* The 3D view: cameras, the land and the placed things drawn through OpenGL 1.x, the sky and
   weather lighting taken from the region's own keyframes, picking, and the world map. */
#include "app.h"
#include <GL/gl.h>

#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif

float stat_triangles;
int stat_blocks, stat_objects, stat_lists_built, stat_scenery;
double stat_frame_ms;
V3 ruler_a, ruler_b, ruler_c;
int ruler_state;
BOOL lock_ground_walk;

static uint32_t epoch = 1;
static BOOL index_dirty = TRUE;
static int *bucket_head;
static int *bucket_next;
static int bucket_cap;

/* ---------- frames and rays ---------- */

typedef struct {
    V3 eye, fwd, right, up;
    float aspect, tan_half, half_h;
    BOOL ortho;
} Frame;

static Frame frame_of(const Pane *p)
{
    Frame f;
    const Camera *c = &p->cam;
    f.aspect = p->h > 0 ? (float)p->w / (float)p->h : 1.0f;
    f.ortho = c->kind != 0;
    f.tan_half = tanf(RAD(c->fov) * 0.5f);
    f.half_h = c->dist;
    switch (c->kind) {
    case 1: f.fwd = v3(0, 0, -1); f.up = v3(0, 1, 0); f.right = v3(1, 0, 0); break;
    case 2: f.fwd = v3(0, 1, 0); f.up = v3(0, 0, 1); f.right = v3(1, 0, 0); break;
    case 3: f.fwd = v3(-1, 0, 0); f.up = v3(0, 0, 1); f.right = v3(0, 1, 0); break;
    default: {
        float yaw = RAD(c->yaw), pitch = RAD(c->pitch);
        f.fwd = v3(sinf(yaw) * cosf(pitch), cosf(yaw) * cosf(pitch), sinf(pitch));
        f.right = vnorm(vcross(f.fwd, v3(0, 0, 1)));
        f.up = vcross(f.right, f.fwd);
        break;
    }
    }
    f.eye = f.ortho ? vsub(c->pos, vmul(f.fwd, 30000.0f)) : c->pos;
    return f;
}

BOOL view_ray(const Pane *p, int mx, int my, V3 *origin, V3 *dir)
{
    if (p->w <= 0 || p->h <= 0)
        return FALSE;
    Frame f = frame_of(p);
    float nx = 2.0f * (mx - p->x) / p->w - 1.0f, ny = 1.0f - 2.0f * (my - p->y) / p->h;
    if (f.ortho) {
        *origin = vadd(f.eye, vadd(vmul(f.right, nx * f.aspect * f.half_h), vmul(f.up, ny * f.half_h)));
        *dir = f.fwd;
    } else {
        *origin = f.eye;
        *dir = vnorm(vadd(f.fwd, vadd(vmul(f.right, nx * f.aspect * f.tan_half), vmul(f.up, ny * f.tan_half))));
    }
    return TRUE;
}

BOOL view_project(const Pane *p, V3 w, float *sx, float *sy)
{
    Frame f = frame_of(p);
    V3 d = vsub(w, f.eye);
    float x = vdot(d, f.right), y = vdot(d, f.up), z = vdot(d, f.fwd), nx, ny;
    if (f.ortho) {
        nx = x / (f.aspect * f.half_h);
        ny = y / f.half_h;
    } else {
        if (z < 0.1f)
            return FALSE;
        nx = x / (z * f.aspect * f.tan_half);
        ny = y / (z * f.tan_half);
    }
    *sx = p->x + (nx * 0.5f + 0.5f) * p->w;
    *sy = p->y + (0.5f - ny * 0.5f) * p->h;
    return TRUE;
}

void view_pane_matrices(const Pane *p, double *proj, double *modl)
{
    Frame f = frame_of(p);
    double nearp = f.ortho ? 1.0 : 0.4, farp = f.ortho ? 70000.0 : fmax(g.draw_dist * 1.3, 3000.0);
    memset(proj, 0, 16 * sizeof(double));
    if (f.ortho) {
        double w = f.half_h * f.aspect, h = f.half_h;
        proj[0] = 1.0 / w;
        proj[5] = 1.0 / h;
        proj[10] = -2.0 / (farp - nearp);
        proj[14] = -(farp + nearp) / (farp - nearp);
        proj[15] = 1.0;
    } else {
        double t = f.tan_half, a = f.aspect;
        proj[0] = 1.0 / (t * a);
        proj[5] = 1.0 / t;
        proj[10] = -(farp + nearp) / (farp - nearp);
        proj[11] = -1.0;
        proj[14] = -2.0 * farp * nearp / (farp - nearp);
    }
    double m[16] = {f.right.x, f.up.x, -f.fwd.x, 0, f.right.y, f.up.y, -f.fwd.y, 0, f.right.z, f.up.z, -f.fwd.z, 0,
                    -vdot(f.right, f.eye), -vdot(f.up, f.eye), vdot(f.fwd, f.eye), 1};
    memcpy(modl, m, sizeof(m));
}

/* ---------- camera movement ---------- */

void view_reset(Camera *c)
{
    memset(c, 0, sizeof(*c));
    c->fov = 62.0f;
    c->speed = 120.0f;
    c->dist = 600.0f;
    c->yaw = 20.0f;
    c->pitch = -25.0f;
    c->target = v3(0, 0, 0);
}

void view_set_kind(Camera *c, int kind)
{
    if (kind && !c->kind)
        c->dist = clampf(c->dist, 40.0f, 3000.0f);
    c->kind = kind;
}

void view_focus(Camera *c, V3 point, float radius)
{
    radius = fmaxf(radius, 4.0f);
    c->target = point;
    if (c->kind) {
        c->pos = point;
        c->dist = clampf(radius * 1.6f, 20.0f, 30000.0f);
        return;
    }
    float yaw = RAD(c->yaw), pitch = RAD(c->pitch);
    V3 fwd = v3(sinf(yaw) * cosf(pitch), cosf(yaw) * cosf(pitch), sinf(pitch));
    float away = radius / tanf(RAD(c->fov) * 0.5f) * 1.4f + 3.0f;
    c->pos = vsub(point, vmul(fwd, away));
    c->dist = away;
}

void view_look(Camera *c, float dyaw, float dpitch)
{
    c->yaw = fmodf(c->yaw + dyaw, 360.0f);
    c->pitch = clampf(c->pitch + dpitch, -89.0f, 89.0f);
}

void view_orbit(Camera *c, float dyaw, float dpitch)
{
    Pane p = {0, 0, 100, 100, *c, 0};
    Frame f = frame_of(&p);
    float dist = vlen(vsub(c->target, c->pos));
    (void)f;
    c->yaw = fmodf(c->yaw + dyaw, 360.0f);
    c->pitch = clampf(c->pitch + dpitch, -89.0f, 89.0f);
    float yaw = RAD(c->yaw), pitch = RAD(c->pitch);
    V3 fwd = v3(sinf(yaw) * cosf(pitch), cosf(yaw) * cosf(pitch), sinf(pitch));
    c->pos = vsub(c->target, vmul(fwd, dist > 1.0f ? dist : c->dist));
}

void view_fly(Camera *c, float dt, float forward, float strafe, float rise)
{
    float yaw = RAD(c->yaw), pitch = RAD(c->pitch);
    V3 fwd = v3(sinf(yaw) * cosf(pitch), cosf(yaw) * cosf(pitch), sinf(pitch));
    V3 right = v3(cosf(yaw), -sinf(yaw), 0);
    V3 move = vadd(vadd(vmul(fwd, forward), vmul(right, strafe)), v3(0, 0, rise));
    c->pos = vadd(c->pos, vmul(move, c->speed * dt));
    c->target = vadd(c->pos, vmul(fwd, 60.0f));
}

void view_pan(Camera *c, float dx, float dy)
{
    if (c->kind) {
        Pane p = {0, 0, 100, 100, *c, c->kind};
        Frame f = frame_of(&p);
        c->pos = vadd(c->pos, vadd(vmul(f.right, -dx), vmul(f.up, -dy)));
        c->target = c->pos;
        return;
    }
    float yaw = RAD(c->yaw);
    V3 right = v3(cosf(yaw), -sinf(yaw), 0);
    V3 up = v3(0, 0, 1);
    V3 move = vadd(vmul(right, -dx), vmul(up, dy));
    c->pos = vadd(c->pos, move);
    c->target = vadd(c->target, move);
}

void view_zoom(Camera *c, float amount)
{
    if (c->kind) {
        c->dist = clampf(c->dist * powf(0.88f, amount), 6.0f, 32000.0f);
        return;
    }
    float yaw = RAD(c->yaw), pitch = RAD(c->pitch);
    V3 fwd = v3(sinf(yaw) * cosf(pitch), cosf(yaw) * cosf(pitch), sinf(pitch));
    float dist = vlen(vsub(c->target, c->pos));
    float step = fmaxf(dist, 8.0f) * 0.14f * amount;
    c->pos = vadd(c->pos, vmul(fwd, step));
}

void view_walk_step(Camera *c, float dt, float forward, float strafe, BOOL jump)
{
    static float vz;
    float yaw = RAD(c->yaw);
    V3 fwd = v3(sinf(yaw), cosf(yaw), 0), right = v3(cosf(yaw), -sinf(yaw), 0);
    float speed = 9.0f * (c->speed / 120.0f);
    V3 move = vadd(vmul(fwd, forward), vmul(right, strafe));
    c->pos.x += move.x * speed * dt;
    c->pos.y += move.y * speed * dt;
    float ground = 0;
    BOOL on = terrain_sample(c->pos.x, c->pos.y, &ground);
    float eye = ground + 1.8f;
    vz -= 24.0f * dt;
    c->pos.z += vz * dt;
    if (!on || c->pos.z <= eye) {
        if (on)
            c->pos.z = eye;
        vz = jump && on ? 8.0f : 0.0f;
    }
    c->target = vadd(c->pos, vmul(fwd, 20.0f));
}

/* ---------- the sky and the day ---------- */

typedef struct {
    float sun, ambient, heading, pitch, fog_min, fog_max;
    float sun_rgb[3], amb_rgb[3], fog_rgb[3];
} Sky;

static void argb_to_rgb(uint32_t c, float *rgb)
{
    rgb[0] = ((c >> 16) & 255) / 255.0f;
    rgb[1] = ((c >> 8) & 255) / 255.0f;
    rgb[2] = (c & 255) / 255.0f;
}

static void sky_at(float t, int weather, Sky *s)
{
    memset(s, 0, sizeof(*s));
    if (weather < 0 || weather >= ed.region.nweather || ed.region.weather[weather].nbands < 1) {
        s->sun = 0.8f;
        s->ambient = 0.4f;
        s->pitch = 50;
        s->fog_max = 4000;
        for (int i = 0; i < 3; ++i)
            s->sun_rgb[i] = s->amb_rgb[i] = s->fog_rgb[i] = 0.8f;
        return;
    }
    const Weather *w = &ed.region.weather[weather];
    t = t - floorf(t);
    int a = 0;
    for (int i = 0; i < w->nbands; ++i)
        if (w->band[i].begin <= t)
            a = i;
    int b = (a + 1) % w->nbands;
    float ta = w->band[a].begin, tb = w->band[b].begin;
    if (tb <= ta)
        tb += 1.0f;
    float tt = t < ta ? t + 1.0f : t;
    float k = tb > ta ? clampf((tt - ta) / (tb - ta), 0, 1) : 0;
    const Band *A = &w->band[a], *B = &w->band[b];
    s->sun = lerpf(A->sun, B->sun, k);
    s->ambient = lerpf(A->ambient, B->ambient, k);
    float dh = B->heading - A->heading;
    if (dh > 180)
        dh -= 360;
    if (dh < -180)
        dh += 360;
    s->heading = A->heading + dh * k;
    s->pitch = lerpf(A->pitch, B->pitch, k);
    s->fog_min = lerpf(A->fog_min, B->fog_min, k);
    s->fog_max = lerpf(A->fog_max, B->fog_max, k);
    float ca[3], cb[3];
    argb_to_rgb(A->sun_color, ca);
    argb_to_rgb(B->sun_color, cb);
    for (int i = 0; i < 3; ++i)
        s->sun_rgb[i] = lerpf(ca[i], cb[i], k);
    argb_to_rgb(A->ambient_color, ca);
    argb_to_rgb(B->ambient_color, cb);
    for (int i = 0; i < 3; ++i)
        s->amb_rgb[i] = lerpf(ca[i], cb[i], k);
    argb_to_rgb(A->fog_color, ca);
    argb_to_rgb(B->fog_color, cb);
    for (int i = 0; i < 3; ++i)
        s->fog_rgb[i] = lerpf(ca[i], cb[i], k);
}

void view_sun(V3 *dir, float *intensity, float rgb[3], float ambient[3], float fog_rgb[3], float *fog_near, float *fog_far)
{
    Sky s;
    sky_at(g.tod, g.weather, &s);
    float h = RAD(s.heading), p = RAD(s.pitch);
    if (dir)
        *dir = v3(sinf(h) * cosf(p), cosf(h) * cosf(p), sinf(p));
    if (intensity)
        *intensity = s.sun;
    for (int i = 0; i < 3; ++i) {
        if (rgb)
            rgb[i] = s.sun_rgb[i];
        if (ambient)
            ambient[i] = s.amb_rgb[i] * s.ambient;
        if (fog_rgb)
            fog_rgb[i] = s.fog_rgb[i];
    }
    if (fog_near)
        *fog_near = s.fog_min;
    if (fog_far)
        *fog_far = s.fog_max;
}

float weather_time_scale(void) { return 1.0f; }

/* ---------- terrain colors ---------- */

void terrain_rgb(int type, float *rgb)
{
    static float cache[MAX_TYPES][3];
    static BOOL have[MAX_TYPES];
    type = type < 0 ? 0 : type >= MAX_TYPES ? MAX_TYPES - 1 : type;
    if (!have[type]) {
        argb_to_rgb(ed.region.terrain[type].color, cache[type]);
        const char *name = ed.region.terrain[type].name;
        float *c = cache[type];
        if (strstr(name, "Rock") || strstr(name, "rock")) {
            c[0] = 0.46f; c[1] = 0.43f; c[2] = 0.39f;
        } else if (strstr(name, "LushGrass")) {
            c[0] = 0.19f; c[1] = 0.40f; c[2] = 0.13f;
        } else if (strstr(name, "forestfloor")) {
            c[0] = 0.15f; c[1] = 0.27f; c[2] = 0.10f;
        } else if (strstr(name, "PatchyGrass")) {
            c[0] = 0.42f; c[1] = 0.47f; c[2] = 0.25f;
        } else if (strstr(name, "Grass") || strstr(name, "grass")) {
            c[0] = 0.29f; c[1] = 0.44f; c[2] = 0.18f;
        } else if (strstr(name, "Dirt") || strstr(name, "Mud")) {
            c[0] = 0.47f; c[1] = 0.36f; c[2] = 0.25f;
        } else if (strstr(name, "sand")) {
            c[0] = 0.76f; c[1] = 0.68f; c[2] = 0.46f;
        } else if (strstr(name, "Marsh")) {
            c[0] = 0.28f; c[1] = 0.42f; c[2] = 0.33f;
        } else if (strstr(name, "Obsidian")) {
            c[0] = 0.14f; c[1] = 0.13f; c[2] = 0.20f;
        } else if (strstr(name, "Snow")) {
            c[0] = 0.93f; c[1] = 0.95f; c[2] = 0.98f;
        } else if (strstr(name, "Ice")) {
            c[0] = 0.72f; c[1] = 0.80f; c[2] = 0.86f;
        } else if (strstr(name, "Water")) {
            for (int k = 0; k < 3; ++k)
                c[k] *= 0.85f;
        } else if (strstr(name, "Volcano") || strstr(name, "Argila") || strstr(name, "Slime")) {
            c[0] = 0.40f; c[1] = 0.30f; c[2] = 0.26f;
        }
        have[type] = TRUE;
    }
    memcpy(rgb, cache[type], 3 * sizeof(float));
}

const char *terrain_color_name(int type) { return terrain_name(type); }

static float vert_z(int gx, int gy)
{
    gx = gx < 0 ? 0 : gx > 2040 ? 2040 : gx;
    gy = gy < 0 ? 0 : gy > 2040 ? 2040 : gy;
    int bx = gx / 8, by = gy / 8;
    if (bx > 254)
        bx = 254;
    if (by > 254)
        by = 254;
    Block *b = block_find(bx, by);
    return b ? block_vertex_z(b, gx - bx * 8, gy - by * 8) : 0.0f;
}

static const Block *vert_block(int gx, int gy, int *i, int *j)
{
    gx = gx < 0 ? 0 : gx > 2040 ? 2040 : gx;
    gy = gy < 0 ? 0 : gy > 2040 ? 2040 : gy;
    int bx = min(gx / 8, 254), by = min(gy / 8, 254);
    *i = gx - bx * 8;
    *j = gy - by * 8;
    return block_find(bx, by);
}

static unsigned hash2(int x, int y)
{
    unsigned h = (unsigned)x * 374761393u + (unsigned)y * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

/* the color a vertex is shown in under the current shading */
static void vertex_color(const Block *b, int i, int j, int gx, int gy, V3 n, BOOL full, float *c)
{
    int at = i * 9 + j;
    int type = terrain_type_of(b, at);
    float z = block_vertex_z(b, i, j);
    float slope = DEG(acosf(clampf(n.z, 0, 1)));
    switch (g.shading) {
    case SH_HEIGHT: {
        static const float stops[][4] = {{0, 0.10f, 0.25f, 0.65f}, {2, 0.20f, 0.55f, 0.30f}, {60, 0.45f, 0.70f, 0.30f},
                                         {140, 0.80f, 0.72f, 0.40f}, {260, 0.60f, 0.42f, 0.28f}, {420, 0.85f, 0.85f, 0.85f},
                                         {700, 1, 1, 1}};
        int k = 0;
        while (k < 5 && z > stops[k + 1][0])
            ++k;
        float t = clampf((z - stops[k][0]) / (stops[k + 1][0] - stops[k][0]), 0, 1);
        for (int m = 0; m < 3; ++m)
            c[m] = lerpf(stops[k][m + 1], stops[k + 1][m + 1], t);
        return;
    }
    case SH_SLOPE:
        c[0] = clampf(slope / 35.0f, 0, 1);
        c[1] = clampf(1.4f - slope / 35.0f, 0, 1) * 0.9f;
        c[2] = 0.15f;
        return;
    case SH_SCENE: {
        int slot = (b->terrain[at] >> 11) & 31;
        unsigned h = hash2(slot, type);
        c[0] = 0.25f + ((h & 255) / 255.0f) * 0.7f;
        c[1] = 0.25f + (((h >> 8) & 255) / 255.0f) * 0.7f;
        c[2] = 0.25f + (((h >> 16) & 255) / 255.0f) * 0.7f;
        return;
    }
    case SH_ROAD: {
        int road = b->terrain[at] & 3;
        terrain_rgb(type, c);
        for (int m = 0; m < 3; ++m)
            c[m] *= 0.35f;
        if (road) {
            c[0] = 1.0f;
            c[1] = 0.55f + 0.15f * road;
            c[2] = 0.1f;
        }
        return;
    }
    case SH_HEAT: {
        int *list;
        int count = objects_in_block(b->x, b->y, &list);
        float t = clampf(count / 40.0f, 0, 1);
        c[0] = 0.15f + 0.85f * t;
        c[1] = 0.55f * (1 - t) + 0.2f;
        c[2] = 0.25f * (1 - t);
        return;
    }
    case SH_LOD:
        c[0] = full ? 0.25f : 0.9f;
        c[1] = full ? 0.8f : 0.75f;
        c[2] = 0.25f;
        return;
    default:
        break;
    }
    if ((g.shading == SH_LIT || g.shading == SH_UNLIT) && ed.ground.ok && ground_avg(type, c)) {
        /* far land: the average color of the ground texture the near land is drawn with */
        if (b->terrain[at] & 3) {
            float road[3];
            if (ground_avg(32, road))
                for (int m = 0; m < 3; ++m)
                    c[m] = lerpf(c[m], road[m], 0.6f);
        }
        float shade = 1.0f + ((hash2(gx, gy) & 255) / 255.0f - 0.5f) * 0.12f;
        for (int m = 0; m < 3; ++m)
            c[m] = clampf(c[m] * shade * 1.12f, 0, 1);
        return;
    }
    terrain_rgb(type, c);
    int road = b->terrain[at] & 3;
    if (road) {
        c[0] = lerpf(c[0], 0.66f, 0.65f);
        c[1] = lerpf(c[1], 0.55f, 0.65f);
        c[2] = lerpf(c[2], 0.40f, 0.65f);
    }
    float v = 0.92f + ((hash2(gx, gy) & 255) / 255.0f) * 0.14f;
    float steep = clampf((slope - 28.0f) / 30.0f, 0, 0.7f);
    if (!strstr(ed.region.terrain[type].name, "Water")) {
        c[0] = lerpf(c[0], 0.42f, steep);
        c[1] = lerpf(c[1], 0.38f, steep);
        c[2] = lerpf(c[2], 0.34f, steep);
    }
    for (int m = 0; m < 3; ++m)
        c[m] *= v;
}

/* ---------- block lists ---------- */

/* ---------- textured ground ---------- */

/* One piece of drawing for one cell: the base texture, a blend of a neighbouring ground type through
   a mask, a road through a mask, or the detail texture. Pass numbers: 0 base, 1 blend, 2 road, 3 detail. */
typedef struct {
    int pass;
    unsigned t0, t1;
    BOOL inv;
    int ci, cj, shift;
    float tile;
    float flat[3];
} Item;

static BOOL use_textures(void)
{
    return (g.shading == SH_LIT || g.shading == SH_UNLIT) && g.ground_textures && ed.ground.ok && gl_multitexture_ok;
}

static int item_order(const void *a, const void *b)
{
    const Item *x = a, *y = b;
    if (x->pass != y->pass)
        return x->pass - y->pass;
    if (x->t0 != y->t0)
        return x->t0 < y->t0 ? -1 : 1;
    if (x->t1 != y->t1)
        return x->t1 < y->t1 ? -1 : 1;
    return (int)x->inv - (int)y->inv;
}

static int popcount4(int m) { return (m & 1) + ((m >> 1) & 1) + ((m >> 2) & 1) + ((m >> 3) & 1); }

static uint32_t mask_with_code(const AlphaMap *list, int n, uint32_t code)
{
    for (int i = 0; i < n; ++i)
        if (list[i].code == code)
            return list[i].tex;
    return 0;
}

static void add_item(Item *items, int *n, int pass, uint32_t tex0, int kind0, uint32_t tex1, BOOL inv, int ci, int cj, int shift, float tile,
                     int flat_type)
{
    Item *it = &items[(*n)++];
    memset(it, 0, sizeof(*it));
    it->pass = pass;
    it->t0 = ground_tex(tex0, kind0);
    it->t1 = tex1 ? ground_tex(tex1, 1) : 0;
    it->inv = inv;
    it->ci = ci;
    it->cj = cj;
    it->shift = shift;
    it->tile = tile > 0 ? tile : 1.0f;
    if (!it->t0)
        terrain_rgb(flat_type, it->flat);
    if (tex1 && !it->t1) {
        /* a mask that cannot be read: no blend rather than a wrong one */
        --*n;
    }
}

/* Which pieces draw a cell, the way the game's own terrain builds it: corners with another ground type
   are blended in through a corner or side mask (it shows the other type where the mask is dark), the
   road likewise, and a detail texture over everything. */
static void classify_cell(const Block *b, int ci, int cj, Item *items, int *n)
{
    int idx[4] = {ci * 9 + cj + 1, (ci + 1) * 9 + cj + 1, (ci + 1) * 9 + cj, ci * 9 + cj}; /* NW NE SE SW, clockwise */
    int type[4], road_mask = 0;
    for (int k = 0; k < 4; ++k) {
        type[k] = terrain_type_of(b, idx[k]);
        if (b->terrain[idx[k]] & 3)
            road_mask |= 1 << k;
    }
    int types[4], counts[4], nt = 0;
    for (int k = 0; k < 4; ++k) {
        int f = -1;
        for (int t = 0; t < nt; ++t)
            if (types[t] == type[k])
                f = t;
        if (f < 0) {
            types[nt] = type[k];
            counts[nt++] = 1;
        } else {
            ++counts[f];
        }
    }
    int base = 0;
    for (int t = 1; t < nt; ++t)
        if (counts[t] > counts[base] || (counts[t] == counts[base] && types[t] < types[base]))
            base = t;
    const GroundDesc *bd = ground_desc(types[base]);
    if (!bd)
        bd = ground_desc(1);
    if (!bd)
        return;
    int gx = b->x * 8 + ci, gy = b->y * 8 + cj;
    add_item(items, n, 0, bd->tex, 0, 0, FALSE, ci, cj, 0, (float)bd->tiling, types[base]);
    /* the other types, lowest number first */
    int order[4], no = 0;
    for (int t = 0; t < nt; ++t)
        if (t != base)
            order[no++] = t;
    for (int a = 1; a < no; ++a)
        for (int c = a; c > 0 && types[order[c]] < types[order[c - 1]]; --c) {
            int tmp = order[c];
            order[c] = order[c - 1];
            order[c - 1] = tmp;
        }
    for (int o = 0; o < no; ++o) {
        int t = types[order[o]], mask = 0;
        for (int k = 0; k < 4; ++k)
            if (type[k] == t)
                mask |= 1 << k;
        const GroundDesc *d = ground_desc(t);
        if (!d)
            continue;
        int count = popcount4(mask);
        if (count == 1) {
            int k = mask == 1 ? 0 : mask == 2 ? 1 : mask == 4 ? 2 : 3;
            add_item(items, n, 1, d->tex, 0, ed.ground.corner[hash2(gx * 3 + k, gy) % (unsigned)ed.ground.ncorner].tex, FALSE, ci, cj, k, (float)d->tiling, t);
        } else if (count == 2) {
            int p = mask & 1 ? 0 : mask & 2 ? 1 : 2, q = mask & 8 ? 3 : mask & 4 ? 2 : 1;
            if (q - p == 1 || (p == 0 && q == 3)) {
                int a = (p == 0 && q == 3) ? 3 : p;
                add_item(items, n, 1, d->tex, 0, ed.ground.side[0].tex, FALSE, ci, cj, (a + 1) % 4, (float)d->tiling, t);
            } else {
                add_item(items, n, 1, d->tex, 0, ed.ground.corner[hash2(gx * 3 + p, gy) % (unsigned)ed.ground.ncorner].tex, FALSE, ci, cj, p, (float)d->tiling, t);
                add_item(items, n, 1, d->tex, 0, ed.ground.corner[hash2(gx * 3 + q, gy) % (unsigned)ed.ground.ncorner].tex, FALSE, ci, cj, q, (float)d->tiling, t);
            }
        } else {
            add_item(items, n, 1, d->tex, 0, 0, FALSE, ci, cj, 0, (float)d->tiling, t);
        }
    }
    const GroundDesc *rd = ground_desc(32);
    if (g.ground_roads && road_mask && rd) {
        int rn = popcount4(road_mask);
        if (rn == 4) {
            add_item(items, n, 2, rd->tex, 0, 0, FALSE, ci, cj, 0, (float)rd->tiling, 32);
        } else if (rn == 3) {
            int missing = !(road_mask & 1) ? 0 : !(road_mask & 2) ? 1 : !(road_mask & 4) ? 2 : 3;
            add_item(items, n, 2, rd->tex, 0, mask_with_code(ed.ground.road, ed.ground.nroad, 8), TRUE, ci, cj, missing, (float)rd->tiling, 32);
        } else if (rn == 2) {
            int p = road_mask & 1 ? 0 : road_mask & 2 ? 1 : 2, q = road_mask & 8 ? 3 : road_mask & 4 ? 2 : 1;
            if (q - p == 1 || (p == 0 && q == 3)) {
                int a = (p == 0 && q == 3) ? 3 : p;
                add_item(items, n, 2, rd->tex, 0, mask_with_code(ed.ground.road, ed.ground.nroad, 9), FALSE, ci, cj, (a + 1) % 4, (float)rd->tiling, 32);
            } else {
                add_item(items, n, 2, rd->tex, 0, mask_with_code(ed.ground.road, ed.ground.nroad, 10), FALSE, ci, cj, (road_mask & 1) ? 0 : 1, (float)rd->tiling, 32);
            }
        } else {
            int k = road_mask == 1 ? 0 : road_mask == 2 ? 1 : road_mask == 4 ? 2 : 3;
            add_item(items, n, 2, rd->tex, 0, mask_with_code(ed.ground.road, ed.ground.nroad, 8), FALSE, ci, cj, k, (float)rd->tiling, 32);
        }
    }
    /* the detail texture is blended over the cell by its own alpha. One texture (the blue sparkle one) is
       shared by every ground type from number 4 up in the tables but is only meant for water. */
    BOOL water = types[base] >= 16 && types[base] <= 20;
    if (g.ground_detail && bd->detail_tex && (bd->detail_tex != 0x050012afu || water || types[base] == 22))
        add_item(items, n, 3, bd->detail_tex, 2, 0, FALSE, ci, cj, 0, (float)bd->detail_tiling, types[base]);
}

#define GL_COMBINE_ 0x8570
#define GL_COMBINE_RGB_ 0x8571
#define GL_COMBINE_ALPHA_ 0x8572
#define GL_SOURCE0_RGB_ 0x8580
#define GL_SOURCE0_ALPHA_ 0x8588
#define GL_OPERAND0_ALPHA_ 0x8598
#define GL_PREVIOUS_ 0x8578

typedef struct { float x, y, z; V3 n; float c[3]; } Vtx;

static void emit_cell(const Vtx *v, const Block *b, const Item *it)
{
    int ci = it->ci, cj = it->cj;
    const Vtx *c[4] = {&v[ci * 9 + cj + 1], &v[(ci + 1) * 9 + cj + 1], &v[(ci + 1) * 9 + cj], &v[ci * 9 + cj]}; /* NW NE SE SW */
    static const float img[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    static const int split0[6] = {3, 2, 1, 3, 1, 0};
    static const int split1[6] = {3, 2, 0, 1, 0, 2};
    const int *order = cell_split(b->x, b->y, ci, cj) == 0 ? split0 : split1;
    glBegin(GL_TRIANGLES);
    for (int k = 0; k < 6; ++k) {
        int q = order[k], m = (q - it->shift + 4) % 4;
        glNormal3f(c[q]->n.x, c[q]->n.y, c[q]->n.z);
        gl_texcoord_unit(0, img[q][0] * it->tile, img[q][1] * it->tile);
        gl_texcoord_unit(1, img[m][0], img[m][1]);
        glVertex3f(c[q]->x, c[q]->y, c[q]->z);
    }
    glEnd();
}

static void block_build_textured(Block *b, const Vtx *v)
{
    Item items[8 * 8 * 8];
    int n = 0;
    for (int ci = 0; ci < 8; ++ci)
        for (int cj = 0; cj < 8; ++cj)
            if (n + 8 <= (int)(sizeof(items) / sizeof(items[0])))
                classify_cell(b, ci, cj, items, &n);
    qsort(items, (size_t)n, sizeof(Item), item_order);
    unsigned list = glGenLists(1);
    glNewList(list, GL_COMPILE);
    glPushAttrib(GL_ENABLE_BIT | GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_TEXTURE_BIT | GL_LIGHTING_BIT | GL_CURRENT_BIT);
    glDepthFunc(GL_LEQUAL);
    glColor3f(1, 1, 1);
    int pass = -1, inv = -1;
    unsigned cur0 = 0xffffffffu, cur1 = 0xffffffffu;
    for (int i = 0; i < n; ++i) {
        const Item *it = &items[i];
        if (it->pass != pass) {
            pass = it->pass;
            cur0 = cur1 = 0xffffffffu;
            inv = -1;
            if (pass == 0) {
                glDisable(GL_BLEND);
                glDepthMask(GL_TRUE);
            } else {
                glEnable(GL_BLEND);
                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                glDepthMask(GL_FALSE);
            }
            gl_active_unit(0);
            glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
        }
        if (it->t0 != cur0) {
            gl_active_unit(0);
            if (it->t0) {
                glEnable(GL_TEXTURE_2D);
                glBindTexture(GL_TEXTURE_2D, it->t0);
                glColor3f(1, 1, 1);
            } else {
                glDisable(GL_TEXTURE_2D);
                glColor3fv(it->flat);
            }
            cur0 = it->t0;
        }
        if (it->t1 != cur1 || (int)it->inv != inv) {
            gl_active_unit(1);
            if (it->t1) {
                glEnable(GL_TEXTURE_2D);
                glBindTexture(GL_TEXTURE_2D, it->t1);
                glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_COMBINE_);
                glTexEnvi(GL_TEXTURE_ENV, GL_COMBINE_RGB_, GL_REPLACE);
                glTexEnvi(GL_TEXTURE_ENV, GL_SOURCE0_RGB_, GL_PREVIOUS_);
                glTexEnvi(GL_TEXTURE_ENV, GL_COMBINE_ALPHA_, GL_REPLACE);
                glTexEnvi(GL_TEXTURE_ENV, GL_SOURCE0_ALPHA_, GL_TEXTURE);
                glTexEnvi(GL_TEXTURE_ENV, GL_OPERAND0_ALPHA_, it->inv ? GL_SRC_ALPHA : GL_ONE_MINUS_SRC_ALPHA);
            } else {
                glDisable(GL_TEXTURE_2D);
            }
            gl_active_unit(0);
            cur1 = it->t1;
            inv = it->inv;
        }
        emit_cell(v, b, it);
    }
    glPopAttrib();
    gl_active_unit(1);
    glDisable(GL_TEXTURE_2D);
    gl_active_unit(0);
    glDisable(GL_TEXTURE_2D);
    glEndList();
    b->list = list;
}

static void block_build(Block *b, BOOL full)
{
    Vtx v[81];
    for (int i = 0; i < 9; ++i) {
        for (int j = 0; j < 9; ++j) {
            int gx = b->x * 8 + i, gy = b->y * 8 + j;
            Vtx *t = &v[i * 9 + j];
            t->x = gx * CELL_METERS;
            t->y = gy * CELL_METERS;
            t->z = block_vertex_z(b, i, j);
            float dx = (vert_z(gx - 1, gy) - vert_z(gx + 1, gy)) / (2.0f * CELL_METERS);
            float dy = (vert_z(gx, gy - 1) - vert_z(gx, gy + 1)) / (2.0f * CELL_METERS);
            t->n = vnorm(v3(dx, dy, 1.0f));
            vertex_color(b, i, j, gx, gy, t->n, full, t->c);
        }
    }
    if (full && use_textures()) {
        block_build_textured(b, v);
        float lo = 1e9f, hi = -1e9f;
        for (int k = 0; k < 81; ++k) {
            lo = fminf(lo, v[k].z);
            hi = fmaxf(hi, v[k].z);
        }
        b->zmin = lo;
        b->zmax = hi;
        ++stat_lists_built;
        return;
    }
    unsigned list = glGenLists(1);
    glNewList(list, GL_COMPILE);
    glBegin(GL_TRIANGLES);
    int step = full ? 1 : 2;
    for (int ci = 0; ci < 8; ci += step) {
        for (int cj = 0; cj < 8; cj += step) {
            const Vtx *sw = &v[ci * 9 + cj], *se = &v[(ci + step) * 9 + cj], *nw = &v[ci * 9 + cj + step],
                      *ne = &v[(ci + step) * 9 + cj + step];
            const Vtx *tri[6] = {sw, se, ne, sw, ne, nw};
            if (cell_split(b->x, b->y, ci, cj) != 0) {
                tri[2] = nw;
                tri[3] = ne;
                tri[4] = nw;
                tri[5] = se;
            }
            for (int k = 0; k < 6; ++k) {
                glColor3fv(tri[k]->c);
                glNormal3f(tri[k]->n.x, tri[k]->n.y, tri[k]->n.z);
                glVertex3f(tri[k]->x, tri[k]->y, tri[k]->z);
            }
        }
    }
    glEnd();
    glEndList();
    if (full)
        b->list = list;
    else
        b->list_far = list;
    float lo = 1e9f, hi = -1e9f;
    for (int k = 0; k < 81; ++k) {
        lo = fminf(lo, v[k].z);
        hi = fmaxf(hi, v[k].z);
    }
    b->zmin = lo;
    b->zmax = hi;
    ++stat_lists_built;
}

static void block_forget(Block *b)
{
    scenery_forget(b);
    if (b->list)
        glDeleteLists(b->list, 1);
    if (b->list_far)
        glDeleteLists(b->list_far, 1);
    b->list = b->list_far = 0;
}

void view_dirty_block(Block *b)
{
    if (b)
        b->stale = TRUE;
}

void view_invalidate_all(void)
{
    ++epoch;
}

/* ---------- the world map ---------- */

enum { MAP_SIZE = 2040 };
static uint32_t *map_pixels;
static unsigned map_texture;
static BOOL map_dirty_all, map_dirty;
static int map_dx0, map_dy0, map_dx1, map_dy1;

static uint32_t map_color(int cx, int cy)
{
    int gx = cx, gy = cy;
    int i, j;
    const Block *b = vert_block(gx, gy, &i, &j);
    if (!b)
        return 0xff202020u;
    int type = terrain_type_of(b, i * 9 + j);
    float c[3];
    terrain_rgb(type, c);
    if (b->terrain[i * 9 + j] & 3) {
        c[0] = 0.75f; c[1] = 0.62f; c[2] = 0.38f;
    }
    float z = vert_z(gx, gy);
    float dzx = vert_z(gx + 1, gy) - vert_z(gx - 1, gy), dzy = vert_z(gx, gy + 1) - vert_z(gx, gy - 1);
    float shade = clampf(0.78f + (dzx * -0.5f + dzy * 0.7f) * 0.012f, 0.35f, 1.3f);
    if (strstr(ed.region.terrain[type].name, "Water"))
        shade = 0.9f + z * 0.0f;
    unsigned r = (unsigned)clampf(c[0] * shade * 255, 0, 255), gg = (unsigned)clampf(c[1] * shade * 255, 0, 255),
             bb = (unsigned)clampf(c[2] * shade * 255, 0, 255);
    return 0xff000000u | bb << 16 | gg << 8 | r;
}

static void map_dirty_cells(int x0, int y0, int x1, int y1)
{
    x0 = max(x0, 0); y0 = max(y0, 0); x1 = min(x1, MAP_SIZE - 1); y1 = min(y1, MAP_SIZE - 1);
    if (!map_dirty) {
        map_dx0 = x0; map_dy0 = y0; map_dx1 = x1; map_dy1 = y1;
    } else {
        map_dx0 = min(map_dx0, x0); map_dy0 = min(map_dy0, y0);
        map_dx1 = max(map_dx1, x1); map_dy1 = max(map_dy1, y1);
    }
    map_dirty = TRUE;
}

void map_rebuild(void)
{
    map_dirty_all = TRUE;
}

static void map_sync(void);

BYTE *map_rgb(int *side)
{
    map_sync();
    if (!map_pixels)
        return NULL;
    BYTE *out = malloc((size_t)MAP_SIZE * MAP_SIZE * 3);
    if (!out)
        return NULL;
    for (int i = 0; i < MAP_SIZE * MAP_SIZE; ++i) {
        out[i * 3] = (BYTE)(map_pixels[i] & 255);
        out[i * 3 + 1] = (BYTE)((map_pixels[i] >> 8) & 255);
        out[i * 3 + 2] = (BYTE)((map_pixels[i] >> 16) & 255);
    }
    *side = MAP_SIZE;
    return out;
}

void map_dirty_block(const Block *b)
{
    map_dirty_cells(b->x * 8 - 1, b->y * 8 - 1, b->x * 8 + 9, b->y * 8 + 9);
}

static void map_sync(void)
{
    if (!map_pixels) {
        map_pixels = malloc((size_t)MAP_SIZE * MAP_SIZE * 4);
        if (!map_pixels)
            return;
        map_dirty_all = TRUE;
    }
    if (!map_texture) {
        glGenTextures(1, &map_texture);
        glBindTexture(GL_TEXTURE_2D, map_texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        map_dirty_all = TRUE;
    }
    glBindTexture(GL_TEXTURE_2D, map_texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    if (map_dirty_all) {
        for (int y = 0; y < MAP_SIZE; ++y)
            for (int x = 0; x < MAP_SIZE; ++x)
                map_pixels[y * MAP_SIZE + x] = map_color(x, y);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, MAP_SIZE, MAP_SIZE, 0, GL_RGBA, GL_UNSIGNED_BYTE, map_pixels);
        map_dirty_all = map_dirty = FALSE;
    } else if (map_dirty) {
        for (int y = map_dy0; y <= map_dy1; ++y)
            for (int x = map_dx0; x <= map_dx1; ++x)
                map_pixels[y * MAP_SIZE + x] = map_color(x, y);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, MAP_SIZE);
        glTexSubImage2D(GL_TEXTURE_2D, 0, map_dx0, map_dy0, map_dx1 - map_dx0 + 1, map_dy1 - map_dy0 + 1, GL_RGBA,
                        GL_UNSIGNED_BYTE, map_pixels + map_dy0 * MAP_SIZE + map_dx0);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        map_dirty = FALSE;
    }
}

static void map_quad(float x0, float y0, float x1, float y1, float z, float u0, float v0, float u1, float v1)
{
    glBegin(GL_QUADS);
    glTexCoord2f(u0, v0); glVertex3f(x0, y0, z);
    glTexCoord2f(u1, v0); glVertex3f(x1, y0, z);
    glTexCoord2f(u1, v1); glVertex3f(x1, y1, z);
    glTexCoord2f(u0, v1); glVertex3f(x0, y1, z);
    glEnd();
}

void map_draw(int x, int y, int w, int h, const Camera *c)
{
    map_sync();
    if (!map_texture)
        return;
    ui_mode_2d();
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, map_texture);
    glColor4f(1, 1, 1, 1);
    glBegin(GL_QUADS);
    glTexCoord2f(0, 1); glVertex2f((float)x, (float)y);
    glTexCoord2f(1, 1); glVertex2f((float)(x + w), (float)y);
    glTexCoord2f(1, 0); glVertex2f((float)(x + w), (float)(y + h));
    glTexCoord2f(0, 0); glVertex2f((float)x, (float)(y + h));
    glEnd();
    glDisable(GL_TEXTURE_2D);
    float total = MAP_SIZE * CELL_METERS;
    if (c) {
        float cx = x + c->pos.x / total * w, cy = y + h - c->pos.y / total * h;
        float yaw = RAD(c->yaw), len = fmaxf(10.0f, w * 0.05f);
        ui_line(cx, cy, cx + sinf(yaw) * len, cy - cosf(yaw) * len, 0xff40e0ffu);
        ui_line(cx - 4, cy, cx + 4, cy, 0xffffffffu);
        ui_line(cx, cy - 4, cx, cy + 4, 0xffffffffu);
    }
    for (int i = 0; i < ed.nobj; i += 1) {
        const Obj *o = &ed.obj[i];
        if (o->source == SRC_MARK && obj_live(o)) {
            V3 wp = obj_world(o);
            float px = x + wp.x / total * w, py = y + h - wp.y / total * h;
            ui_fill((int)px - 1, (int)py - 1, 3, 3, 0xff00e0ffu);
        }
    }
    ui_frame(x, y, w, h, 0xff808080u);
}

BOOL map_pick(int x, int y, int w, int h, int mx, int my, V3 *world)
{
    if (mx < x || my < y || mx >= x + w || my >= y + h)
        return FALSE;
    float total = MAP_SIZE * CELL_METERS;
    float wx = (float)(mx - x) / w * total, wy = (float)(y + h - my) / h * total;
    float z = 0;
    terrain_sample(wx, wy, &z);
    *world = v3(wx, wy, z);
    return TRUE;
}

/* ---------- objects ---------- */

void objects_reindex(void)
{
    index_dirty = TRUE;
}

static void index_build(void)
{
    if (!bucket_head)
        bucket_head = malloc(65536 * sizeof(int));
    if (ed.cap_obj > bucket_cap) {
        free(bucket_next);
        bucket_next = malloc((size_t)ed.cap_obj * sizeof(int));
        bucket_cap = bucket_next ? ed.cap_obj : 0;
    }
    if (!bucket_head)
        return;
    memset(bucket_head, 0xff, 65536 * sizeof(int));     /* a new world has no objects at all */
    if (ed.nobj > bucket_cap)
        return;
    for (int i = ed.nobj - 1; i >= 0; --i) {
        const Obj *o = &ed.obj[i];
        bucket_next[i] = bucket_head[o->block];
        bucket_head[o->block] = i;
    }
    index_dirty = FALSE;
}

int objects_in_block(int bx, int by, int **list)
{
    static int scratch[4096];
    if (index_dirty)
        index_build();
    int n = 0;
    if (bx < 0 || by < 0 || bx > 255 || by > 255 || !bucket_head)
        return 0;
    for (int i = bucket_head[(bx << 8) | by]; i >= 0 && n < 4096; i = bucket_next[i])
        if (obj_live(&ed.obj[i]))
            scratch[n++] = i;
    if (list)
        *list = scratch;
    return n;
}

BOOL obj_live(const Obj *o)
{
    return !(o->flags & OF_DELETED);
}

static BOOL source_shown(const Obj *o)
{
    switch (o->source) {
    case SRC_BUILDING: return g.buildings;
    case SRC_MARK: return g.markers;
    case SRC_ENC: return g.encounters;
    default: return g.objects;
    }
}

BOOL obj_pickable(const Obj *o)
{
    return obj_live(o) && !(o->flags & OF_HIDDEN) && ed.layer_visible[o->layer & 15] && source_shown(o);
}

#define GL_ALPHA_TEST_ 0x0BC0

static void mesh_vertices(const Mesh *m, int first, int count, BOOL colors, BOOL coords)
{
    glBegin(GL_TRIANGLES);
    for (int i = first; i < first + count; ++i) {
        if (colors)
            glColor3ub(m->col[i * 3], m->col[i * 3 + 1], m->col[i * 3 + 2]);
        if (coords)
            glTexCoord2fv(m->uv + i * 2);
        glNormal3fv(m->nrm + i * 3);
        glVertex3fv(m->pos + i * 3);
    }
    glEnd();
}

/* The shape alone, in whatever color is set: for outlines and the overdraw view. */
static unsigned mesh_plain(Mesh *m)
{
    if (!m->list_plain) {
        m->list_plain = glGenLists(1);
        glNewList(m->list_plain, GL_COMPILE);
        mesh_vertices(m, 0, m->nvert, FALSE, FALSE);
        glEndList();
    }
    return m->list_plain;
}

static unsigned mesh_flat(Mesh *m)
{
    if (!m->list_flat) {
        m->list_flat = glGenLists(1);
        glNewList(m->list_flat, GL_COMPILE);
        mesh_vertices(m, 0, m->nvert, TRUE, FALSE);
        glEndList();
    }
    return m->list_flat;
}

/* With the game's textures; cut-outs (leaves, hair) are left out where the texture is see-through. */
static unsigned mesh_textured(Mesh *m)
{
    if (!m->list) {
        unsigned tex[96];
        /* the textures are made before the list: making one inside would record it into the list */
        for (int k = 0; k < m->nbatch && k < 96; ++k)
            tex[k] = model_texture(m->batch[k].tex, m->batch[k].pal, m->batch[k].clip);
        m->list = glGenLists(1);
        glNewList(m->list, GL_COMPILE);
        for (int k = 0; k < m->nbatch && k < 96; ++k) {
            const Batch *b = &m->batch[k];
            if (tex[k]) {
                glEnable(GL_TEXTURE_2D);
                glBindTexture(GL_TEXTURE_2D, tex[k]);
                glColor3f(1, 1, 1);
            } else {
                glDisable(GL_TEXTURE_2D);
                glColor3ub(b->rgb[0], b->rgb[1], b->rgb[2]);
            }
            if (tex[k] && b->clip) {
                glEnable(GL_ALPHA_TEST_);
                glAlphaFunc(GL_GREATER, 0.35f);
            } else {
                glDisable(GL_ALPHA_TEST_);
            }
            mesh_vertices(m, b->first, b->count, FALSE, tex[k] != 0);
        }
        glDisable(GL_ALPHA_TEST_);
        glDisable(GL_TEXTURE_2D);
        glEndList();
    }
    return m->list;
}

static unsigned mesh_list(Mesh *m)
{
    if (g.shading == SH_OVERDRAW)
        return mesh_plain(m);
    if (g.shading == SH_FLAT || !g.model_textures)
        return mesh_flat(m);
    return mesh_textured(m);
}

static void obj_matrix(const Obj *o, V3 at, float *m)
{
    Q4 q = o->rot;
    float s = o->scale > 0.01f ? o->scale : 1.0f;
    float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z, xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z,
          wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    m[0] = s * (1 - 2 * (yy + zz)); m[1] = s * 2 * (xy + wz); m[2] = s * 2 * (xz - wy); m[3] = 0;
    m[4] = s * 2 * (xy - wz); m[5] = s * (1 - 2 * (xx + zz)); m[6] = s * 2 * (yz + wx); m[7] = 0;
    m[8] = s * 2 * (xz + wy); m[9] = s * 2 * (yz - wx); m[10] = s * (1 - 2 * (xx + yy)); m[11] = 0;
    m[12] = at.x; m[13] = at.y; m[14] = at.z; m[15] = 1;
}

BOOL view_mesh_bounds(const Obj *o, V3 *lo, V3 *hi)
{
    Mesh *m = o->model ? mesh_get(o->model) : NULL;
    if (!m)
        return FALSE;
    *lo = m->bmin;
    *hi = m->bmax;
    return TRUE;
}

static float obj_radius(const Obj *o)
{
    if (o->source == SRC_ENC)
        return 16.0f;
    if (o->source == SRC_MARK)
        return fmaxf(o->scale, 1.5f);
    V3 lo, hi;
    if (view_mesh_bounds(o, &lo, &hi))
        return fmaxf(vlen(vsub(hi, lo)) * 0.5f * (o->scale > 0.01f ? o->scale : 1.0f), 0.8f);
    return 1.6f;
}

static void box_lines(V3 lo, V3 hi)
{
    glBegin(GL_LINES);
    for (int i = 0; i < 4; ++i) {
        float x0 = (i & 1) ? hi.x : lo.x, y0 = (i & 2) ? hi.y : lo.y;
        glVertex3f(x0, y0, lo.z); glVertex3f(x0, y0, hi.z);
    }
    for (int k = 0; k < 2; ++k) {
        float z = k ? hi.z : lo.z;
        glVertex3f(lo.x, lo.y, z); glVertex3f(hi.x, lo.y, z);
        glVertex3f(hi.x, lo.y, z); glVertex3f(hi.x, hi.y, z);
        glVertex3f(hi.x, hi.y, z); glVertex3f(lo.x, hi.y, z);
        glVertex3f(lo.x, hi.y, z); glVertex3f(lo.x, lo.y, z);
    }
    glEnd();
}

static void circle_lines(V3 c, float r, int axis, int n)
{
    glBegin(GL_LINE_LOOP);
    for (int i = 0; i < n; ++i) {
        float a = 6.2831853f * i / n, ca = cosf(a) * r, sa = sinf(a) * r;
        if (axis == 2)
            glVertex3f(c.x + ca, c.y + sa, c.z);
        else if (axis == 1)
            glVertex3f(c.x + ca, c.y, c.z + sa);
        else
            glVertex3f(c.x, c.y + ca, c.z + sa);
    }
    glEnd();
}

static const float marker_color[MK_COUNT][3] = {
    {0.8f, 0.8f, 0.8f}, {1.0f, 0.95f, 0.4f}, {0.4f, 0.9f, 0.5f}, {1.0f, 0.45f, 0.35f}, {0.9f, 0.5f, 1.0f},
    {0.4f, 0.8f, 1.0f}, {0.4f, 1.0f, 0.9f}, {1.0f, 0.8f, 0.3f}, {1.0f, 0.65f, 0.2f}, {0.7f, 0.7f, 1.0f},
    {0.9f, 0.6f, 0.9f}, {1.0f, 0.2f, 0.2f}, {0.5f, 0.6f, 1.0f}, {0.6f, 0.9f, 0.4f}, {0.7f, 0.5f, 0.3f}};

const char *const marker_names[MK_COUNT] = {"", "Comment pin", "Patrol point", "Spawn point", "Trigger volume", "Audio volume",
                                            "Checkpoint", "Loot spawner", "Quest marker", "Cover point", "Camera rail point",
                                            "Cutscene marker", "Kill volume", "Gravity volume", "Streaming volume",
                                            "Obstacle"};

static void draw_marker(const Obj *o, V3 at)
{
    int k = o->weenie > 0 && o->weenie < MK_COUNT ? (int)o->weenie : 1;
    const float *c = marker_color[k];
    glColor3f(c[0], c[1], c[2]);
    float r = o->scale > 0.5f ? o->scale : 2.0f;
    BOOL volume = k == MK_TRIGGER || k == MK_AUDIO || k == MK_KILL || k == MK_GRAVITY || k == MK_STREAM || k == MK_OBSTACLE ||
                  k == MK_SPAWN;
    if (volume) {
        circle_lines(at, r, 2, 40);
        circle_lines(at, r, 1, 40);
        circle_lines(at, r, 0, 40);
    }
    float s = volume ? 1.2f : 1.8f;
    glBegin(GL_LINES);
    glVertex3f(at.x - s, at.y, at.z); glVertex3f(at.x + s, at.y, at.z);
    glVertex3f(at.x, at.y - s, at.z); glVertex3f(at.x, at.y + s, at.z);
    glVertex3f(at.x, at.y, at.z - s); glVertex3f(at.x, at.y, at.z + s * 2.5f);
    glEnd();
    glBegin(GL_LINE_LOOP);
    glVertex3f(at.x + s, at.y, at.z + s * 2.5f); glVertex3f(at.x, at.y + s, at.z + s * 2.5f);
    glVertex3f(at.x - s, at.y, at.z + s * 2.5f); glVertex3f(at.x, at.y - s, at.z + s * 2.5f);
    glEnd();
}

static void draw_plain_marker(V3 at, const float *c)
{
    glColor3f(c[0], c[1], c[2]);
    glBegin(GL_LINES);
    glVertex3f(at.x - 1.4f, at.y, at.z + 1.4f); glVertex3f(at.x + 1.4f, at.y, at.z + 1.4f);
    glVertex3f(at.x, at.y - 1.4f, at.z + 1.4f); glVertex3f(at.x, at.y + 1.4f, at.z + 1.4f);
    glVertex3f(at.x, at.y, at.z); glVertex3f(at.x, at.y, at.z + 2.8f);
    glEnd();
}

/* A ray against the triangles of an object's mesh, in the mesh's own space. */
BOOL view_object_hit(const Obj *o, V3 origin, V3 dir, float *t_out)
{
    V3 center = obj_world(o);
    Mesh *m = o->model ? mesh_get(o->model) : NULL;
    float s = o->scale > 0.01f ? o->scale : 1.0f;
    if (!m) {
        V3 d = vsub(center, origin);
        float along = vdot(d, dir);
        V3 closest = vadd(origin, vmul(dir, along));
        float r = o->source == SRC_ENC ? 12.0f : fmaxf(o->source == SRC_MARK ? o->scale : 1.8f, 1.6f);
        if (o->source == SRC_MARK && o->weenie != MK_NOTE && o->weenie != MK_PATROL && o->weenie != MK_CHECKPOINT &&
            o->weenie != MK_QUEST && o->weenie != MK_COVER && o->weenie != MK_CAMERA && o->weenie != MK_CUTSCENE &&
            o->weenie != MK_LOOT)
            r = 3.0f;
        if (along > 0 && vlen(vsub(closest, center)) <= r) {
            *t_out = along;
            return TRUE;
        }
        return FALSE;
    }
    Q4 inv = qconj(o->rot);
    V3 lo = qrot(inv, vsub(origin, center)), ld = qrot(inv, dir);
    lo = vmul(lo, 1.0f / s);
    /* the bounding box first */
    float t0 = 0, t1 = 1e9f;
    const float *bo = &lo.x, *bd = &ld.x, *bmin = &m->bmin.x, *bmax = &m->bmax.x;
    for (int a = 0; a < 3; ++a) {
        if (fabsf(bd[a]) < 1e-8f) {
            if (bo[a] < bmin[a] || bo[a] > bmax[a])
                return FALSE;
        } else {
            float ta = (bmin[a] - bo[a]) / bd[a], tb = (bmax[a] - bo[a]) / bd[a];
            if (ta > tb) {
                float x = ta; ta = tb; tb = x;
            }
            t0 = fmaxf(t0, ta);
            t1 = fminf(t1, tb);
            if (t0 > t1)
                return FALSE;
        }
    }
    float best = 1e30f;
    for (int i = 0; i + 2 < m->nvert; i += 3) {
        V3 a, b, c;
        memcpy(&a, m->pos + i * 3, 12);
        memcpy(&b, m->pos + i * 3 + 3, 12);
        memcpy(&c, m->pos + i * 3 + 6, 12);
        V3 e1 = vsub(b, a), e2 = vsub(c, a), pv = vcross(ld, e2);
        float det = vdot(e1, pv);
        if (fabsf(det) < 1e-9f)
            continue;
        float inv_det = 1.0f / det;
        V3 tv = vsub(lo, a);
        float u = vdot(tv, pv) * inv_det;
        if (u < 0 || u > 1)
            continue;
        V3 qv = vcross(tv, e1);
        float v = vdot(ld, qv) * inv_det;
        if (v < 0 || u + v > 1)
            continue;
        float t = vdot(e2, qv) * inv_det;
        if (t > 0 && t < best)
            best = t;
    }
    if (best >= 1e30f) {
        /* thin or single-sided models: accept a hit on the box when the ray passes close to the middle */
        return FALSE;
    }
    *t_out = best * s;
    return TRUE;
}

int view_pick(const Pane *p, int mx, int my)
{
    V3 origin, dir;
    if (!view_ray(p, mx, my, &origin, &dir))
        return -1;
    int best = -1;
    float best_t = 1e30f;
    BOOL ortho = p->cam.kind != 0;
    for (int i = 0; i < ed.nobj; ++i) {
        const Obj *o = &ed.obj[i];
        if (!obj_pickable(o))
            continue;
        V3 center = obj_world(o), d = vsub(center, origin);
        float along = vdot(d, dir);
        if (!ortho && along < -50.0f)
            continue;
        V3 closest = vadd(origin, vmul(dir, along));
        float off = vlen(vsub(closest, center));
        if (off > 140.0f)
            continue;
        float r = obj_radius(o) * 1.2f + 1.0f;
        if (off > r + 4.0f)
            continue;
        float t;
        if (view_object_hit(o, origin, dir, &t) && t < best_t) {
            best_t = t;
            best = i;
        }
    }
    return best;
}

BOOL view_ground(V3 origin, V3 dir, V3 *hit)
{
    float t = 0, step = 6.0f, z;
    BOOL was_above = FALSE;
    float last_t = 0;
    for (int n = 0; n < 6000 && t < 60000.0f; ++n) {
        V3 p = vadd(origin, vmul(dir, t));
        if (p.x < 0 || p.y < 0 || p.x >= MAP_SIZE * CELL_METERS || p.y >= MAP_SIZE * CELL_METERS) {
            if (was_above && (p.x < -2000 || p.y < -2000 || p.x > 51000 || p.y > 51000))
                break;
            last_t = t;
            t += step;
            continue;
        }
        if (terrain_sample(p.x, p.y, &z)) {
            BOOL above = p.z > z;
            if (was_above && !above) {
                float lo = last_t, hi = t;
                for (int k = 0; k < 24; ++k) {
                    float mid = (lo + hi) * 0.5f;
                    V3 q = vadd(origin, vmul(dir, mid));
                    float zz;
                    if (terrain_sample(q.x, q.y, &zz) && q.z > zz)
                        lo = mid;
                    else
                        hi = mid;
                }
                V3 q = vadd(origin, vmul(dir, (lo + hi) * 0.5f));
                terrain_sample(q.x, q.y, &z);
                *hit = v3(q.x, q.y, z);
                return TRUE;
            }
            was_above = above;
        }
        last_t = t;
        step = fminf(48.0f, 5.0f + t * 0.004f);
        t += step;
    }
    return FALSE;
}

/* ---------- drawing a pane ---------- */

static void set_color(float r, float gg, float b, float a) { glColor4f(r, gg, b, a); }

static void draw_sky(const Sky *s, BOOL ortho)
{
    float zen[3], hor[3];
    float day = clampf(s->sun * (0.35f + 0.65f * sinf(RAD(clampf(s->pitch, 0, 90)))), 0, 1);
    for (int i = 0; i < 3; ++i) {
        hor[i] = s->fog_rgb[i];
        float blue[3] = {0.22f, 0.42f, 0.82f};
        zen[i] = lerpf(s->fog_rgb[i] * 0.5f, blue[i] * (0.3f + 0.7f * day), 0.65f);
    }
    if (ortho) {
        for (int i = 0; i < 3; ++i)
            zen[i] = hor[i] = 0.12f + 0.04f * i;
    }
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_LIGHTING);
    glDisable(GL_FOG);
    glMatrixMode(GL_PROJECTION); glPushMatrix(); glLoadIdentity();
    glMatrixMode(GL_MODELVIEW); glPushMatrix(); glLoadIdentity();
    glBegin(GL_QUADS);
    glColor3fv(hor); glVertex2f(-1, -1); glVertex2f(1, -1);
    glColor3fv(zen); glVertex2f(1, 1); glVertex2f(-1, 1);
    glEnd();
    glMatrixMode(GL_PROJECTION); glPopMatrix();
    glMatrixMode(GL_MODELVIEW); glPopMatrix();
}

static void setup_lighting(const Sky *s, BOOL lit)
{
    if (!lit) {
        glDisable(GL_LIGHTING);
        return;
    }
    float h = RAD(s->heading), p = RAD(s->pitch);
    float dir[4] = {sinf(h) * cosf(p), cosf(h) * cosf(p), sinf(p), 0.0f};
    if (dir[2] < 0.2f)
        dir[2] = 0.2f;
    float k = g.exposure;
    float diffuse[4] = {s->sun_rgb[0] * s->sun * k * 1.05f, s->sun_rgb[1] * s->sun * k * 1.05f, s->sun_rgb[2] * s->sun * k * 1.05f, 1};
    float ambient[4] = {fmaxf(s->amb_rgb[0] * s->ambient * k, 0.28f), fmaxf(s->amb_rgb[1] * s->ambient * k, 0.28f),
                        fmaxf(s->amb_rgb[2] * s->ambient * k, 0.30f), 1};
    glEnable(GL_LIGHTING);
    glEnable(GL_LIGHT0);
    glLightfv(GL_LIGHT0, GL_POSITION, dir);
    glLightfv(GL_LIGHT0, GL_DIFFUSE, diffuse);
    glLightfv(GL_LIGHT0, GL_AMBIENT, ambient);
    float zero[4] = {0, 0, 0, 1};
    glLightfv(GL_LIGHT0, GL_SPECULAR, zero);
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT, zero);
    glLightModeli(GL_LIGHT_MODEL_TWO_SIDE, 1);
    glEnable(GL_COLOR_MATERIAL);
    glColorMaterial(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE);
    glEnable(GL_NORMALIZE);
}

static BOOL block_in_view(const Frame *f, int bx, int by, float limit)
{
    float cx = (bx + 0.5f) * BLOCK_METERS, cy = (by + 0.5f) * BLOCK_METERS;
    if (f->ortho) {
        V3 d = v3(cx - f->eye.x, cy - f->eye.y, 0);
        if (f->fwd.z != 0)
            d = v3(cx - f->eye.x, cy - f->eye.y, 0);
        float x = vdot(d, f->right), y = vdot(d, f->up);
        float hw = f->half_h * f->aspect + 160.0f, hh = f->half_h + 160.0f;
        if (f->fwd.z == 0)
            return fabsf(x) < hw + 200 && TRUE;
        return fabsf(x) < hw && fabsf(y) < hh;
    }
    V3 d = vsub(v3(cx, cy, f->eye.z > 0 ? fminf(f->eye.z, 300.0f) * 0.2f : 0), f->eye);
    float dist = vlen(d);
    if (dist > limit)
        return FALSE;
    if (dist < BLOCK_METERS * 1.6f)
        return TRUE;
    float along = vdot(d, f->fwd);
    float cone = 1.0f / f->tan_half;
    (void)cone;
    return along > -BLOCK_METERS * 1.2f && along > dist * -0.3f && (vdot(vnorm(d), f->fwd) > 0.15f - 0.12f * (f->tan_half * f->aspect));
}

static void draw_terrain(const Pane *p, const Frame *f)
{
    stat_blocks = 0;
    stat_triangles = 0;
    int builds_full = 36, builds_far = 160;
    float limit = g.draw_dist;
    int cbx = (int)floorf(f->eye.x / BLOCK_METERS), cby = (int)floorf(f->eye.y / BLOCK_METERS);
    int x0, x1, y0, y1;
    if (f->ortho) {
        float cx = p->cam.pos.x, cy = p->cam.pos.y;
        float hw = f->half_h * f->aspect, hh = f->half_h;
        if (p->cam.kind == 1) {
            x0 = (int)floorf((cx - hw) / BLOCK_METERS) - 1; x1 = (int)floorf((cx + hw) / BLOCK_METERS) + 1;
            y0 = (int)floorf((cy - hh) / BLOCK_METERS) - 1; y1 = (int)floorf((cy + hh) / BLOCK_METERS) + 1;
        } else if (p->cam.kind == 2) {
            x0 = (int)floorf((cx - hw) / BLOCK_METERS) - 1; x1 = (int)floorf((cx + hw) / BLOCK_METERS) + 1;
            y0 = (int)floorf((cy - 1500.0f) / BLOCK_METERS); y1 = (int)floorf((cy + 1500.0f) / BLOCK_METERS);
        } else {
            y0 = (int)floorf((cy - hw) / BLOCK_METERS) - 1; y1 = (int)floorf((cy + hw) / BLOCK_METERS) + 1;
            x0 = (int)floorf((cx - 1500.0f) / BLOCK_METERS); x1 = (int)floorf((cx + 1500.0f) / BLOCK_METERS);
        }
    } else {
        int r = (int)ceilf(limit / BLOCK_METERS) + 1;
        x0 = cbx - r; x1 = cbx + r; y0 = cby - r; y1 = cby + r;
        /* looking down from high up: the land under the view, not a square around the eye */
    }
    x0 = max(x0, 0); y0 = max(y0, 0); x1 = min(x1, 255); y1 = min(y1, 255);
    if ((x1 - x0 + 1) * (y1 - y0 + 1) > 9000) {
        /* too many to draw as geometry: a thin ring of detail, the rest from the map */
        int cx = (x0 + x1) / 2, cy = (y0 + y1) / 2;
        x0 = max(cx - 45, 0); x1 = min(cx + 45, 255); y0 = max(cy - 45, 0); y1 = min(cy + 45, 255);
    }
    for (int bx = x0; bx <= x1; ++bx) {
        for (int by = y0; by <= y1; ++by) {
            Block *b = block_find(bx, by);
            if (!b || !block_in_view(f, bx, by, limit))
                continue;
            if (b->stale || b->built != epoch) {
                block_forget(b);
                b->stale = FALSE;
                b->built = epoch;
            }
            float cx = (bx + 0.5f) * BLOCK_METERS, cy = (by + 0.5f) * BLOCK_METERS;
            float dist = hypotf(cx - f->eye.x, cy - f->eye.y);
            BOOL full = f->ortho ? f->half_h < 2600.0f : dist < fmaxf(g.detail_dist, BLOCK_METERS * 2.0f);
            if (full) {
                if (!b->list && builds_full > 0) {
                    block_build(b, TRUE);
                    --builds_full;
                }
            } else if (!b->list_far && builds_far > 0) {
                block_build(b, FALSE);
                --builds_far;
            }
            unsigned list = full && b->list ? b->list : b->list_far ? b->list_far : b->list;
            if (!list)
                continue;
            glCallList(list);
            ++stat_blocks;
            stat_triangles += (list == b->list) ? 128.0f : 32.0f;
        }
    }
}

static void obj_matrix(const Obj *o, V3 at, float *m);
static unsigned mesh_list(Mesh *m);

/* The trees, rocks and plants the game would grow, as the generator in scenery.c places them. */
static void draw_scenery(const Pane *p, const Frame *f)
{
    stat_scenery = 0;
    if (!g.scenery || g.scenery_dist < 30.0f)
        return;
    float limit = fminf(g.scenery_dist, g.draw_dist);
    V3 at = f->ortho ? v3(p->cam.pos.x, p->cam.pos.y, 0) : f->eye;
    if (f->ortho)
        limit = fminf(fmaxf(f->half_h * f->aspect * 1.3f, 120.0f), 900.0f);
    int r = (int)ceilf(limit / BLOCK_METERS) + 1;
    int cbx = (int)floorf(at.x / BLOCK_METERS), cby = (int)floorf(at.y / BLOCK_METERS);
    int builds = 10, drawn = 0;
    float limit2 = limit * limit;
    for (int bx = max(cbx - r, 0); bx <= min(cbx + r, 255); ++bx) {
        for (int by = max(cby - r, 0); by <= min(cby + r, 255); ++by) {
            Block *b = block_find(bx, by);
            if (!b)
                continue;
            float mx = (bx + 0.5f) * BLOCK_METERS - at.x, my = (by + 0.5f) * BLOCK_METERS - at.y;
            if (mx * mx + my * my > (limit + 140.0f) * (limit + 140.0f))
                continue;
            if (!b->scenery && builds-- <= 0)
                continue;
            int n;
            const void *list = scenery_get(b, &n);
            for (int i = 0; i < n && drawn < 90000; ++i) {
                uint32_t model;
                V3 local;
                float scale;
                Q4 rot;
                scenery_item(list, i, &model, &local, &scale, &rot);
                V3 world = v3(bx * BLOCK_METERS + local.x, by * BLOCK_METERS + local.y, local.z);
                float dx = world.x - at.x, dy = world.y - at.y;
                if (dx * dx + dy * dy > limit2)
                    continue;
                if (!f->ortho && vdot(vsub(world, f->eye), f->fwd) < -20.0f)
                    continue;
                Mesh *m = mesh_get(model);
                if (!m)
                    continue;
                Obj tmp = {0};
                tmp.rot = rot;
                tmp.scale = scale;
                float mat[16];
                obj_matrix(&tmp, world, mat);
                glPushMatrix();
                glMultMatrixf(mat);
                glCallList(mesh_list(m));
                glPopMatrix();
                stat_triangles += m->nvert / 3.0f;
                ++drawn;
            }
        }
    }
    stat_scenery = drawn;
}

static void draw_grid(const Pane *p, const Frame *f)
{
    if (!g.block_grid && !g.cell_grid && !g.grid)
        return;
    glDisable(GL_LIGHTING);
    glDisable(GL_TEXTURE_2D);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    float cx = f->ortho ? p->cam.pos.x : f->eye.x, cy = f->ortho ? p->cam.pos.y : f->eye.y;
    if (g.block_grid) {
        int bx = (int)floorf(cx / BLOCK_METERS), by = (int)floorf(cy / BLOCK_METERS);
        int r = f->ortho ? (int)fminf(f->half_h * f->aspect / BLOCK_METERS + 2, 30) : 4;
        set_color(1.0f, 0.82f, 0.25f, 0.55f);
        glLineWidth(1.0f);
        for (int i = bx - r; i <= bx + r + 1; ++i) {
            glBegin(GL_LINE_STRIP);
            for (int s = (by - r) * 8; s <= (by + r + 1) * 8; ++s) {
                float x = i * BLOCK_METERS, y = s * CELL_METERS, z;
                if (i >= 0 && i <= 255 && s >= 0 && s <= 2040 && terrain_sample(fminf(x, 48959.0f), fminf(y, 48959.0f), &z))
                    glVertex3f(x, y, z + 0.6f);
            }
            glEnd();
        }
        for (int j = by - r; j <= by + r + 1; ++j) {
            glBegin(GL_LINE_STRIP);
            for (int s = (bx - r) * 8; s <= (bx + r + 1) * 8; ++s) {
                float x = s * CELL_METERS, y = j * BLOCK_METERS, z;
                if (j >= 0 && j <= 255 && s >= 0 && s <= 2040 && terrain_sample(fminf(x, 48959.0f), fminf(y, 48959.0f), &z))
                    glVertex3f(x, y, z + 0.6f);
            }
            glEnd();
        }
        glLineWidth(1.0f);
    }
    if (g.cell_grid && (!f->ortho || f->half_h < 700.0f)) {
        int gx = (int)floorf(cx / CELL_METERS), gy = (int)floorf(cy / CELL_METERS);
        int r = f->ortho ? (int)(f->half_h * f->aspect / CELL_METERS) + 2 : 16;
        r = min(r, 40);
        set_color(1, 1, 1, 0.28f);
        for (int i = gx - r; i <= gx + r; ++i) {
            glBegin(GL_LINE_STRIP);
            for (int s = gy - r; s <= gy + r; ++s)
                if (i >= 0 && i <= 2040 && s >= 0 && s <= 2040)
                    glVertex3f(i * CELL_METERS, s * CELL_METERS, vert_z(i, s) + 0.45f);
            glEnd();
        }
        for (int j = gy - r; j <= gy + r; ++j) {
            glBegin(GL_LINE_STRIP);
            for (int s = gx - r; s <= gx + r; ++s)
                if (j >= 0 && j <= 2040 && s >= 0 && s <= 2040)
                    glVertex3f(s * CELL_METERS, j * CELL_METERS, vert_z(s, j) + 0.45f);
            glEnd();
        }
    }
    if (g.grid && f->ortho && p->cam.kind != 1) {
        /* a metre scale in the elevation views */
        float step = f->half_h > 400 ? 100.0f : f->half_h > 80 ? 10.0f : 2.0f;
        set_color(0.6f, 0.7f, 0.9f, 0.3f);
        glBegin(GL_LINES);
        float z0 = floorf((p->cam.pos.z - f->half_h) / step) * step;
        for (float z = z0; z < p->cam.pos.z + f->half_h; z += step) {
            if (p->cam.kind == 2) {
                glVertex3f(p->cam.pos.x - f->half_h * f->aspect, p->cam.pos.y, z);
                glVertex3f(p->cam.pos.x + f->half_h * f->aspect, p->cam.pos.y, z);
            } else {
                glVertex3f(p->cam.pos.x, p->cam.pos.y - f->half_h * f->aspect, z);
                glVertex3f(p->cam.pos.x, p->cam.pos.y + f->half_h * f->aspect, z);
            }
        }
        glEnd();
    }
}

void view_draw_mesh_thumb(uint32_t model, int x, int y, int w, int h, float spin)
{
    Mesh *m = mesh_get(model);
    if (!m || w < 4 || h < 4)
        return;
    glViewport(x, win_h - y - h, w, h);
    glEnable(GL_SCISSOR_TEST);
    glScissor(x, win_h - y - h, w, h);
    glClear(GL_DEPTH_BUFFER_BIT);
    V3 mid = vmul(vadd(m->bmin, m->bmax), 0.5f), ext = vsub(m->bmax, m->bmin);
    float radius = fmaxf(vlen(ext) * 0.5f, 0.2f);
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    float a = (float)w / h;
    glOrtho(-radius * a * 1.05, radius * a * 1.05, -radius * 1.05, radius * 1.05, -radius * 4, radius * 4);
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();
    glRotatef(-62.0f, 1, 0, 0);
    glRotatef(spin, 0, 0, 1);
    glTranslatef(-mid.x, -mid.y, -mid.z);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_LIGHTING);
    glEnable(GL_LIGHT0);
    float pos[4] = {0.3f, -0.5f, 0.9f, 0}, dif[4] = {0.95f, 0.95f, 0.9f, 1}, amb[4] = {0.35f, 0.35f, 0.4f, 1};
    glLightfv(GL_LIGHT0, GL_POSITION, pos);
    glLightfv(GL_LIGHT0, GL_DIFFUSE, dif);
    glLightfv(GL_LIGHT0, GL_AMBIENT, amb);
    glLightModeli(GL_LIGHT_MODEL_TWO_SIDE, 1);
    glEnable(GL_COLOR_MATERIAL);
    glColorMaterial(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE);
    glEnable(GL_NORMALIZE);
    glCallList(mesh_list(m));
    glDisable(GL_LIGHTING);
    glDisable(GL_DEPTH_TEST);
    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, win_w, win_h);
}

void view_build_meshes_for(int index)
{
    if (index >= 0 && index < ed.nobj && ed.obj[index].model)
        mesh_get(ed.obj[index].model);
}

static void draw_objects(const Pane *p, const Frame *f, const Sky *sky)
{
    if (index_dirty)
        index_build();
    if (!bucket_head)
        return;
    float limit = g.objects_far ? g.draw_dist : fminf(g.draw_dist, 1500.0f);
    if (f->ortho)
        limit = fmaxf(f->half_h * f->aspect * 1.5f, 400.0f);
    int cbx = (int)floorf((f->ortho ? p->cam.pos.x : f->eye.x) / BLOCK_METERS);
    int cby = (int)floorf((f->ortho ? p->cam.pos.y : f->eye.y) / BLOCK_METERS);
    int r = (int)ceilf(limit / BLOCK_METERS) + 1;
    r = min(r, 40);
    stat_objects = 0;
    BOOL lit = g.shading == SH_LIT || g.shading == SH_FLAT || g.shading == SH_WIRE;
    float time_s = (float)GetTickCount() * 0.001f;
    (void)time_s;
    (void)sky;
    for (int bx = max(cbx - r, 0); bx <= min(cbx + r, 255); ++bx) {
        for (int by = max(cby - r, 0); by <= min(cby + r, 255); ++by) {
            for (int i = bucket_head[(bx << 8) | by]; i >= 0; i = bucket_next[i]) {
                const Obj *o = &ed.obj[i];
                if (!obj_pickable(o) || o->source == SRC_ENC)
                    continue;
                V3 at = obj_world(o);
                float dist = vlen(vsub(at, f->ortho ? v3(p->cam.pos.x, p->cam.pos.y, at.z) : f->eye));
                if (dist > limit)
                    continue;
                if (!f->ortho) {
                    float along = vdot(vsub(at, f->eye), f->fwd);
                    if (along < -40.0f)
                        continue;
                }
                ++stat_objects;
                BOOL selected = (o->flags & OF_SELECTED) != 0;
                if (o->source == SRC_MARK) {
                    glDisable(GL_LIGHTING);
                    draw_marker(o, at);
                    if (lit)
                        glEnable(GL_LIGHTING);
                } else {
                    Mesh *m = o->model ? mesh_get(o->model) : NULL;
                    if (m && g.shading != SH_OVERDRAW) {
                        float mat[16];
                        obj_matrix(o, at, mat);
                        glPushMatrix();
                        glMultMatrixf(mat);
                        if (selected) {
                            glDisable(GL_LIGHTING);
                            glColor3f(1, 0.9f, 0.2f);
                            glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
                            glEnable(GL_POLYGON_OFFSET_LINE);
                            glPolygonOffset(-1.0f, -1.0f);
                            glCallList(mesh_plain(m));
                            glDisable(GL_POLYGON_OFFSET_LINE);
                            glPolygonMode(GL_FRONT_AND_BACK, g.shading == SH_WIRE ? GL_LINE : GL_FILL);
                            if (lit)
                                glEnable(GL_LIGHTING);
                        }
                        glCallList(mesh_list(m));
                        glPopMatrix();
                        stat_triangles += m->nvert / 3.0f;
                    } else if (m) {
                        float mat[16];
                        obj_matrix(o, at, mat);
                        glPushMatrix();
                        glMultMatrixf(mat);
                        glColor4f(0.1f, 0.06f, 0.03f, 1);
                        glCallList(mesh_list(m));
                        glPopMatrix();
                    } else {
                        glDisable(GL_LIGHTING);
                        float c[3] = {((ed.layer_color[o->layer & 15] >> 16) & 255) / 255.0f,
                                      ((ed.layer_color[o->layer & 15] >> 8) & 255) / 255.0f,
                                      (ed.layer_color[o->layer & 15] & 255) / 255.0f};
                        draw_plain_marker(at, c);
                        if (lit)
                            glEnable(GL_LIGHTING);
                    }
                }
            }
        }
    }
    /* outlines of the selected, and of the object under the mouse */
    glDisable(GL_LIGHTING);
    glDisable(GL_TEXTURE_2D);
    for (int s = 0; s < nsel; ++s) {
        const Obj *o = &ed.obj[sel[s]];
        if (!obj_live(o))
            continue;
        V3 lo, hi;
        float m4[16];
        obj_matrix(o, obj_world(o), m4);
        if (!view_mesh_bounds(o, &lo, &hi)) {
            lo = v3(-1.2f, -1.2f, 0);
            hi = v3(1.2f, 1.2f, 2.8f);
        }
        glPushMatrix();
        glMultMatrixf(m4);
        glColor3f(1.0f, 0.85f, 0.15f);
        box_lines(lo, hi);
        glPopMatrix();
    }
    if (hover_obj >= 0 && hover_obj < ed.nobj && !(ed.obj[hover_obj].flags & OF_SELECTED)) {
        const Obj *o = &ed.obj[hover_obj];
        V3 lo, hi;
        float m4[16];
        obj_matrix(o, obj_world(o), m4);
        if (!view_mesh_bounds(o, &lo, &hi)) {
            lo = v3(-1.2f, -1.2f, 0);
            hi = v3(1.2f, 1.2f, 2.8f);
        }
        glPushMatrix();
        glMultMatrixf(m4);
        glColor3f(0.95f, 0.95f, 1.0f);
        box_lines(lo, hi);
        glPopMatrix();
    }
    if (g.bounds || g.hulls) {
        glColor4f(0.5f, 0.9f, 1.0f, 0.6f);
        for (int bx = max(cbx - 3, 0); bx <= min(cbx + 3, 255); ++bx) {
            for (int by = max(cby - 3, 0); by <= min(cby + 3, 255); ++by) {
                for (int i = bucket_head[(bx << 8) | by]; i >= 0; i = bucket_next[i]) {
                    const Obj *o = &ed.obj[i];
                    V3 lo, hi;
                    if (!obj_pickable(o) || o->source == SRC_MARK || o->source == SRC_ENC || !view_mesh_bounds(o, &lo, &hi))
                        continue;
                    float m4[16];
                    obj_matrix(o, obj_world(o), m4);
                    glPushMatrix();
                    glMultMatrixf(m4);
                    box_lines(lo, hi);
                    glPopMatrix();
                }
            }
        }
    }
    /* spawn cells */
    if (g.encounters && ed.layer_visible[5]) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);
        int rr = min(r, 6);
        for (int bx = max(cbx - rr, 0); bx <= min(cbx + rr, 255); ++bx) {
            for (int by = max(cby - rr, 0); by <= min(cby + rr, 255); ++by) {
                for (int i = bucket_head[(bx << 8) | by]; i >= 0; i = bucket_next[i]) {
                    const Obj *o = &ed.obj[i];
                    if (o->source != SRC_ENC || !obj_live(o) || (o->flags & OF_HIDDEN))
                        continue;
                    int cx = (int)(o->pos.x / CELL_METERS), cy = (int)(o->pos.y / CELL_METERS);
                    float x0 = bx * BLOCK_METERS + cx * CELL_METERS, y0 = by * BLOCK_METERS + cy * CELL_METERS;
                    BOOL selected = (o->flags & OF_SELECTED) != 0;
                    glColor4f(selected ? 1.0f : 0.95f, selected ? 0.9f : 0.25f, 0.2f, selected ? 0.55f : 0.30f);
                    glBegin(GL_QUADS);
                    glVertex3f(x0 + 1, y0 + 1, vert_z(bx * 8 + cx, by * 8 + cy) + 0.8f);
                    glVertex3f(x0 + CELL_METERS - 1, y0 + 1, vert_z(bx * 8 + cx + 1, by * 8 + cy) + 0.8f);
                    glVertex3f(x0 + CELL_METERS - 1, y0 + CELL_METERS - 1, vert_z(bx * 8 + cx + 1, by * 8 + cy + 1) + 0.8f);
                    glVertex3f(x0 + 1, y0 + CELL_METERS - 1, vert_z(bx * 8 + cx, by * 8 + cy + 1) + 0.8f);
                    glEnd();
                }
            }
        }
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }
}

static void draw_ruler(void)
{
    if (ruler_state == 0)
        return;
    glDisable(GL_LIGHTING);
    glDisable(GL_DEPTH_TEST);
    glColor3f(1, 0.3f, 0.9f);
    glLineWidth(2.0f);
    glBegin(GL_LINES);
    glVertex3f(ruler_a.x, ruler_a.y, ruler_a.z); glVertex3f(ruler_b.x, ruler_b.y, ruler_b.z);
    if (ruler_state >= 3) {
        glVertex3f(ruler_b.x, ruler_b.y, ruler_b.z); glVertex3f(ruler_c.x, ruler_c.y, ruler_c.z);
    }
    glEnd();
    glLineWidth(1.0f);
    glEnable(GL_DEPTH_TEST);
}

static void draw_axis_triad(const Pane *p)
{
    int size = (int)(70 * ui_scale);
    glViewport(p->x + 8, win_h - (p->y + p->h) + 8, size, size);
    glEnable(GL_SCISSOR_TEST);
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    glOrtho(-1.4, 1.4, -1.4, 1.4, -5, 5);
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    Frame f = frame_of(p);
    double m[16] = {f.right.x, f.up.x, -f.fwd.x, 0, f.right.y, f.up.y, -f.fwd.y, 0, f.right.z, f.up.z, -f.fwd.z, 0, 0, 0, 0, 1};
    glLoadMatrixd(m);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_LIGHTING);
    glLineWidth(2.0f);
    glBegin(GL_LINES);
    glColor3f(1, 0.25f, 0.25f); glVertex3f(0, 0, 0); glVertex3f(1, 0, 0);
    glColor3f(0.3f, 1, 0.3f); glVertex3f(0, 0, 0); glVertex3f(0, 1, 0);
    glColor3f(0.35f, 0.5f, 1); glVertex3f(0, 0, 0); glVertex3f(0, 0, 1);
    glEnd();
    glLineWidth(1.0f);
    glMatrixMode(GL_MODELVIEW); glPopMatrix();
    glMatrixMode(GL_PROJECTION); glPopMatrix();
    glViewport(0, 0, win_w, win_h);
}

void view_render(const Pane *p)
{
    LARGE_INTEGER t0, t1, freq;
    QueryPerformanceCounter(&t0);
    QueryPerformanceFrequency(&freq);
    stat_lists_built = 0;
    if (p->w < 8 || p->h < 8)
        return;
    int gl_y = win_h - p->y - p->h;
    glViewport(p->x, gl_y, p->w, p->h);
    glEnable(GL_SCISSOR_TEST);
    glScissor(p->x, gl_y, p->w, p->h);
    Frame f = frame_of(p);
    Sky sky;
    sky_at(g.tod, g.weather, &sky);
    glClear(GL_DEPTH_BUFFER_BIT);
    glDisable(GL_BLEND);
    glDisable(GL_TEXTURE_2D);
    if (g.sky)
        draw_sky(&sky, f.ortho);
    else {
        glClearColor(0.1f, 0.1f, 0.12f, 1);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    double proj[16], modl[16];
    view_pane_matrices(p, proj, modl);
    glMatrixMode(GL_PROJECTION);
    glLoadMatrixd(proj);
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixd(modl);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_CULL_FACE);
    glShadeModel(GL_SMOOTH);
    BOOL lit = g.shading == SH_LIT || g.shading == SH_FLAT || g.shading == SH_WIRE;
    setup_lighting(&sky, lit);
    glPolygonMode(GL_FRONT_AND_BACK, g.shading == SH_WIRE ? GL_LINE : GL_FILL);
    if (g.fog && !f.ortho && (g.shading == SH_LIT || g.shading == SH_UNLIT || g.shading == SH_FLAT)) {
        float fc[4] = {sky.fog_rgb[0], sky.fog_rgb[1], sky.fog_rgb[2], 1};
        glEnable(GL_FOG);
        glFogi(GL_FOG_MODE, GL_LINEAR);
        glFogfv(GL_FOG_COLOR, fc);
        glFogf(GL_FOG_START, fmaxf(sky.fog_min, 0.0f));
        glFogf(GL_FOG_END, fmaxf(sky.fog_max, 600.0f));
    } else {
        glDisable(GL_FOG);
    }
    if (g.shading == SH_OVERDRAW) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_LIGHTING);
        glColor3f(0.07f, 0.045f, 0.03f);
    }
    BOOL map_ground = f.ortho && p->cam.kind == 1 && f.half_h > 3200.0f;
    if (map_ground) {
        map_sync();
        glDisable(GL_LIGHTING);
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, map_texture);
        glColor3f(1, 1, 1);
        float total = MAP_SIZE * CELL_METERS;
        map_quad(0, 0, total, total, 0, 0, 0, 1, 1);
        glDisable(GL_TEXTURE_2D);
    } else if (g.shading == SH_OVERDRAW) {
        draw_terrain(p, &f);
    } else {
        draw_terrain(p, &f);
    }
    if (g.shading == SH_WIRE)
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL), glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    /* models have many upright faces, which the high sun barely lights: a little more ambient for them */
    static const float lift[4] = {0.22f, 0.22f, 0.22f, 1}, none[4] = {0, 0, 0, 1};
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT, lift);
    draw_scenery(p, &f);
    draw_objects(p, &f, &sky);
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT, none);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    glDisable(GL_FOG);
    glDisable(GL_LIGHTING);
    if (g.shading == SH_OVERDRAW) {
        glDisable(GL_BLEND);
        glEnable(GL_DEPTH_TEST);
    }
    draw_grid(p, &f);
    draw_ruler();
    glDisable(GL_FOG);
    glDisable(GL_LIGHTING);
    glEnable(GL_DEPTH_TEST);
    tool_draw(p);
    if (g.axes)
        draw_axis_triad(p);
    glViewport(0, 0, win_w, win_h);
    glDisable(GL_SCISSOR_TEST);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    QueryPerformanceCounter(&t1);
    stat_frame_ms = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart;
}

void view_init(void)
{
    epoch = 1;
    terrain_gl_init();
}

void view_free(void)
{
    scenery_free_all();
    ground_tex_free();
    free(map_pixels);
    free(bucket_head);
    free(bucket_next);
    map_pixels = NULL;
    bucket_head = bucket_next = NULL;
}
