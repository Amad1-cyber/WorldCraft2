/* The panels around the viewport: the tool strip, the tool options bar, the dock with its tabs
   (scene, properties, assets, land, sky, view, checks, map, help), the console and the command palette. */
#include "app.h"
#include <GL/gl.h>
#include <commdlg.h>

const char *const shading_names[SH_COUNT] = {"Textured", "Textured, unlit", "Flat colors", "Wireframe", "Height", "Ground type", "Slope", "Scenery slot",
                                             "Roads", "Object density", "Detail levels", "Overdraw"};

enum { TAB_SCENE, TAB_PROPS, TAB_ASSETS, TAB_LAND, TAB_SKY, TAB_VIEW, TAB_WORLD, TAB_CHECK, TAB_MAP, TAB_HELP, TAB_COUNT };
int ui_panel = TAB_SCENE;
static int tab_scroll[TAB_COUNT];

void app_open_panel(int panel) { ui_panel = panel; }

static const char *const tab_names[TAB_COUNT] = {"Scene", "Props", "Assets", "Land", "Sky", "View", "World", "Check", "Map", "Help"};

/* ---------- tool strip ---------- */

void ui_toolbar(Rect r)
{
    static const struct { const char *title; int first, last; } groups[] = {
        {"Transform", TL_SELECT, TL_SCALE}, {"Sculpt", TL_RAISE, TL_STAMP}, {"Paint", TL_PAINT, TL_SCENE},
        {"Objects", TL_PLACE, TL_SPLINE}, {"Gameplay", TL_MARKER, TL_SPAWN}, {"Measure", TL_RULER, TL_ANGLE}};
    ui_clip_push(r);
    lay_begin(r.x + S(6), r.y + S(4), r.w - S(12));
    for (int gi = 0; gi < 6; ++gi) {
        lay_header(groups[gi].title);
        for (int t = groups[gi].first; t <= groups[gi].last; t += 2) {
            Rect row = lay_row(S(26));
            for (int k = 0; k < 2; ++k) {
                if (t + k > groups[gi].last)
                    break;
                Rect c = lay_cols(row, k, 2);
                if (ui_button(c, tool_name(t + k), g.tool == t + k))
                    tool_set(t + k);
                ui_tooltip(c, tool_hint(t + k));
            }
        }
    }
    lay_skip(S(6));
    Rect row = lay_row(S(26));
    if (ui_button(lay_cols(row, 0, 2), "Undo", FALSE))
        undo_undo();
    if (ui_button(lay_cols(row, 1, 2), "Redo", FALSE))
        undo_redo();
    row = lay_row(S(26));
    if (ui_button(lay_cols(row, 0, 2), g.walk ? "Eject" : "Play", g.walk))
        cmd_exec("play");
    if (ui_button(lay_cols(row, 1, 2), "Focus", FALSE))
        cmd_exec("focus");
    ui_clip_pop();
}

/* ---------- tool options ---------- */

static Rect hrow;
static int hx;

static Rect hnext(int w)
{
    Rect r = {hx, hrow.y, S(w), hrow.h};
    hx += S(w) + S(5);
    return r;
}

void ui_options_bar(Rect r)
{
    hrow = (Rect){r.x + S(8), r.y + S(7), 0, r.h - S(14)};
    hx = hrow.x;
    ui_clip_push(r);
    char title[96];
    snprintf(title, sizeof(title), "%s", tool_name(g.tool));
    Rect t = hnext(78);
    ui_text_at(t.x, t.y + (t.h - S(15)) / 2, UI_ACCENT, title);
    int tool = g.tool;
    if (tool >= TL_RAISE && tool <= TL_ERODE) {
        ui_slider(hnext(150), "Radius m", &g.radius, 6, 400, "%.0f");
        ui_slider(hnext(140), "Strength", &g.strength, 1, 120, "%.0f");
        ui_slider(hnext(130), "Falloff", &g.falloff, 0, 1, "%.2f");
        if (tool == TL_FLATTEN) {
            ui_check(hnext(110), "Pick height", &g.flat_pick);
            if (!g.flat_pick)
                ui_number(hnext(120), "Height m", &g.flat_height, 1.0f, "%.0f");
        }
        if (tool == TL_TERRACE)
            ui_number(hnext(130), "Step m", &g.terrace_step, 0.5f, "%.1f");
        if (tool == TL_NOISE)
            ui_number(hnext(130), "Scale", &g.noise_scale, 0.1f, "%.1f");
    } else if (tool == TL_STAMP) {
        ui_cycle(hnext(120), "Shape", &g.stamp, stamp_names, stamp_count);
        ui_slider(hnext(150), "Radius m", &g.radius, 24, 600, "%.0f");
        ui_slider(hnext(150), "Height m", &g.stamp_height, -200, 300, "%.0f");
    } else if (tool == TL_PAINT || tool == TL_ROAD || tool == TL_SCENE) {
        ui_slider(hnext(150), "Radius m", &g.radius, 6, 300, "%.0f");
        ui_slider(hnext(130), "Hardness", &g.falloff, 0, 0.9f, "%.2f");
        if (tool == TL_PAINT) {
            Rect c = hnext(190);
            char name[48];
            snprintf(name, sizeof(name), "%s", terrain_name(g.paint_type));
            const char *names[1] = {name};
            int zero = 0;
            const GroundDesc *pd = ground_desc(g.paint_type);
            unsigned ptex = pd ? ground_tex(pd->tex, 0) : 0;
            float rgb[3];
            terrain_rgb(g.paint_type, rgb);
            if (ptex)
                ui_image(c.x, c.y, c.h, c.h, ptex);
            else
                ui_fill(c.x, c.y, c.h, c.h, 0xff000000u | (unsigned)(rgb[0] * 255) << 16 | (unsigned)(rgb[1] * 255) << 8 | (unsigned)(rgb[2] * 255));
            c.x += c.h + S(4);
            c.w -= c.h + S(4);
            if (ui_cycle(c, "", &zero, names, 1))
                g.paint_type = (g.paint_type + 1) % max(ed.region.nterrain, 1);
            ui_check(hnext(100), "With road", &g.paint_road);
        }
        if (tool == TL_ROAD) {
            float v = (float)g.road_value;
            if (ui_slider(hnext(130), "Road type", &v, 1, 3, "%.0f"))
                g.road_value = (int)(v + 0.5f);
        }
        if (tool == TL_SCENE) {
            float v = (float)g.scene_slot;
            if (ui_slider(hnext(150), "Scenery slot", &v, 0, 31, "%.0f"))
                g.scene_slot = (int)(v + 0.5f);
        }
    } else if (tool == TL_PLACE || tool == TL_SCATTER || tool == TL_ERASE) {
        char label[64];
        if (asset_current)
            snprintf(label, sizeof(label), "%s %08x", asset_is_weenie ? "class" : "model", asset_current);
        else
            snprintf(label, sizeof(label), "no asset chosen");
        Rect c = hnext(170);
        ui_text_clipped(c.x, c.y + (c.h - S(15)) / 2, c.w, asset_current ? UI_TEXT : UI_WARN, label);
        if (tool != TL_PLACE)
            ui_slider(hnext(140), "Radius m", &g.radius, 6, 300, "%.0f");
        if (tool == TL_SCATTER)
            ui_slider(hnext(130), "Density", &g.scatter_density, 0.05f, 3, "%.2f");
        ui_slider(hnext(140), "Turn jitter", &g.jitter_yaw, 0, 180, "%.0f");
        if (tool != TL_ERASE)
            ui_slider(hnext(140), "Size jitter", &g.jitter_scale, 0, 0.8f, "%.2f");
        ui_check(hnext(110), "On the slope", &g.align_normal);
        ui_check(hnext(100), "Grid snap", &g.snap_grid);
    } else if (tool == TL_SPLINE) {
        static const char *const modes[] = {"Objects along", "Road", "Both"};
        ui_cycle(hnext(150), "Mode", &g.spline_mode, modes, 3);
        ui_slider(hnext(130), "Spacing m", &g.spline_spacing, 0, 40, "%.1f");
        ui_slider(hnext(130), "Road width", &g.road_width, 4, 60, "%.0f");
        char points[48];
        snprintf(points, sizeof(points), "%d points", spline_points());
        Rect c = hnext(70);
        ui_text_at(c.x, c.y + (c.h - S(15)) / 2, UI_DIM, points);
        if (ui_button(hnext(70), "Finish", FALSE))
            spline_commit();
        if (ui_button(hnext(60), "Clear", FALSE))
            spline_clear();
    } else if (tool == TL_MARKER) {
        int kind = g.marker_kind - 1;
        if (ui_cycle(hnext(200), "Kind", &kind, marker_names + 1, MK_COUNT - 1))
            g.marker_kind = kind + 1;
        ui_slider(hnext(150), "Radius m", &g.marker_radius, 2, 200, "%.0f");
    } else if (tool == TL_SPAWN) {
        const Weenie *w = weenie_find(g.spawn_weenie);
        char label[96];
        snprintf(label, sizeof(label), "creature: %s", w ? w->name : "pick one in Assets (Classes)");
        Rect c = hnext(260);
        ui_text_clipped(c.x, c.y + (c.h - S(15)) / 2, c.w, w ? UI_TEXT : UI_WARN, label);
        ui_text_at(hnext(300).x, hrow.y + S(5), UI_DIM, "Alt removes. Spawns are per 24 m cell.");
    } else if (tool == TL_RULER || tool == TL_ANGLE) {
        ui_text_at(hnext(300).x, hrow.y + S(5), UI_DIM, "Click points on the ground; the result is in the console.");
    } else {
        ui_check(hnext(100), "Grid snap", &g.snap_grid);
        ui_check(hnext(100), "Surface", &g.snap_surface);
        ui_check(hnext(90), "Socket", &g.snap_socket);
        static const char *const spaces[] = {"World", "Local", "Parent"};
        ui_cycle(hnext(120), "Space", &g.space, spaces, 3);
        static const char *const pivots[] = {"Center", "First", "Cursor"};
        ui_cycle(hnext(120), "Pivot", &g.pivot, pivots, 3);
        ui_number(hnext(120), "Step m", &g.snap_move, 0.25f, "%.2f");
        if (tool == TL_SELECT) {
            static const char *const modes[] = {"Box / lasso", "Paint"};
            ui_cycle(hnext(150), "Select", &g.select_mode, modes, 2);
            static const char *const sources[] = {"Any kind", "Placed", "Static", "Building", "New", "Marker", "Spawn"};
            int s = g.filter_source + 1;
            if (ui_cycle(hnext(150), "Only", &s, sources, 7))
                g.filter_source = s - 1;
        }
    }
    ui_clip_pop();
    ui_frame(r.x, r.y + r.h - 1, r.w, 1, UI_LINE);
}

