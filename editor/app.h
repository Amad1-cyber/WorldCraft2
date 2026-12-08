/* What the editor's windows, tools and files share: the view settings, the tool settings, the
   selection, undo, and the functions each source file offers the others. */
#ifndef AC1EDIT_APP_H
#define AC1EDIT_APP_H

#include "ed.h"

int app_run(HINSTANCE instance, int show, const wchar_t *command_line);
int app_selftest(const wchar_t *command_line);

/* ---------- settings ---------- */

enum { SH_LIT, SH_UNLIT, SH_FLAT, SH_WIRE, SH_HEIGHT, SH_TYPE, SH_SLOPE, SH_SCENE, SH_ROAD, SH_HEAT, SH_LOD, SH_OVERDRAW, SH_COUNT };

enum { TL_SELECT, TL_MOVE, TL_ROTATE, TL_SCALE, TL_RAISE, TL_LOWER, TL_SMOOTH, TL_FLATTEN, TL_TERRACE, TL_NOISE,
       TL_ERODE, TL_STAMP, TL_PAINT, TL_ROAD, TL_SCENE, TL_PLACE, TL_SCATTER, TL_ERASE, TL_SPLINE, TL_MARKER,
       TL_SPAWN, TL_RULER, TL_ANGLE, TL_COUNT };

enum { MK_NOTE = 1, MK_PATROL, MK_SPAWN, MK_TRIGGER, MK_AUDIO, MK_CHECKPOINT, MK_LOOT, MK_QUEST, MK_COVER,
       MK_CAMERA, MK_CUTSCENE, MK_KILL, MK_GRAVITY, MK_STREAM, MK_OBSTACLE, MK_COUNT };

typedef struct {
    /* view */
    int shading;
    BOOL grid, block_grid, cell_grid, axes, objects, buildings, markers, encounters, hulls, bounds, labels;
    BOOL safe, stats, fog, sky, minimap, roads, water, objects_far;
    float draw_dist, exposure, tod, tod_speed;
    int weather, layout, safe_frame;
    BOOL tod_play, walk;
    /* terrain brushes */
    float radius, strength, falloff, flat_height, terrace_step, noise_scale;
    BOOL flat_pick;
    int stamp, paint_type, road_value, scene_slot;
    BOOL paint_road;
    /* objects */
    float scatter_density, jitter_scale, jitter_yaw, jitter_pos;
    BOOL align_normal, random_pick;
    BOOL snap_grid, snap_surface, snap_socket, drop_after;
    float snap_move, snap_rot, snap_scale;
    int space, pivot, marker_kind;
    float marker_radius;
    uint32_t spawn_weenie;
    float spline_spacing;
    int spline_mode;            /* 0 repeat the asset, 1 flatten and paint a road, 2 both */
    float road_width;
    int filter_source;          /* selection filter: -1 any, else a source */
    int filter_layer;
    float dup_count, dup_gap;
    int autosave_minutes;
    int select_mode;            /* 0 click/box, 1 paint */
    BOOL lock_buildings;
    float stamp_height;
    int tool;
    BOOL ground_textures, ground_detail, ground_roads;
    float detail_dist;
    BOOL scenery;
    float scenery_dist;
    BOOL model_textures;
} Settings;

extern Settings g;

typedef struct { int x, y, w, h; Camera cam; int kind; } Pane;

/* ---------- selection and undo (tools.c) ---------- */

extern int *sel;
extern int nsel;
extern uint32_t asset_current;      /* the model or class the place tool uses */
extern BOOL asset_is_weenie;
extern uint32_t palette[8];
extern BOOL palette_weenie[8];
extern int npalette;

