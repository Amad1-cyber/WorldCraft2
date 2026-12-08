/* The editing tools: selection, the move/turn/scale gizmos, terrain brushes, painting, scattering,
   splines, markers and spawn cells, and the undo history that every one of them goes through. */
#include "app.h"
#include <GL/gl.h>
#include <time.h>

Settings g;
int *sel;
int nsel;
static int sel_cap;
uint32_t asset_current;
BOOL asset_is_weenie;
uint32_t palette[8];
BOOL palette_weenie[8];
int npalette;
V3 cursor_world;
BOOL cursor_valid;
int hover_obj = -1;

const char *const stamp_names[] = {"Hill", "Crater", "Mesa", "Ridge", "Dunes", "Volcano", "Pit"};
const int stamp_count = 7;

static unsigned rng_state = 2463534242u;
static float frand(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return (rng_state & 0xffffff) / 16777216.0f;
}

void settings_defaults(void)
{
    memset(&g, 0, sizeof(g));
    g.shading = SH_LIT;
    g.grid = g.block_grid = g.axes = TRUE;
    g.objects = g.buildings = g.markers = g.encounters = g.sky = g.fog = g.minimap = TRUE;
    g.draw_dist = 2600.0f;
    g.exposure = 1.0f;
    g.tod = 0.5f;
    g.tod_speed = 0.02f;
    g.layout = 0;
    g.radius = 60.0f;
    g.strength = 24.0f;
    g.falloff = 0.6f;
    g.flat_height = 40.0f;
    g.flat_pick = TRUE;
    g.terrace_step = 8.0f;
    g.noise_scale = 4.0f;
    g.stamp_height = 40.0f;
    g.paint_type = 1;
    g.road_value = 1;
    g.scene_slot = 0;
    g.scatter_density = 0.6f;
    g.jitter_scale = 0.15f;
    g.jitter_yaw = 180.0f;
    g.jitter_pos = 2.0f;
    g.align_normal = FALSE;
    g.snap_move = 2.0f;
    g.snap_rot = 15.0f;
    g.snap_scale = 0.1f;
    g.snap_surface = TRUE;
    g.marker_kind = MK_NOTE;
    g.marker_radius = 12.0f;
    g.spline_spacing = 4.0f;
    g.road_width = 8.0f;
    g.filter_source = -1;
    g.filter_layer = -1;
    g.dup_count = 4;
    g.dup_gap = 6.0f;
    g.autosave_minutes = 5;
    g.lock_buildings = TRUE;
    g.fog = TRUE;
    g.ground_textures = g.ground_detail = g.ground_roads = TRUE;
    g.detail_dist = 1700.0f;
    g.scenery = TRUE;
    g.model_textures = TRUE;
    g.scenery_dist = 520.0f;
    /* start at the time of day the sun is highest in the first weather group */
    if (ed.region.nweather > 0) {
        float best = -1, at = 0.5f;
        const Weather *w = &ed.region.weather[0];
        for (int i = 0; i < w->nbands; ++i) {
            float v = w->band[i].sun * sinf(RAD(clampf(w->band[i].pitch, 0, 90)));
            if (v > best) {
                best = v;
                at = w->band[i].begin + 0.02f;
            }
        }
        g.tod = at;
    }
}

float terrain_vz(int gx, int gy)
{
    gx = gx < 0 ? 0 : gx > 2040 ? 2040 : gx;
    gy = gy < 0 ? 0 : gy > 2040 ? 2040 : gy;
    int bx = min(gx / 8, 254), by = min(gy / 8, 254);
    Block *b = block_find(bx, by);
    return b ? block_vertex_z(b, gx - bx * 8, gy - by * 8) : 0.0f;
}

/* ---------- the undo history ---------- */

typedef struct { uint16_t id; uint8_t h0[VERTS], h1[VERTS]; uint16_t t0[VERTS], t1[VERTS]; } BlockDiff;
typedef struct { int index; Obj before, after; } ObjDiff;
typedef struct {
    char name[56];
    BlockDiff *block;
    int nblock;
    ObjDiff *obj;
    int nobj;
    int count_before;
    Obj *added;
    int nadded;
} Undo;

static Undo *history;
static int nhistory, cap_history, position;
static uint16_t *edited;
static int nedited, cap_edited;
static uint8_t edited_flag[65536];

BOOL obj_differs(const Obj *a, const Obj *b)
{
    return a->guid != b->guid || a->weenie != b->weenie || a->model != b->model || a->block != b->block ||
           a->cell != b->cell || a->pos.x != b->pos.x || a->pos.y != b->pos.y || a->pos.z != b->pos.z ||
           a->rot.w != b->rot.w || a->rot.x != b->rot.x || a->rot.y != b->rot.y || a->rot.z != b->rot.z ||
           a->scale != b->scale || a->source != b->source || a->layer != b->layer ||
           ((a->flags ^ b->flags) & ~OF_SELECTED) || a->parent != b->parent || a->slot != b->slot ||
           a->group != b->group || strcmp(a->name, b->name) || strcmp(a->tag, b->tag);
}

void block_touch(Block *b)
{
    b->stale = TRUE;
    map_dirty_block(b);
    if (!edited_flag[b->id]) {
        edited_flag[b->id] = 1;
        if (nedited == cap_edited) {
            cap_edited = cap_edited ? cap_edited * 2 : 256;
            edited = realloc(edited, (size_t)cap_edited * sizeof(*edited));
        }
        if (edited)
            edited[nedited++] = b->id;
    }
}

void block_touch_around(float gx, float gy, float radius)
{
    int x0 = (int)floorf((gx - radius - CELL_METERS) / BLOCK_METERS), x1 = (int)floorf((gx + radius + CELL_METERS) / BLOCK_METERS);
    int y0 = (int)floorf((gy - radius - CELL_METERS) / BLOCK_METERS), y1 = (int)floorf((gy + radius + CELL_METERS) / BLOCK_METERS);
    for (int bx = x0; bx <= x1; ++bx)
        for (int by = y0; by <= y1; ++by) {
            Block *b = block_find(bx, by);
            if (b) {
                b->stale = TRUE;
                map_dirty_block(b);
            }
        }
}

BOOL undo_pending(void)
{
    if (nedited)
        return TRUE;
    int n = min(ed.nobj, ed.nshadow);
    for (int i = 0; i < n; ++i)
        if (obj_differs(&ed.obj[i], &ed.shadow[i]))
            return TRUE;
    return ed.nobj != ed.nshadow;
}

static void undo_free(Undo *u)
{
    free(u->block);
    free(u->obj);
    free(u->added);
    memset(u, 0, sizeof(*u));
}

void undo_clear(void)
{
    for (int i = 0; i < nhistory; ++i)
        undo_free(&history[i]);
    nhistory = position = 0;
}

static void sync_shadow(void)
{
    memcpy(ed.shadow, ed.obj, (size_t)ed.nobj * sizeof(Obj));
    ed.nshadow = ed.nobj;
}

void undo_commit(const char *name)
{
    Undo rec = {0};
    snprintf(rec.name, sizeof(rec.name), "%s", name);
    rec.count_before = ed.nshadow;
    for (int k = 0; k < nedited; ++k) {
        Block *b = ed.at[edited[k]];
        edited_flag[edited[k]] = 0;
        if (!b || (!memcmp(b->height, b->sh_height, VERTS) && !memcmp(b->terrain, b->sh_terrain, sizeof(b->terrain))))
            continue;
        BlockDiff *grown = realloc(rec.block, (size_t)(rec.nblock + 1) * sizeof(BlockDiff));
        if (!grown)
            continue;
        rec.block = grown;
        BlockDiff *d = &rec.block[rec.nblock++];
        d->id = b->id;
        memcpy(d->h0, b->sh_height, VERTS);
        memcpy(d->h1, b->height, VERTS);
        memcpy(d->t0, b->sh_terrain, sizeof(d->t0));
        memcpy(d->t1, b->terrain, sizeof(d->t1));
        memcpy(b->sh_height, b->height, VERTS);
        memcpy(b->sh_terrain, b->terrain, sizeof(b->terrain));
    }
    nedited = 0;
    int n = min(ed.nobj, ed.nshadow);
    for (int i = 0; i < n; ++i) {
        if (!obj_differs(&ed.obj[i], &ed.shadow[i]))
            continue;
        ObjDiff *grown = realloc(rec.obj, (size_t)(rec.nobj + 1) * sizeof(ObjDiff));
        if (!grown)
            break;
        rec.obj = grown;
        ObjDiff *d = &rec.obj[rec.nobj++];
        d->index = i;
        d->before = ed.shadow[i];
        d->after = ed.obj[i];
    }
    if (ed.nobj > ed.nshadow) {
        rec.nadded = ed.nobj - ed.nshadow;
        rec.added = malloc((size_t)rec.nadded * sizeof(Obj));
        if (rec.added)
            memcpy(rec.added, ed.obj + ed.nshadow, (size_t)rec.nadded * sizeof(Obj));
    }
    sync_shadow();
    if (!rec.nblock && !rec.nobj && !rec.nadded) {
        undo_free(&rec);
        return;
    }
    for (int i = position; i < nhistory; ++i)
        undo_free(&history[i]);
    nhistory = position;
    if (nhistory == 200) {
        undo_free(&history[0]);
        memmove(history, history + 1, 199 * sizeof(Undo));
        --nhistory;
    }
    if (nhistory == cap_history) {
        cap_history = cap_history ? cap_history * 2 : 64;
        history = realloc(history, (size_t)cap_history * sizeof(Undo));
    }
    history[nhistory++] = rec;
    position = nhistory;
    project_dirty = TRUE;
    objects_reindex();
    app_title_changed();
}

static void apply_block(const BlockDiff *d, BOOL forward)
{
    Block *b = ed.at[d->id];
    if (!b)
        return;
    memcpy(b->height, forward ? d->h1 : d->h0, VERTS);
    memcpy(b->terrain, forward ? d->t1 : d->t0, sizeof(b->terrain));
    memcpy(b->sh_height, b->height, VERTS);
    memcpy(b->sh_terrain, b->terrain, sizeof(b->terrain));
    b->stale = TRUE;
    map_dirty_block(b);
    block_touch_around(b->x * BLOCK_METERS + 96, b->y * BLOCK_METERS + 96, 96);
}

BOOL undo_undo(void)
{
    if (undo_pending())
        undo_commit("Edit");
    if (position <= 0)
        return FALSE;
    Undo *u = &history[--position];
    for (int i = 0; i < u->nblock; ++i)
        apply_block(&u->block[i], FALSE);
    for (int i = u->nobj - 1; i >= 0; --i)
        ed.obj[u->obj[i].index] = u->obj[i].before;
    if (u->nadded)
        ed.nobj = u->count_before;
    sel_clear();
    sync_shadow();
    objects_reindex();
    project_dirty = TRUE;
    app_title_changed();
    return TRUE;
}

BOOL undo_redo(void)
{
    if (position >= nhistory)
        return FALSE;
    Undo *u = &history[position++];
    for (int i = 0; i < u->nblock; ++i)
        apply_block(&u->block[i], TRUE);
    for (int i = 0; i < u->nobj; ++i)
        ed.obj[u->obj[i].index] = u->obj[i].after;
    for (int i = 0; i < u->nadded; ++i)
        obj_add(&u->added[i]);
    sel_clear();
    sync_shadow();
    objects_reindex();
    project_dirty = TRUE;
    app_title_changed();
    return TRUE;
}

int undo_count(void) { return nhistory; }
int undo_position(void) { return position; }
const char *undo_name(int i) { return i >= 0 && i < nhistory ? history[i].name : ""; }

/* ---------- selection ---------- */

BOOL sel_has(int index)
{
    return index >= 0 && index < ed.nobj && (ed.obj[index].flags & OF_SELECTED);
}

void sel_clear(void)
{
    for (int i = 0; i < nsel; ++i)
        if (sel[i] < ed.nobj)
            ed.obj[sel[i]].flags &= (uint16_t)~OF_SELECTED;
    nsel = 0;
}

static void sel_push(int index)
{
    if (nsel == sel_cap) {
        sel_cap = sel_cap ? sel_cap * 2 : 256;
        sel = realloc(sel, (size_t)sel_cap * sizeof(int));
    }
    if (sel) {
        sel[nsel++] = index;
        ed.obj[index].flags |= OF_SELECTED;
    }
}

void sel_add(int index)
{
    if (index < 0 || index >= ed.nobj || !obj_live(&ed.obj[index]) || sel_has(index))
        return;
    sel_push(index);
    uint16_t group = ed.obj[index].group;
    if (group)
        for (int i = 0; i < ed.nobj; ++i)
            if (ed.obj[i].group == group && obj_live(&ed.obj[i]) && !sel_has(i))
                sel_push(i);
}