/* ---------- the dock ---------- */

typedef struct { int *items; int n; unsigned key; } Index;
static Index outliner;
static char search[48];
static int out_scroll, out_layer = -1;

static void row_text(Rect r, BOOL hov, BOOL on, uint32_t color, const char *text)
{
    if (on)
        ui_fill(r.x, r.y, r.w, r.h, 0xff4a3c16);
    else if (hov)
        ui_fill(r.x, r.y, r.w, r.h, UI_HOT);
    ui_text_clipped(r.x + S(6), r.y + (r.h - S(16)) / 2, r.w - S(10), color, text);
}

static void outliner_row(Rect r, int index, BOOL hov, BOOL on, void *context)
{
    (void)context;
    const Obj *o = &ed.obj[outliner.items[index]];
    if (o->flags & OF_SELECTED)
        on = TRUE;
    if (on)
        ui_fill(r.x, r.y, r.w, r.h, 0xff4a3c16);
    else if (hov)
        ui_fill(r.x, r.y, r.w, r.h, UI_HOT);
    uint32_t c = 0xff000000u | ed.layer_color[o->layer & 15];
    ui_fill(r.x + S(4), r.y + S(5), S(8), r.h - S(10), c);
    static const char *const tag[] = {"obj", "stat", "bldg", "new", "mark", "spwn"};
    char label[96];
    snprintf(label, sizeof(label), "%s%s", (o->flags & OF_LOCKED) ? "[lock] " : "", o->name);
    ui_text_clipped(r.x + S(18), r.y + (r.h - S(16)) / 2, r.w - S(70), (o->flags & OF_HIDDEN) ? UI_DIM : UI_TEXT, label);
    ui_text_at(r.x + r.w - S(44), r.y + (r.h - S(16)) / 2, UI_DIM, tag[o->source % 6]);
}

static void outliner_build(void)
{
    unsigned key = (unsigned)ed.nobj * 2654435761u ^ (unsigned)out_layer * 97u ^ (unsigned)undo_position() * 31u ^
                   (unsigned)undo_count() * 131u ^ (ed.layer_visible[5] ? 7u : 0u) ^ (unsigned)nsel * 17u;
    for (const char *p = search; *p; ++p)
        key = key * 33u + (unsigned char)*p;
    if (key == outliner.key && outliner.items)
        return;
    outliner.key = key;
    free(outliner.items);
    outliner.items = malloc((size_t)(ed.nobj + 1) * sizeof(int));
    outliner.n = 0;
    char needle[48];
    snprintf(needle, sizeof(needle), "%s", search);
    for (char *p = needle; *p; ++p)
        *p = (char)tolower((unsigned char)*p);
    for (int i = 0; outliner.items && i < ed.nobj; ++i) {
        const Obj *o = &ed.obj[i];
        if (!obj_live(o) || (o->source == SRC_ENC && !ed.layer_visible[5]))
            continue;
        if (out_layer >= 0 && o->layer != out_layer)
            continue;
        if (needle[0]) {
            char name[96];
            snprintf(name, sizeof(name), "%s %s", o->name, o->tag);
            for (char *p = name; *p; ++p)
                *p = (char)tolower((unsigned char)*p);
            if (!strstr(name, needle))
                continue;
        }
        outliner.items[outliner.n++] = i;
    }
}

static void tab_scene(Rect area)
{
    scroll_begin(area, &tab_scroll[TAB_SCENE]);
    lay_header("Layers");
    for (int l = 0; l < ed.nlayers; ++l) {
        Rect row = lay_row(S(22));
        Rect a = {row.x, row.y, S(22), row.h}, b = {row.x + S(24), row.y, S(22), row.h};
        BOOL vis = ed.layer_visible[l], lock = ed.layer_locked[l];
        if (ui_button(a, vis ? "o" : "-", vis))
            ed.layer_visible[l] = !vis;
        if (ui_button(b, lock ? "L" : ".", lock))
            ed.layer_locked[l] = !lock;
        ui_tooltip(a, "show or hide the layer");
        ui_tooltip(b, "lock the layer so it cannot be edited");
        int count = 0;
        for (int i = 0; i < ed.nobj; i += 1)
            count += ed.obj[i].layer == l && obj_live(&ed.obj[i]);
        ui_fill(row.x + S(50), row.y + S(4), S(8), row.h - S(8), 0xff000000u | ed.layer_color[l]);
        char text[64];
        snprintf(text, sizeof(text), "%s  (%d)", ed.layer_name[l], count);
        Rect name = {row.x + S(62), row.y, row.w - S(62) - S(60), row.h};
        if (ui_button(name, text, out_layer == l))
            out_layer = out_layer == l ? -1 : l;
        if (ui_button((Rect){row.x + row.w - S(56), row.y, S(56), row.h}, "Select", FALSE))
            sel_in_layer(l);
    }
    if (ed.nlayers < MAX_LAYERS && ui_button(lay_row(S(22)), "New layer", FALSE)) {
        int l = ed.nlayers++;
        snprintf(ed.layer_name[l], sizeof(ed.layer_name[l]), "Layer %d", l + 1);
        ed.layer_color[l] = 0xa0c0ff;
        ed.layer_visible[l] = TRUE;
    }
    lay_header("Outliner");
    Rect r = lay_row(S(24));
    ui_text_field(r, "outliner-search", search, sizeof(search));
    if (!search[0] && !ui_focus_active())
        ui_text_at(r.x + S(8), r.y + S(4), UI_DIM, "search by name or tag");
    outliner_build();
    char count[64];
    snprintf(count, sizeof(count), "%d shown, %d selected", outliner.n, nsel);
    ui_label(lay_row(S(18)), UI_DIM, count);
    Rect list = lay_row(S(360));
    int clicked = ui_list(list, outliner.n, &out_scroll, -1, S(22), outliner_row, NULL);
    if (clicked >= 0) {
        int i = outliner.items[clicked];
        if (ui_mods & 2)
            sel_toggle(i);
        else if (ui_mods & 1)
            sel_add(i);
        else {
            sel_clear();
            sel_add(i);
        }
        if (mouse.dbl)
            cmd_exec("focus");
    }
    Rect row = lay_row(S(24));
    if (ui_button(lay_cols(row, 0, 3), "Select all", FALSE))
        sel_all();
    if (ui_button(lay_cols(row, 1, 3), "Invert", FALSE))
        sel_invert();
    if (ui_button(lay_cols(row, 2, 3), "None", FALSE))
        sel_clear();
    row = lay_row(S(24));
    if (ui_button(lay_cols(row, 0, 3), "Hide", FALSE))
        sel_hide();
    if (ui_button(lay_cols(row, 1, 3), "Isolate", FALSE))
        sel_isolate();
    if (ui_button(lay_cols(row, 2, 3), "Show all", FALSE))
        sel_unhide_all();
    row = lay_row(S(24));
    if (ui_button(lay_cols(row, 0, 3), "Lock", FALSE))
        sel_lock(TRUE);
    if (ui_button(lay_cols(row, 1, 3), "Unlock", FALSE))
        sel_lock(FALSE);
    if (ui_button(lay_cols(row, 2, 3), "Same kind", FALSE))
        sel_same_model();
    row = lay_row(S(24));
    if (ui_button(lay_cols(row, 0, 2), "Group", FALSE))
        sel_group();
    if (ui_button(lay_cols(row, 1, 2), "Ungroup", FALSE))
        sel_ungroup();
    scroll_end(area, &tab_scroll[TAB_SCENE]);
}

/* ----- properties ----- */