void tools_init(void);
void tools_free(void);
BOOL sel_has(int index);
void sel_clear(void);
void sel_add(int index);
void sel_toggle(int index);
void sel_all(void);
void sel_invert(void);
void sel_same_model(void);
void sel_in_layer(int layer);
void sel_group(void);
void sel_ungroup(void);
void sel_hide(void);
void sel_lock(BOOL lock);
void sel_isolate(void);
void sel_unhide_all(void);
V3 sel_center(void);
void sel_delete(void);
void sel_duplicate_line(int count, V3 step);
void sel_duplicate_grid(int nx, int ny, float sx, float sy);
void sel_duplicate_circle(int count, float radius);
void sel_mirror(int axis);
void sel_drop(void);
void sel_set_layer(int layer);
void sel_replace(uint32_t model, BOOL weenie);
void sel_jitter(void);
void sel_snap_grid(void);
void sel_nudge(V3 delta);
void sel_rotate_by(float degrees);
void sel_align_normal(void);
void obj_changed(int index);
BOOL obj_differs(const Obj *a, const Obj *b);
void terrain_set_heights(int gx0, int gy0, int w, int h, const float *z);
BYTE *map_rgb(int *side);
int  obj_new(uint32_t model, uint32_t weenie, V3 world, float yaw, uint8_t source);
void obj_remove(int index);
BOOL obj_live(const Obj *o);
BOOL obj_pickable(const Obj *o);
void objects_reindex(void);
int  objects_in_block(int bx, int by, int **list);

/* the undo history */
void undo_commit(const char *name);
BOOL undo_undo(void);
BOOL undo_redo(void);
int  undo_count(void);
int  undo_position(void);
const char *undo_name(int i);
void undo_clear(void);
BOOL undo_pending(void);

/* tool input: mouse events on a 3D pane */
void tool_press(const Pane *p, int mx, int my, int button, int mods);
void tool_drag(const Pane *p, int mx, int my, int mods);
void tool_release(const Pane *p, int mx, int my, int button, int mods);
void tool_hover(const Pane *p, int mx, int my, int mods);
void tool_update(float dt);
void tool_draw(const Pane *p);
void tool_draw_2d(const Pane *p);
void settings_defaults(void);
float terrain_vz(int gx, int gy);
void map_dirty_block(const Block *b);
void tool_cancel(void);
void tool_set(int tool);
const char *tool_name(int tool);
const char *tool_hint(int tool);
void tool_drop_asset(const Pane *p, int mx, int my, uint32_t id, BOOL weenie);
BOOL tool_busy(void);
extern V3 cursor_world;
extern BOOL cursor_valid;
extern int hover_obj;
extern const char *const stamp_names[];
extern const int stamp_count;
extern const char *const marker_names[];
void terrain_stamp_at(V3 at, int stamp, float radius, float height);
void terrain_auto_texture(V3 center, float radius);
void terrain_flatten_block(int block);
void terrain_smooth_block(int block, int passes);
void terrain_fill_block(int block, int type);
void terrain_noise_block(int block, float amount);
void terrain_erode_block(int block, int passes);
void terrain_road_along(const V3 *pts, int n, float width, BOOL flatten, BOOL paint);
void spline_clear(void);
void spline_commit(void);
int  spline_points(void);
void prefab_save(const char *name);
BOOL prefab_place(const char *name, V3 at, float yaw);
int  prefab_list(char names[][48], int max);
void world_apply_block_edit(Block *b);
void block_touch(Block *b);
void block_touch_around(float gx, float gy, float radius);

/* ---------- scenery (scenery.c) ---------- */

const void *scenery_get(Block *b, int *count);
void scenery_forget(Block *b);
void scenery_item(const void *list, int i, uint32_t *model, V3 *local, float *scale, Q4 *rot);
void scenery_free_all(void);
void scenery_dump(uint32_t scene_type);
extern int stat_scenery;

/* ---------- ground textures (terrain.c) ---------- */

extern BOOL gl_multitexture_ok;
void terrain_gl_init(void);
void gl_active_unit(int unit);
void gl_texcoord_unit(int unit, float s, float t);
unsigned ground_tex(uint32_t id, int kind);
unsigned model_texture(uint32_t id, uint32_t palette, BOOL clip);
BOOL ground_avg(int type, float *rgb);
void ground_tex_free(void);