void sel_toggle(int index)
{
    if (!sel_has(index)) {
        sel_add(index);
        return;
    }
    uint16_t group = ed.obj[index].group;
    int out = 0;
    for (int i = 0; i < nsel; ++i) {
        if (sel[i] == index || (group && ed.obj[sel[i]].group == group))
            ed.obj[sel[i]].flags &= (uint16_t)~OF_SELECTED;
        else
            sel[out++] = sel[i];
    }
    nsel = out;
}

static BOOL filter_ok(const Obj *o)
{
    if (!obj_pickable(o) || (o->flags & OF_LOCKED) || ed.layer_locked[o->layer & 15])
        return FALSE;
    if (g.filter_source >= 0 && o->source != g.filter_source)
        return FALSE;
    if (g.filter_layer >= 0 && o->layer != g.filter_layer)
        return FALSE;
    return TRUE;
}

void sel_all(void)
{
    sel_clear();
    for (int i = 0; i < ed.nobj; ++i)
        if (filter_ok(&ed.obj[i]) && ed.obj[i].source != SRC_ENC)
            sel_add(i);
}

void sel_invert(void)
{
    int *old = malloc((size_t)(nsel + 1) * sizeof(int));
    int n = nsel;
    if (!old)
        return;
    memcpy(old, sel, (size_t)nsel * sizeof(int));
    sel_clear();
    for (int i = 0; i < ed.nobj; ++i) {
        BOOL was = FALSE;
        for (int k = 0; k < n && !was; ++k)
            was = old[k] == i;
        if (!was && filter_ok(&ed.obj[i]) && ed.obj[i].source != SRC_ENC)
            sel_add(i);
    }
    free(old);
}

void sel_same_model(void)
{
    if (!nsel)
        return;
    uint32_t model = ed.obj[sel[0]].model, weenie = ed.obj[sel[0]].weenie;
    uint8_t source = ed.obj[sel[0]].source;
    for (int i = 0; i < ed.nobj; ++i) {
        const Obj *o = &ed.obj[i];
        if (filter_ok(o) && o->source == source && (model ? o->model == model : o->weenie == weenie))
            sel_add(i);
    }
}

void sel_in_layer(int layer)
{
    sel_clear();
    for (int i = 0; i < ed.nobj; ++i)
        if (ed.obj[i].layer == layer && filter_ok(&ed.obj[i]))
            sel_add(i);
}

V3 sel_center(void)
{
    V3 c = {0, 0, 0};
    if (!nsel)
        return c;
    if (g.pivot == 1)
        return obj_world(&ed.obj[sel[0]]);
    if (g.pivot == 2 && cursor_valid)
        return cursor_world;
    for (int i = 0; i < nsel; ++i)
        c = vadd(c, obj_world(&ed.obj[sel[i]]));
    return vmul(c, 1.0f / nsel);
}

void obj_changed(int index)
{
    (void)index;
    objects_reindex();
}

BOOL obj_editable(const Obj *o);
BOOL obj_editable(const Obj *o)
{
    if (!obj_live(o) || (o->flags & OF_LOCKED) || ed.layer_locked[o->layer & 15])
        return FALSE;
    if (o->source == SRC_BUILDING && g.lock_buildings)
        return FALSE;
    return TRUE;
}

int obj_new(uint32_t model, uint32_t weenie, V3 world, float yaw, uint8_t source)
{
    Obj o = {0};
    o.model = model;
    o.weenie = weenie;
    o.scale = 1.0f;
    o.rot = q_from_euler(yaw, 0, 0);
    o.source = source;
    o.cell = 0xffff;
    obj_set_world(&o, world);
    const Weenie *w = weenie ? weenie_find(weenie) : NULL;
    if (w && !model)
        o.model = w->setup;
    if (source == SRC_DB || source == SRC_ENC) {
        o.guid = ed.next_guid ? ed.next_guid++ : 0x7ff00000u + (uint32_t)ed.nobj;
        if (source == SRC_ENC)
            o.guid = 0x0e000000u | (uint32_t)(ed.nobj & 0xffffff);
    } else {
        o.guid = 0x0d000000u | (uint32_t)(ed.nobj & 0xffffff);
    }
    if (source == SRC_MARK)
        snprintf(o.name, sizeof(o.name), "%s %d", marker_names[weenie < MK_COUNT ? weenie : 1], ed.nobj);
    else if (w)
        snprintf(o.name, sizeof(o.name), "%s", w->name);
    else
        snprintf(o.name, sizeof(o.name), "static %08x", model);
    o.layer = source == SRC_MARK ? 4 : source == SRC_ENC ? 5 : source == SRC_DB ? 3 : 1;
    Obj *added = obj_add(&o);
    objects_reindex();
    if (!added)
        return -1;
    Block *b = block_find(o.block >> 8, o.block & 255);
    if (b && g.shading == SH_HEAT)
        b->stale = TRUE;
    return (int)(added - ed.obj);
}

void obj_remove(int index)
{
    if (index < 0 || index >= ed.nobj)
        return;
    ed.obj[index].flags |= OF_DELETED;
    ed.obj[index].flags &= (uint16_t)~OF_SELECTED;
    int out = 0;
    for (int i = 0; i < nsel; ++i)
        if (sel[i] != index)
            sel[out++] = sel[i];
    nsel = out;
}

void sel_delete(void)
{
    int removed = 0, skipped = 0;
    for (int i = nsel - 1; i >= 0; --i) {
        int k = sel[i];
        if (!obj_editable(&ed.obj[k])) {
            ++skipped;
            continue;
        }
        obj_remove(k);
        ++removed;
    }
    if (removed)
        undo_commit("Delete");
    if (skipped)
        app_toast("%d locked object%s left alone", skipped, skipped == 1 ? "" : "s");
}

void sel_hide(void)
{
    for (int i = 0; i < nsel; ++i)
        ed.obj[sel[i]].flags |= OF_HIDDEN;
    sel_clear();
    undo_commit("Hide");
}

void sel_unhide_all(void)
{
    for (int i = 0; i < ed.nobj; ++i)
        ed.obj[i].flags &= (uint16_t)~OF_HIDDEN;
    for (int l = 0; l < ed.nlayers; ++l)
        ed.layer_visible[l] = l != 5 || g.encounters;
    undo_commit("Show all");
}

void sel_lock(BOOL lock)
{
    for (int i = 0; i < nsel; ++i) {
        if (lock)
            ed.obj[sel[i]].flags |= OF_LOCKED;
        else
            ed.obj[sel[i]].flags &= (uint16_t)~OF_LOCKED;
    }
    undo_commit(lock ? "Lock" : "Unlock");
}

void sel_isolate(void)
{
    if (!nsel)
        return;
    for (int i = 0; i < ed.nobj; ++i)
        if (!sel_has(i) && ed.obj[i].source != SRC_ENC)
            ed.obj[i].flags |= OF_HIDDEN;
    undo_commit("Isolate");
}

void sel_group(void)
{
    static uint16_t next_group = 1;
    for (int i = 0; i < ed.nobj; ++i)
        if (ed.obj[i].group >= next_group)
            next_group = (uint16_t)(ed.obj[i].group + 1);
    for (int i = 0; i < nsel; ++i)
        ed.obj[sel[i]].group = next_group;
    ++next_group;
    undo_commit("Group");
}

void sel_ungroup(void)
{
    for (int i = 0; i < nsel; ++i)
        ed.obj[sel[i]].group = 0;
    undo_commit("Ungroup");
}

void sel_set_layer(int layer)
{
    for (int i = 0; i < nsel; ++i)
        ed.obj[sel[i]].layer = (uint8_t)layer;
    undo_commit("Move to layer");
}

/* Moves every selected object by a world offset. */
void sel_nudge(V3 delta)
{
    int moved = 0;
    for (int i = 0; i < nsel; ++i) {
        Obj *o = &ed.obj[sel[i]];
        if (!obj_editable(o))
            continue;
        obj_set_world(o, vadd(obj_world(o), delta));
        ++moved;
    }
    if (moved) {
        objects_reindex();
        undo_commit("Nudge");
    }
}

void sel_rotate_by(float degrees)
{
    V3 pivot = sel_center();
    Q4 turn = qaxis(v3(0, 0, 1), RAD(degrees));
    for (int i = 0; i < nsel; ++i) {
        Obj *o = &ed.obj[sel[i]];
        if (!obj_editable(o))
            continue;
        o->rot = qnorm(qmul(turn, o->rot));
        obj_set_world(o, vadd(pivot, qrot(turn, vsub(obj_world(o), pivot))));
    }
    objects_reindex();
    undo_commit("Rotate");
}

static float ground_under(V3 w, float fallback)
{
    float z;
    return terrain_sample(w.x, w.y, &z) ? z : fallback;
}

void sel_drop(void)
{
    int n = 0;
    for (int i = 0; i < nsel; ++i) {
        Obj *o = &ed.obj[sel[i]];
        if (!obj_editable(o))
            continue;
        V3 w = obj_world(o), lo, hi;
        float base = 0;
        if (view_mesh_bounds(o, &lo, &hi))
            base = -lo.z * o->scale;
        w.z = ground_under(w, w.z) + (base > 0 && base < 3.0f ? base : 0);
        obj_set_world(o, w);
        ++n;
    }
    if (n)
        undo_commit("Drop to ground");
}

void sel_align_normal(void)
{
    for (int i = 0; i < nsel; ++i) {
        Obj *o = &ed.obj[sel[i]];
        if (!obj_editable(o))
            continue;
        V3 w = obj_world(o), n = terrain_normal(w.x, w.y);
        float yaw, pitch, roll;
        q_to_euler(o->rot, &yaw, &pitch, &roll);
        V3 axis = vcross(v3(0, 0, 1), n);
        float angle = acosf(clampf(n.z, -1, 1));
        Q4 tilt = vlen(axis) > 1e-5f ? qaxis(axis, angle) : q4(1, 0, 0, 0);
        o->rot = qnorm(qmul(tilt, q_from_euler(yaw, 0, 0)));
    }
    undo_commit("Align to ground");
}

void sel_jitter(void)
{
    for (int i = 0; i < nsel; ++i) {
        Obj *o = &ed.obj[sel[i]];
        if (!obj_editable(o))
            continue;
        V3 w = obj_world(o);
        w.x += (frand() - 0.5f) * 2 * g.jitter_pos;
        w.y += (frand() - 0.5f) * 2 * g.jitter_pos;
        w.z = ground_under(w, w.z);
        obj_set_world(o, w);
        o->rot = qnorm(qmul(qaxis(v3(0, 0, 1), RAD((frand() - 0.5f) * 2 * g.jitter_yaw)), o->rot));
        o->scale = clampf(o->scale * (1.0f + (frand() - 0.5f) * 2 * g.jitter_scale), 0.2f, 5.0f);
    }
    objects_reindex();
    undo_commit("Jitter");
}

void sel_snap_grid(void)
{
    float s = fmaxf(g.snap_move, 0.1f);
    for (int i = 0; i < nsel; ++i) {
        Obj *o = &ed.obj[sel[i]];
        if (!obj_editable(o))
            continue;
        V3 w = obj_world(o);
        w.x = floorf(w.x / s + 0.5f) * s;
        w.y = floorf(w.y / s + 0.5f) * s;
        obj_set_world(o, w);
    }
    objects_reindex();
    undo_commit("Snap to grid");
}

static int clone_of(int index, V3 world)
{
    Obj copy = ed.obj[index];
    copy.flags = (uint16_t)(copy.flags & ~(OF_SELECTED | OF_DELETED));
    copy.parent = 0;
    if (copy.source == SRC_STATIC || copy.source == SRC_BUILDING)
        copy.source = SRC_NEW;
    if (copy.source == SRC_DB || copy.source == SRC_ENC)
        copy.guid = ed.next_guid ? ed.next_guid++ : copy.guid + 0x100000;
    else
        copy.guid = 0x0d000000u | (uint32_t)(ed.nobj & 0xffffff);
    obj_set_world(&copy, world);
    Obj *added = obj_add(&copy);
    return added ? (int)(added - ed.obj) : -1;
}

/* Clones the selection; the clones become the selection. */
static int *clone_selection(int *count)
{
    int n = nsel;
    int *ids = malloc((size_t)(n + 1) * sizeof(int));
    if (!ids)
        return NULL;
    memcpy(ids, sel, (size_t)n * sizeof(int));
    *count = n;
    return ids;
}

void sel_duplicate_line(int count, V3 step)
{
    int n;
    int *ids = clone_selection(&n);
    if (!ids)
        return;
    int created = 0;
    for (int k = 1; k <= count; ++k) {
        for (int i = 0; i < n; ++i) {
            if (!obj_editable(&ed.obj[ids[i]]))
                continue;
            if (clone_of(ids[i], vadd(obj_world(&ed.obj[ids[i]]), vmul(step, (float)k))) >= 0)
                ++created;
        }
    }
    free(ids);
    objects_reindex();
    if (created)
        undo_commit("Duplicate along a line");
}