static void tab_props(Rect area)
{
    scroll_begin(area, &tab_scroll[TAB_PROPS]);
    if (!nsel) {
        ui_label(lay_row(S(22)), UI_DIM, "Nothing is selected.");
        ui_label(lay_row(S(22)), UI_DIM, "Click an object, or drag a box around some.");
        scroll_end(area, &tab_scroll[TAB_PROPS]);
        return;
    }
    Obj *o = &ed.obj[sel[0]];
    char text[160];
    if (nsel > 1)
        snprintf(text, sizeof(text), "%d objects selected (first shown)", nsel);
    else
        snprintf(text, sizeof(text), "%s", "1 object selected");
    lay_header(text);
    Rect r = lay_row(S(24));
    char name[NAME_LEN];
    snprintf(name, sizeof(name), "%s", o->name);
    if (ui_text_field(r, "prop-name", name, sizeof(name)) || (ui_focus_active() && 0)) {
        for (int i = 0; i < nsel; ++i)
            snprintf(ed.obj[sel[i]].name, NAME_LEN, "%s", name);
    } else if (strcmp(name, o->name)) {
        snprintf(o->name, NAME_LEN, "%s", name);
    }
    static const char *const sources[] = {"placed by the server", "static in the landscape", "building", "added by you", "marker", "spawn cell"};
    snprintf(text, sizeof(text), "%s    guid %08x", sources[o->source % 6], o->guid);
    ui_label(lay_row(S(18)), UI_DIM, text);
    if (o->weenie) {
        const Weenie *w = weenie_find(o->weenie);
        snprintf(text, sizeof(text), "class %u  %s", o->weenie, w ? w->klass : "");
        ui_label(lay_row(S(18)), UI_DIM, text);
    }
    if (o->model) {
        snprintf(text, sizeof(text), "model %08x", o->model);
        ui_label(lay_row(S(18)), UI_DIM, text);
    }
    int layer = o->layer;
    static const char *layer_names[MAX_LAYERS];
    for (int i = 0; i < ed.nlayers; ++i)
        layer_names[i] = ed.layer_name[i];
    if (ui_cycle(lay_row(S(24)), "Layer", &layer, layer_names, ed.nlayers))
        sel_set_layer(layer);
    r = lay_row(S(24));
    char tag[TAG_LEN];
    snprintf(tag, sizeof(tag), "%s", o->tag);
    if (ui_text_field(r, "prop-tag", tag, sizeof(tag)))
        for (int i = 0; i < nsel; ++i)
            snprintf(ed.obj[sel[i]].tag, TAG_LEN, "%s", tag);
    else if (strcmp(tag, o->tag))
        for (int i = 0; i < nsel; ++i)
            snprintf(ed.obj[sel[i]].tag, TAG_LEN, "%s", tag);
    if (!tag[0] && !ui_focus_active())
        ui_text_at(r.x + S(8), r.y + S(4), UI_DIM, "tag (for searching and exports)");
    Rect row = lay_row(S(22));
    BOOL locked = (o->flags & OF_LOCKED) != 0, hidden = (o->flags & OF_HIDDEN) != 0;
    if (ui_check(lay_cols(row, 0, 2), "Locked", &locked))
        for (int i = 0; i < nsel; ++i)
            ed.obj[sel[i]].flags = (uint16_t)(locked ? (ed.obj[sel[i]].flags | OF_LOCKED) : (ed.obj[sel[i]].flags & ~OF_LOCKED));
    if (ui_check(lay_cols(row, 1, 2), "Hidden", &hidden))
        for (int i = 0; i < nsel; ++i)
            ed.obj[sel[i]].flags = (uint16_t)(hidden ? (ed.obj[sel[i]].flags | OF_HIDDEN) : (ed.obj[sel[i]].flags & ~OF_HIDDEN));

    lay_header("Transform");
    V3 w = nsel > 1 ? sel_center() : obj_world(o);
    float x = w.x, y = w.y, z = w.z;
    BOOL moved = FALSE;
    row = lay_row(S(24));
    moved |= ui_number(lay_cols(row, 0, 3), "X", &x, 0.25f, "%.2f");
    moved |= ui_number(lay_cols(row, 1, 3), "Y", &y, 0.25f, "%.2f");
    moved |= ui_number(lay_cols(row, 2, 3), "Z", &z, 0.25f, "%.2f");
    if (moved) {
        V3 delta = v3(x - w.x, y - w.y, z - w.z);
        for (int i = 0; i < nsel; ++i) {
            Obj *ob = &ed.obj[sel[i]];
            if (ob->flags & OF_LOCKED)
                continue;
            if (ob->source == SRC_BUILDING && g.lock_buildings)
                continue;
            obj_set_world(ob, vadd(obj_world(ob), delta));
        }
        objects_reindex();
    }
    float yaw, pitch, roll;
    q_to_euler(o->rot, &yaw, &pitch, &roll);
    float yaw0 = yaw, pitch0 = pitch, roll0 = roll;
    row = lay_row(S(24));
    BOOL turned = FALSE;
    turned |= ui_number(lay_cols(row, 0, 3), "Yaw", &yaw, 0.5f, "%.1f");
    turned |= ui_number(lay_cols(row, 1, 3), "Pitch", &pitch, 0.5f, "%.1f");
    turned |= ui_number(lay_cols(row, 2, 3), "Roll", &roll, 0.5f, "%.1f");
    if (turned) {
        for (int i = 0; i < nsel; ++i) {
            Obj *ob = &ed.obj[sel[i]];
            if ((ob->flags & OF_LOCKED) || (ob->source == SRC_BUILDING && g.lock_buildings))
                continue;
            float a, b, c;
            q_to_euler(ob->rot, &a, &b, &c);
            ob->rot = q_from_euler(a + (yaw - yaw0), b + (pitch - pitch0), c + (roll - roll0));
        }
    }
    float scale = o->scale;
    if (ui_number(lay_row(S(24)), "Scale (preview only)", &scale, 0.01f, "%.2f"))
        for (int i = 0; i < nsel; ++i)
            ed.obj[sel[i]].scale = clampf(scale, 0.05f, 20.0f);
    snprintf(text, sizeof(text), "block %04X   cell %04X   %s", o->block, o->cell, o->parent ? "linked to a parent" : "");
    ui_label(lay_row(S(18)), UI_DIM, text);
    if (o->source == SRC_MARK) {
        float radius = o->scale;
        if (ui_number(lay_row(S(24)), "Radius m", &radius, 0.5f, "%.1f"))
            for (int i = 0; i < nsel; ++i)
                ed.obj[sel[i]].scale = clampf(radius, 1, 500);
        int kind = (int)o->weenie - 1;
        if (kind >= 0 && ui_cycle(lay_row(S(24)), "Kind", &kind, marker_names + 1, MK_COUNT - 1))
            for (int i = 0; i < nsel; ++i)
                if (ed.obj[sel[i]].source == SRC_MARK)
                    ed.obj[sel[i]].weenie = (uint32_t)kind + 1;
    }
    if (o->source == SRC_DB) {
        float parent = (float)o->parent;
        if (ui_number(lay_row(S(24)), "Linked parent guid", &parent, 1.0f, "%.0f"))
            o->parent = (uint32_t)parent;
    }
    lay_header("Actions");
    row = lay_row(S(24));
    if (ui_button(lay_cols(row, 0, 3), "Drop", FALSE))
        sel_drop();
    if (ui_button(lay_cols(row, 1, 3), "Slope", FALSE))
        sel_align_normal();
    if (ui_button(lay_cols(row, 2, 3), "Delete", FALSE))
        sel_delete();
    row = lay_row(S(24));
    if (ui_button(lay_cols(row, 0, 3), "Jitter", FALSE))
        sel_jitter();
    if (ui_button(lay_cols(row, 1, 3), "Snap", FALSE))
        sel_snap_grid();
    if (ui_button(lay_cols(row, 2, 3), "Focus", FALSE))
        cmd_exec("focus");
    row = lay_row(S(24));
    if (ui_button(lay_cols(row, 0, 2), "Mirror east-west", FALSE))
        sel_mirror(0);
    if (ui_button(lay_cols(row, 1, 2), "Mirror north-south", FALSE))
        sel_mirror(1);
    lay_header("Duplicate");
    row = lay_row(S(24));
    ui_number(lay_cols(row, 0, 2), "Copies", &g.dup_count, 0.1f, "%.0f");
    ui_number(lay_cols(row, 1, 2), "Gap m", &g.dup_gap, 0.1f, "%.1f");
    row = lay_row(S(24));
    if (ui_button(lay_cols(row, 0, 3), "Line east", FALSE))
        sel_duplicate_line((int)g.dup_count, v3(g.dup_gap, 0, 0));
    if (ui_button(lay_cols(row, 1, 3), "Line north", FALSE))
        sel_duplicate_line((int)g.dup_count, v3(0, g.dup_gap, 0));
    if (ui_button(lay_cols(row, 2, 3), "Circle", FALSE))
        sel_duplicate_circle((int)g.dup_count, g.dup_gap * g.dup_count / 6.2831853f);
    row = lay_row(S(24));
    if (ui_button(lay_cols(row, 0, 1), "Grid (copies x copies)", FALSE))
        sel_duplicate_grid((int)g.dup_count, (int)g.dup_count, g.dup_gap, g.dup_gap);
    scroll_end(area, &tab_scroll[TAB_PROPS]);
}

/* ----- assets ----- */

typedef struct { uint32_t id; int count; } Used;
static Used *used;
static int nused, used_for_objects = -1;
static int asset_mode, asset_scroll, asset_selected = -1;
static char asset_search[48];
static int *weenie_view, nweenie_view;
static unsigned weenie_key;
static char prefab_names[64][48];
static int nprefab;
static char prefab_name[40] = "prefab";

static int used_order(const void *a, const void *b)
{
    const Used *x = a, *y = b;
    return x->id < y->id ? -1 : x->id > y->id;
}

static int used_by_count(const void *a, const void *b)
{
    const Used *x = a, *y = b;
    return y->count - x->count;
}

static void build_used(void)
{
    if (used_for_objects == ed.nobj && used)
        return;
    free(used);
    used = malloc((size_t)(ed.nobj + 1) * sizeof(Used));
    nused = 0;
    int n = 0;
    for (int i = 0; used && i < ed.nobj; ++i)
        if ((ed.obj[i].source == SRC_STATIC || ed.obj[i].source == SRC_NEW) && ed.obj[i].model && obj_live(&ed.obj[i]))
            used[n++] = (Used){ed.obj[i].model, 1};
    if (used) {
        qsort(used, (size_t)n, sizeof(Used), used_order);
        for (int i = 0; i < n; ++i) {
            if (nused && used[nused - 1].id == used[i].id)
                ++used[nused - 1].count;
            else
                used[nused++] = used[i];
        }
        qsort(used, (size_t)nused, sizeof(Used), used_by_count);
    }
    used_for_objects = ed.nobj;
}

static void build_weenie_view(void)
{
    unsigned key = 2166136261u;
    for (const char *p = asset_search; *p; ++p)
        key = (key ^ (unsigned char)*p) * 16777619u;
    key ^= (unsigned)ed.nweenie;
    if (key == weenie_key && weenie_view)
        return;
    weenie_key = key;
    free(weenie_view);
    weenie_view = malloc((size_t)(ed.nweenie + 1) * sizeof(int));
    nweenie_view = 0;
    char needle[48];
    snprintf(needle, sizeof(needle), "%s", asset_search);
    for (char *p = needle; *p; ++p)
        *p = (char)tolower((unsigned char)*p);
    for (int i = 0; weenie_view && i < ed.nweenie; ++i) {
        const Weenie *w = &ed.weenie[i];
        if (!w->setup)
            continue;
        if (needle[0]) {
            char hay[120];
            snprintf(hay, sizeof(hay), "%s %s %u", w->name, w->klass, w->id);
            for (char *p = hay; *p; ++p)
                *p = (char)tolower((unsigned char)*p);
            if (!strstr(hay, needle))
                continue;
        }
        weenie_view[nweenie_view++] = i;
    }
}

static void asset_row_common(Rect r, BOOL hov, BOOL on, uint32_t model, const char *line1, const char *line2)
{
    if (on)
        ui_fill(r.x, r.y, r.w, r.h, 0xff4a3c16);
    else if (hov)
        ui_fill(r.x, r.y, r.w, r.h, UI_HOT);
    ui_fill(r.x + S(3), r.y + S(3), r.h - S(6), r.h - S(6), 0xff0c0f13);
    if (model) {
        static float spin;
        spin = fmodf(spin + 0.02f, 360.0f);
        view_draw_mesh_thumb(model, r.x + S(3), r.y + S(3), r.h - S(6), r.h - S(6), 30.0f + (hov ? (float)(GetTickCount() / 20 % 360) : 0));
        ui_clip_push(r);
        ui_clip_pop();
    }
    ui_text_clipped(r.x + r.h + S(2), r.y + S(7), r.w - r.h - S(6), UI_TEXT, line1);
    ui_text_clipped(r.x + r.h + S(2), r.y + S(7) + S(17), r.w - r.h - S(6), UI_DIM, line2);
}