/* ---------- view (view.c) ---------- */

void view_init(void);
void view_free(void);
void view_render(const Pane *p);
void view_pane_matrices(const Pane *p, double *proj, double *modl);
BOOL view_ray(const Pane *p, int mx, int my, V3 *origin, V3 *dir);
BOOL view_ground(V3 origin, V3 dir, V3 *hit);
int  view_pick(const Pane *p, int mx, int my);
BOOL view_project(const Pane *p, V3 world, float *sx, float *sy);
void view_focus(Camera *c, V3 point, float radius);
void view_set_kind(Camera *c, int kind);
void view_reset(Camera *c);
void view_fly(Camera *c, float dt, float forward, float strafe, float rise);
void view_look(Camera *c, float dyaw, float dpitch);
void view_orbit(Camera *c, float dyaw, float dpitch);
void view_pan(Camera *c, float dx, float dy);
void view_zoom(Camera *c, float amount);
void view_walk_step(Camera *c, float dt, float forward, float strafe, BOOL jump);
void view_sun(V3 *dir, float *intensity, float rgb[3], float ambient[3], float fog_rgb[3], float *fog_near, float *fog_far);
void view_invalidate_all(void);
void view_build_meshes_for(int index);
BOOL view_mesh_bounds(const Obj *o, V3 *lo, V3 *hi);
void view_draw_mesh_thumb(uint32_t model, int x, int y, int w, int h, float spin);
void map_rebuild(void);
void map_draw(int x, int y, int w, int h, const Camera *c);
BOOL map_pick(int x, int y, int w, int h, int mx, int my, V3 *world);
void view_dirty_block(Block *b);
BOOL view_object_hit(const Obj *o, V3 origin, V3 dir, float *t);
extern float stat_triangles;
extern int stat_blocks, stat_objects, stat_lists_built;
extern double stat_frame_ms;
extern V3 ruler_a, ruler_b, ruler_c;
extern int ruler_state;
extern BOOL lock_ground_walk;
float weather_time_scale(void);
const char *terrain_color_name(int type);
void terrain_rgb(int type, float *rgb);

/* ---------- ui (ui.c) ---------- */

typedef struct { int x, y, w, h; } Rect;
extern int win_w, win_h;
extern float ui_scale;
void ui_text_at(int x, int y, uint32_t rgba, const char *text);
int  ui_text_w(const char *text);
void ui_fill(int x, int y, int w, int h, uint32_t rgba);
void ui_frame(int x, int y, int w, int h, uint32_t rgba);
void ui_line(float x0, float y0, float x1, float y1, uint32_t rgba);
void ui_image(int x, int y, int w, int h, unsigned gl_texture);
void ui_mode_2d(void);