void sel_duplicate_grid(int nx, int ny, float sx, float sy)
{
    int n;
    int *ids = clone_selection(&n);
    if (!ids)
        return;
    int created = 0;
    for (int ix = 0; ix < nx; ++ix)
        for (int iy = 0; iy < ny; ++iy) {
            if (!ix && !iy)
                continue;
            for (int i = 0; i < n; ++i)
                if (obj_editable(&ed.obj[ids[i]]) &&
                    clone_of(ids[i], vadd(obj_world(&ed.obj[ids[i]]), v3(ix * sx, iy * sy, 0))) >= 0)
                    ++created;
        }
    free(ids);
    objects_reindex();
    if (created)
        undo_commit("Duplicate in a grid");
}

void sel_duplicate_circle(int count, float radius)
{
    int n;
    V3 pivot = sel_center();
    int *ids = clone_selection(&n);
    if (!ids)
        return;
    int created = 0;
    for (int k = 1; k < count; ++k) {
        float a = 6.2831853f * k / count;
        Q4 turn = qaxis(v3(0, 0, 1), a);
        for (int i = 0; i < n; ++i) {
            if (!obj_editable(&ed.obj[ids[i]]))
                continue;
            V3 rel = vsub(obj_world(&ed.obj[ids[i]]), pivot);
            V3 at = vadd(pivot, qrot(turn, rel));
            if (radius > 0.1f && vlen(rel) < 0.01f)
                at = vadd(pivot, v3(sinf(a) * radius, cosf(a) * radius, 0));
            int c = clone_of(ids[i], at);
            if (c >= 0) {
                ed.obj[c].rot = qnorm(qmul(turn, ed.obj[ids[i]].rot));
                ++created;
            }
        }
    }
    free(ids);
    objects_reindex();
    if (created)
        undo_commit("Duplicate around a circle");
}

void sel_mirror(int axis)
{
    V3 pivot = sel_center();
    for (int i = 0; i < nsel; ++i) {
        Obj *o = &ed.obj[sel[i]];
        if (!obj_editable(o))
            continue;
        V3 w = obj_world(o);
        if (axis == 0)
            w.x = 2 * pivot.x - w.x;
        else
            w.y = 2 * pivot.y - w.y;
        obj_set_world(o, w);
        float yaw, pitch, roll;
        q_to_euler(o->rot, &yaw, &pitch, &roll);
        /* the heading is mirrored about the chosen plane: north-south turns it the opposite way */
        yaw = axis == 0 ? -yaw : 180.0f - yaw;
        o->rot = q_from_euler(yaw, pitch, -roll);
    }
    objects_reindex();
    undo_commit("Mirror");
}

void sel_replace(uint32_t model, BOOL weenie)
{
    int n = 0;
    for (int i = 0; i < nsel; ++i) {
        Obj *o = &ed.obj[sel[i]];
        if (!obj_editable(o) || o->source == SRC_MARK || o->source == SRC_BUILDING)
            continue;
        if (weenie) {
            const Weenie *w = weenie_find(model);
            if (!w)
                continue;
            o->weenie = model;
            o->model = w->setup;
            snprintf(o->name, sizeof(o->name), "%s", w->name);
        } else {
            o->model = model;
            if (o->source == SRC_DB)
                continue;
            snprintf(o->name, sizeof(o->name), "static %08x", model);
        }
        ++n;
    }
    if (n)
        undo_commit("Replace");
}

/* ---------- prefabs ---------- */

static void prefab_dir(wchar_t *out)
{
    swprintf_s(out, ED_PATH, L"%ls\\editor\\prefabs", ed.root);
    CreateDirectoryW(out, NULL);
}

void prefab_save(const char *name)
{
    if (!nsel || !name || !*name)
        return;
    wchar_t dir[ED_PATH], path[ED_PATH], wide[64];
    prefab_dir(dir);
    MultiByteToWideChar(CP_UTF8, 0, name, -1, wide, 64);
    swprintf_s(path, ED_PATH, L"%ls\\%ls.pfb", dir, wide);
    FILE *f = _wfopen(path, L"wb");
    if (!f)
        return;
    V3 c = sel_center();
    float low = 1e9f;
    for (int i = 0; i < nsel; ++i)
        low = fminf(low, obj_world(&ed.obj[sel[i]]).z);
    fprintf(f, "ac1prefab 1\n");
    for (int i = 0; i < nsel; ++i) {
        const Obj *o = &ed.obj[sel[i]];
        V3 w = obj_world(o);
        fprintf(f, "%d %u %u %.4f %.4f %.4f %.6f %.6f %.6f %.6f %.4f %d %s\n", o->source, o->model, o->weenie, w.x - c.x,
                w.y - c.y, w.z - low, o->rot.w, o->rot.x, o->rot.y, o->rot.z, o->scale, o->layer, o->name);
    }
    fclose(f);
    con_print("prefab '%s' saved with %d objects", name, nsel);
}

BOOL prefab_place(const char *name, V3 at, float yaw)
{
    wchar_t dir[ED_PATH], path[ED_PATH], wide[64];
    prefab_dir(dir);
    MultiByteToWideChar(CP_UTF8, 0, name, -1, wide, 64);
    swprintf_s(path, ED_PATH, L"%ls\\%ls.pfb", dir, wide);
    FILE *f = _wfopen(path, L"rb");
    if (!f)
        return FALSE;
    char line[256];
    fgets(line, sizeof(line), f);
    Q4 turn = qaxis(v3(0, 0, 1), RAD(yaw));
    sel_clear();
    int placed = 0;
    while (fgets(line, sizeof(line), f)) {
        int source, layer, used = 0;
        unsigned model, weenie;
        float dx, dy, dz, qw, qx, qy, qz, scale;
        if (sscanf(line, "%d %u %u %f %f %f %f %f %f %f %f %d %n", &source, &model, &weenie, &dx, &dy, &dz, &qw, &qx, &qy,
                   &qz, &scale, &layer, &used) < 12)
            continue;
        V3 w = vadd(at, qrot(turn, v3(dx, dy, 0)));
        w.z = ground_under(w, at.z) + dz;
        int src = source == SRC_DB ? SRC_DB : source == SRC_MARK ? SRC_MARK : SRC_NEW;
        int i = obj_new(model, weenie, w, 0, (uint8_t)src);
        if (i < 0)
            continue;
        Obj *o = &ed.obj[i];
        o->rot = qnorm(qmul(turn, q4(qw, qx, qy, qz)));
        o->scale = scale;
        o->layer = (uint8_t)layer;
        if (used) {
            char *nl = strpbrk(line + used, "\r\n");
            if (nl)
                *nl = 0;
            snprintf(o->name, sizeof(o->name), "%s", line + used);
        }
        sel_add(i);
        ++placed;
    }
    fclose(f);
    if (placed)
        undo_commit("Place prefab");
    return placed > 0;
}

int prefab_list(char names[][48], int max)
{
    wchar_t dir[ED_PATH], pattern[ED_PATH];
    prefab_dir(dir);
    swprintf_s(pattern, ED_PATH, L"%ls\\*.pfb", dir);
    WIN32_FIND_DATAW data;
    HANDLE h = FindFirstFileW(pattern, &data);
    int n = 0;
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    do {
        if (n < max) {
            char utf[96];
            WideCharToMultiByte(CP_UTF8, 0, data.cFileName, -1, utf, sizeof(utf), NULL, NULL);
            char *dot = strrchr(utf, '.');
            if (dot)
                *dot = 0;
            snprintf(names[n++], 48, "%s", utf);
        }
    } while (FindNextFileW(h, &data));
    FindClose(h);
    return n;
}

/* ---------- terrain editing ---------- */

static float *stroke_z, *stroke_z0;
static uint8_t *stroke_seen;
static int *stroke_list;
static int stroke_n, stroke_cap;
enum { GRID = 2041 };

static BOOL stroke_ready(void)
{
    if (stroke_z)
        return TRUE;
    stroke_z = malloc((size_t)GRID * GRID * sizeof(float));
    stroke_z0 = malloc((size_t)GRID * GRID * sizeof(float));
    stroke_seen = calloc((size_t)GRID * GRID, 1);
    return stroke_z && stroke_z0 && stroke_seen;
}

static int stroke_touch(int gx, int gy)
{
    int at = gy * GRID + gx;
    if (!stroke_seen[at]) {
        stroke_seen[at] = 1;
        stroke_z[at] = stroke_z0[at] = terrain_vz(gx, gy);
        if (stroke_n == stroke_cap) {
            stroke_cap = stroke_cap ? stroke_cap * 2 : 4096;
            stroke_list = realloc(stroke_list, (size_t)stroke_cap * sizeof(int));
        }
        if (stroke_list)
            stroke_list[stroke_n++] = at;
    }
    return at;
}

static void stroke_reset(void)
{
    for (int i = 0; i < stroke_n; ++i)
        stroke_seen[stroke_list[i]] = 0;
    stroke_n = 0;
}

static void set_vertex(int gx, int gy, float z)
{
    int idx = table_index(z);
    Block *o[4];
    int at[4];
    int n = vertex_owners(gx, gy, o, at);
    for (int k = 0; k < n; ++k)
        if (o[k]->height[at[k]] != idx) {
            o[k]->height[at[k]] = (uint8_t)idx;
            block_touch(o[k]);
        }
}

static void set_vertex_bits(int gx, int gy, uint16_t mask, uint16_t value)
{
    Block *o[4];
    int at[4];
    int n = vertex_owners(gx, gy, o, at);
    for (int k = 0; k < n; ++k) {
        uint16_t now = (uint16_t)((o[k]->terrain[at[k]] & ~mask) | (value & mask));
        if (now != o[k]->terrain[at[k]]) {
            o[k]->terrain[at[k]] = now;
            block_touch(o[k]);
        }
    }
}

static float brush_weight(float dist, float radius)
{
    if (dist >= radius)
        return 0.0f;
    float inner = radius * (1.0f - clampf(g.falloff, 0, 0.98f));
    if (dist <= inner)
        return 1.0f;
    float t = (dist - inner) / (radius - inner);
    return 0.5f + 0.5f * cosf(t * PI_F);
}

static float value_noise(float x, float y)
{
    int xi = (int)floorf(x), yi = (int)floorf(y);
    float fx = x - xi, fy = y - yi;
    fx = fx * fx * (3 - 2 * fx);
    fy = fy * fy * (3 - 2 * fy);
    float v[4];
    for (int k = 0; k < 4; ++k) {
        unsigned h = (unsigned)(xi + (k & 1)) * 374761393u + (unsigned)(yi + (k >> 1)) * 668265263u;
        h = (h ^ (h >> 13)) * 1274126177u;
        v[k] = ((h ^ (h >> 16)) & 0xffff) / 65535.0f;
    }
    return lerpf(lerpf(v[0], v[1], fx), lerpf(v[2], v[3], fx), fy);
}

static float fractal(float x, float y)
{
    float sum = 0, amp = 0.5f, f = 1.0f;
    for (int i = 0; i < 4; ++i) {
        sum += value_noise(x * f, y * f) * amp;
        amp *= 0.5f;
        f *= 2.0f;
    }
    return sum / 0.9375f;
}

static float stamp_profile(int stamp, float t, float dx, float dy)
{
    switch (stamp) {
    case 0: return expf(-t * t * 3.2f);
    case 1: {
        float bowl = -(1.0f - clampf(t / 0.7f, 0, 1) * clampf(t / 0.7f, 0, 1));
        float rim = expf(-powf((t - 0.82f) / 0.14f, 2.0f));
        return t < 0.7f ? bowl * 0.9f : rim * 0.45f - (t > 1 ? 0 : 0);
    }
    case 2: return t < 0.55f ? 1.0f : clampf(1.0f - (t - 0.55f) / 0.25f, 0, 1);
    case 3: return expf(-dx * dx * 0.7f) * expf(-dy * dy * 9.0f);
    case 4: return (0.5f + 0.5f * sinf(dx * 9.0f + dy * 2.0f)) * (1.0f - t * t) * 0.45f;
    case 5: return t < 0.18f ? -0.35f + t * 4.0f : clampf(1.0f - t * 1.05f, 0, 1) * clampf(1.0f - t * 0.3f, 0, 1);
    default: return -expf(-t * t * 3.2f);
    }
}