static void static_row(Rect r, int i, BOOL hov, BOOL on, void *ctx)
{
    (void)ctx;
    char a[64], b[64];
    snprintf(a, sizeof(a), "model %08x", used[i].id);
    snprintf(b, sizeof(b), "used %d times in the world", used[i].count);
    asset_row_common(r, hov, on, used[i].id, a, b);
    if (hov && mouse.down[0] && (abs(mouse.dx) + abs(mouse.dy) > 4) && !asset_drag) {
        asset_drag = 1;
        asset_drag_id = used[i].id;
        asset_drag_weenie = FALSE;
    }
}

static void weenie_row(Rect r, int i, BOOL hov, BOOL on, void *ctx)
{
    (void)ctx;
    const Weenie *w = &ed.weenie[weenie_view[i]];
    char b[96];
    snprintf(b, sizeof(b), "class %u  %s", w->id, w->klass);
    asset_row_common(r, hov, on, w->setup, w->name, b);
    if (hov && mouse.down[0] && (abs(mouse.dx) + abs(mouse.dy) > 4) && !asset_drag) {
        asset_drag = 1;
        asset_drag_id = w->id;
        asset_drag_weenie = TRUE;
    }
}

static void prefab_row(Rect r, int i, BOOL hov, BOOL on, void *ctx)
{
    (void)ctx;
    row_text(r, hov, on, UI_TEXT, prefab_names[i]);
}

static void tab_assets(Rect area)
{
    scroll_begin(area, &tab_scroll[TAB_ASSETS]);
    static const char *const modes[] = {"Models in the world", "Server classes", "Prefabs"};
    ui_cycle(lay_row(S(24)), "Browse", &asset_mode, modes, 3);
    Rect r = lay_row(S(24));
    ui_text_field(r, "asset-search", asset_search, sizeof(asset_search));
    if (!asset_search[0] && !ui_focus_active())
        ui_text_at(r.x + S(8), r.y + S(4), UI_DIM, "search");
    Rect list = lay_row(S(330));
    if (asset_mode == 0) {
        build_used();
        int c = ui_list(list, nused, &asset_scroll, asset_selected, S(52), static_row, NULL);
        if (c >= 0) {
            asset_selected = c;
            asset_current = used[c].id;
            asset_is_weenie = FALSE;
            if (mouse.dbl && npalette < 8) {
                palette[npalette] = asset_current;
                palette_weenie[npalette++] = FALSE;
            }
        }
    } else if (asset_mode == 1) {
        build_weenie_view();
        int c = ui_list(list, nweenie_view, &asset_scroll, asset_selected, S(52), weenie_row, NULL);
        if (c >= 0) {
            asset_selected = c;
            asset_current = ed.weenie[weenie_view[c]].id;
            asset_is_weenie = TRUE;
            g.spawn_weenie = asset_current;
            if (mouse.dbl && npalette < 8) {
                palette[npalette] = asset_current;
                palette_weenie[npalette++] = TRUE;
            }
        }
    } else {
        nprefab = prefab_list(prefab_names, 64);
        int c = ui_list(list, nprefab, &asset_scroll, asset_selected, S(24), prefab_row, NULL);
        if (c >= 0)
            asset_selected = c;
    }
    char text[96];
    if (asset_mode == 2) {
        Rect row = lay_row(S(24));
        if (ui_button(lay_cols(row, 0, 2), "Place at cursor", FALSE) && asset_selected >= 0 && asset_selected < nprefab && cursor_valid)
            prefab_place(prefab_names[asset_selected], cursor_world, 0);
        if (ui_button(lay_cols(row, 1, 2), "Save selection", FALSE))
            prefab_save(prefab_name);
        ui_text_field(lay_row(S(24)), "prefab-name", prefab_name, sizeof(prefab_name));
    } else {
        snprintf(text, sizeof(text), "chosen: %s", asset_current ? (asset_is_weenie ? "a server class" : "a model") : "nothing");
        ui_label(lay_row(S(20)), UI_DIM, text);
        Rect row = lay_row(S(24));
        if (ui_button(lay_cols(row, 0, 3), "Add to palette", FALSE) && asset_current && npalette < 8) {
            palette[npalette] = asset_current;
            palette_weenie[npalette++] = asset_is_weenie;
        }
        if (ui_button(lay_cols(row, 1, 3), "Clear palette", FALSE))
            npalette = 0;
        if (ui_button(lay_cols(row, 2, 3), "Replace selection", FALSE) && asset_current)
            sel_replace(asset_current, asset_is_weenie);
        ui_check(lay_row(S(22)), "Pick from the palette at random", &g.random_pick);
        lay_header("Palette (used by Scatter and Spline)");
        for (int i = 0; i < npalette; ++i) {
            Rect pr = lay_row(S(22));
            snprintf(text, sizeof(text), "%s %u", palette_weenie[i] ? "class" : "model", palette[i]);
            if (!palette_weenie[i])
                snprintf(text, sizeof(text), "model %08x", palette[i]);
            Rect a = {pr.x, pr.y, pr.w - S(26), pr.h};
            if (ui_button(a, text, palette[i] == asset_current))
                asset_current = palette[i], asset_is_weenie = palette_weenie[i];
            if (ui_button((Rect){pr.x + pr.w - S(24), pr.y, S(24), pr.h}, "x", FALSE)) {
                memmove(palette + i, palette + i + 1, (size_t)(npalette - i - 1) * sizeof(palette[0]));
                memmove(palette_weenie + i, palette_weenie + i + 1, (size_t)(npalette - i - 1) * sizeof(palette_weenie[0]));
                --npalette;
                --i;
            }
        }
        if (!npalette)
            ui_label(lay_row(S(20)), UI_DIM, "Double-click an asset to add it here.");
    }
    scroll_end(area, &tab_scroll[TAB_ASSETS]);
}

/* ----- land ----- */

static int type_scroll;
static char heightmap_name[40] = "heightmap";
static int hm_size = 1;

static void type_row(Rect r, int i, BOOL hov, BOOL on, void *ctx)
{
    (void)ctx;
    if (on)
        ui_fill(r.x, r.y, r.w, r.h, 0xff4a3c16);
    else if (hov)
        ui_fill(r.x, r.y, r.w, r.h, UI_HOT);
    const GroundDesc *d = ground_desc(i);
    unsigned tex = d ? ground_tex(d->tex, 0) : 0;
    if (tex) {
        ui_image(r.x + S(4), r.y + S(2), r.h - S(4), r.h - S(4), tex);
    } else {
        float rgb[3];
        terrain_rgb(i, rgb);
        ui_fill(r.x + S(4), r.y + S(2), r.h - S(4), r.h - S(4), 0xff000000u | (unsigned)(rgb[0] * 255) << 16 | (unsigned)(rgb[1] * 255) << 8 | (unsigned)(rgb[2] * 255));
    }
    ui_text_clipped(r.x + r.h + S(6), r.y + (r.h - S(16)) / 2, r.w - r.h - S(10), UI_TEXT, terrain_name(i));
}