/* widgets: immediate mode, drawn where they are called */
typedef struct { int x, y, dx, dy; BOOL down[3], pressed[3], released[3], dbl; int wheel; } UiMouse;
extern UiMouse mouse;
extern int ui_mods;
extern BOOL wheel_used;
#define S(v) ((int)((v) * ui_scale + 0.5f))
#define UI_BG      0xff15181eu
#define UI_PANEL   0xff1e232bu
#define UI_RAISED  0xff2a313cu
#define UI_HOT     0xff3a4554u
#define UI_LINE    0xff3b4452u
#define UI_TEXT    0xffdfe4ecu
#define UI_DIM     0xff8a93a3u
#define UI_ACCENT  0xffe0b050u
#define UI_ACCENT_DARK 0xff6b5420u
#define UI_GOOD    0xff6cd08au
#define UI_WARN    0xffe8c050u
#define UI_BAD     0xffe86868u
BOOL ui_inside(Rect r, int x, int y);
BOOL ui_hover(Rect r);
BOOL ui_button(Rect r, const char *label, BOOL on);
BOOL ui_check(Rect r, const char *label, BOOL *v);
BOOL ui_slider(Rect r, const char *label, float *v, float lo, float hi, const char *fmt);
BOOL ui_number(Rect r, const char *label, float *v, float step, const char *fmt);
BOOL ui_text_field(Rect r, const char *id, char *buf, int cap);
BOOL ui_cycle(Rect r, const char *label, int *v, const char *const *names, int n);
void ui_label(Rect r, uint32_t color, const char *text);
void ui_text_clipped(int x, int y, int max_w, uint32_t color, const char *text);
void ui_clip_push(Rect r);
void ui_clip_pop(void);
typedef void (*RowFn)(Rect r, int index, BOOL hovered, BOOL selected, void *context);
int  ui_list(Rect r, int count, int *scroll, int selected, int row_h, RowFn row, void *context);
void lay_begin(int x, int y, int w);
Rect lay_row(int h);
Rect lay_cols(Rect r, int i, int n);
int  lay_y(void);
void lay_skip(int h);
void lay_header(const char *text);
void lay_text(const char *text, uint32_t color);
BOOL app_confirm_danger(const wchar_t *text);
void app_relaunch(void);
void scroll_begin(Rect area, int *scroll);
void scroll_end(Rect area, int *scroll);
BOOL ui_focus_active(void);
void ui_focus_set(const char *id);
void ui_focus_clear(void);
extern int ui_nav_key;
void ui_tooltip(Rect r, const char *text);
void ui_panels(void);
void ui_toolbar(Rect r);
void ui_options_bar(Rect r);
void ui_dock(Rect r);
void ui_console_draw(Rect r);
void ui_palette_draw(void);
BOOL ui_palette_open(void);
void ui_palette_toggle(void);
void ui_console_toggle(void);
BOOL ui_console_open(void);
BOOL ui_console_key(int vk);
void ui_console_focus(void);
extern Pane panes[4];
extern int active_pane;
extern int asset_drag;
extern uint32_t asset_drag_id;
extern BOOL asset_drag_weenie;
void ui_after_frame(void);
void ui_text_chars(char *out, int *n);
int  ui_key_pop(void);
extern const char *const shading_names[];
extern const char *const tool_names_list[];
void con_print(const char *format, ...);
void con_clear(void);
extern int con_lines;
const char *con_line(int i);
void status_set(const char *format, ...);
void app_quit(void);
void app_title_changed(void);
void app_screenshot(const char *name);
void app_toast(const char *format, ...);
void app_request_redraw(void);
void app_open_panel(int panel);
BOOL app_confirm(const wchar_t *text);
extern BOOL project_dirty;
extern wchar_t project_path[ED_PATH];
extern int ui_panel;
extern Camera bookmark[10];
extern BOOL bookmark_set[10];

/* ---------- commands (cmd.c) ---------- */

typedef struct {
    const char *name;
    const char *menu;       /* "File", "Edit", ... or NULL for the palette only */
    const char *label;
    const char *key;        /* default shortcut, such as "ctrl+s" */
    void (*run)(const char *arg);
} Command;

extern const Command commands[];
extern const int command_count;
void cmd_exec(const char *line);
BOOL cmd_key(const char *chord);
const char *cmd_key_for(const char *name);
void cmd_load_keys(void);
void cmd_bind(const char *chord, const char *name);
void cmd_run_script(const char *path);
void validate_run(void);
extern int lint_count;
typedef struct { int object; int severity; char text[96]; } Lint;
extern Lint *lint;
void validate_fix_duplicates(void);
void validate_fix_below_ground(void);
void stats_text(char *out, size_t cap);
BOOL features_load(void);
typedef struct { int number; char area[24]; char name[72]; char status[12]; char note[220]; } Feature;
extern Feature *features;
extern int nfeatures;

/* ---------- files (export.c) ---------- */