void terrain_stamp_at(V3 at, int stamp, float radius, float height)
{
    if (!stroke_ready())
        return;
    int x0 = (int)floorf((at.x - radius) / CELL_METERS), x1 = (int)ceilf((at.x + radius) / CELL_METERS);
    int y0 = (int)floorf((at.y - radius) / CELL_METERS), y1 = (int)ceilf((at.y + radius) / CELL_METERS);
    for (int gx = max(x0, 0); gx <= min(x1, 2040); ++gx) {
        for (int gy = max(y0, 0); gy <= min(y1, 2040); ++gy) {
            float dx = gx * CELL_METERS - at.x, dy = gy * CELL_METERS - at.y, d = hypotf(dx, dy);
            if (d > radius)
                continue;
            float t = d / radius, edge = brush_weight(d, radius);
            float p = stamp_profile(stamp, t, dx / radius * 3, dy / radius * 3);
            int s = stroke_touch(gx, gy);
            set_vertex(gx, gy, stroke_z0[s] + p * height * (edge > 0.01f ? 1.0f : 0.0f) * fmaxf(edge, t < 0.8f ? 1.0f : edge));
        }
    }
    block_touch_around(at.x, at.y, radius);
    stroke_reset();
    undo_commit("Stamp");
}

static int find_type(const char *name)
{
    for (int i = 0; i < ed.region.nterrain; ++i)
        if (!_stricmp(ed.region.terrain[i].name, name))
            return i;
    return -1;
}

static BOOL is_water(int type)
{
    return type >= 0 && type < ed.region.nterrain && strstr(ed.region.terrain[type].name, "ater") != NULL;
}

void terrain_auto_texture(V3 c, float radius)
{
    int rock = find_type("BarrenRock"), semi = find_type("SemiBarrenRock"), snow = find_type("Snow"),
        sand = find_type("sand-yellow"), grass = find_type("Grassland"), lush = find_type("LushGrass"),
        patchy = find_type("PatchyGrassland"), dirt = find_type("PatchyDirt");
    int x0 = (int)floorf((c.x - radius) / CELL_METERS), x1 = (int)ceilf((c.x + radius) / CELL_METERS);
    int y0 = (int)floorf((c.y - radius) / CELL_METERS), y1 = (int)ceilf((c.y + radius) / CELL_METERS);
    int changed = 0;
    for (int gx = max(x0, 0); gx <= min(x1, 2040); ++gx) {
        for (int gy = max(y0, 0); gy <= min(y1, 2040); ++gy) {
            float d = hypotf(gx * CELL_METERS - c.x, gy * CELL_METERS - c.y);
            if (d > radius)
                continue;
            Block *o[4];
            int at[4];
            if (!vertex_owners(gx, gy, o, at))
                continue;
            int old = terrain_type_of(o[0], at[0]);
            if (is_water(old))
                continue;
            float z = terrain_vz(gx, gy);
            float dx = terrain_vz(gx + 1, gy) - terrain_vz(gx - 1, gy), dy = terrain_vz(gx, gy + 1) - terrain_vz(gx, gy - 1);
            float slope = DEG(atanf(hypotf(dx, dy) / (2.0f * CELL_METERS)));
            float n = fractal(gx * 0.35f, gy * 0.35f);
            int type = old;
            if (slope > 36 && rock >= 0)
                type = rock;
            else if (slope > 24 && semi >= 0)
                type = semi;
            else if (z > 360 && snow >= 0 && slope < 30)
                type = snow;
            else if (z < 5 && sand >= 0)
                type = sand;
            else if (n > 0.66f && lush >= 0)
                type = lush;
            else if (n < 0.28f && patchy >= 0)
                type = patchy;
            else if (n < 0.14f && dirt >= 0)
                type = dirt;
            else if (grass >= 0)
                type = grass;
            if (type != old) {
                set_vertex_bits(gx, gy, 31 << 2, (uint16_t)(type << 2));
                ++changed;
            }
        }
    }
    block_touch_around(c.x, c.y, radius);
    con_print("auto texture: %d vertices changed", changed);
    undo_commit("Auto texture");
}

static void for_block_vertices(int block, void (*fn)(int gx, int gy, void *), void *ctx)
{
    int bx = block >> 8, by = block & 255;
    for (int i = 0; i <= 8; ++i)
        for (int j = 0; j <= 8; ++j)
            fn(bx * 8 + i, by * 8 + j, ctx);
}

static void flatten_fn(int gx, int gy, void *ctx)
{
    set_vertex(gx, gy, *(float *)ctx);
}

void terrain_flatten_block(int block)
{
    Block *b = ed.at[block];
    if (!b)
        return;
    float sum = 0;
    for (int i = 0; i < VERTS; ++i)
        sum += table_height(b->height[i]);
    float mean = sum / VERTS;
    for_block_vertices(block, flatten_fn, &mean);
    block_touch_around(b->x * BLOCK_METERS + 96, b->y * BLOCK_METERS + 96, 96);
    undo_commit("Flatten landblock");
}

void terrain_smooth_block(int block, int passes)
{
    Block *b = ed.at[block];
    if (!b)
        return;
    for (int p = 0; p < passes; ++p) {
        float out[VERTS];
        for (int i = 0; i < 9; ++i)
            for (int j = 0; j < 9; ++j) {
                int gx = b->x * 8 + i, gy = b->y * 8 + j;
                out[i * 9 + j] = (terrain_vz(gx - 1, gy) + terrain_vz(gx + 1, gy) + terrain_vz(gx, gy - 1) +
                                  terrain_vz(gx, gy + 1) + terrain_vz(gx, gy) * 4.0f) / 8.0f;
            }
        for (int i = 0; i < 9; ++i)
            for (int j = 0; j < 9; ++j)
                set_vertex(b->x * 8 + i, b->y * 8 + j, out[i * 9 + j]);
    }
    block_touch_around(b->x * BLOCK_METERS + 96, b->y * BLOCK_METERS + 96, 96);
    undo_commit("Smooth landblock");
}

void terrain_fill_block(int block, int type)
{
    Block *b = ed.at[block];
    if (!b || type < 0 || type >= ed.region.nterrain)
        return;
    for (int i = 0; i < VERTS; ++i)
        b->terrain[i] = (uint16_t)((b->terrain[i] & ~(31 << 2)) | type << 2);
    block_touch(b);
    undo_commit("Fill landblock");
}

void terrain_noise_block(int block, float amount)
{
    Block *b = ed.at[block];
    if (!b)
        return;
    for (int i = 0; i < 9; ++i)
        for (int j = 0; j < 9; ++j) {
            int gx = b->x * 8 + i, gy = b->y * 8 + j;
            set_vertex(gx, gy, terrain_vz(gx, gy) + (fractal(gx * 0.25f, gy * 0.25f) - 0.5f) * 2 * amount);
        }
    block_touch_around(b->x * BLOCK_METERS + 96, b->y * BLOCK_METERS + 96, 96);
    undo_commit("Noise landblock");
}