static void tab_land(Rect area)
{
    scroll_begin(area, &tab_scroll[TAB_LAND]);
    lay_header("Brush");
    ui_slider(lay_row(S(22)), "Radius m", &g.radius, 6, 600, "%.0f");
    ui_slider(lay_row(S(22)), "Strength", &g.strength, 1, 120, "%.0f");
    ui_slider(lay_row(S(22)), "Falloff", &g.falloff, 0, 1, "%.2f");
    Rect row = lay_row(S(22));
    ui_check(lay_cols(row, 0, 2), "Flatten to pick", &g.flat_pick);
    ui_number(lay_cols(row, 1, 2), "Height", &g.flat_height, 1.0f, "%.0f");
    row = lay_row(S(22));
    ui_number(lay_cols(row, 0, 2), "Terrace step", &g.terrace_step, 0.5f, "%.1f");
    ui_number(lay_cols(row, 1, 2), "Noise scale", &g.noise_scale, 0.1f, "%.1f");
    lay_header("Ground types");
    Rect list = lay_row(S(210));
    int c = ui_list(list, ed.region.nterrain, &type_scroll, g.paint_type, S(30), type_row, NULL);
    if (c >= 0) {
        g.paint_type = c;
        tool_set(TL_PAINT);
    }
    row = lay_row(S(22));
    float v = (float)g.scene_slot;
    if (ui_slider(lay_cols(row, 0, 2), "Slot", &v, 0, 31, "%.0f"))
        g.scene_slot = (int)(v + 0.5f);
    v = (float)g.road_value;
    if (ui_slider(lay_cols(row, 1, 2), "Road", &v, 0, 3, "%.0f"))
        g.road_value = (int)(v + 0.5f);
    if (g.paint_type >= 0 && g.paint_type < ed.region.nterrain) {
        char text[96];
        snprintf(text, sizeof(text), "slot %d grows scene type %u here", g.scene_slot, ed.region.terrain[g.paint_type].scene[g.scene_slot & 31]);
        ui_label(lay_row(S(18)), UI_DIM, text);
    }
    lay_header("Stamps");
    row = lay_row(S(24));
    ui_cycle(lay_cols(row, 0, 2), "Shape", &g.stamp, stamp_names, stamp_count);
    if (ui_button(lay_cols(row, 1, 2), "Use stamp tool", g.tool == TL_STAMP))
        tool_set(TL_STAMP);
    ui_slider(lay_row(S(22)), "Stamp height m", &g.stamp_height, -200, 300, "%.0f");
    lay_header("Automatic texturing");
    row = lay_row(S(24));
    if (ui_button(lay_cols(row, 0, 2), "At cursor", FALSE) && cursor_valid)
        terrain_auto_texture(cursor_world, g.radius * 2);
    if (ui_button(lay_cols(row, 1, 2), "Whole landblock", FALSE) && cursor_valid)
        terrain_auto_texture(v3(floorf(cursor_world.x / BLOCK_METERS) * BLOCK_METERS + 96, floorf(cursor_world.y / BLOCK_METERS) * BLOCK_METERS + 96, 0), 120);
    ui_label(lay_row(S(34)), UI_DIM, "Steep ground becomes rock, high ground snow, low ground sand, flat ground a mix of grasses.");
    lay_header("Landblock under the cursor");
    int block = cursor_valid ? ((int)(cursor_world.x / BLOCK_METERS) << 8 | (int)(cursor_world.y / BLOCK_METERS)) : -1;
    char text[96];
    snprintf(text, sizeof(text), block >= 0 ? "landblock %04X" : "move the mouse over the land", block);
    ui_label(lay_row(S(18)), UI_TEXT, text);
    if (block >= 0 && block < 65536) {
        row = lay_row(S(24));
        if (ui_button(lay_cols(row, 0, 3), "Flatten", FALSE))
            terrain_flatten_block(block);
        if (ui_button(lay_cols(row, 1, 3), "Smooth", FALSE))
            terrain_smooth_block(block, 2);
        if (ui_button(lay_cols(row, 2, 3), "Erode", FALSE))
            terrain_erode_block(block, 3);
        row = lay_row(S(24));
        if (ui_button(lay_cols(row, 0, 2), "Add noise", FALSE))
            terrain_noise_block(block, 6.0f);
        if (ui_button(lay_cols(row, 1, 2), "Fill with ground type", FALSE))
            terrain_fill_block(block, g.paint_type);
    }
    lay_header("Heightmap files");
    ui_text_field(lay_row(S(24)), "hm-name", heightmap_name, sizeof(heightmap_name));
    static const char *const sizes[] = {"This landblock", "5 x 5 around it", "The whole world"};
    ui_cycle(lay_row(S(24)), "Area", &hm_size, sizes, 3);
    row = lay_row(S(24));
    if (ui_button(lay_cols(row, 0, 2), "Export RAW + PNG", FALSE) && cursor_valid) {
        int bx = (int)(cursor_world.x / BLOCK_METERS), by = (int)(cursor_world.y / BLOCK_METERS), r = hm_size == 0 ? 0 : 2;
        char report[300];
        if (hm_size == 2)
            heightmap_export(heightmap_name, 0, 0, 254, 254, report, sizeof(report));
        else
            heightmap_export(heightmap_name, max(bx - r, 0), max(by - r, 0), min(bx + r, 254), min(by + r, 254), report, sizeof(report));
        app_toast("%s", report);
    }
    if (ui_button(lay_cols(row, 1, 2), "Import RAW/BMP at cursor", FALSE) && cursor_valid) {
        wchar_t file[ED_PATH] = L"";
        OPENFILENAMEW ofn = {sizeof(ofn)};
        ofn.lpstrFilter = L"Heightmaps (*.raw;*.r16;*.bmp)\0*.raw;*.r16;*.bmp\0All files\0*.*\0";
        ofn.lpstrFile = file;
        ofn.nMaxFile = ED_PATH;
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
        if (GetOpenFileNameW(&ofn)) {
            char report[300];
            heightmap_import(file, (int)(cursor_world.x / BLOCK_METERS), (int)(cursor_world.y / BLOCK_METERS), report, sizeof(report));
            app_toast("%s", report);
        }
    }
    ui_label(lay_row(S(34)), UI_DIM, "Files go to editor\\out\\heightmaps. 16-bit values are meters x 64.");
    scroll_end(area, &tab_scroll[TAB_LAND]);
}

/* ----- sky ----- */

static int sky_band;

static void band_write(int w, int b)
{
    Band *band = &ed.region.weather[w].band[b];
    BYTE *raw = ed.region.raw + band->at;
    if (band->at + 44 > ed.region.size)
        return;
    memcpy(raw, &band->begin, 4);
    memcpy(raw + 4, &band->sun, 4);
    memcpy(raw + 8, &band->heading, 4);
    memcpy(raw + 12, &band->pitch, 4);
    put_word(raw + 16, band->sun_color);
    memcpy(raw + 20, &band->ambient, 4);
    put_word(raw + 24, band->ambient_color);
    memcpy(raw + 28, &band->fog_min, 4);
    memcpy(raw + 32, &band->fog_max, 4);
    put_word(raw + 36, band->fog_color);
    project_dirty = TRUE;
}

/* Sets one number of one keyframe: sky <weather> <keyframe> <field> <value>, for scripts. */
BOOL sky_set_field(int w, int b, const char *field, float v)
{
    if (w < 0 || w >= ed.region.nweather || b < 0 || b >= ed.region.weather[w].nbands)
        return FALSE;
    Band *band = &ed.region.weather[w].band[b];
    if (!_stricmp(field, "begin")) band->begin = v;
    else if (!_stricmp(field, "sun")) band->sun = v;
    else if (!_stricmp(field, "heading")) band->heading = v;
    else if (!_stricmp(field, "pitch")) band->pitch = v;
    else if (!_stricmp(field, "ambient")) band->ambient = v;
    else if (!_stricmp(field, "fogmin")) band->fog_min = v;
    else if (!_stricmp(field, "fogmax")) band->fog_max = v;
    else return FALSE;
    band_write(w, b);
    return TRUE;
}

static BOOL color_edit(const char *label, uint32_t *argb)
{
    float c[3] = {(float)((*argb >> 16) & 255), (float)((*argb >> 8) & 255), (float)(*argb & 255)};
    BOOL changed = FALSE;
    Rect row = lay_row(S(22));
    Rect sw = {row.x, row.y, S(26), row.h};
    ui_fill(sw.x, sw.y, sw.w, sw.h, 0xff000000u | *argb);
    ui_frame(sw.x, sw.y, sw.w, sw.h, UI_LINE);
    Rect rest = {row.x + S(30), row.y, row.w - S(30), row.h};
    ui_label(rest, UI_TEXT, label);
    row = lay_row(S(20));
    char id[48];
    for (int k = 0; k < 3; ++k) {
        snprintf(id, sizeof(id), "%s-%c", label, "RGB"[k]);
        char shown[8] = {"RGB"[k], 0};
        changed |= ui_slider(lay_cols(row, k, 3), shown, &c[k], 0, 255, "%.0f");
        (void)id;
    }
    if (changed)
        *argb = 0xff000000u | (unsigned)c[0] << 16 | (unsigned)c[1] << 8 | (unsigned)c[2];
    return changed;
}

static void tab_sky(Rect area)
{
    scroll_begin(area, &tab_scroll[TAB_SKY]);
    lay_header("Day and weather");
    ui_slider(lay_row(S(24)), "Time of day", &g.tod, 0, 0.9999f, "%.3f");
    char text[64];
    snprintf(text, sizeof(text), "about %02d:%02d on a 24 hour clock", (int)(g.tod * 24), (int)(fmodf(g.tod * 24 * 60, 60)));
    ui_label(lay_row(S(18)), UI_DIM, text);
    Rect row = lay_row(S(24));
    ui_check(lay_cols(row, 0, 2), "Run the day", &g.tod_play);
    ui_slider(lay_cols(row, 1, 2), "Speed", &g.tod_speed, 0.002f, 0.2f, "%.3f");
    static const char *names[MAX_GROUPS];
    for (int i = 0; i < ed.region.nweather; ++i)
        names[i] = ed.region.weather[i].name;
    if (ui_cycle(lay_row(S(24)), "Weather", &g.weather, names, max(ed.region.nweather, 1)))
        sky_band = 0;
    row = lay_row(S(24));
    ui_check(lay_cols(row, 0, 2), "Fog", &g.fog);
    ui_check(lay_cols(row, 1, 2), "Sky", &g.sky);
    ui_slider(lay_row(S(22)), "Exposure (view only)", &g.exposure, 0.3f, 2.0f, "%.2f");
    if (g.weather >= 0 && g.weather < ed.region.nweather) {
        Weather *w = &ed.region.weather[g.weather];
        lay_header("Keyframes of this weather");
        for (int i = 0; i < w->nbands; ++i) {
            char label[96];
            snprintf(label, sizeof(label), "%d: begins %.3f  sun %.2f  fog %.0f-%.0f", i, w->band[i].begin, w->band[i].sun, w->band[i].fog_min, w->band[i].fog_max);
            Rect r = lay_row(S(20));
            if (ui_button(r, label, sky_band == i)) {
                sky_band = i;
                g.tod = w->band[i].begin + 0.001f;
            }
        }
        if (sky_band >= w->nbands)
            sky_band = 0;
        Band *b = &w->band[sky_band];
        BOOL changed = FALSE;
        lay_header("Edit the selected keyframe");
        changed |= ui_slider(lay_row(S(22)), "Begins at", &b->begin, 0, 1, "%.3f");
        changed |= ui_slider(lay_row(S(22)), "Sun strength", &b->sun, 0, 1.5f, "%.2f");
        changed |= ui_slider(lay_row(S(22)), "Sun heading", &b->heading, 0, 360, "%.0f");
        changed |= ui_slider(lay_row(S(22)), "Sun height angle", &b->pitch, 0, 90, "%.1f");
        changed |= ui_slider(lay_row(S(22)), "Ambient", &b->ambient, 0, 1.5f, "%.2f");
        changed |= ui_slider(lay_row(S(22)), "Fog starts m", &b->fog_min, 0, 3000, "%.0f");
        changed |= ui_slider(lay_row(S(22)), "Fog ends m", &b->fog_max, 50, 8000, "%.0f");
        changed |= color_edit("Sun color", &b->sun_color);
        changed |= color_edit("Ambient color", &b->ambient_color);
        changed |= color_edit("Fog and horizon color", &b->fog_color);
        if (changed)
            band_write(g.weather, sky_band);
        Rect r2 = lay_row(S(24));
        if (ui_button(lay_cols(r2, 0, 2), "Reset all sky edits", FALSE) && ed.region_base && ed.region_base_size == ed.region.size) {
            memcpy(ed.region.raw, ed.region_base, ed.region.size);
            for (int wi = 0; wi < ed.region.nweather; ++wi)
                for (int bi = 0; bi < ed.region.weather[wi].nbands; ++bi) {
                    Band *bd = &ed.region.weather[wi].band[bi];
                    const BYTE *raw = ed.region.raw + bd->at;
                    memcpy(&bd->begin, raw, 4);
                    memcpy(&bd->sun, raw + 4, 4);
                    memcpy(&bd->heading, raw + 8, 4);
                    memcpy(&bd->pitch, raw + 12, 4);
                    bd->sun_color = word(raw + 16);
                    memcpy(&bd->ambient, raw + 20, 4);
                    bd->ambient_color = word(raw + 24);
                    memcpy(&bd->fog_min, raw + 28, 4);
                    memcpy(&bd->fog_max, raw + 32, 4);
                    bd->fog_color = word(raw + 36);
                }
        }
        ui_label(lay_row(S(46)), UI_DIM, "These are the game's own keyframes. Exporting writes them into a copy of portal.dat. Sky edits are not part of undo.");
    }
    scroll_end(area, &tab_scroll[TAB_SKY]);
}