BOOL project_save(const wchar_t *path);
BOOL project_load(const wchar_t *path, BOOL merge);
void project_autosave(void);
BOOL project_recover(void);
void project_session_open(void);
void project_session_close(void);
typedef struct {
    wchar_t dir[ED_PATH];   /* where the files were written */
    int blocks, infos;      /* terrain landblocks and landblock records rewritten in cell.dat */
    BOOL portal, cell_ok;
    int upd, ins, del, enc_add, enc_del, markers;
} ExportInfo;
/* the records written into a copy of an archive, so the result can be checked */
typedef struct { uint32_t id, size; BYTE *data; } Written;
typedef struct { Written *w; int n, cap; BOOL failed; } WriteList;
BOOL archive_check(const Dat *made, const Dat *before, WriteList *list, char *problem, size_t cap);
void writes_free(WriteList *list);
BOOL put_record(Dat *dat, WriteList *list, uint32_t id, const BYTE *data, uint32_t size);
BOOL save_checked(Dat *dat, const wchar_t *path, const Dat *before, WriteList *list, char *problem, size_t cap);
BOOL export_world(const char *name, char *report, size_t cap);
BOOL export_world_ex(const char *name, ExportInfo *info, char *report, size_t cap);
BOOL heightmap_export(const char *name, int x0, int y0, int x1, int y1, char *report, size_t cap);
BOOL heightmap_import(const wchar_t *path, int x0, int y0, char *report, size_t cap);
BOOL minimap_export(const char *name);
BOOL bmp_write(const wchar_t *path, const BYTE *rgb, int w, int h, BOOL bottom_up);
void export_dir(wchar_t *out, size_t cap, const char *sub);
void version_save(void);

typedef struct {
    int blocks;
    int db_changed, db_added, db_removed;
    int stat_changed, stat_added, stat_removed, bldg_changed;
    int enc_added, enc_removed, markers;
    BOOL sky;
} EditCounts;
void edit_counts(EditCounts *c);

/* ---------- the game server worlds (worlds.c) ---------- */

enum { MOST_WORLDS = 32 };
typedef struct {
    char key[16], label[72], schema[48];
    int db_port;
    wchar_t db_ini[ED_PATH], db_client[ED_PATH];
    wchar_t folder[ED_PATH];    /* a world made with Create your own world, or empty */
    BOOL live, update, available;
} World;
int  worlds_list(World *out, int max);
BOOL world_apply(const char *key);
void world_last_key(char *out, size_t cap);
void world_remember(const char *key);
BOOL world_register(const char *key, const char *label, const wchar_t *folder, int db_port);

/* ---------- making a world of your own (worldgen.c) ---------- */

enum { LAND_HILLS, LAND_FLAT, LAND_ISLAND, LAND_MOUNTAINS, LAND_SHAPES };
enum { GROUND_GRASS, GROUND_LUSH, GROUND_DESERT, GROUND_SNOW, GROUND_KINDS };
enum { LAND_SMALLEST = 2, LAND_LARGEST = 250 };    /* landblocks (192 m) each way */

typedef struct {
    int width, length;          /* landblocks, east-west and south-north */
    int shape, ground;          /* LAND_..., GROUND_... */
    uint32_t seed;
    float start_x, start_y;     /* meters in the game's world: where new characters appear */
} LandPlan;

void land_area(const LandPlan *p, int *x0, int *y0, int *x1, int *y1);  /* the land's corners, in vertices */
BOOL land_start_ok(const LandPlan *p, float x, float y);
BOOL land_default_start(LandPlan *p);
float land_height_at(const LandPlan *p, float x, float y);              /* meters */
void land_preview(const LandPlan *p, uint32_t *bgra, int w, int h);       /* north up, top row first */
BOOL land_write_cells(const LandPlan *p, Dat *cell, const Dat *before, WriteList *list);
BOOL land_write_start(Dat *portal, WriteList *list, float x, float y, float z);
BOOL land_read_start(const Dat *portal, float *x, float *y, float *z);

/* ---------- running a world of your own (server.c) ---------- */

extern wchar_t server_home[ED_PATH];                       /* the folder holding local-server */
BOOL tcp_open_here(int port);
BOOL udp_open_here(int port);
void server_files(const wchar_t *name, wchar_t *out);      /* a file of the server kit (local-server) */
BOOL server_kit_ready(void);                               /* local-server is there to make servers with */
BOOL run_hidden(const wchar_t *exe, const wchar_t *args, const wchar_t *folder, const wchar_t *input,
                const wchar_t *output, const wchar_t *messages, DWORD wait_ms);