void terrain_erode_block(int block, int passes)
{
    Block *b = ed.at[block];
    if (!b)
        return;
    for (int p = 0; p < passes; ++p) {
        for (int i = 0; i < 9; ++i)
            for (int j = 0; j < 9; ++j) {
                int gx = b->x * 8 + i, gy = b->y * 8 + j;
                float z = terrain_vz(gx, gy), low = z;
                int lx = gx, ly = gy;
                static const int d[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                for (int k = 0; k < 4; ++k) {
                    float nz = terrain_vz(gx + d[k][0], gy + d[k][1]);
                    if (nz < low) {
                        low = nz;
                        lx = gx + d[k][0];
                        ly = gy + d[k][1];
                    }
                }
                float diff = z - low;
                if (diff > 14.0f) {
                    float amt = (diff - 14.0f) * 0.25f;
                    set_vertex(gx, gy, z - amt);
                    set_vertex(lx, ly, low + amt);
                }
            }
    }
    block_touch_around(b->x * BLOCK_METERS + 96, b->y * BLOCK_METERS + 96, 96);
    undo_commit("Erode landblock");
}

/* ---------- splines and roads ---------- */

static V3 spline[64];
static int nspline;

void spline_clear(void) { nspline = 0; }
int spline_points(void) { return nspline; }

static float segment_distance(V3 p, V3 a, V3 b, float *t_out)
{
    V3 ab = v3(b.x - a.x, b.y - a.y, 0), ap = v3(p.x - a.x, p.y - a.y, 0);
    float len2 = vdot(ab, ab), t = len2 > 1e-6f ? clampf(vdot(ap, ab) / len2, 0, 1) : 0;
    *t_out = t;
    V3 q = v3(a.x + ab.x * t, a.y + ab.y * t, 0);
    return hypotf(p.x - q.x, p.y - q.y);
}

void terrain_road_along(const V3 *pts, int n, float width, BOOL flatten, BOOL paint)
{
    if (n < 2)
        return;
    float lo_x = 1e9f, hi_x = -1e9f, lo_y = 1e9f, hi_y = -1e9f;
    float total = 0, *run = malloc((size_t)n * sizeof(float));
    if (!run)
        return;
    run[0] = 0;
    for (int i = 0; i < n; ++i) {
        lo_x = fminf(lo_x, pts[i].x); hi_x = fmaxf(hi_x, pts[i].x);
        lo_y = fminf(lo_y, pts[i].y); hi_y = fmaxf(hi_y, pts[i].y);
        if (i) {
            total += hypotf(pts[i].x - pts[i - 1].x, pts[i].y - pts[i - 1].y);
            run[i] = total;
        }
    }
    float margin = width * 1.5f + CELL_METERS;
    int x0 = (int)floorf((lo_x - margin) / CELL_METERS), x1 = (int)ceilf((hi_x + margin) / CELL_METERS);
    int y0 = (int)floorf((lo_y - margin) / CELL_METERS), y1 = (int)ceilf((hi_y + margin) / CELL_METERS);
    int changed = 0;
    for (int gx = max(x0, 0); gx <= min(x1, 2040); ++gx) {
        for (int gy = max(y0, 0); gy <= min(y1, 2040); ++gy) {
            V3 p = v3(gx * CELL_METERS, gy * CELL_METERS, 0);
            float best = 1e9f, target = 0;
            for (int i = 0; i + 1 < n; ++i) {
                float t;
                float d = segment_distance(p, pts[i], pts[i + 1], &t);
                if (d < best) {
                    best = d;
                    target = lerpf(pts[i].z, pts[i + 1].z, t);
                }
            }
            if (best > width * 1.5f)
                continue;
            if (flatten) {
                float blend = best <= width * 0.5f ? 1.0f : clampf(1.0f - (best - width * 0.5f) / width, 0, 1);
                float z = terrain_vz(gx, gy);
                set_vertex(gx, gy, lerpf(z, target, blend));
                ++changed;
            }
            if (paint && best <= width * 0.5f + CELL_METERS * 0.5f)
                set_vertex_bits(gx, gy, 3, 1);
        }
    }
    free(run);
    block_touch_around((lo_x + hi_x) * 0.5f, (lo_y + hi_y) * 0.5f, fmaxf(hi_x - lo_x, hi_y - lo_y) * 0.5f + margin);
    con_print("road: %d vertices shaped", changed);
}

static void spline_samples(V3 *out, int *count, float spacing, int max)
{
    *count = 0;
    float carry = 0;
    for (int i = 0; i + 1 < nspline && *count < max; ++i) {
        V3 a = spline[i], b = spline[i + 1];
        float len = hypotf(b.x - a.x, b.y - a.y);
        for (float d = carry; d <= len && *count < max; d += spacing) {
            float t = len > 0 ? d / len : 0;
            V3 s = v3(lerpf(a.x, b.x, t), lerpf(a.y, b.y, t), 0);
            s.z = (float)atan2(b.x - a.x, b.y - a.y);
            out[(*count)++] = s;
            carry = d + spacing - len;
        }
        if (carry < 0)
            carry = 0;
    }
}

void spline_commit(void)
{
    if (nspline < 2) {
        nspline = 0;
        return;
    }
    if ((g.spline_mode == 1 || g.spline_mode == 2)) {
        V3 pts[64];
        for (int i = 0; i < nspline; ++i)
            pts[i] = spline[i];
        terrain_road_along(pts, nspline, g.road_width, TRUE, TRUE);
    }
    if ((g.spline_mode == 0 || g.spline_mode == 2) && (asset_current || npalette)) {
        static V3 samples[2048];
        int n;
        float spacing = fmaxf(g.spline_spacing, 0.5f);
        V3 lo, hi;
        Obj probe = {0};
        probe.model = asset_current;
        if (!asset_is_weenie && view_mesh_bounds(&probe, &lo, &hi) && g.spline_spacing < 0.01f)
            spacing = fmaxf(hi.x - lo.x, 1.0f);
        spline_samples(samples, &n, spacing, 2048);
        int created = 0;
        for (int i = 0; i < n; ++i) {
            V3 at = v3(samples[i].x, samples[i].y, 0);
            at.z = ground_under(at, 0);
            uint32_t id = asset_current;
            BOOL weenie = asset_is_weenie;
            if (npalette) {
                int k = g.random_pick ? (int)(frand() * npalette) % npalette : i % npalette;
                id = palette[k];
                weenie = palette_weenie[k];
            }
            const Weenie *w = weenie ? weenie_find(id) : NULL;
            int c = obj_new(weenie ? (w ? w->setup : 0) : id, weenie ? id : 0, at, DEG(samples[i].z) , weenie ? SRC_DB : SRC_NEW);
            if (c >= 0)
                ++created;
        }
        con_print("spline: %d objects placed", created);
    }
    nspline = 0;
    undo_commit("Spline");
}

/* ---------- tool state ---------- */

static BOOL pressing, box_active, lasso_active, gizmo_active;
static int press_x, press_y, cur_x, cur_y;
static int press_mods;
static Pane press_pane;
static V3 stroke_last;
static float scatter_accum;
static float flat_target;
static BOOL erase_mode;
static V3 lasso_pts_dummy;
static POINT lasso[256];
static int nlasso;

/* gizmo drag */
static int gizmo_axis;
static V3 drag_pivot, drag_axis_dir[3];
static float drag_t0, drag_angle0, drag_len;
static V3 drag_hit0;
typedef struct { int index; V3 world; Q4 rot; float scale; } Start;
static Start *starts;
static int nstarts;
static const char *drag_name = "Move";

const char *tool_name(int t)
{
    static const char *const names[TL_COUNT] = {"Select", "Move", "Rotate", "Scale", "Raise", "Lower", "Smooth", "Flatten",
                                                "Terrace", "Noise", "Erode", "Stamp", "Paint", "Road", "Scene slot", "Place",
                                                "Scatter", "Erase", "Spline", "Marker", "Spawn", "Ruler", "Angle"};
    return t >= 0 && t < TL_COUNT ? names[t] : "";
}

const char *tool_hint(int t)
{
    static const char *const hints[TL_COUNT] = {
        "Click selects, drag draws a box (Alt lassos). Shift adds, Ctrl toggles. Right button looks around.",
        "Drag an arrow to move along an axis, a square for a plane. Alt-drag duplicates.",
        "Drag a ring to turn the selection about that axis.",
        "Drag an arrow or the middle to scale (the game does not store scale: preview only).",
        "Hold the left button to raise the land under the brush.",
        "Hold the left button to lower the land under the brush.",
        "Hold the left button to smooth the land.",
        "Hold the left button to level the land to the height under the first click, or the set height.",
        "Hold the left button to step the land into terraces.",
        "Hold the left button to roughen the land with noise.",
        "Hold the left button to slide steep ground downhill.",
        "Click to press the chosen shape into the land.",
        "Hold the left button to paint a ground type (Ctrl paints the road bit only).",
        "Hold the left button to lay road (Alt removes it).",
        "Hold the left button to set the scenery slot, which decides which trees and plants grow there.",
        "Click to place the chosen asset on the ground. Drag from the Assets list to drop it.",
        "Hold the left button to scatter the palette over the ground.",
        "Hold the left button to remove placed things under the brush.",
        "Click points; Enter or double-click finishes: objects along it, or a road, or both.",
        "Click to place a marker of the chosen kind.",
        "Click or drag to put a creature spawn in each 24 m cell; Alt removes.",
        "Click two points to measure.",
        "Click three points: the angle is measured at the second."};
    return t >= 0 && t < TL_COUNT ? hints[t] : "";
}

void tool_set(int t)
{
    if (pressing)
        tool_cancel();
    g.tool = t;
    if (t != TL_SPLINE)
        spline_clear();
    if (t == TL_SPAWN) {
        g.encounters = TRUE;
        ed.layer_visible[5] = TRUE;
    }
    if (t == TL_RULER || t == TL_ANGLE)
        ruler_state = 0;
}

BOOL tool_busy(void) { return pressing; }

void tool_cancel(void)
{
    pressing = box_active = lasso_active = pick_start = FALSE;
    if (gizmo_active) {
        for (int i = 0; i < nstarts; ++i) {
            Obj *o = &ed.obj[starts[i].index];
            obj_set_world(o, starts[i].world);
            o->rot = starts[i].rot;
            o->scale = starts[i].scale;
        }
        gizmo_active = FALSE;
        objects_reindex();
    }
    if (stroke_n)
        stroke_reset();
}

void tools_init(void)
{
    settings_defaults();
    memset(edited_flag, 0, sizeof(edited_flag));
}

void tools_free(void)
{
    undo_clear();
    free(history);
    free(edited);
    free(sel);
    free(stroke_z);
    free(stroke_z0);
    free(stroke_seen);
    free(stroke_list);
    free(starts);
    history = NULL;
}

/* ---------- gizmo geometry ---------- */

static void axis_frame(V3 *axis)
{
    axis[0] = v3(1, 0, 0);
    axis[1] = v3(0, 1, 0);
    axis[2] = v3(0, 0, 1);
    if ((g.space == 1 || g.space == 2) && nsel) {
        const Obj *o = &ed.obj[sel[0]];
        Q4 q = o->rot;
        if (g.space == 2 && o->parent) {
            for (int i = 0; i < ed.nobj; ++i)
                if (ed.obj[i].guid == o->parent && ed.obj[i].source == SRC_DB) {
                    q = ed.obj[i].rot;
                    break;
                }
        }
        for (int i = 0; i < 3; ++i)
            axis[i] = vnorm(qrot(q, axis[i]));
    }
}

static float gizmo_length(const Pane *p, V3 pivot)
{
    if (p->cam.kind)
        return p->cam.dist * 2.0f * 120.0f / (float)p->h;
    float dist = vlen(vsub(pivot, p->cam.pos));
    return dist * tanf(RAD(p->cam.fov) * 0.5f) * 2.0f * 120.0f / (float)p->h;
}

static float seg_dist2d(float px, float py, float ax, float ay, float bx, float by)
{
    float dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy;
    float t = len2 > 1e-6f ? clampf(((px - ax) * dx + (py - ay) * dy) / len2, 0, 1) : 0;
    return hypotf(px - (ax + dx * t), py - (ay + dy * t));
}

/* Which handle is under the mouse: 0-2 axes, 3-5 planes (move) or 3 the middle (scale), -1 none. */
static int gizmo_pick(const Pane *p, int mx, int my)
{
    if (!nsel || (g.tool != TL_MOVE && g.tool != TL_ROTATE && g.tool != TL_SCALE))
        return -1;
    V3 pivot = sel_center(), axis[3];
    axis_frame(axis);
    float len = gizmo_length(p, pivot), best = 9.0f;
    int pick = -1;
    float sx, sy, ex, ey;
    if (!view_project(p, pivot, &sx, &sy))
        return -1;
    if (g.tool == TL_ROTATE) {
        for (int a = 0; a < 3; ++a) {
            V3 u = axis[(a + 1) % 3], v = axis[(a + 2) % 3];
            float px = 0, py = 0;
            BOOL have = FALSE;
            for (int k = 0; k <= 48; ++k) {
                float ang = 6.2831853f * k / 48;
                V3 w = vadd(pivot, vmul(vadd(vmul(u, cosf(ang)), vmul(v, sinf(ang))), len * 0.85f));
                float qx, qy;
                if (!view_project(p, w, &qx, &qy)) {
                    have = FALSE;
                    continue;
                }
                if (have) {
                    float d = seg_dist2d((float)mx, (float)my, px, py, qx, qy);
                    if (d < best) {
                        best = d;
                        pick = a;
                    }
                }
                px = qx;
                py = qy;
                have = TRUE;
            }
        }
        return pick;
    }
    for (int a = 0; a < 3; ++a) {
        if (!view_project(p, vadd(pivot, vmul(axis[a], len)), &ex, &ey))
            continue;
        float d = seg_dist2d((float)mx, (float)my, sx, sy, ex, ey);
        if (d < best) {
            best = d;
            pick = a;
        }
    }
    if (g.tool == TL_MOVE) {
        for (int a = 0; a < 3; ++a) {
            V3 mid = vadd(pivot, vmul(vadd(axis[(a + 1) % 3], axis[(a + 2) % 3]), len * 0.3f));
            if (view_project(p, mid, &ex, &ey) && hypotf(mx - ex, my - ey) < 9.0f && hypotf(mx - ex, my - ey) < best + 3.0f) {
                best = hypotf(mx - ex, my - ey);
                pick = 3 + a; /* the plane across the other two: 3 is YZ, 4 is ZX, 5 is XY */
            }
        }
    }
    if (g.tool == TL_SCALE && hypotf(mx - sx, my - sy) < 12.0f)
        pick = 3;
    return pick;
}

static void line3(V3 a, V3 b)
{
    glVertex3f(a.x, a.y, a.z);
    glVertex3f(b.x, b.y, b.z);
}

static void draw_gizmo(const Pane *p)
{
    if (!nsel || (g.tool != TL_MOVE && g.tool != TL_ROTATE && g.tool != TL_SCALE))
        return;
    V3 pivot = sel_center(), axis[3];
    axis_frame(axis);
    float len = gizmo_length(p, pivot);
    static const float col[3][3] = {{1, 0.25f, 0.25f}, {0.3f, 1, 0.3f}, {0.35f, 0.5f, 1}};
    int hot = gizmo_active ? gizmo_axis : gizmo_pick(p, cur_x, cur_y);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_LIGHTING);
    glLineWidth(2.5f);
    for (int a = 0; a < 3; ++a) {
        BOOL h = hot == a || (g.tool == TL_MOVE && hot >= 3 && hot - 3 != a);
        glColor3f(h ? 1 : col[a][0], h ? 0.95f : col[a][1], h ? 0.2f : col[a][2]);
        if (g.tool == TL_ROTATE) {
            V3 u = axis[(a + 1) % 3], v = axis[(a + 2) % 3];
            glBegin(GL_LINE_LOOP);
            for (int k = 0; k < 64; ++k) {
                float ang = 6.2831853f * k / 64;
                V3 w = vadd(pivot, vmul(vadd(vmul(u, cosf(ang)), vmul(v, sinf(ang))), len * 0.85f));
                glVertex3f(w.x, w.y, w.z);
            }
            glEnd();
        } else {
            glBegin(GL_LINES);
            line3(pivot, vadd(pivot, vmul(axis[a], len)));
            glEnd();
            V3 tip = vadd(pivot, vmul(axis[a], len));
            V3 u = axis[(a + 1) % 3], v = axis[(a + 2) % 3];
            float s = len * 0.07f;
            if (g.tool == TL_SCALE) {
                glBegin(GL_LINE_LOOP);
                line3(vadd(tip, vadd(vmul(u, s), vmul(v, s))), vadd(tip, vadd(vmul(u, -s), vmul(v, s))));
                line3(vadd(tip, vadd(vmul(u, -s), vmul(v, -s))), vadd(tip, vadd(vmul(u, s), vmul(v, -s))));
                glEnd();
            } else {
                glBegin(GL_TRIANGLES);
                V3 base = vsub(tip, vmul(axis[a], len * 0.16f));
                V3 c1 = vadd(base, vmul(u, s)), c2 = vadd(base, vmul(v, s)), c3 = vsub(base, vmul(u, s)), c4 = vsub(base, vmul(v, s));
                V3 t[12] = {tip, c1, c2, tip, c2, c3, tip, c3, c4, tip, c4, c1};
                for (int k = 0; k < 12; ++k)
                    glVertex3f(t[k].x, t[k].y, t[k].z);
                glEnd();
            }
        }
    }
    if (g.tool == TL_MOVE) {
        for (int a = 0; a < 3; ++a) {
            V3 u = axis[(a + 1) % 3], v = axis[(a + 2) % 3];
            float s0 = len * 0.18f, s1 = len * 0.42f;
            glColor4f(hot == 3 + a ? 1 : col[a][0], hot == 3 + a ? 0.95f : col[a][1], hot == 3 + a ? 0.2f : col[a][2], 0.9f);
            glBegin(GL_LINE_LOOP);
            V3 q[4] = {vadd(pivot, vadd(vmul(u, s0), vmul(v, s0))), vadd(pivot, vadd(vmul(u, s1), vmul(v, s0))),
                       vadd(pivot, vadd(vmul(u, s1), vmul(v, s1))), vadd(pivot, vadd(vmul(u, s0), vmul(v, s1)))};
            for (int k = 0; k < 4; ++k)
                glVertex3f(q[k].x, q[k].y, q[k].z);
            glEnd();
        }
    }
    glLineWidth(1.0f);
    glEnable(GL_DEPTH_TEST);
}

static void draw_ring(V3 c, float r, float lift)
{
    glBegin(GL_LINE_LOOP);
    for (int i = 0; i < 72; ++i) {
        float a = 6.2831853f * i / 72, x = c.x + cosf(a) * r, y = c.y + sinf(a) * r, z;
        if (!terrain_sample(x, y, &z))
            z = c.z;
        glVertex3f(x, y, z + lift);
    }
    glEnd();
}

BOOL pick_start;