/* ----- view ----- */

static void tab_view(Rect area)
{
    scroll_begin(area, &tab_scroll[TAB_VIEW]);
    lay_header("Camera");
    Pane *p = &panes[active_pane];
    ui_cycle(lay_row(S(24)), "Shading", &g.shading, shading_names, SH_COUNT);
    ui_slider(lay_row(S(22)), "Field of view", &p->cam.fov, 30, 110, "%.0f");
    ui_slider(lay_row(S(22)), "Fly speed m/s", &p->cam.speed, 4, 3000, "%.0f");
    ui_slider(lay_row(S(22)), "Draw distance m", &g.draw_dist, 600, 9000, "%.0f");
    Rect row = lay_row(S(24));
    if (ui_button(lay_cols(row, 0, 4), "Persp", p->cam.kind == 0))
        cmd_exec("view persp");
    if (ui_button(lay_cols(row, 1, 4), "Top", p->cam.kind == 1))
        cmd_exec("view top");
    if (ui_button(lay_cols(row, 2, 4), "Front", p->cam.kind == 2))
        cmd_exec("view front");
    if (ui_button(lay_cols(row, 3, 4), "Side", p->cam.kind == 3))
        cmd_exec("view side");
    row = lay_row(S(24));
    if (ui_button(lay_cols(row, 0, 2), g.layout ? "One pane" : "Four panes", g.layout))
        g.layout = !g.layout;
    static const char *const frames[] = {"No frame", "16:9", "4:3 (the game)", "Square", "21:9"};
    ui_cycle(lay_cols(row, 1, 2), "Safe frame", &g.safe_frame, frames, 5);
    lay_header("Ground and scenery");
    BOOL changed = FALSE;
    row = lay_row(S(22));
    changed |= ui_check(lay_cols(row, 0, 2), "Ground textures", &g.ground_textures);
    changed |= ui_check(lay_cols(row, 1, 2), "Detail textures", &g.ground_detail);
    row = lay_row(S(22));
    changed |= ui_check(lay_cols(row, 0, 2), "Roads", &g.ground_roads);
    ui_check(lay_cols(row, 1, 2), "Scenery", &g.scenery);
    ui_check(lay_row(S(22)), "Model textures", &g.model_textures);
    ui_slider(lay_row(S(22)), "Full-detail ground m", &g.detail_dist, 400, 6000, "%.0f");
    ui_slider(lay_row(S(22)), "Scenery distance m", &g.scenery_dist, 60, 1500, "%.0f");
    if (changed)
        view_invalidate_all();
    ui_label(lay_row(S(34)), UI_DIM, "Trees, rocks and plants are made the way the game makes them from each corner's ground type and scenery slot.");
    lay_header("Show");
    row = lay_row(S(22));
    ui_check(lay_cols(row, 0, 2), "Objects", &g.objects);
    ui_check(lay_cols(row, 1, 2), "Buildings", &g.buildings);
    row = lay_row(S(22));
    ui_check(lay_cols(row, 0, 2), "Markers", &g.markers);
    if (ui_check(lay_cols(row, 1, 2), "Spawn cells", &g.encounters))
        ed.layer_visible[5] = g.encounters;
    row = lay_row(S(22));
    ui_check(lay_cols(row, 0, 2), "Landblock grid", &g.block_grid);
    ui_check(lay_cols(row, 1, 2), "Cell grid", &g.cell_grid);
    row = lay_row(S(22));
    ui_check(lay_cols(row, 0, 2), "Axes", &g.axes);
    ui_check(lay_cols(row, 1, 2), "Labels", &g.labels);
    row = lay_row(S(22));
    ui_check(lay_cols(row, 0, 2), "Bounds boxes", &g.bounds);
    ui_check(lay_cols(row, 1, 2), "Far objects", &g.objects_far);
    row = lay_row(S(22));
    ui_check(lay_cols(row, 0, 2), "Stats", &g.stats);
    ui_check(lay_cols(row, 1, 2), "Minimap", &g.minimap);
    lay_header("Snapping");
    row = lay_row(S(22));
    ui_check(lay_cols(row, 0, 3), "Grid", &g.snap_grid);
    ui_check(lay_cols(row, 1, 3), "Surface", &g.snap_surface);
    ui_check(lay_cols(row, 2, 3), "Socket", &g.snap_socket);
    row = lay_row(S(22));
    ui_number(lay_cols(row, 0, 3), "Move", &g.snap_move, 0.25f, "%.2f");
    ui_number(lay_cols(row, 1, 3), "Turn", &g.snap_rot, 1.0f, "%.0f");
    ui_number(lay_cols(row, 2, 3), "Scale", &g.snap_scale, 0.01f, "%.2f");
    row = lay_row(S(22));
    ui_check(lay_cols(row, 0, 2), "Drop to ground after moving", &g.drop_after);
    ui_check(lay_cols(row, 1, 2), "Lock buildings", &g.lock_buildings);
    lay_header("Bookmarks (click to jump, Ctrl-click to set)");
    for (int i = 0; i < 10; i += 5) {
        row = lay_row(S(24));
        for (int k = 0; k < 5; ++k) {
            char label[8];
            snprintf(label, sizeof(label), "%d", i + k + 1);
            if (ui_button(lay_cols(row, k, 5), label, bookmark_set[i + k])) {
                if (ui_mods & 2) {
                    bookmark[i + k] = p->cam;
                    bookmark_set[i + k] = TRUE;
                } else if (bookmark_set[i + k]) {
                    p->cam = bookmark[i + k];
                }
            }
        }
    }
    scroll_end(area, &tab_scroll[TAB_VIEW]);
}

/* ----- the world: save it, export a copy, update the game ----- */

static Backup backup_list[32];
static int nbackup, backup_pick, backup_scroll;
static DWORD backup_read;
static char export_name[40] = "world";

static void backup_row(Rect r, int i, BOOL hov, BOOL on, void *ctx)
{
    (void)ctx;
    const Backup *b = &backup_list[i];
    char text[160];
    snprintf(text, sizeof(text), "%s  %s%s%s%s", b->when, b->cell ? "cell " : "", b->portal ? "portal " : "", b->db_applied ? "database " : "",
             b->restored ? "(restored)" : b->done ? "" : "(not finished)");
    row_text(r, hov, on, b->restored ? UI_DIM : UI_TEXT, text);
}

/* A world made with Create your own world: its size, its server and where players start. */
static void made_world_section(const MadeWorld *w)
{
    lay_header("This world and its server");
    char line[220];
    snprintf(line, sizeof(line), "%d x %d landblocks (%.1f x %.1f km)", w->width, w->length, w->width * 0.192f, w->length * 0.192f);
    lay_text(line, UI_TEXT);
    if (w->server) {
        static DWORD looked;
        static BOOL running;
        if (!looked || GetTickCount() - looked > 700) {
            running = world_server_running(w);
            looked = GetTickCount() | 1;
        }
        snprintf(line, sizeof(line), "Server on game port %d. %s", w->port, running ? "Running." : "Stopped.");
        lay_text(line, running ? UI_GOOD : UI_DIM);
        Rect row = lay_row(S(28));
        if (ui_button(lay_cols(row, 0, 3), "Start server", running))
            cmd_exec("serverstart");
        if (ui_button(lay_cols(row, 1, 3), "Stop", FALSE))
            cmd_exec("serverstop");
        if (ui_button(lay_cols(row, 2, 3), "Play...", FALSE))
            cmd_exec("playworld");
        BOOL network = w->network;
        if (ui_check(lay_row(S(22)), "Others on my network can join", &network)) {
            char report[200];
            if (ed.role != ROLE_ADMIN)
                app_toast("only an admin changes who can join");
            else {
                world_set_network(network, report, sizeof(report));
                app_toast("%s", report);
            }
        }
    } else {
        lay_text("No server: this world is its game files only.", UI_DIM);
    }
    float ns = (w->start_y / CELL_METERS - 1019.5f) / 10.0f, ew = (w->start_x / CELL_METERS - 1019.5f) / 10.0f;
    snprintf(line, sizeof(line), "Players start at %.1f%c, %.1f%c (the red pole).", fabsf(ns), ns >= 0 ? 'N' : 'S', fabsf(ew),
             ew >= 0 ? 'E' : 'W');
    lay_text(line, UI_TEXT);
    Rect row = lay_row(S(28));
    if (ui_button(lay_cols(row, 0, 2), "Move the start", pick_start))
        cmd_exec("setstart");
    if (ui_button(lay_cols(row, 1, 2), "Open its folder", FALSE))
        cmd_exec("worldfolder");
}