void world_database_open(void);                            /* start the open made world's database */
void world_database_close(void);
BOOL database_start(const wchar_t *ini, const wchar_t *data, int port, const wchar_t *log);
void database_stop(const wchar_t *admin_ini);
BOOL random_secret(char *out, size_t cap);

typedef struct {
    char name[40];
    int width, length, port, db_port;
    BOOL server, network;
    float start_x, start_y, start_z;
    char account[32];           /* the last account name used to play it */
} MadeWorld;
BOOL made_world_read(const wchar_t *folder, MadeWorld *w);
void made_world_write(const wchar_t *folder, const MadeWorld *w);
BOOL world_server_running(const MadeWorld *w);
BOOL world_server_start(const wchar_t *folder, const MadeWorld *w, char *report, size_t cap);
BOOL world_server_stop(const wchar_t *folder, const MadeWorld *w, char *report, size_t cap);
BOOL world_play(const wchar_t *folder, const MadeWorld *w, const wchar_t *account, const wchar_t *password, char *report,
                size_t cap);
BOOL world_set_start(float x, float y, char *report, size_t cap);   /* the world that is open */
BOOL world_set_network(BOOL on, char *report, size_t cap);
const MadeWorld *made_world_open(void);     /* the open world's settings when it is a made one, else NULL */
void made_world_changed(void);
extern BOOL pick_start;                     /* the next click in a view sets the player start */

/* ---------- Create your own world (newworld.c) ---------- */

typedef struct {
    char name[40];
    LandPlan land;
    BOOL server, network;
    int port;
    char key[16];               /* filled in */
    wchar_t folder[ED_PATH];    /* filled in */
} NewWorld;
typedef void (*Progress)(void *context, const char *text);
extern wchar_t worlds_home[ED_PATH];    /* where new worlds are made; --worlds-dir changes it */
BOOL new_world_create(NewWorld *w, Progress progress, void *context, char *problem, size_t cap);
int  new_world_port(void);              /* a game port no world here uses yet */
void new_world_defaults(NewWorld *w);
BOOL new_world_dialog(HWND owner, NewWorld *made);
BOOL play_dialog(HWND owner, const wchar_t *folder, MadeWorld *w, char *report, size_t cap);
BOOL new_world_picture(const wchar_t *file, const NewWorld *shown, const char *status);  /* for the tutorial */
BOOL play_picture(const wchar_t *file, const MadeWorld *shown);

/* ---------- recording (record.c) ---------- */

extern BOOL recording;
BOOL record_open(const wchar_t *script, const wchar_t *video, int w, int h);
BOOL record_before(void);
void record_after(void);
void record_close(void);

/* ---------- activation (login.c) ---------- */

BOOL login_ok(void);
BOOL login_add_editor(HWND owner);
HWND app_window(void);
void login_deactivate(void);

/* ---------- the game world (game.c) ---------- */

typedef struct {
    wchar_t dir[ED_PATH];
    char name[48], when[32];
    BOOL cell, portal, revert, db_applied, done, restored;
    char world[16], schema[48];   /* whose database the update changed */
} Backup;
BOOL game_running(void);
BOOL game_may_change(char *report, size_t cap);
void game_plan(char *out, size_t cap);
int  game_backups(Backup *out, int max);
BOOL game_update(BOOL want_files, BOOL want_db, char *report, size_t cap);
BOOL game_restore(const Backup *b, char *report, size_t cap);
void game_relaunch(const wchar_t *options);
extern wchar_t app_options[512];
BOOL sky_set_field(int w, int b, const char *field, float v);
extern BOOL auto_yes;
BOOL *world_files_flag(void);
BOOL *world_db_flag(void);
void bake_report(char *out, size_t cap);

#endif