/* A made world shows where its new players appear: a pole and a ring on the ground. */
static void draw_start(void)
{
    const MadeWorld *w = made_world_open();
    if (!w)
        return;
    glDisable(GL_DEPTH_TEST);
    glColor3f(1.0f, 0.36f, 0.22f);
    glLineWidth(3.0f);
    glBegin(GL_LINES);
    glVertex3f(w->start_x, w->start_y, w->start_z);
    glVertex3f(w->start_x, w->start_y, w->start_z + 14.0f);
    glEnd();
    glBegin(GL_LINE_LOOP);
    for (int i = 0; i < 24; ++i)
        glVertex3f(w->start_x + 3.0f * cosf(i * PI_F / 12.0f), w->start_y + 3.0f * sinf(i * PI_F / 12.0f), w->start_z + 0.3f);
    glEnd();
    glLineWidth(1.0f);
    glEnable(GL_DEPTH_TEST);
}

void tool_draw(const Pane *p)
{
    glDisable(GL_LIGHTING);
    glDisable(GL_TEXTURE_2D);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    draw_start();
    BOOL brush = (g.tool >= TL_RAISE && g.tool <= TL_SCENE && g.tool != TL_STAMP) || g.tool == TL_SCATTER ||
                 g.tool == TL_ERASE || g.tool == TL_STAMP || (g.tool == TL_SELECT && g.select_mode == 1);
    if (brush && cursor_valid) {
        glDepthMask(GL_FALSE);
        glLineWidth(2.0f);
        glColor4f(1, 1, 1, 0.95f);
        draw_ring(cursor_world, g.radius, 0.7f);
        glColor4f(1, 0.9f, 0.3f, 0.8f);
        draw_ring(cursor_world, g.radius * (1.0f - clampf(g.falloff, 0, 0.98f)), 0.7f);
        glLineWidth(1.0f);
        glDepthMask(GL_TRUE);
    }
    if (g.tool == TL_SPLINE && nspline) {
        glDisable(GL_DEPTH_TEST);
        glColor3f(1, 0.7f, 0.2f);
        glLineWidth(2.0f);
        glBegin(GL_LINE_STRIP);
        for (int i = 0; i < nspline; ++i)
            glVertex3f(spline[i].x, spline[i].y, spline[i].z + 1.0f);
        if (cursor_valid)
            glVertex3f(cursor_world.x, cursor_world.y, cursor_world.z + 1.0f);
        glEnd();
        glPointSize(7.0f);
        glBegin(GL_POINTS);
        for (int i = 0; i < nspline; ++i)
            glVertex3f(spline[i].x, spline[i].y, spline[i].z + 1.0f);
        glEnd();
        glLineWidth(1.0f);
        glEnable(GL_DEPTH_TEST);
    }
    if ((g.tool == TL_PLACE || g.tool == TL_MARKER || g.tool == TL_SPAWN) && cursor_valid) {
        glDisable(GL_DEPTH_TEST);
        glColor4f(0.4f, 1, 0.5f, 0.9f);
        if (g.tool == TL_SPAWN) {
            int cx = (int)(cursor_world.x / CELL_METERS), cy = (int)(cursor_world.y / CELL_METERS);
            glBegin(GL_LINE_LOOP);
            glVertex3f(cx * CELL_METERS, cy * CELL_METERS, cursor_world.z + 1);
            glVertex3f((cx + 1) * CELL_METERS, cy * CELL_METERS, cursor_world.z + 1);
            glVertex3f((cx + 1) * CELL_METERS, (cy + 1) * CELL_METERS, cursor_world.z + 1);
            glVertex3f(cx * CELL_METERS, (cy + 1) * CELL_METERS, cursor_world.z + 1);
            glEnd();
        } else {
            draw_ring(cursor_world, g.tool == TL_MARKER ? g.marker_radius : 1.5f, 0.6f);
            glBegin(GL_LINES);
            glVertex3f(cursor_world.x, cursor_world.y, cursor_world.z);
            glVertex3f(cursor_world.x, cursor_world.y, cursor_world.z + 4);
            glEnd();
        }
        glEnable(GL_DEPTH_TEST);
    }
    draw_gizmo(p);
    glDisable(GL_BLEND);
}

void tool_draw_2d(const Pane *p)
{
    const MadeWorld *w = made_world_open();
    float px, py;
    if (w && view_project(p, v3(w->start_x, w->start_y, w->start_z + 15.0f), &px, &py)) {
        const char *label = "Players start";
        int width = ui_text_w(label);
        ui_fill((int)px - width / 2 - 5, (int)py - 18, width + 10, 18, 0xc0101418u);
        ui_text_at((int)px - width / 2, (int)py - 17, 0xffff9a70u, label);
    }
    if (pick_start) {
        const char *hint = "Click where new players should start (Esc cancels)";
        int width = ui_text_w(hint);
        ui_fill(p->x + (p->w - width) / 2 - 8, p->y + 30, width + 16, 24, 0xe0101418u);
        ui_text_at(p->x + (p->w - width) / 2, p->y + 34, UI_ACCENT, hint);
    }
    if (box_active && press_pane.x == p->x && press_pane.y == p->y) {
        int x0 = min(press_x, cur_x), y0 = min(press_y, cur_y), x1 = max(press_x, cur_x), y1 = max(press_y, cur_y);
        ui_fill(x0, y0, x1 - x0, y1 - y0, 0x30ffd040u);
        ui_frame(x0, y0, x1 - x0, y1 - y0, 0xffffd040u);
    }
    if (lasso_active && nlasso > 1)
        for (int i = 0; i + 1 < nlasso; ++i)
            ui_line((float)lasso[i].x, (float)lasso[i].y, (float)lasso[i + 1].x, (float)lasso[i + 1].y, 0xffffd040u);
    if (ruler_state) {
        char text[96];
        float sx, sy, ex, ey;
        if (ruler_state >= 2 && view_project(p, ruler_a, &sx, &sy) && view_project(p, ruler_b, &ex, &ey)) {
            float d = vlen(vsub(ruler_b, ruler_a));
            snprintf(text, sizeof(text), "%.1f m   %.2f cells   %.2f blocks", d, d / CELL_METERS, d / BLOCK_METERS);
            if (g.tool == TL_ANGLE && ruler_state >= 3) {
                V3 a = vnorm(vsub(ruler_a, ruler_b)), c = vnorm(vsub(ruler_c, ruler_b));
                snprintf(text, sizeof(text), "%.1f degrees", DEG(acosf(clampf(vdot(a, c), -1, 1))));
            }
            ui_text_at((int)((sx + ex) * 0.5f), (int)((sy + ey) * 0.5f) - 16, 0xffff80f0u, text);
        }
    }
}

/* ---------- mouse handling ---------- */

static void begin_gizmo_drag(const Pane *p, int mx, int my, int axis)
{
    V3 o, d;
    if (!view_ray(p, mx, my, &o, &d))
        return;
    gizmo_axis = axis;
    drag_pivot = sel_center();
    axis_frame(drag_axis_dir);
    drag_len = gizmo_length(p, drag_pivot);
    free(starts);
    starts = malloc((size_t)(nsel + 1) * sizeof(Start));
    nstarts = 0;
    for (int i = 0; starts && i < nsel; ++i) {
        const Obj *ob = &ed.obj[sel[i]];
        if (!obj_editable(ob))
            continue;
        starts[nstarts++] = (Start){sel[i], obj_world(ob), ob->rot, ob->scale};
    }
    if (!nstarts) {
        app_toast("nothing here can be changed (locked or a building)");
        return;
    }
    gizmo_active = TRUE;
    drag_name = g.tool == TL_MOVE ? "Move" : g.tool == TL_ROTATE ? "Rotate" : "Scale";
    if (g.tool == TL_MOVE) {
        if (axis < 3) {
            V3 a = drag_axis_dir[axis], w0 = vsub(drag_pivot, o);
            float b = vdot(a, d), e = vdot(a, w0), f = vdot(d, w0), den = 1.0f - b * b;
            drag_t0 = fabsf(den) > 1e-5f ? (b * f - e) / den : 0;
            drag_t0 = -drag_t0;
        } else {
            V3 n = drag_axis_dir[axis - 3];
            float den = vdot(n, d);
            float t = fabsf(den) > 1e-5f ? vdot(n, vsub(drag_pivot, o)) / den : 0;
            drag_hit0 = vadd(o, vmul(d, t));
        }
    } else if (g.tool == TL_ROTATE) {
        V3 n = drag_axis_dir[axis];
        float den = vdot(n, d);
        float t = fabsf(den) > 1e-5f ? vdot(n, vsub(drag_pivot, o)) / den : 0;
        V3 hit = vsub(vadd(o, vmul(d, t)), drag_pivot);
        V3 u = drag_axis_dir[(axis + 1) % 3], v = drag_axis_dir[(axis + 2) % 3];
        drag_angle0 = atan2f(vdot(hit, v), vdot(hit, u));
    } else {
        drag_t0 = (float)hypot(mx - press_x, my - press_y);
    }
}

static V3 snap_world(V3 w, float step)
{
    w.x = floorf(w.x / step + 0.5f) * step;
    w.y = floorf(w.y / step + 0.5f) * step;
    w.z = floorf(w.z / step + 0.5f) * step;
    return w;
}