static void tab_world(Rect area)
{
    scroll_begin(area, &tab_scroll[TAB_WORLD]);
    lay_header("Signed in");
    char who[200];
    snprintf(who, sizeof(who), "%s%s on %s%s%s", ed.user, ed.role == ROLE_EDITOR ? " (side editor)" : "", ed.world_label, ed.world_live ? " (live)" : "",
             ed.world_update ? "" : " - read-only");
    lay_text(who, ed.world_live ? UI_WARN : UI_TEXT);
    if (ed.role == ROLE_ADMIN && ui_button(lay_row(S(28)), "Create your own world...", FALSE))
        cmd_exec("newworld");
    if (made_world_open())
        made_world_section(made_world_open());
    lay_header("Your edits");
    const wchar_t *name = project_path[0] ? wcsrchr(project_path, L'\\') : NULL;
    char text[600], file[96] = "not saved yet";
    if (project_path[0])
        WideCharToMultiByte(CP_UTF8, 0, name ? name + 1 : project_path, -1, file, sizeof(file), NULL, NULL);
    snprintf(text, sizeof(text), "%s%s", file, project_dirty ? "  (changes not saved)" : project_path[0] ? "  (saved)" : "");
    ui_label(lay_row(S(20)), project_dirty ? UI_WARN : UI_TEXT, text);
    bake_report(text, sizeof(text));
    lay_text(text, UI_DIM);
    Rect row = lay_row(S(28));
    if (ui_button(lay_cols(row, 0, 2), "Save world (Ctrl+S)", project_dirty))
        cmd_exec("save");
    if (ui_button(lay_cols(row, 1, 2), "Save world as...", FALSE))
        cmd_exec("saveas");
    lay_text(ed.world_folder[0] ? "A saved world keeps every edit, layer and bookmark in one file in this world's folder (out\\projects). "
                                  "It does not change the game."
                                : "A saved world keeps every edit, layer and bookmark in one file under editor\\out\\projects. "
                                  "It does not change the game.",
             UI_DIM);

    lay_header("Update the game world");
    if (ed.role == ROLE_EDITOR) {
        lay_text("Side editors save and export. An admin applies the work: File, Merge another saved world, then Update game world.", UI_DIM);
        goto after_update;
    }
    game_plan(text, sizeof(text));
    lay_text(text, UI_TEXT);
    BOOL *files = world_files_flag(), *db = world_db_flag();
    ui_check(lay_row(S(22)), "Game files (cell.dat and portal.dat)", files);
    char dbline[120];
    snprintf(dbline, sizeof(dbline), "World database (%s)",
             !ed.db_port ? "none for this world" : !ed.world_update ? "read-only here" : ed.have_db ? "running" : "not running");
    ui_check(lay_row(S(22)), dbline, db);
    if (game_running())
        lay_text("The game is running. Close it before updating.", UI_BAD);
    Rect big = lay_row(S(34));
    if (ui_button(big, "Update game world...", FALSE))
        cmd_exec("update");
    lay_text("Backs the originals up first, asks you to confirm, and restarts WorldCraft2 on the updated world. Only the world you signed in to can be written, and a read-only world's database never is.", UI_DIM);

after_update:
    lay_header("Export a copy (does not change the game)");
    ui_text_field(lay_row(S(24)), "export-name", export_name, sizeof(export_name));
    if (ui_button(lay_row(S(26)), "Export world files", FALSE)) {
        char cmd[80];
        snprintf(cmd, sizeof(cmd), "export %s", export_name);
        cmd_exec(cmd);
    }
    lay_text("Writes cell.dat, portal.dat, SQL (and the SQL that undoes it), markers and a README to editor\\out\\export.", UI_DIM);

    lay_header("Earlier updates");
    if (GetTickCount() - backup_read > 1500 || !backup_read) {
        nbackup = game_backups(backup_list, 32);
        backup_read = GetTickCount();
        if (backup_pick >= nbackup)
            backup_pick = 0;
    }
    if (!nbackup) {
        lay_text("None yet. Each update is kept here so it can be taken back.", UI_DIM);
    } else {
        Rect list = lay_row(S(22) * min(nbackup, 5) + S(6));
        int c = ui_list(list, nbackup, &backup_scroll, backup_pick, S(22), backup_row, NULL);
        if (c >= 0)
            backup_pick = c;
        if (ui_button(lay_row(S(26)), "Restore the selected one...", FALSE)) {
            char cmd[24];
            snprintf(cmd, sizeof(cmd), "restore %d", backup_pick + 1);
            cmd_exec(cmd);
        }
    }
    scroll_end(area, &tab_scroll[TAB_WORLD]);
}

/* ----- checks ----- */

static int lint_scroll, history_scroll;

static void lint_row(Rect r, int i, BOOL hov, BOOL on, void *ctx)
{
    (void)ctx;
    uint32_t c = lint[i].severity >= 2 ? UI_BAD : lint[i].severity == 1 ? UI_WARN : UI_DIM;
    row_text(r, hov, on, c, lint[i].text);
}

static void history_row(Rect r, int i, BOOL hov, BOOL on, void *ctx)
{
    (void)ctx;
    char text[96];
    snprintf(text, sizeof(text), "%d. %s", i + 1, undo_name(i));
    row_text(r, hov, on, i < undo_position() ? UI_TEXT : UI_DIM, text);
}

static void tab_check(Rect area)
{
    scroll_begin(area, &tab_scroll[TAB_CHECK]);
    lay_header("Validation");
    Rect row = lay_row(S(24));
    if (ui_button(lay_cols(row, 0, 2), "Check the world", FALSE))
        validate_run();
    if (ui_button(lay_cols(row, 1, 2), "Fix duplicates", FALSE))
        validate_fix_duplicates();
    row = lay_row(S(24));
    if (ui_button(lay_cols(row, 0, 2), "Lift buried objects", FALSE))
        validate_fix_below_ground();
    if (ui_button(lay_cols(row, 1, 2), "Edit summary", FALSE)) {
        char text[1024];
        bake_report(text, sizeof(text));
        con_print("%s", text);
        app_open_panel(TAB_CHECK);
    }
    char count[64];
    snprintf(count, sizeof(count), "%d findings", lint_count);
    ui_label(lay_row(S(18)), lint_count ? UI_WARN : UI_GOOD, count);
    Rect list = lay_row(S(220));
    int c = ui_list(list, lint_count, &lint_scroll, -1, S(20), lint_row, NULL);
    if (c >= 0 && lint[c].object >= 0 && lint[c].object < ed.nobj) {
        sel_clear();
        sel_add(lint[c].object);
        cmd_exec("focus");
    }
    lay_header("History (click to go back to a step)");
    list = lay_row(S(200));
    c = ui_list(list, undo_count(), &history_scroll, undo_position() - 1, S(20), history_row, NULL);
    if (c >= 0) {
        while (undo_position() > c + 1 && undo_undo()) {}
        while (undo_position() < c + 1 && undo_redo()) {}
    }
    row = lay_row(S(24));
    if (ui_button(lay_cols(row, 0, 2), "Undo", FALSE))
        undo_undo();
    if (ui_button(lay_cols(row, 1, 2), "Redo", FALSE))
        undo_redo();
    scroll_end(area, &tab_scroll[TAB_CHECK]);
}

/* ----- map ----- */

static void tab_map(Rect area)
{
    scroll_begin(area, &tab_scroll[TAB_MAP]);
    lay_header("The world, one pixel per 24 m cell");
    int side = area.w - S(24);
    Rect r = lay_row(side);
    map_draw(r.x, r.y, side, side, &panes[active_pane].cam);
    V3 at;
    if (ui_hover(r) && mouse.pressed[0] && map_pick(r.x, r.y, side, side, mouse.x, mouse.y, &at)) {
        Camera *c = &panes[active_pane].cam;
        at.z += 120.0f;
        if (c->kind == 0) {
            float yaw = RAD(c->yaw), pitch = RAD(c->pitch);
            V3 fwd = v3(sinf(yaw) * cosf(pitch), cosf(yaw) * cosf(pitch), sinf(pitch));
            c->pos = vsub(vadd(at, v3(0, 0, -60)), vmul(fwd, 160.0f));
            c->target = v3(at.x, at.y, at.z - 120);
        } else {
            c->pos = at;
        }
        mouse.pressed[0] = FALSE;
    }
    char text[160];
    if (ui_hover(r) && map_pick(r.x, r.y, side, side, mouse.x, mouse.y, &at)) {
        snprintf(text, sizeof(text), "x %.0f y %.0f  height %.0f m  landblock %02X%02X", at.x, at.y, at.z, (int)(at.x / BLOCK_METERS), (int)(at.y / BLOCK_METERS));
        ui_label(lay_row(S(18)), UI_TEXT, text);
    } else {
        ui_label(lay_row(S(18)), UI_DIM, "Click the map to fly there.");
    }
    stats_text(text, sizeof(text));
    lay_text(text, UI_DIM);
    Rect row = lay_row(S(24));
    if (ui_button(lay_cols(row, 0, 2), "Rebuild map", FALSE))
        map_rebuild();
    if (ui_button(lay_cols(row, 1, 2), "Export map image", FALSE) && minimap_export("world-map"))
        app_toast("map written to editor\\out\\maps");
    scroll_end(area, &tab_scroll[TAB_MAP]);
}

/* ----- help ----- */

static int feature_scroll, feature_filter, feature_sel = -1;
static int *feature_view, nfeature_view;
static unsigned feature_key;

static void feature_row(Rect r, int i, BOOL hov, BOOL on, void *ctx)
{
    (void)ctx;
    const Feature *f = &features[feature_view[i]];
    if (on)
        ui_fill(r.x, r.y, r.w, r.h, 0xff4a3c16);
    else if (hov)
        ui_fill(r.x, r.y, r.w, r.h, UI_HOT);
    uint32_t c = !strcmp(f->status, "Done") ? UI_GOOD : !strcmp(f->status, "Partly") ? UI_WARN : !strcmp(f->status, "Mapped") ? 0xff70b0ff : !strcmp(f->status, "Annotation") ? 0xffd090ff : UI_DIM;
    char num[16];
    snprintf(num, sizeof(num), "%d", f->number);
    ui_text_at(r.x + S(3), r.y + S(3), UI_DIM, num);
    ui_text_clipped(r.x + S(30), r.y + S(3), r.w - S(110), UI_TEXT, f->name);
    ui_text_at(r.x + r.w - S(66), r.y + S(3), c, f->status);
}

static void tab_help(Rect area)
{
    scroll_begin(area, &tab_scroll[TAB_HELP]);
    lay_header("What the editor does (all 150 items, honestly)");
    static const char *const filters[] = {"All", "Done", "Partly", "Mapped", "Annotation", "Not applicable"};
    ui_cycle(lay_row(S(24)), "Show", &feature_filter, filters, 6);
    unsigned key = (unsigned)feature_filter * 7u + (unsigned)nfeatures;
    if (key != feature_key || !feature_view) {
        free(feature_view);
        feature_view = malloc((size_t)(nfeatures + 1) * sizeof(int));
        nfeature_view = 0;
        for (int i = 0; feature_view && i < nfeatures; ++i) {
            const char *want = feature_filter == 0 ? NULL : filters[feature_filter];
            if (!want || !strcmp(features[i].status, want))
                feature_view[nfeature_view++] = i;
        }
        feature_key = key;
    }
    int done = 0, partly = 0, mapped = 0, note = 0, none = 0;
    for (int i = 0; i < nfeatures; ++i) {
        done += !strcmp(features[i].status, "Done");
        partly += !strcmp(features[i].status, "Partly");
        mapped += !strcmp(features[i].status, "Mapped");
        note += !strcmp(features[i].status, "Annotation");
        none += !strncmp(features[i].status, "Not", 3);
    }
    char text[160];
    snprintf(text, sizeof(text), "%d done, %d partly, %d mapped, %d annotation, %d not in the game", done, partly, mapped, note, none);
    ui_label(lay_row(S(18)), UI_DIM, text);
    Rect list = lay_row(S(300));
    int c = ui_list(list, nfeature_view, &feature_scroll, feature_sel, S(22), feature_row, NULL);
    if (c >= 0)
        feature_sel = c;
    if (feature_sel >= 0 && feature_sel < nfeature_view) {
        const Feature *f = &features[feature_view[feature_sel]];
        snprintf(text, sizeof(text), "%d. %s [%s]", f->number, f->name, f->status);
        ui_label(lay_row(S(20)), UI_ACCENT, text);
        /* the note, wrapped */
        char line[200];
        const char *p = f->note;
        while (*p) {
            int n = 0, last = 0;
            while (p[n] && ui_text_w(line) < list.w - S(16) && n < 190) {
                line[n] = p[n];
                line[n + 1] = 0;
                if (p[n] == ' ')
                    last = n;
                ++n;
            }
            if (p[n] && last > 0)
                n = last;
            snprintf(line, sizeof(line), "%.*s", n, p);
            ui_label(lay_row(S(18)), UI_TEXT, line);
            p += n;
            while (*p == ' ')
                ++p;
        }
    }
    lay_header("Keys");
    ui_label(lay_row(S(18)), UI_DIM, "F1 / Ctrl+P  command palette      `  console");
    ui_label(lay_row(S(18)), UI_DIM, "Right button + WASD/QE fly, wheel speed, Shift fast");
    ui_label(lay_row(S(18)), UI_DIM, "Middle button pan, wheel zoom, Alt+left orbit, F focus");
    ui_label(lay_row(S(18)), UI_DIM, "Q select  W move  E rotate  R scale  Del delete");
    ui_label(lay_row(S(18)), UI_DIM, "Ctrl+Z / Ctrl+Y undo and redo    Ctrl+S save");
    ui_label(lay_row(S(18)), UI_DIM, "Shortcuts can be changed: bind ctrl+k save");
    scroll_end(area, &tab_scroll[TAB_HELP]);
}

void ui_dock(Rect r)
{
    int th = S(24);
    for (int i = 0; i < TAB_COUNT; ++i) {
        int per_row = 5;
        int row = i / per_row, col = i % per_row;
        int count = row == 0 ? per_row : TAB_COUNT - per_row;
        Rect t = {r.x + S(4) + col * ((r.w - S(8)) / count), r.y + S(4) + row * (th + S(2)), (r.w - S(8)) / count - S(2), th};
        if (ui_button(t, tab_names[i], ui_panel == i))
            ui_panel = i;
    }
    Rect area = {r.x, r.y + S(8) + 2 * (th + S(2)), r.w, r.h - S(8) - 2 * (th + S(2))};
    ui_fill(area.x, area.y, area.w, area.h, 0xff1a1f26);
    switch (ui_panel) {
    case TAB_SCENE: tab_scene(area); break;
    case TAB_PROPS: tab_props(area); break;
    case TAB_ASSETS: tab_assets(area); break;
    case TAB_LAND: tab_land(area); break;
    case TAB_SKY: tab_sky(area); break;
    case TAB_VIEW: tab_view(area); break;
    case TAB_WORLD: tab_world(area); break;
    case TAB_CHECK: tab_check(area); break;
    case TAB_MAP: tab_map(area); break;
    default: tab_help(area); break;
    }
    ui_frame(r.x, r.y, 1, r.h, 0xff000000);
}

/* ---------- console and command palette ---------- */

static BOOL console_open_flag, palette_open;
static char console_input[160];
static char history[32][160];
static int nhistory, history_at;
static char palette_input[64];
static int palette_pick;

BOOL ui_console_open(void) { return console_open_flag; }
BOOL ui_palette_open(void) { return palette_open; }

void ui_console_toggle(void)
{
    console_open_flag = !console_open_flag;
    if (console_open_flag)
        ui_focus_set("console");
    else
        ui_focus_clear();
}

void ui_console_focus(void)
{
    console_open_flag = TRUE;
    ui_focus_set("console");
}

void ui_palette_toggle(void)
{
    palette_open = !palette_open;
    palette_input[0] = 0;
    palette_pick = 0;
    if (palette_open)
        ui_focus_set("palette");
    else
        ui_focus_clear();
}

void ui_console_draw(Rect r)
{
    ui_fill(r.x, r.y, r.w, r.h, 0xff12161c);
    if (console_open_flag) {
        int lines = min(con_lines, 14), h = lines * S(18) + S(8);
        int x = S(128), w = win_w - S(128) - S(352);
        int y = r.y - h;
        ui_fill(x, y, w, h, 0xe00c0f13);
        ui_frame(x, y, w, h, UI_LINE);
        ui_clip_push((Rect){x, y, w, h});
        for (int i = 0; i < lines; ++i)
            ui_text_clipped(x + S(8), y + S(4) + i * S(18), w - S(16), UI_TEXT, con_line(con_lines - lines + i));
        ui_clip_pop();
    }
    Rect field = {r.x + S(26), r.y + S(3), r.w - S(34), r.h - S(6)};
    ui_text_at(r.x + S(8), r.y + (r.h - S(16)) / 2, UI_ACCENT, ">");
    if (console_open_flag) {
        if (ui_nav_key == VK_UP && nhistory) {
            history_at = max(history_at - 1, 0);
            snprintf(console_input, sizeof(console_input), "%s", history[history_at]);
        } else if (ui_nav_key == VK_DOWN && nhistory) {
            history_at = min(history_at + 1, nhistory);
            snprintf(console_input, sizeof(console_input), "%s", history_at < nhistory ? history[history_at] : "");
        }
        if (ui_text_field(field, "console", console_input, sizeof(console_input))) {
            if (console_input[0]) {
                con_print("> %s", console_input);
                if (nhistory == 32) {
                    memmove(history[0], history[1], sizeof(history[0]) * 31);
                    --nhistory;
                }
                snprintf(history[nhistory++], sizeof(history[0]), "%s", console_input);
                history_at = nhistory;
                cmd_exec(console_input);
            }
            console_input[0] = 0;
            ui_console_focus();
        }
        if (!ui_focus_active())
            console_open_flag = FALSE;
    } else {
        ui_fill(field.x, field.y, field.w, field.h, UI_RAISED);
        ui_frame(field.x, field.y, field.w, field.h, UI_LINE);
        ui_text_clipped(field.x + S(6), field.y + (field.h - S(16)) / 2, field.w - S(12), UI_DIM,
                        con_lines ? con_line(con_lines - 1) : "press ` to type a command (help lists them)");
        if (ui_hover(field) && mouse.pressed[0]) {
            ui_console_focus();
            mouse.pressed[0] = FALSE;
        }
    }
}

static BOOL match(const char *hay, const char *needle)
{
    if (!*needle)
        return TRUE;
    char a[160], b[64];
    snprintf(a, sizeof(a), "%s", hay);
    snprintf(b, sizeof(b), "%s", needle);
    for (char *p = a; *p; ++p)
        *p = (char)tolower((unsigned char)*p);
    for (char *p = b; *p; ++p)
        *p = (char)tolower((unsigned char)*p);
    return strstr(a, b) != NULL;
}

void ui_palette_draw(void)
{
    if (!palette_open)
        return;
    ui_fill(0, 0, win_w, win_h, 0x80000000);
    int w = min(S(620), win_w - S(40)), x = (win_w - w) / 2, y = S(70);
    ui_fill(x, y, w, S(36), 0xff1a1f26);
    ui_frame(x, y, w, S(36), UI_ACCENT);
    if (ui_nav_key == VK_DOWN)
        ++palette_pick;
    if (ui_nav_key == VK_UP && palette_pick > 0)
        --palette_pick;
    BOOL enter = ui_text_field((Rect){x + S(6), y + S(5), w - S(12), S(26)}, "palette", palette_input, sizeof(palette_input));
    int shown[24], n = 0;
    for (int i = 0; i < command_count && n < 24; ++i) {
        char hay[160];
        snprintf(hay, sizeof(hay), "%s %s", commands[i].name, commands[i].label);
        if (match(hay, palette_input) && strcmp(commands[i].label, "-"))
            shown[n++] = i;
    }
    palette_pick = n ? min(palette_pick, n - 1) : 0;
    int row_h = S(26), lh = n * row_h + S(6);
    ui_fill(x, y + S(38), w, lh, 0xf01a1f26);
    ui_frame(x, y + S(38), w, lh, UI_LINE);
    for (int k = 0; k < n; ++k) {
        Rect rr = {x + S(3), y + S(41) + k * row_h, w - S(6), row_h};
        BOOL hov = ui_inside(rr, mouse.x, mouse.y);
        if (hov && (mouse.dx || mouse.dy))
            palette_pick = k;
        if (k == palette_pick)
            ui_fill(rr.x, rr.y, rr.w, rr.h, 0xff4a3c16);
        const Command *c = &commands[shown[k]];
        ui_text_clipped(rr.x + S(8), rr.y + (rr.h - S(16)) / 2, rr.w - S(180), UI_TEXT, c->label);
        ui_text_at(rr.x + rr.w - S(170), rr.y + (rr.h - S(16)) / 2, UI_DIM, c->name);
        const char *key = cmd_key_for(c->name);
        if (key && *key)
            ui_text_at(rr.x + rr.w - ui_text_w(key) - S(8), rr.y + (rr.h - S(16)) / 2, UI_ACCENT, key);
        if (hov && mouse.pressed[0]) {
            palette_open = FALSE;
            ui_focus_clear();
            commands[shown[k]].run("");
            mouse.pressed[0] = FALSE;
            return;
        }
    }
    if (enter && n) {
        palette_open = FALSE;
        ui_focus_clear();
        commands[shown[palette_pick]].run("");
    } else if (mouse.pressed[0] && !ui_inside((Rect){x, y, w, S(38) + lh}, mouse.x, mouse.y)) {
        palette_open = FALSE;
        ui_focus_clear();
    }
}

BOOL ui_console_key(int vk) { (void)vk; return FALSE; }
void ui_panels(void) {}