static BOOL socket_snap(V3 at, V3 *out)
{
    float best = 3.0f;
    BOOL found = FALSE;
    int bx = (int)(at.x / BLOCK_METERS), by = (int)(at.y / BLOCK_METERS);
    for (int x = bx - 1; x <= bx + 1; ++x)
        for (int y = by - 1; y <= by + 1; ++y) {
            int *list;
            int n = objects_in_block(x, y, &list);
            for (int k = 0; k < n; ++k) {
                const Obj *o = &ed.obj[list[k]];
                if (sel_has(list[k]) || o->source == SRC_ENC || !obj_pickable(o))
                    continue;
                V3 w = obj_world(o), lo, hi;
                V3 spots[3] = {w, w, w};
                int count = 1;
                if (view_mesh_bounds(o, &lo, &hi)) {
                    spots[1] = vadd(w, qrot(o->rot, v3((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, hi.z * o->scale)));
                    spots[2] = vadd(w, qrot(o->rot, v3(hi.x * o->scale, hi.y * o->scale, lo.z * o->scale)));
                    count = 3;
                }
                for (int s = 0; s < count; ++s) {
                    float d = vlen(vsub(spots[s], at));
                    if (d < best) {
                        best = d;
                        *out = spots[s];
                        found = TRUE;
                    }
                }
            }
        }
    return found;
}

static void drag_gizmo(const Pane *p, int mx, int my)
{
    V3 o, d;
    if (!view_ray(p, mx, my, &o, &d))
        return;
    V3 delta = {0, 0, 0};
    float angle = 0, factor = 1.0f;
    V3 newpivot = drag_pivot;
    if (g.tool == TL_MOVE) {
        if (gizmo_axis < 3) {
            V3 a = drag_axis_dir[gizmo_axis], w0 = vsub(drag_pivot, o);
            float b = vdot(a, d), e = vdot(a, w0), f = vdot(d, w0), den = 1.0f - b * b;
            float t = fabsf(den) > 1e-5f ? -(b * f - e) / den : 0;
            delta = vmul(a, t - drag_t0);
        } else {
            V3 n = drag_axis_dir[gizmo_axis - 3];
            float den = vdot(n, d);
            if (fabsf(den) > 1e-5f) {
                float t = vdot(n, vsub(drag_pivot, o)) / den;
                delta = vsub(vadd(o, vmul(d, t)), drag_hit0);
            }
        }
        newpivot = vadd(drag_pivot, delta);
        if (g.snap_grid) {
            V3 s = snap_world(newpivot, fmaxf(g.snap_move, 0.1f));
            if (gizmo_axis < 3) {
                V3 a = drag_axis_dir[gizmo_axis];
                float k = vdot(vsub(s, drag_pivot), a);
                newpivot = vadd(drag_pivot, vmul(a, k));
            } else {
                newpivot = s;
            }
        }
        if (g.snap_socket) {
            V3 spot;
            if (socket_snap(newpivot, &spot))
                newpivot = spot;
        }
        delta = vsub(newpivot, drag_pivot);
        for (int i = 0; i < nstarts; ++i) {
            Obj *ob = &ed.obj[starts[i].index];
            V3 w = vadd(starts[i].world, delta);
            if (g.snap_surface && (gizmo_axis == 3 + 2 || gizmo_axis == 2 - 99))
                w.z = ground_under(w, w.z) + (starts[i].world.z - ground_under(starts[i].world, starts[i].world.z));
            obj_set_world(ob, w);
        }
    } else if (g.tool == TL_ROTATE) {
        V3 n = drag_axis_dir[gizmo_axis];
        float den = vdot(n, d);
        float t = fabsf(den) > 1e-5f ? vdot(n, vsub(drag_pivot, o)) / den : 0;
        V3 hit = vsub(vadd(o, vmul(d, t)), drag_pivot);
        V3 u = drag_axis_dir[(gizmo_axis + 1) % 3], v = drag_axis_dir[(gizmo_axis + 2) % 3];
        angle = atan2f(vdot(hit, v), vdot(hit, u)) - drag_angle0;
        if (g.snap_grid) {
            float step = RAD(fmaxf(g.snap_rot, 1.0f));
            angle = floorf(angle / step + 0.5f) * step;
        }
        Q4 turn = qaxis(n, angle);
        for (int i = 0; i < nstarts; ++i) {
            Obj *ob = &ed.obj[starts[i].index];
            ob->rot = qnorm(qmul(turn, starts[i].rot));
            obj_set_world(ob, vadd(drag_pivot, qrot(turn, vsub(starts[i].world, drag_pivot))));
        }
        char text[64];
        snprintf(text, sizeof(text), "turned %.1f degrees", DEG(angle));
        status_set("%s", text);
    } else {
        float now = (float)hypot(mx - press_x, my - press_y);
        float sx0, sy0;
        view_project(p, drag_pivot, &sx0, &sy0);
        float r0 = (float)hypot(press_x - sx0, press_y - sy0), r1 = (float)hypot(mx - sx0, my - sy0);
        (void)now;
        factor = r0 > 4.0f ? r1 / r0 : 1.0f;
        if (g.snap_grid) {
            float step = fmaxf(g.snap_scale, 0.01f);
            factor = floorf(factor / step + 0.5f) * step;
            if (factor < step)
                factor = step;
        }
        for (int i = 0; i < nstarts; ++i) {
            Obj *ob = &ed.obj[starts[i].index];
            ob->scale = clampf(starts[i].scale * factor, 0.05f, 20.0f);
            obj_set_world(ob, vadd(drag_pivot, vmul(vsub(starts[i].world, drag_pivot), factor)));
        }
        status_set("scale x%.2f", factor);
    }
    objects_reindex();
}

static void set_hover(const Pane *p, int mx, int my, int mods)
{
    V3 o, d, hit;
    cursor_valid = FALSE;
    if (view_ray(p, mx, my, &o, &d) && view_ground(o, d, &hit)) {
        cursor_world = hit;
        cursor_valid = TRUE;
    }
    BOOL brush = g.tool >= TL_RAISE && g.tool <= TL_SCENE;
    hover_obj = -1;
    if (!brush && !pressing && (g.tool == TL_SELECT || g.tool == TL_MOVE || g.tool == TL_ROTATE || g.tool == TL_SCALE))
        hover_obj = view_pick(p, mx, my);
    (void)mods;
}

static BOOL point_in_lasso(float x, float y)
{
    BOOL inside = FALSE;
    for (int i = 0, j = nlasso - 1; i < nlasso; j = i++)
        if (((lasso[i].y > y) != (lasso[j].y > y)) &&
            (x < (float)(lasso[j].x - lasso[i].x) * (y - lasso[i].y) / (float)(lasso[j].y - lasso[i].y) + lasso[i].x))
            inside = !inside;
    return inside;
}

static void select_region(const Pane *p, BOOL lasso_mode, int x0, int y0, int x1, int y1, BOOL additive)
{
    if (!additive)
        sel_clear();
    for (int i = 0; i < ed.nobj; ++i) {
        const Obj *o = &ed.obj[i];
        if (!filter_ok(o) || o->source == SRC_ENC)
            continue;
        float sx, sy;
        if (!view_project(p, obj_world(o), &sx, &sy))
            continue;
        BOOL inside = lasso_mode ? point_in_lasso(sx, sy) : (sx >= x0 && sx <= x1 && sy >= y0 && sy <= y1);
        if (inside)
            sel_add(i);
    }
}

/* Spawn cells are selectable too: by click, through the cell under the mouse. */
static int enc_at(V3 at)
{
    int bx = (int)(at.x / BLOCK_METERS), by = (int)(at.y / BLOCK_METERS);
    int cx = (int)((at.x - bx * BLOCK_METERS) / CELL_METERS), cy = (int)((at.y - by * BLOCK_METERS) / CELL_METERS);
    int *list;
    int n = objects_in_block(bx, by, &list);
    for (int k = 0; k < n; ++k) {
        const Obj *o = &ed.obj[list[k]];
        if (o->source == SRC_ENC && (int)(o->pos.x / CELL_METERS) == cx && (int)(o->pos.y / CELL_METERS) == cy)
            return list[k];
    }
    return -1;
}

static void place_asset(V3 at, float yaw)
{
    if (!asset_current && !npalette) {
        app_toast("pick an asset in the Assets panel first");
        return;
    }
    uint32_t id = asset_current;
    BOOL weenie = asset_is_weenie;
    if (npalette && g.random_pick) {
        int k = (int)(frand() * npalette) % npalette;
        id = palette[k];
        weenie = palette_weenie[k];
    }
    if (g.snap_grid) {
        at.x = floorf(at.x / g.snap_move + 0.5f) * g.snap_move;
        at.y = floorf(at.y / g.snap_move + 0.5f) * g.snap_move;
        at.z = ground_under(at, at.z);
    }
    int i;
    if (weenie) {
        const Weenie *w = weenie_find(id);
        i = obj_new(w ? w->setup : 0, id, at, yaw, SRC_DB);
    } else {
        i = obj_new(id, 0, at, yaw, SRC_NEW);
    }
    if (i < 0)
        return;
    if (g.align_normal)
        ;
    sel_clear();
    sel_add(i);
    if (g.align_normal)
        sel_align_normal();
    else
        undo_commit("Place");
}

static void scatter_at(V3 c)
{
    if (!asset_current && !npalette) {
        app_toast("pick an asset or build a palette first");
        return;
    }
    int count = (int)ceilf(g.scatter_density * g.radius * g.radius / 400.0f);
    count = count < 1 ? 1 : count > 60 ? 60 : count;
    for (int k = 0; k < count; ++k) {
        float a = frand() * 6.2831853f, r = sqrtf(frand()) * g.radius;
        V3 at = v3(c.x + cosf(a) * r, c.y + sinf(a) * r, 0);
        if (!terrain_sample(at.x, at.y, &at.z))
            continue;
        BOOL crowded = FALSE;
        int bx = (int)(at.x / BLOCK_METERS), by = (int)(at.y / BLOCK_METERS);
        int *list;
        int n = objects_in_block(bx, by, &list);
        for (int q = 0; q < n && !crowded; ++q) {
            V3 w = obj_world(&ed.obj[list[q]]);
            crowded = ed.obj[list[q]].source != SRC_ENC && hypotf(w.x - at.x, w.y - at.y) < 1.4f;
        }
        if (crowded)
            continue;
        uint32_t id = asset_current;
        BOOL weenie = asset_is_weenie;
        if (npalette) {
            int pick = (int)(frand() * npalette) % npalette;
            id = palette[pick];
            weenie = palette_weenie[pick];
        }
        float yaw = (frand() - 0.5f) * 2 * g.jitter_yaw;
        int i;
        if (weenie) {
            const Weenie *w = weenie_find(id);
            i = obj_new(w ? w->setup : 0, id, at, yaw, SRC_DB);
        } else {
            i = obj_new(id, 0, at, yaw, SRC_NEW);
        }
        if (i < 0)
            continue;
        ed.obj[i].scale = clampf(1.0f + (frand() - 0.5f) * 2 * g.jitter_scale, 0.3f, 4.0f);
        if (g.align_normal) {
            V3 nm = terrain_normal(at.x, at.y), axis = vcross(v3(0, 0, 1), nm);
            if (vlen(axis) > 1e-5f)
                ed.obj[i].rot = qnorm(qmul(qaxis(axis, acosf(clampf(nm.z, -1, 1))), ed.obj[i].rot));
        }
    }
}

static void erase_at(V3 c)
{
    int bx0 = (int)floorf((c.x - g.radius) / BLOCK_METERS), bx1 = (int)floorf((c.x + g.radius) / BLOCK_METERS);
    int by0 = (int)floorf((c.y - g.radius) / BLOCK_METERS), by1 = (int)floorf((c.y + g.radius) / BLOCK_METERS);
    for (int bx = bx0; bx <= bx1; ++bx)
        for (int by = by0; by <= by1; ++by) {
            int *list;
            int n = objects_in_block(bx, by, &list), kept[4096];
            memcpy(kept, list, (size_t)n * sizeof(int));
            for (int k = 0; k < n; ++k) {
                Obj *o = &ed.obj[kept[k]];
                V3 w = obj_world(o);
                if (o->source == SRC_ENC || o->source == SRC_MARK || !obj_editable(o) || hypotf(w.x - c.x, w.y - c.y) > g.radius)
                    continue;
                if (g.filter_source >= 0 && o->source != g.filter_source)
                    continue;
                obj_remove(kept[k]);
            }
        }
    objects_reindex();
}

static void spawn_cell(V3 at, BOOL remove)
{
    int e = enc_at(at);
    if (remove) {
        if (e >= 0) {
            obj_remove(e);
            objects_reindex();
        }
        return;
    }
    if (e >= 0 && ed.obj[e].weenie == g.spawn_weenie)
        return;
    if (e >= 0)
        obj_remove(e);
    int bx = (int)(at.x / BLOCK_METERS), by = (int)(at.y / BLOCK_METERS);
    int cx = (int)((at.x - bx * BLOCK_METERS) / CELL_METERS), cy = (int)((at.y - by * BLOCK_METERS) / CELL_METERS);
    V3 centre = v3(bx * BLOCK_METERS + (cx + 0.5f) * CELL_METERS, by * BLOCK_METERS + (cy + 0.5f) * CELL_METERS, 0);
    terrain_sample(centre.x, centre.y, &centre.z);
    int i = obj_new(0, g.spawn_weenie, centre, 0, SRC_ENC);
    if (i >= 0) {
        ed.obj[i].cell = (uint16_t)((cx & 15) << 4 | (cy & 15));
        const Weenie *w = weenie_find(g.spawn_weenie);
        snprintf(ed.obj[i].name, sizeof(ed.obj[i].name), "spawn %s", w ? w->name : "creature");
    }
}

/* The brush, applied once. dt is the time since the last application. */
static void brush_apply(V3 c, float dt)
{
    if (!stroke_ready())
        return;
    float r = g.radius;
    int x0 = (int)floorf((c.x - r) / CELL_METERS), x1 = (int)ceilf((c.x + r) / CELL_METERS);
    int y0 = (int)floorf((c.y - r) / CELL_METERS), y1 = (int)ceilf((c.y + r) / CELL_METERS);
    int tool = g.tool;
    for (int gx = max(x0, 0); gx <= min(x1, 2040); ++gx) {
        for (int gy = max(y0, 0); gy <= min(y1, 2040); ++gy) {
            float d = hypotf(gx * CELL_METERS - c.x, gy * CELL_METERS - c.y);
            float w = brush_weight(d, r);
            if (w <= 0.0f)
                continue;
            int s = stroke_touch(gx, gy);
            float z = stroke_z[s];
            switch (tool) {
            case TL_RAISE: z += g.strength * dt * w; break;
            case TL_LOWER: z -= g.strength * dt * w; break;
            case TL_SMOOTH: {
                float avg = (terrain_vz(gx - 1, gy) + terrain_vz(gx + 1, gy) + terrain_vz(gx, gy - 1) + terrain_vz(gx, gy + 1)) * 0.25f;
                z = lerpf(z, avg, clampf(g.strength * 0.08f * dt * w * 8.0f, 0, 1));
                break;
            }
            case TL_FLATTEN:
                z = lerpf(z, flat_target, clampf(g.strength * 0.1f * dt * 6.0f * w, 0, 1));
                break;
            case TL_TERRACE: {
                float step = fmaxf(g.terrace_step, 1.0f), target = floorf(stroke_z0[s] / step + 0.5f) * step;
                z = lerpf(z, target, clampf(dt * 5.0f * w, 0, 1));
                break;
            }
            case TL_NOISE:
                z = stroke_z0[s] + (fractal(gx * 0.18f * g.noise_scale * 0.25f, gy * 0.18f * g.noise_scale * 0.25f) - 0.5f) * g.strength * w;
                break;
            case TL_ERODE: {
                static const int dir[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                float low = z;
                int lx = -1, ly = -1;
                for (int k = 0; k < 4; ++k) {
                    int nx = gx + dir[k][0], ny = gy + dir[k][1];
                    if (nx < 0 || ny < 0 || nx > 2040 || ny > 2040)
                        continue;
                    float nz = stroke_seen[ny * GRID + nx] ? stroke_z[ny * GRID + nx] : terrain_vz(nx, ny);
                    if (nz < low) {
                        low = nz;
                        lx = nx;
                        ly = ny;
                    }
                }
                float talus = 10.0f, diff = z - low;
                if (lx >= 0 && diff > talus) {
                    float amount = (diff - talus) * 0.3f * w * clampf(dt * 8.0f, 0, 1);
                    z -= amount;
                    int ns = stroke_touch(lx, ly);
                    stroke_z[ns] += amount;
                    set_vertex(lx, ly, stroke_z[ns]);
                }
                break;
            }
            default: break;
            }
            stroke_z[s] = z;
            set_vertex(gx, gy, z);
        }
    }
    block_touch_around(c.x, c.y, r);
}

static void paint_apply(V3 c, BOOL alt, BOOL ctrl)
{
    float r = g.radius;
    int x0 = (int)floorf((c.x - r) / CELL_METERS), x1 = (int)ceilf((c.x + r) / CELL_METERS);
    int y0 = (int)floorf((c.y - r) / CELL_METERS), y1 = (int)ceilf((c.y + r) / CELL_METERS);
    for (int gx = max(x0, 0); gx <= min(x1, 2040); ++gx)
        for (int gy = max(y0, 0); gy <= min(y1, 2040); ++gy) {
            float d = hypotf(gx * CELL_METERS - c.x, gy * CELL_METERS - c.y);
            if (brush_weight(d, r) < 0.3f)
                continue;
            if (g.tool == TL_PAINT) {
                if (!ctrl)
                    set_vertex_bits(gx, gy, 31 << 2, (uint16_t)(g.paint_type << 2));
                if (g.paint_road || ctrl)
                    set_vertex_bits(gx, gy, 3, (uint16_t)(alt ? 0 : g.road_value));
            } else if (g.tool == TL_ROAD) {
                set_vertex_bits(gx, gy, 3, (uint16_t)(alt ? 0 : (g.road_value ? g.road_value : 1)));
            } else if (g.tool == TL_SCENE) {
                set_vertex_bits(gx, gy, 31 << 11, (uint16_t)(g.scene_slot << 11));
            }
        }
    block_touch_around(c.x, c.y, r);
}

void tool_hover(const Pane *p, int mx, int my, int mods)
{
    cur_x = mx;
    cur_y = my;
    set_hover(p, mx, my, mods);
}

void tool_press(const Pane *p, int mx, int my, int button, int mods)
{
    if (button != 0)
        return;
    pressing = TRUE;
    press_pane = *p;
    press_x = cur_x = mx;
    press_y = cur_y = my;
    press_mods = mods;
    set_hover(p, mx, my, mods);
    if (pick_start) {
        pick_start = pressing = FALSE;
        char report[200] = "point at the ground";
        if (cursor_valid)
            world_set_start(cursor_world.x, cursor_world.y, report, sizeof(report));
        app_toast("%s", report);
        return;
    }
    BOOL shift = (mods & 1) != 0, ctrl = (mods & 2) != 0, alt = (mods & 4) != 0;
    int tool = g.tool;
    if ((tool == TL_MOVE || tool == TL_ROTATE || tool == TL_SCALE) && nsel) {
        int axis = gizmo_pick(p, mx, my);
        if (axis >= 0) {
            if (alt && tool == TL_MOVE) {
                /* alt-drag duplicates the selection and moves the copies */
                int n;
                int *ids = clone_selection(&n);
                if (ids) {
                    sel_clear();
                    for (int i = 0; i < n; ++i)
                        if (obj_editable(&ed.obj[ids[i]])) {
                            int c = clone_of(ids[i], obj_world(&ed.obj[ids[i]]));
                            if (c >= 0)
                                sel_add(c);
                        }
                    free(ids);
                    objects_reindex();
                }
            }
            begin_gizmo_drag(p, mx, my, axis);
            return;
        }
    }
    switch (tool) {
    case TL_SELECT: case TL_MOVE: case TL_ROTATE: case TL_SCALE: {
        if (g.select_mode == 1 && tool == TL_SELECT) {
            if (!shift && !ctrl)
                sel_clear();
            break;
        }
        int hit = view_pick(p, mx, my);
        if (hit >= 0 && filter_ok(&ed.obj[hit])) {
            if (ctrl)
                sel_toggle(hit);
            else if (shift)
                sel_add(hit);
            else if (!sel_has(hit)) {
                sel_clear();
                sel_add(hit);
            }
            if ((tool == TL_MOVE || tool == TL_SELECT) && !ctrl && !shift && nsel) {
                /* dragging the object itself slides it over the ground */
                V3 o, d, ground;
                if (tool == TL_MOVE && view_ray(p, mx, my, &o, &d) && view_ground(o, d, &ground)) {
                    begin_gizmo_drag(p, mx, my, 5);
                    drag_hit0 = ground;
                    gizmo_axis = 5;
                    drag_axis_dir[2] = v3(0, 0, 1);
                    drag_pivot = sel_center();
                    float den = d.z;
                    float t = fabsf(den) > 1e-5f ? (drag_pivot.z - o.z) / den : 0;
                    drag_hit0 = vadd(o, vmul(d, t));
                }
            }
        } else if (tool == TL_SELECT || !nsel || hit < 0) {
            if (hit < 0 && g.tool != TL_SELECT) {
                box_active = TRUE;
                break;
            }
            if (alt) {
                lasso_active = TRUE;
                nlasso = 0;
                lasso[nlasso++] = (POINT){mx, my};
            } else {
                box_active = TRUE;
            }
        }
        break;
    }
    case TL_RAISE: case TL_LOWER: case TL_SMOOTH: case TL_FLATTEN: case TL_TERRACE: case TL_NOISE: case TL_ERODE:
        if (cursor_valid) {
            flat_target = g.flat_pick ? cursor_world.z : g.flat_height;
            stroke_last = cursor_world;
            brush_apply(cursor_world, 0.016f);
        }
        break;
    case TL_STAMP:
        if (cursor_valid)
            terrain_stamp_at(cursor_world, g.stamp, g.radius, g.stamp_height);
        pressing = FALSE;
        break;
    case TL_PAINT: case TL_ROAD: case TL_SCENE:
        if (cursor_valid)
            paint_apply(cursor_world, alt, ctrl);
        break;
    case TL_PLACE:
        if (cursor_valid)
            place_asset(cursor_world, g.jitter_yaw > 0 ? (frand() - 0.5f) * 2 * g.jitter_yaw : 0);
        pressing = FALSE;
        break;
    case TL_SCATTER:
        if (cursor_valid) {
            scatter_at(cursor_world);
            stroke_last = cursor_world;
        }
        break;
    case TL_ERASE:
        if (cursor_valid)
            erase_at(cursor_world);
        break;
    case TL_SPLINE:
        if (cursor_valid && nspline < 63) {
            spline[nspline++] = cursor_world;
        }
        pressing = FALSE;
        break;
    case TL_MARKER:
        if (cursor_valid) {
            int i = obj_new(0, (uint32_t)g.marker_kind, cursor_world, 0, SRC_MARK);
            if (i >= 0) {
                ed.obj[i].scale = g.marker_radius;
                sel_clear();
                sel_add(i);
                undo_commit("Place marker");
            }
        }
        pressing = FALSE;
        break;
    case TL_SPAWN:
        if (cursor_valid)
            spawn_cell(cursor_world, alt);
        break;
    case TL_RULER: case TL_ANGLE:
        if (cursor_valid) {
            int need = tool == TL_RULER ? 2 : 3;
            if (ruler_state >= need)
                ruler_state = 0;
            if (ruler_state == 0)
                ruler_a = cursor_world;
            else if (ruler_state == 1)
                ruler_b = cursor_world;
            else
                ruler_c = cursor_world;
            ++ruler_state;
            if (tool == TL_RULER && ruler_state == 2) {
                float d = vlen(vsub(ruler_b, ruler_a));
                con_print("distance %.2f m (%.2f cells, %.3f blocks), height difference %.2f m", d, d / CELL_METERS,
                          d / BLOCK_METERS, ruler_b.z - ruler_a.z);
            }
        }
        pressing = FALSE;
        break;
    default:
        break;
    }
}

void tool_drag(const Pane *p, int mx, int my, int mods)
{
    cur_x = mx;
    cur_y = my;
    if (!pressing)
        return;
    set_hover(p, mx, my, mods);
    BOOL alt = (mods & 4) != 0, ctrl = (mods & 2) != 0;
    if (gizmo_active) {
        drag_gizmo(&press_pane, mx, my);
        return;
    }
    if (lasso_active && nlasso < 255) {
        lasso[nlasso++] = (POINT){mx, my};
        return;
    }
    if (g.tool == TL_SELECT && g.select_mode == 1 && cursor_valid) {
        for (int i = 0; i < ed.nobj; ++i) {
            const Obj *o = &ed.obj[i];
            if (!filter_ok(o) || o->source == SRC_ENC)
                continue;
            V3 w = obj_world(o);
            if (hypotf(w.x - cursor_world.x, w.y - cursor_world.y) < g.radius)
                sel_add(i);
        }
        return;
    }
    if (!cursor_valid)
        return;
    switch (g.tool) {
    case TL_PAINT: case TL_ROAD: case TL_SCENE:
        paint_apply(cursor_world, alt, ctrl);
        break;
    case TL_SCATTER:
        if (hypotf(cursor_world.x - stroke_last.x, cursor_world.y - stroke_last.y) > g.radius * 0.5f) {
            scatter_at(cursor_world);
            stroke_last = cursor_world;
        }
        break;
    case TL_ERASE:
        erase_at(cursor_world);
        break;
    case TL_SPAWN:
        spawn_cell(cursor_world, alt);
        break;
    default:
        break;
    }
}

void tool_update(float dt)
{
    if (!pressing || gizmo_active || !cursor_valid)
        return;
    if (g.tool >= TL_RAISE && g.tool <= TL_ERODE && g.tool != TL_STAMP)
        brush_apply(cursor_world, dt);
}

void tool_release(const Pane *p, int mx, int my, int button, int mods)
{
    if (button != 0 || !pressing)
        return;
    pressing = FALSE;
    cur_x = mx;
    cur_y = my;
    BOOL shift = (mods & 1) != 0, ctrl = (mods & 2) != 0;
    if (gizmo_active) {
        gizmo_active = FALSE;
        if (g.snap_surface && g.tool == TL_MOVE && gizmo_axis != 2 && g.drop_after)
            sel_drop();
        else
            undo_commit(drag_name);
        return;
    }
    if (box_active) {
        box_active = FALSE;
        int x0 = min(press_x, mx), y0 = min(press_y, my), x1 = max(press_x, mx), y1 = max(press_y, my);
        if (x1 - x0 < 4 && y1 - y0 < 4) {
            if (!shift && !ctrl) {
                /* a click on nothing: maybe a spawn cell, otherwise clear */
                int e = cursor_valid && g.encounters ? enc_at(cursor_world) : -1;
                sel_clear();
                if (e >= 0)
                    sel_add(e);
            }
        } else {
            select_region(&press_pane, FALSE, x0, y0, x1, y1, shift || ctrl);
        }
        return;
    }
    if (lasso_active) {
        lasso_active = FALSE;
        if (nlasso > 2)
            select_region(&press_pane, TRUE, 0, 0, 0, 0, shift || ctrl);
        return;
    }
    switch (g.tool) {
    case TL_RAISE: case TL_LOWER: case TL_SMOOTH: case TL_FLATTEN: case TL_TERRACE: case TL_NOISE: case TL_ERODE:
        stroke_reset();
        undo_commit(tool_name(g.tool));
        break;
    case TL_PAINT: case TL_ROAD: case TL_SCENE:
        undo_commit(tool_name(g.tool));
        break;
    case TL_SCATTER:
        undo_commit("Scatter");
        break;
    case TL_ERASE:
        undo_commit("Erase");
        break;
    case TL_SPAWN:
        undo_commit("Spawn cells");
        break;
    default:
        break;
    }
    (void)p;
    (void)press_mods;
    (void)lasso_pts_dummy;
    (void)erase_mode;
    (void)scatter_accum;
}

void tool_drop_asset(const Pane *p, int mx, int my, uint32_t id, BOOL weenie)
{
    V3 o, d, hit;
    if (!view_ray(p, mx, my, &o, &d) || !view_ground(o, d, &hit))
        return;
    uint32_t saved = asset_current;
    BOOL saved_w = asset_is_weenie;
    asset_current = id;
    asset_is_weenie = weenie;
    place_asset(hit, 0);
    asset_current = saved;
    asset_is_weenie = saved_w;
}

void world_apply_block_edit(Block *b)
{
    block_touch(b);
}

/* Sets a rectangle of vertices from a list of heights, row 0 being the southern edge. */
void terrain_set_heights(int gx0, int gy0, int w, int h, const float *z)
{
    for (int row = 0; row < h; ++row)
        for (int col = 0; col < w; ++col)
            set_vertex(gx0 + col, gy0 + row, z[(size_t)row * w + col]);
    block_touch_around(gx0 * CELL_METERS + w * 12.0f, gy0 * CELL_METERS + h * 12.0f, fmaxf((float)w, (float)h) * 12.0f + 24.0f);
    undo_commit("Import heightmap");
}
