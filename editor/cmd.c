/* Commands: every action the editor can do has a name, so the same list drives the menu bar, the
   command palette, the console, the keyboard shortcuts and script files. Also the world check
   (validation) and the honest feature list. */
#include "app.h"
#include <commdlg.h>
#include <shellapi.h>
#include <stdarg.h>

/* ---------- helpers for the commands ---------- */

static Pane *pane_now(void) { return &panes[active_pane]; }

static BOOL arg_float(const char *arg, int index, float *out)
{
    const char *p = arg;
    for (int i = 0; i < index; ++i) {
        while (*p && *p != ' ')
            ++p;
        while (*p == ' ')
            ++p;
    }
    if (!*p)
        return FALSE;
    char *end;
    double v = strtod(p, &end);
    if (end == p)
        return FALSE;
    *out = (float)v;
    return TRUE;
}

static void do_new(const char *arg)
{
    (void)arg;
    if (project_dirty && !app_confirm(L"Discard the changes that are not saved and start over from the original world?"))
        return;
    /* the original world: undo everything */
    while (undo_undo()) {}
    undo_clear();
    project_path[0] = 0;
    project_dirty = FALSE;
    app_title_changed();
    con_print("back at the original world (reload the editor to also reset terrain edits made before undo history)");
}

static void do_save(const char *arg)
{
    if (arg && *arg)
        MultiByteToWideChar(CP_UTF8, 0, arg, -1, project_path, ED_PATH);
    if (!project_path[0]) {
        /* the first save needs no questions: the world goes to editor\out\projects\world.ac1proj */
        wchar_t dir[ED_PATH];
        export_dir(dir, ED_PATH, "projects");
        swprintf_s(project_path, ED_PATH, L"%ls\\world.ac1proj", dir);
    }
    if (undo_pending())
        undo_commit("Edit");
    if (project_save(project_path)) {
        project_dirty = FALSE;
        app_title_changed();
        app_toast("world saved: %ls", wcsrchr(project_path, L'\\') ? wcsrchr(project_path, L'\\') + 1 : project_path);
    } else {
        app_toast("could not save the world");
    }
}

static void do_save_dialog(void)
{
    wchar_t file[ED_PATH] = L"world.ac1proj";
    OPENFILENAMEW ofn = {sizeof(ofn)};
    ofn.lpstrFilter = L"WorldCraft2 worlds (*.ac1proj)\0*.ac1proj\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = ED_PATH;
    ofn.lpstrDefExt = L"ac1proj";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    wchar_t dir[ED_PATH];
    export_dir(dir, ED_PATH, "projects");
    ofn.lpstrInitialDir = dir;
    if (!GetSaveFileNameW(&ofn))
        return;
    wcscpy_s(project_path, ED_PATH, file);
    do_save("");
}

static void do_save_as(const char *arg)
{
    (void)arg;
    do_save_dialog();
}

static void do_open(const char *arg)
{
    wchar_t file[ED_PATH] = L"";
    if (arg && *arg) {
        MultiByteToWideChar(CP_UTF8, 0, arg, -1, file, ED_PATH);
    } else {
        OPENFILENAMEW ofn = {sizeof(ofn)};
        ofn.lpstrFilter = L"WorldCraft2 worlds (*.ac1proj)\0*.ac1proj\0";
        ofn.lpstrFile = file;
        ofn.nMaxFile = ED_PATH;
        wchar_t dir[ED_PATH];
        export_dir(dir, ED_PATH, "projects");
        ofn.lpstrInitialDir = dir;
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
        if (!GetOpenFileNameW(&ofn))
            return;
    }
    if (project_load(file, FALSE)) {
        wcscpy_s(project_path, ED_PATH, file);
        project_dirty = FALSE;
        app_title_changed();
        app_toast("project opened");
    } else {
        app_toast("that project could not be opened");
    }
}

static void do_merge(const char *arg)
{
    wchar_t file[ED_PATH] = L"";
    if (arg && *arg) {
        MultiByteToWideChar(CP_UTF8, 0, arg, -1, file, ED_PATH);
    } else {
        OPENFILENAMEW ofn = {sizeof(ofn)};
        ofn.lpstrFilter = L"WorldCraft2 worlds (*.ac1proj)\0*.ac1proj\0";
        ofn.lpstrFile = file;
        ofn.nMaxFile = ED_PATH;
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
        if (!GetOpenFileNameW(&ofn))
            return;
    }
    if (project_load(file, TRUE))
        app_toast("merged: where both changed the same thing the merged project won (see the console)");
    else
        app_toast("that project could not be merged");
}

static void do_export(const char *arg)
{
    char report[1500];
    if (undo_pending())
        undo_commit("Edit");
    if (export_world(arg && *arg ? arg : "world", report, sizeof(report)))
        app_toast("exported; the game's own files were not touched");
    else
        app_toast("export failed");
    con_print("%s", report);
}

static void do_version(const char *arg) { (void)arg; version_save(); }

static BOOL world_files = TRUE, world_db = TRUE;

/* Puts the edited world into the game: the client's data files and the chosen world's database. */
static void do_update(const char *arg)
{
    BOOL files = world_files, db = world_db;
    if (!_stricmp(arg, "files")) { files = TRUE; db = FALSE; }
    else if (!_stricmp(arg, "db")) { files = FALSE; db = TRUE; }
    else if (!_stricmp(arg, "all")) { files = db = TRUE; }
    if (undo_pending())
        undo_commit("Edit");
    char plan[700];
    game_plan(plan, sizeof(plan));
    if (strstr(plan, "nothing to update")) {
        app_toast("there is nothing to update: the game world already matches your edits");
        return;
    }
    char refused[200];
    if (!game_may_change(refused, sizeof(refused))) {
        app_toast("%s", refused);
        return;
    }
    if (game_running()) {
        app_toast("the game is running: close it first, then update the game world");
        return;
    }
    wchar_t wplan[800], wworld[96], text[2000];
    MultiByteToWideChar(CP_UTF8, 0, plan, -1, wplan, 800);
    MultiByteToWideChar(CP_UTF8, 0, ed.world_label, -1, wworld, 96);
    swprintf_s(text, 2000,
               L"Update the game world with your edits?\n\nWorld: %ls%ls\n%ls\n\n"
               L"This changes %ls%ls%ls.\n"
               L"Everything that changes is backed up first to %ls, and \"Restore\" in the World tab puts it back.\n"
               L"%ls\n\n"
               L"WorldCraft2 will restart afterwards to read the updated world.",
               wworld, ed.world_live ? L" (LIVE: other people play here)" : L"", wplan, files ? L"the game's own files (cell.dat, portal.dat)" : L"",
               files && db && ed.world_update ? L" and " : L"",
               db && ed.world_update ? L"that world's database" : db ? L" (its database is read-only here and is left alone)" : L"",
               ed.world_folder[0] ? L"the world's backups folder" : L"editor\\backups",
               ed.world_folder[0] ? L"These are this world's own files and server; your other worlds are not affected."
                                  : L"The client's files are shared by every world you play, so terrain edits show on all of them.");
    if (!app_confirm_danger(text))
        return;
    if (ed.world_live && ed.world_update && db &&
        !app_confirm_danger(L"This world is LIVE. People playing there will meet these changes after its server restarts.\n\nReally write to its database?"))
        return;
    char report[1800];
    BOOL ok = game_update(files, db, report, sizeof(report));
    con_print("%s", report);
    wchar_t wreport[1900];
    MultiByteToWideChar(CP_UTF8, 0, report, -1, wreport, 1900);
    if (!auto_yes)
        MessageBoxW(NULL, wreport, ok ? L"WorldCraft2: game world updated" : L"WorldCraft2: the game world was not changed",
                MB_OK | (ok ? MB_ICONINFORMATION : MB_ICONWARNING));
    if (ok)
        app_relaunch();
}

static void do_restore(const char *arg)
{
    char refused[200];
    if (!game_may_change(refused, sizeof(refused))) {
        app_toast("%s", refused);
        return;
    }
    Backup list[32];
    int n = game_backups(list, 32);
    int pick = *arg ? atoi(arg) - 1 : 0;
    if (!n) {
        app_toast("there are no earlier updates to restore");
        app_open_panel(6);
        return;
    }
    if (pick < 0 || pick >= n) {
        con_print("restore <number>: 1 is the newest of %d updates (see the World tab)", n);
        app_open_panel(6);
        return;
    }
    Backup *b = &list[pick];
    wchar_t name[64], text[1400];
    MultiByteToWideChar(CP_UTF8, 0, b->name, -1, name, 64);
    swprintf_s(text, 1400,
               L"Put the game world back as it was before %ls?\n\nThe client files (cell.dat, portal.dat) are restored from the backup%ls.\n"
               L"Changes made by later updates to those files are undone too.\n\nWorldCraft2 will restart afterwards.",
               name, b->db_applied ? L", and the database changes of that update are taken back" : L"");
    if (!app_confirm_danger(text))
        return;
    char report[1200];
    BOOL ok = game_restore(b, report, sizeof(report));
    con_print("%s", report);
    wchar_t wreport[1300];
    MultiByteToWideChar(CP_UTF8, 0, report, -1, wreport, 1300);
    if (!auto_yes)
        MessageBoxW(NULL, wreport, ok ? L"WorldCraft2: restored" : L"WorldCraft2: nothing was restored", MB_OK | (ok ? MB_ICONINFORMATION : MB_ICONWARNING));
    if (ok)
        app_relaunch();
}

static void do_world(const char *arg) { (void)arg; app_open_panel(6); }

static void do_new_world(const char *arg)
{
    (void)arg;
    if (recording)
        return;     /* a tutorial shows a picture of the window instead */
    if (ed.test_mode || ed.role != ROLE_ADMIN) {
        app_toast("only a signed-in admin can create a world");
        return;
    }
    static NewWorld w;
    if (!new_world_dialog(app_window(), &w))
        return;
    wchar_t text[600];
    swprintf_s(text, 600, L"Your world \"%hs\" is ready: %d x %d landblocks%hs.\n\n"
                          L"Open it now? WorldCraft2 restarts, and you sign in to it.",
               w.name, w.land.width, w.land.length, w.server ? ", with a server of its own" : "");
    if (MessageBoxW(app_window(), text, L"WorldCraft2: your world is ready", MB_YESNO | MB_ICONINFORMATION) != IDYES) {
        app_toast("%s is in the list of worlds at the next sign-in", w.name);
        return;
    }
    if (project_dirty) {
        int answer = MessageBoxW(app_window(), L"Save the changes to the world you have open first?", L"WorldCraft2",
                                 MB_YESNOCANCEL | MB_ICONQUESTION);
        if (answer == IDCANCEL)
            return;
        if (answer == IDYES)
            do_save("");
    }
    app_relaunch();
}

/* The made world that is open, or a note that there is none. */
static const MadeWorld *made_or_say(void)
{
    const MadeWorld *w = made_world_open();
    if (!w)
        app_toast("this is for a world made with Create your own world");
    return w;
}

static void do_server_start(const char *arg)
{
    (void)arg;
    const MadeWorld *w = made_or_say();
    if (!w)
        return;
    if (ed.role != ROLE_ADMIN) {
        app_toast("only an admin starts the server");
        return;
    }
    char report[300];
    world_server_start(ed.world_folder, w, report, sizeof(report));
    app_toast("%s", report);
    con_print("%s", report);
}

static void do_server_stop(const char *arg)
{
    (void)arg;
    const MadeWorld *w = made_or_say();
    if (!w)
        return;
    if (ed.role != ROLE_ADMIN) {
        app_toast("only an admin stops the server");
        return;
    }
    char report[300];
    world_server_stop(ed.world_folder, w, report, sizeof(report));
    app_toast("%s", report);
    con_print("%s", report);
}

static void do_play_world(const char *arg)
{
    (void)arg;
    const MadeWorld *w = made_or_say();
    if (!w)
        return;
    if (ed.test_mode) {
        app_toast("the game is not started in the test modes");
        return;
    }
    MadeWorld copy = *w;
    char report[300];
    if (play_dialog(app_window(), ed.world_folder, &copy, report, sizeof(report)))
        app_toast("%s", report);
    made_world_changed();
}

static void do_set_start(const char *arg)
{
    if (!made_or_say())
        return;
    char refused[200];
    if (!game_may_change(refused, sizeof(refused))) {
        app_toast("%s", refused);
        return;
    }
    float x, y;
    if (sscanf(arg, "%f %f", &x, &y) == 2) {    /* setstart x y, in meters */
        char report[200];
        world_set_start(x, y, report, sizeof(report));
        app_toast("%s", report);
        return;
    }
    pick_start = TRUE;
}

static void do_world_folder(const char *arg)
{
    (void)arg;
    if (made_or_say())
        ShellExecuteW(NULL, L"open", ed.world_folder, NULL, NULL, SW_SHOWNORMAL);
}

static void do_add_user(const char *arg)
{
    (void)arg;
    if (ed.test_mode || ed.role != ROLE_ADMIN) {
        app_toast("only a signed-in admin can add a side editor");
        return;
    }
    login_add_editor(app_window());
}

static void do_signout(const char *arg)
{
    (void)arg;
    login_deactivate();
    app_toast("this computer is deactivated: WorldCraft2 asks for the Admin sign-in the next time it starts");
}
static void do_world_files(const char *arg) { (void)arg; world_files = !world_files; }

BOOL *world_files_flag(void) { return &world_files; }
BOOL *world_db_flag(void) { return &world_db; }
static void do_quit(const char *arg) { (void)arg; app_quit(); }
static void do_undo(const char *arg) { (void)arg; if (!undo_undo()) app_toast("nothing to undo"); }
static void do_redo(const char *arg) { (void)arg; if (!undo_redo()) app_toast("nothing to redo"); }
static void do_delete(const char *arg) { (void)arg; sel_delete(); }
static void do_select_all(const char *arg) { (void)arg; sel_all(); }
static void do_select_none(const char *arg) { (void)arg; sel_clear(); }
static void do_invert(const char *arg) { (void)arg; sel_invert(); }
static void do_same(const char *arg) { (void)arg; sel_same_model(); }
static void do_group(const char *arg) { (void)arg; sel_group(); }
static void do_ungroup(const char *arg) { (void)arg; sel_ungroup(); }
static void do_hide(const char *arg) { (void)arg; sel_hide(); }
static void do_show_all(const char *arg) { (void)arg; sel_unhide_all(); }
static void do_isolate(const char *arg) { (void)arg; sel_isolate(); }
static void do_lock(const char *arg) { (void)arg; sel_lock(TRUE); }
static void do_unlock(const char *arg) { (void)arg; sel_lock(FALSE); }
static void do_drop(const char *arg) { (void)arg; sel_drop(); }
static void do_slope(const char *arg) { (void)arg; sel_align_normal(); }
static void do_jitter(const char *arg) { (void)arg; sel_jitter(); }
static void do_snap_sel(const char *arg) { (void)arg; sel_snap_grid(); }
static void do_mirror_x(const char *arg) { (void)arg; sel_mirror(0); }
static void do_mirror_y(const char *arg) { (void)arg; sel_mirror(1); }

static void do_duplicate(const char *arg)
{
    (void)arg;
    if (!nsel)
        return;
    sel_duplicate_line(1, v3(4, 4, 0));
}

static void do_line(const char *arg)
{
    float n = g.dup_count, dx = g.dup_gap, dy = 0;
    arg_float(arg, 0, &n);
    arg_float(arg, 1, &dx);
    arg_float(arg, 2, &dy);
    sel_duplicate_line((int)n, v3(dx, dy, 0));
}

static void do_circle(const char *arg)
{
    float n = 8, r = 12;
    arg_float(arg, 0, &n);
    arg_float(arg, 1, &r);
    sel_duplicate_circle((int)n, r);
}

static void do_grid(const char *arg)
{
    float nx = 4, ny = 4, sx = 6, sy = 6;
    arg_float(arg, 0, &nx);
    arg_float(arg, 1, &ny);
    arg_float(arg, 2, &sx);
    arg_float(arg, 3, &sy);
    sel_duplicate_grid((int)nx, (int)ny, sx, sy);
}

static void do_rotate(const char *arg)
{
    float d = 15;
    arg_float(arg, 0, &d);
    sel_rotate_by(d);
}

static void do_nudge(const char *arg)
{
    float x = 0, y = 0, z = 0;
    arg_float(arg, 0, &x);
    arg_float(arg, 1, &y);
    arg_float(arg, 2, &z);
    sel_nudge(v3(x, y, z));
}

static void do_focus(const char *arg)
{
    (void)arg;
    Pane *p = pane_now();
    if (nsel) {
        V3 c = sel_center(), lo = c, hi = c;
        float radius = 6;
        for (int i = 0; i < nsel; ++i) {
            V3 w = obj_world(&ed.obj[sel[i]]);
            lo = v3(fminf(lo.x, w.x), fminf(lo.y, w.y), fminf(lo.z, w.z));
            hi = v3(fmaxf(hi.x, w.x), fmaxf(hi.y, w.y), fmaxf(hi.z, w.z));
            V3 a, b;
            if (view_mesh_bounds(&ed.obj[sel[i]], &a, &b))
                radius = fmaxf(radius, vlen(vsub(b, a)) * 0.5f * ed.obj[sel[i]].scale);
        }
        float spread = vlen(vsub(hi, lo)) * 0.5f;
        if (spread > 700.0f) {
            /* spread too far to see at once: go to the first one */
            V3 w = obj_world(&ed.obj[sel[0]]);
            view_focus(&p->cam, w, 12.0f);
        } else {
            view_focus(&p->cam, c, fmaxf(radius, spread));
        }
    } else if (cursor_valid) {
        view_focus(&p->cam, cursor_world, 60);
    }
}

static void do_home(const char *arg)
{
    (void)arg;
    Camera *c = &pane_now()->cam;
    int kind = c->kind;
    view_reset(c);
    c->kind = kind;
    V3 town = v3(32544.0f, 34640.0f, 0);
    const MadeWorld *made = made_world_open();
    if (made)
        town = v3(made->start_x, made->start_y, 0);
    terrain_sample(town.x, town.y, &town.z);
    c->yaw = 205;
    view_focus(c, town, 90);
}

static void do_view(const char *arg)
{
    Camera *c = &pane_now()->cam;
    if (!strcmp(arg, "top"))
        view_set_kind(c, 1);
    else if (!strcmp(arg, "front"))
        view_set_kind(c, 2);
    else if (!strcmp(arg, "side"))
        view_set_kind(c, 3);
    else {
        c->kind = 0;
    }
    if (c->kind) {
        c->pos = c->target.x || c->target.y ? c->target : c->pos;
        c->dist = clampf(c->dist < 20 ? 300 : c->dist, 60, 4000);
    }
}

static void do_top(const char *a) { (void)a; do_view("top"); }
static void do_front(const char *a) { (void)a; do_view("front"); }
static void do_side(const char *a) { (void)a; do_view("side"); }
static void do_persp(const char *a) { (void)a; do_view("persp"); }

static void do_goto(const char *arg)
{
    float x, y, z = 0;
    Camera *c = &pane_now()->cam;
    if (!arg_float(arg, 0, &x) || !arg_float(arg, 1, &y)) {
        con_print("usage: goto x y   (meters), or: block 0xA9B4, or: coords 42.1N 33.6E");
        return;
    }
    terrain_sample(x, y, &z);
    view_focus(c, v3(x, y, z), 80);
}

static void do_block(const char *arg)
{
    unsigned id = (unsigned)strtoul(arg, NULL, 16);
    int bx = id >> 8 & 255, by = id & 255;
    if (!block_find(bx, by)) {
        con_print("no landblock %04X", id & 0xffff);
        return;
    }
    V3 mid = v3(bx * BLOCK_METERS + 96, by * BLOCK_METERS + 96, 0);
    terrain_sample(mid.x, mid.y, &mid.z);
    view_focus(&pane_now()->cam, mid, 150);
    con_print("landblock %02X%02X", bx, by);
}

static void do_coords(const char *arg)
{
    char a[32], b[32];
    if (sscanf(arg, "%31s %31s", a, b) != 2) {
        con_print("usage: coords 42.1N 33.6E");
        return;
    }
    float ns = (float)atof(a), ew = (float)atof(b);
    if (strpbrk(a, "sS"))
        ns = -ns;
    if (strpbrk(b, "wW"))
        ew = -ew;
    char text[64];
    snprintf(text, sizeof(text), "%.1f %.1f", (ew * 10 + 1019.5f) * CELL_METERS, (ns * 10 + 1019.5f) * CELL_METERS);
    do_goto(text);
}

static void do_bookmark(const char *arg)
{
    int n = atoi(arg) - 1;
    if (n < 0 || n > 9)
        return;
    bookmark[n] = pane_now()->cam;
    bookmark_set[n] = TRUE;
    con_print("bookmark %d set", n + 1);
}

static void do_jump(const char *arg)
{
    int n = atoi(arg) - 1;
    if (n >= 0 && n < 10 && bookmark_set[n])
        pane_now()->cam = bookmark[n];
}

#define JUMP_FN(n) static void do_jump##n(const char *a) { (void)a; do_jump(#n); }
#define SETBM_FN(n) static void do_setbm##n(const char *a) { (void)a; do_bookmark(#n); }
SETBM_FN(1) SETBM_FN(2) SETBM_FN(3) SETBM_FN(4) SETBM_FN(5) SETBM_FN(6) SETBM_FN(7) SETBM_FN(8) SETBM_FN(9)
JUMP_FN(1) JUMP_FN(2) JUMP_FN(3) JUMP_FN(4) JUMP_FN(5) JUMP_FN(6) JUMP_FN(7) JUMP_FN(8) JUMP_FN(9)

static void do_tool(const char *arg)
{
    for (int i = 0; i < TL_COUNT; ++i)
        if (!_stricmp(arg, tool_name(i))) {
            tool_set(i);
            return;
        }
    con_print("tools: select move rotate scale raise lower smooth flatten terrace noise erode stamp paint road \"scene slot\" place scatter erase spline marker spawn ruler angle");
}

#define TOOL_FN(name, t) static void do_tool_##name(const char *a) { (void)a; tool_set(t); }
TOOL_FN(select, TL_SELECT) TOOL_FN(move, TL_MOVE) TOOL_FN(rotate, TL_ROTATE) TOOL_FN(scale, TL_SCALE)
TOOL_FN(raise, TL_RAISE) TOOL_FN(lower, TL_LOWER) TOOL_FN(smooth, TL_SMOOTH) TOOL_FN(flatten, TL_FLATTEN)
TOOL_FN(paint, TL_PAINT) TOOL_FN(place, TL_PLACE) TOOL_FN(scatter, TL_SCATTER) TOOL_FN(spline, TL_SPLINE)

static void do_play(const char *arg)
{
    (void)arg;
    g.walk = !g.walk;
    Pane *p = pane_now();
    if (g.walk) {
        p->cam.kind = 0;
        float z;
        if (terrain_sample(p->cam.pos.x, p->cam.pos.y, &z))
            p->cam.pos.z = z + 1.8f;
        p->cam.pitch = 0;
        con_print("play mode: walking on the land. F5 or Esc ejects.");
    } else {
        con_print("ejected: free camera");
    }
}

static void do_eject(const char *arg)
{
    (void)arg;
    if (g.walk)
        do_play("");
    else
        tool_cancel();
}

static void do_palette(const char *arg) { (void)arg; ui_palette_toggle(); }
static void do_console(const char *arg) { (void)arg; ui_console_toggle(); }
static void do_shot(const char *arg) { app_screenshot(arg); }

static void do_shading(const char *arg)
{
    for (int i = 0; i < SH_COUNT; ++i)
        if (!_stricmp(arg, shading_names[i]) || (*arg && strstr(shading_names[i], arg))) {
            g.shading = i;
            view_invalidate_all();
            return;
        }
    g.shading = (g.shading + 1) % SH_COUNT;
    view_invalidate_all();
    con_print("shading: %s", shading_names[g.shading]);
}

static void do_wire(const char *arg)
{
    (void)arg;
    g.shading = g.shading == SH_WIRE ? SH_LIT : SH_WIRE;
    view_invalidate_all();
}

static void do_toggle(const char *arg)
{
    struct { const char *name; BOOL *flag; } flags[] = {
        {"grid", &g.block_grid}, {"cells", &g.cell_grid}, {"axes", &g.axes}, {"objects", &g.objects},
        {"buildings", &g.buildings}, {"markers", &g.markers}, {"spawns", &g.encounters}, {"bounds", &g.bounds},
        {"labels", &g.labels}, {"fog", &g.fog}, {"sky", &g.sky}, {"stats", &g.stats}, {"minimap", &g.minimap},
        {"snap", &g.snap_grid}, {"surface", &g.snap_surface}, {"socket", &g.snap_socket}, {"quad", (BOOL *)&g.layout},
        {"tod", &g.tod_play}, {"far", &g.objects_far}, {"lockbuildings", &g.lock_buildings}};
    for (int i = 0; i < (int)(sizeof(flags) / sizeof(flags[0])); ++i)
        if (!_stricmp(arg, flags[i].name)) {
            *flags[i].flag = !*flags[i].flag;
            if (flags[i].flag == &g.encounters)
                ed.layer_visible[5] = g.encounters;
            con_print("%s: %s", arg, *flags[i].flag ? "on" : "off");
            return;
        }
    con_print("toggles: grid cells axes objects buildings markers spawns bounds labels fog sky stats minimap snap surface socket quad tod far lockbuildings");
}

#define TOGGLE_FN(name) static void do_t_##name(const char *a) { (void)a; do_toggle(#name); }
TOGGLE_FN(grid) TOGGLE_FN(cells) TOGGLE_FN(axes) TOGGLE_FN(stats) TOGGLE_FN(snap) TOGGLE_FN(quad) TOGGLE_FN(minimap) TOGGLE_FN(labels)
TOGGLE_FN(bounds) TOGGLE_FN(fog) TOGGLE_FN(spawns)

static void do_set(const char *arg)
{
    char name[32];
    float v = 0;
    if (sscanf(arg, "%31s %f", name, &v) != 2 && !(sscanf(arg, "%31s", name) == 1 && (!_stricmp(name, "model") || !_stricmp(name, "class")))) {
        con_print("set radius|strength|falloff|height|step|fov|dist|speed|draw|tod|weather|exposure|spacing|width <number>");
        return;
    }
    Camera *c = &pane_now()->cam;
    if (!_stricmp(name, "radius")) g.radius = v;
    else if (!_stricmp(name, "strength")) g.strength = v;
    else if (!_stricmp(name, "falloff")) g.falloff = v;
    else if (!_stricmp(name, "height")) { g.flat_height = v; g.flat_pick = FALSE; }
    else if (!_stricmp(name, "step")) g.snap_move = v;
    else if (!_stricmp(name, "fov")) c->fov = v;
    else if (!_stricmp(name, "dist")) c->dist = clampf(v, 4.0f, 30000.0f);
    else if (!_stricmp(name, "speed")) c->speed = v;
    else if (!_stricmp(name, "draw")) g.draw_dist = v;
    else if (!_stricmp(name, "tod")) g.tod = v;
    else if (!_stricmp(name, "weather")) g.weather = (int)v;
    else if (!_stricmp(name, "exposure")) g.exposure = v;
    else if (!_stricmp(name, "spacing")) g.spline_spacing = v;
    else if (!_stricmp(name, "width")) g.road_width = v;
    else if (!_stricmp(name, "terrace")) g.terrace_step = v;
    else if (!_stricmp(name, "type")) g.paint_type = (int)v;
    else if (!_stricmp(name, "slot")) g.scene_slot = (int)v;
    else if (!_stricmp(name, "marker")) g.marker_kind = (int)v;
    else if (!_stricmp(name, "class") || !_stricmp(name, "model")) {
        /* ids are too big for a float: read them as whole numbers (0x... allowed) */
        const char *value = strchr(arg, ' ');
        uint32_t id = value ? (uint32_t)strtoul(value, NULL, 0) : 0;
        asset_current = id;
        asset_is_weenie = !_stricmp(name, "class");
        if (asset_is_weenie)
            g.spawn_weenie = id;
        con_print(asset_is_weenie ? "class = %u" : "model = %08x", id);
        return;
    }
    else { con_print("unknown setting %s", name); return; }
    con_print("%s = %g", name, v);
}

static void do_time(const char *arg)
{
    float t;
    if (arg_float(arg, 0, &t))
        g.tod = clampf(t > 1.0f ? t / 24.0f : t, 0, 0.9999f);
}

static void do_sky(const char *arg)
{
    int w, b;
    char field[24];
    float v;
    if (sscanf(arg, "%d %d %23s %f", &w, &b, field, &v) != 4 || !sky_set_field(w, b, field, v))
        con_print("sky <weather number> <keyframe number> <begin|sun|heading|pitch|ambient|fogmin|fogmax> <value>");
    else
        con_print("weather %d keyframe %d: %s = %g", w, b, field, v);
}

static void do_weather(const char *arg)
{
    for (int i = 0; i < ed.region.nweather; ++i)
        if (!_stricmp(arg, ed.region.weather[i].name)) {
            g.weather = i;
            return;
        }
    g.weather = (g.weather + 1) % max(ed.region.nweather, 1);
    con_print("weather: %s", ed.region.weather[g.weather].name);
}

static void do_autotex(const char *arg)
{
    float r = g.radius * 2;
    arg_float(arg, 0, &r);
    if (cursor_valid)
        terrain_auto_texture(cursor_world, r);
}

static void do_stats(const char *arg)
{
    (void)arg;
    char text[600];
    stats_text(text, sizeof(text));
    con_print("%s", text);
}

static void do_validate(const char *arg) { (void)arg; validate_run(); app_open_panel(7); }
static void do_fix_dupes(const char *arg) { (void)arg; validate_fix_duplicates(); }
static void do_fix_ground(const char *arg) { (void)arg; validate_fix_below_ground(); }
static void do_bake(const char *arg)
{
    (void)arg;
    char text[1024];
    bake_report(text, sizeof(text));
    con_print("%s", text);
}

static void do_find(const char *arg)
{
    char needle[48];
    snprintf(needle, sizeof(needle), "%s", arg);
    for (char *p = needle; *p; ++p)
        *p = (char)tolower((unsigned char)*p);
    if (!needle[0]) {
        con_print("usage: find <part of a name or tag>");
        return;
    }
    sel_clear();
    int found = 0;
    for (int i = 0; i < ed.nobj; ++i) {
        const Obj *o = &ed.obj[i];
        if (!obj_pickable(o) || o->source == SRC_ENC)
            continue;
        char hay[96];
        snprintf(hay, sizeof(hay), "%s %s", o->name, o->tag);
        for (char *p = hay; *p; ++p)
            *p = (char)tolower((unsigned char)*p);
        if (strstr(hay, needle)) {
            sel_add(i);
            ++found;
        }
    }
    con_print("%d objects match '%s' and are selected", found, arg);
    if (found)
        do_focus("");
}

static void do_help(const char *arg)
{
    (void)arg;
    con_print("commands (also in the palette, F1):");
    char line[200] = "";
    for (int i = 0; i < command_count; ++i) {
        if (strlen(line) + strlen(commands[i].name) + 2 > 110) {
            con_print("  %s", line);
            line[0] = 0;
        }
        strcat_s(line, sizeof(line), commands[i].name);
        strcat_s(line, sizeof(line), " ");
    }
    if (line[0])
        con_print("  %s", line);
    con_print("also: goto x y | block 0xA9B4 | coords 42.1N 33.6E | set radius 80 | toggle grid | bind ctrl+k save | run script.txt");
}

static void do_clear(const char *arg) { (void)arg; con_clear(); }
static void do_panel(const char *arg) { app_open_panel(atoi(arg)); }

static void do_bind(const char *arg)
{
    char chord[48], name[64];
    if (sscanf(arg, "%47s %63s", chord, name) != 2) {
        con_print("usage: bind ctrl+k save");
        return;
    }
    cmd_bind(chord, name);
}

static void do_run(const char *arg) { cmd_run_script(arg); }

static void do_marker(const char *arg)
{
    float k = 1;
    arg_float(arg, 0, &k);
    g.marker_kind = (int)clampf(k, 1, MK_COUNT - 1);
    tool_set(TL_MARKER);
}

static void do_prefab(const char *arg)
{
    if (!*arg) {
        con_print("usage: prefab <name>   saves the selection");
        return;
    }
    prefab_save(arg);
}

static void do_place_prefab(const char *arg)
{
    if (cursor_valid && prefab_place(arg, cursor_world, 0))
        con_print("prefab placed");
    else
        con_print("no such prefab, or the mouse is not over the land");
}

static void do_reload_meshes(const char *arg)
{
    (void)arg;
    mesh_free_all();
    con_print("model cache emptied; models are read again as they are needed");
}

static void do_minimap_export(const char *arg)
{
    if (minimap_export(arg && *arg ? arg : "world-map"))
        con_print("map written to editor\\out\\maps");
}

static void do_hm_export(const char *arg)
{
    char report[300];
    if (!cursor_valid) {
        con_print("point at the land first");
        return;
    }
    int bx = (int)(cursor_world.x / BLOCK_METERS), by = (int)(cursor_world.y / BLOCK_METERS);
    heightmap_export(arg && *arg ? arg : "heightmap", max(bx - 2, 0), max(by - 2, 0), min(bx + 2, 254), min(by + 2, 254), report, sizeof(report));
    con_print("%s", report);
}

static void do_hm_world(const char *arg)
{
    char report[300];
    heightmap_export(arg && *arg ? arg : "world-heightmap", 0, 0, 254, 254, report, sizeof(report));
    con_print("%s", report);
}

static void do_spline_finish(const char *arg) { (void)arg; spline_commit(); }
static void do_spline_clear(const char *arg) { (void)arg; spline_clear(); }
static void do_nothing(const char *arg) { (void)arg; }
static void do_bigger(const char *arg) { (void)arg; g.radius = clampf(g.radius * 1.2f, 4, 600); }
static void do_smaller(const char *arg) { (void)arg; g.radius = clampf(g.radius / 1.2f, 4, 600); }
static void do_snap_to_grid_toggle(const char *arg) { (void)arg; g.snap_grid = !g.snap_grid; con_print("grid snapping %s", g.snap_grid ? "on" : "off"); }

static void do_features(const char *arg)
{
    (void)arg;
    int done = 0, partly = 0, mapped = 0, note = 0, none = 0;
    for (int i = 0; i < nfeatures; ++i) {
        done += !strcmp(features[i].status, "Done");
        partly += !strcmp(features[i].status, "Partly");
        mapped += !strcmp(features[i].status, "Mapped");
        note += !strcmp(features[i].status, "Annotation");
        none += !strncmp(features[i].status, "Not", 3);
    }
    con_print("%d requested features: %d done, %d partly, %d mapped to what AC1 has, %d editor annotations, %d not in the 1999 game", nfeatures, done, partly, mapped, note, none);
    app_open_panel(9);
}

static void do_ruler_clear(const char *arg) { (void)arg; ruler_state = 0; }

/* whole-landblock edits by name, for scripts: flattenblock A9B4, fillblock A9B4 3 ... */
static int block_arg(const char *arg)
{
    unsigned id = (unsigned)strtoul(arg, NULL, 16);
    return block_find(id >> 8 & 255, id & 255) ? (int)(id & 0xffff) : -1;
}

static void do_flatten_block(const char *arg) { int b = block_arg(arg); if (b >= 0) terrain_flatten_block(b); else con_print("flattenblock <landblock in hex>"); }
static void do_smooth_block(const char *arg) { int b = block_arg(arg); if (b >= 0) terrain_smooth_block(b, 2); else con_print("smoothblock <landblock in hex>"); }
static void do_noise_block(const char *arg) { int b = block_arg(arg); if (b >= 0) terrain_noise_block(b, 6.0f); else con_print("noiseblock <landblock in hex>"); }
static void do_erode_block(const char *arg) { int b = block_arg(arg); if (b >= 0) terrain_erode_block(b, 3); else con_print("erodeblock <landblock in hex>"); }

static void do_fill_block(const char *arg)
{
    int b = block_arg(arg), type = 1;
    const char *space = strchr(arg, ' ');
    if (space)
        type = atoi(space + 1);
    if (b >= 0)
        terrain_fill_block(b, type);
    else
        con_print("fillblock <landblock in hex> <ground type number>");
}

/* put x y 0x01000e2a  places a static model; put x y 1758 places a server object class */
static void do_put(const char *arg)
{
    float x, y;
    char id[32];
    if (sscanf(arg, "%f %f %31s", &x, &y, id) != 3) {
        con_print("put <x> <y> <model in hex like 0x01000e2a, or a class number>");
        return;
    }
    V3 at = v3(x, y, 0);
    terrain_sample(x, y, &at.z);
    int i = !strncmp(id, "0x", 2) ? obj_new((uint32_t)strtoul(id, NULL, 16), 0, at, 0, SRC_NEW) : obj_new(0, (uint32_t)atoi(id), at, 0, SRC_DB);
    if (i >= 0) {
        sel_clear();
        sel_add(i);
        undo_commit("Place");
        con_print("placed %s at %.1f %.1f", ed.obj[i].name, x, y);
    }
}

/* spawn x y 1234  puts a creature spawn in the cell at that place */
static void do_spawn(const char *arg)
{
    float x, y;
    unsigned weenie;
    if (sscanf(arg, "%f %f %u", &x, &y, &weenie) != 3) {
        con_print("spawn <x> <y> <creature class number>");
        return;
    }
    int bx = (int)(x / BLOCK_METERS), by = (int)(y / BLOCK_METERS);
    int cx = (int)((x - bx * BLOCK_METERS) / CELL_METERS), cy = (int)((y - by * BLOCK_METERS) / CELL_METERS);
    V3 at = v3(bx * BLOCK_METERS + (cx + 0.5f) * CELL_METERS, by * BLOCK_METERS + (cy + 0.5f) * CELL_METERS, 0);
    terrain_sample(at.x, at.y, &at.z);
    int i = obj_new(0, weenie, at, 0, SRC_ENC);
    if (i >= 0) {
        ed.obj[i].cell = (uint16_t)((cx & 15) << 4 | (cy & 15));
        undo_commit("Spawn cell");
        con_print("spawn cell added at landblock %04X, cell %d,%d", bx << 8 | by, cx, cy);
    }
}

const Command commands[] = {
    {"newworld", "File", "Create your own world...", NULL, do_new_world},
    {"-", "File", "-", NULL, do_nothing},
    {"new", "File", "Back to the original world", "ctrl+n", do_new},
    {"open", "File", "Open saved world...", "ctrl+o", do_open},
    {"save", "File", "Save world", "ctrl+s", do_save},
    {"saveas", "File", "Save world as...", "ctrl+shift+s", do_save_as},
    {"merge", "File", "Merge another saved world in...", NULL, do_merge},
    {"version", "File", "Save a numbered version", NULL, do_version},
    {"-", "File", "-", NULL, do_nothing},
    {"update", "File", "Update game world...", "ctrl+u", do_update},
    {"restore", "File", "Restore an earlier game world...", NULL, do_restore},
    {"world", NULL, "Open the World tab", NULL, do_world},
    {"adduser", "File", "Add a side editor...", NULL, do_add_user},
    {"signout", "File", "Deactivate this computer", NULL, do_signout},
    {"serverstart", "File", "Start this world's server", NULL, do_server_start},
    {"serverstop", "File", "Stop this world's server", NULL, do_server_stop},
    {"playworld", "File", "Play this world in the game...", NULL, do_play_world},
    {"setstart", "File", "Move the player start (then click the spot)", NULL, do_set_start},
    {"worldfolder", "File", "Open this world's folder", NULL, do_world_folder},
    {"worldfiles", NULL, "Toggle updating the client files", NULL, do_world_files},
    {"export", "File", "Export world files only (cell.dat, portal.dat, SQL)", "ctrl+e", do_export},
    {"screenshot", "File", "Screenshot", "f9", do_shot},
    {"hmexport", "File", "Export heightmap around the cursor", NULL, do_hm_export},
    {"hmworld", "File", "Export the whole world heightmap", NULL, do_hm_world},
    {"mapexport", "File", "Export the world map image", NULL, do_minimap_export},
    {"-", "File", "-", NULL, do_nothing},
    {"quit", "File", "Quit", "alt+f4", do_quit},

    {"undo", "Edit", "Undo", "ctrl+z", do_undo},
    {"redo", "Edit", "Redo", "ctrl+y", do_redo},
    {"-", "Edit", "-", NULL, do_nothing},
    {"delete", "Edit", "Delete", "delete", do_delete},
    {"duplicate", "Edit", "Duplicate", "ctrl+d", do_duplicate},
    {"drop", "Edit", "Drop to the ground", "end", do_drop},
    {"slope", "Edit", "Follow the slope", NULL, do_slope},
    {"jitter", "Edit", "Jitter position, turn and size", NULL, do_jitter},
    {"snapsel", "Edit", "Snap selection to the grid", NULL, do_snap_sel},
    {"mirrorx", "Edit", "Mirror east-west", NULL, do_mirror_x},
    {"mirrory", "Edit", "Mirror north-south", NULL, do_mirror_y},
    {"rotate", "Edit", "Turn selection 15 degrees", NULL, do_rotate},
    {"line", NULL, "Duplicate along a line", NULL, do_line},
    {"circle", NULL, "Duplicate around a circle", NULL, do_circle},
    {"grid", NULL, "Duplicate in a grid", NULL, do_grid},
    {"nudge", NULL, "Move the selection by x y z meters", NULL, do_nudge},

    {"selectall", "Select", "Select all", "ctrl+a", do_select_all},
    {"selectnone", "Select", "Select none", "ctrl+shift+a", do_select_none},
    {"invert", "Select", "Invert selection", "ctrl+i", do_invert},
    {"same", "Select", "Select the same kind", NULL, do_same},
    {"group", "Select", "Group", "ctrl+g", do_group},
    {"ungroup", "Select", "Ungroup", "ctrl+shift+g", do_ungroup},
    {"hide", "Select", "Hide selection", "h", do_hide},
    {"isolate", "Select", "Isolate selection", "shift+h", do_isolate},
    {"showall", "Select", "Show everything", "alt+h", do_show_all},
    {"lock", "Select", "Lock selection", "ctrl+l", do_lock},
    {"unlock", "Select", "Unlock selection", "ctrl+shift+l", do_unlock},
    {"find", NULL, "Find objects by name", NULL, do_find},
    {"put", NULL, "Place a model or class at x y", NULL, do_put},
    {"spawn", NULL, "Add a creature spawn at x y", NULL, do_spawn},
    {"flattenblock", NULL, "Flatten a landblock", NULL, do_flatten_block},
    {"smoothblock", NULL, "Smooth a landblock", NULL, do_smooth_block},
    {"noiseblock", NULL, "Add noise to a landblock", NULL, do_noise_block},
    {"erodeblock", NULL, "Erode a landblock", NULL, do_erode_block},
    {"fillblock", NULL, "Fill a landblock with a ground type", NULL, do_fill_block},

    {"select", "Tools", "Select tool", "q", do_tool_select},
    {"move", "Tools", "Move tool", "w", do_tool_move},
    {"rotatetool", "Tools", "Rotate tool", "e", do_tool_rotate},
    {"scaletool", "Tools", "Scale tool", "r", do_tool_scale},
    {"raise", "Tools", "Raise land", "1", do_tool_raise},
    {"lower", "Tools", "Lower land", "2", do_tool_lower},
    {"smooth", "Tools", "Smooth land", "3", do_tool_smooth},
    {"flatten", "Tools", "Flatten land", "4", do_tool_flatten},
    {"paint", "Tools", "Paint ground", "5", do_tool_paint},
    {"place", "Tools", "Place objects", "6", do_tool_place},
    {"scatter", "Tools", "Scatter objects", "7", do_tool_scatter},
    {"spline", "Tools", "Spline", "8", do_tool_spline},
    {"tool", NULL, "Choose a tool by name", NULL, do_tool},
    {"marker", NULL, "Marker tool with kind number", NULL, do_marker},
    {"finish", NULL, "Finish the spline", "enter", do_spline_finish},
    {"clearspline", NULL, "Clear the spline", NULL, do_spline_clear},
    {"bigger", NULL, "Bigger brush", "]", do_bigger},
    {"smaller", NULL, "Smaller brush", "[", do_smaller},
    {"autotex", "Tools", "Auto texture around the cursor", NULL, do_autotex},
    {"prefab", NULL, "Save selection as a prefab", NULL, do_prefab},
    {"placeprefab", NULL, "Place a prefab at the cursor", NULL, do_place_prefab},
    {"gridsnap", NULL, "Toggle grid snapping", NULL, do_snap_to_grid_toggle},

    {"focus", "View", "Focus on selection", "f", do_focus},
    {"home", "View", "Home (Holtburg, or the player start)", "home", do_home},
    {"top", "View", "Top view", "num7", do_top},
    {"front", "View", "Front view", "num1", do_front},
    {"side", "View", "Side view", "num3", do_side},
    {"persp", "View", "Perspective view", "num5", do_persp},
    {"quad", "View", "Four panes", "f4", do_t_quad},
    {"play", "View", "Play / eject", "f5", do_play},
    {"eject", NULL, "Eject", "escape", do_eject},
    {"wireframe", "View", "Wireframe", "f3", do_wire},
    {"shading", "View", "Next shading mode", "f2", do_shading},
    {"gridlines", "View", "Landblock grid", "g", do_t_grid},
    {"celllines", "View", "Cell grid", "shift+g", do_t_cells},
    {"axes", "View", "Axes", NULL, do_t_axes},
    {"stats", "View", "Statistics", "shift+f", do_t_stats},
    {"minimap", "View", "Minimap", "m", do_t_minimap},
    {"labels", "View", "Labels", NULL, do_t_labels},
    {"bounds", "View", "Bounding boxes", "b", do_t_bounds},
    {"spawns", "View", "Spawn cells", NULL, do_t_spawns},
    {"fog", "View", "Fog", NULL, do_t_fog},
    {"snapmode", "View", "Grid snapping", "x", do_t_snap},
    {"bookmark", NULL, "Set bookmark 1-9", NULL, do_bookmark},
    {"jump", NULL, "Jump to bookmark 1-9", NULL, do_jump},
    {"setbm1", NULL, "Set bookmark 1", "ctrl+1", do_setbm1},
    {"setbm2", NULL, "Set bookmark 2", "ctrl+2", do_setbm2},
    {"setbm3", NULL, "Set bookmark 3", "ctrl+3", do_setbm3},
    {"setbm4", NULL, "Set bookmark 4", "ctrl+4", do_setbm4},
    {"setbm5", NULL, "Set bookmark 5", "ctrl+5", do_setbm5},
    {"setbm6", NULL, "Set bookmark 6", "ctrl+6", do_setbm6},
    {"setbm7", NULL, "Set bookmark 7", "ctrl+7", do_setbm7},
    {"setbm8", NULL, "Set bookmark 8", "ctrl+8", do_setbm8},
    {"setbm9", NULL, "Set bookmark 9", "ctrl+9", do_setbm9},
    {"jump1", NULL, "Jump to bookmark 1", "alt+1", do_jump1},
    {"jump2", NULL, "Jump to bookmark 2", "alt+2", do_jump2},
    {"jump3", NULL, "Jump to bookmark 3", "alt+3", do_jump3},
    {"jump4", NULL, "Jump to bookmark 4", "alt+4", do_jump4},
    {"jump5", NULL, "Jump to bookmark 5", "alt+5", do_jump5},
    {"jump6", NULL, "Jump to bookmark 6", "alt+6", do_jump6},
    {"jump7", NULL, "Jump to bookmark 7", "alt+7", do_jump7},
    {"jump8", NULL, "Jump to bookmark 8", "alt+8", do_jump8},
    {"jump9", NULL, "Jump to bookmark 9", "alt+9", do_jump9},
    {"goto", NULL, "Go to x y meters", NULL, do_goto},
    {"block", NULL, "Go to a landblock (hex)", NULL, do_block},
    {"coords", NULL, "Go to game coordinates", NULL, do_coords},
    {"view", NULL, "View: top front side persp", NULL, do_view},
    {"rulerclear", NULL, "Clear the ruler", NULL, do_ruler_clear},

    {"time", "Sky", "Set the time of day (0-1)", NULL, do_time},
    {"weather", "Sky", "Next weather", NULL, do_weather},
    {"sky", NULL, "Set a sky keyframe number", NULL, do_sky},
    {"toggle", NULL, "Toggle a view option", NULL, do_toggle},
    {"set", NULL, "Set a number", NULL, do_set},

    {"validate", "World", "Check the world", "ctrl+k", do_validate},
    {"fixdupes", "World", "Remove duplicate objects", NULL, do_fix_dupes},
    {"fixground", "World", "Lift objects out of the ground", NULL, do_fix_ground},
    {"summary", "World", "Summary of your edits", NULL, do_bake},
    {"stats_text", "World", "World statistics", NULL, do_stats},
    {"reloadmeshes", "World", "Empty the model cache", NULL, do_reload_meshes},

    {"palette", "Help", "Command palette", "f1", do_palette},
    {"palette2", NULL, "Command palette", "ctrl+p", do_palette},
    {"console", "Help", "Console", "`", do_console},
    {"features", "Help", "What the editor can do", NULL, do_features},
    {"help", "Help", "List commands", NULL, do_help},
    {"clear", NULL, "Clear the console", NULL, do_clear},
    {"panel", NULL, "Open a dock tab (0 to 8)", NULL, do_panel},
    {"bind", NULL, "Bind a shortcut", NULL, do_bind},
    {"run", NULL, "Run a script file", NULL, do_run},
};

const int command_count = (int)(sizeof(commands) / sizeof(commands[0]));

/* ---------- shortcuts ---------- */

static char bound_chord[256][32];
static int bound_cmd[256];
static int nbound;

static const char *key_override(int i)
{
    for (int k = 0; k < nbound; ++k)
        if (bound_cmd[k] == i)
            return bound_chord[k];
    return NULL;
}

const char *cmd_key_for(const char *name)
{
    for (int i = 0; i < command_count; ++i)
        if (!strcmp(commands[i].name, name)) {
            const char *o = key_override(i);
            return o ? o : commands[i].key;
        }
    return NULL;
}

void cmd_bind(const char *chord, const char *name)
{
    int found = -1;
    for (int i = 0; i < command_count; ++i)
        if (!strcmp(commands[i].name, name))
            found = i;
    if (found < 0) {
        con_print("no command called %s", name);
        return;
    }
    for (int k = 0; k < nbound; ++k)
        if (bound_cmd[k] == found) {
            snprintf(bound_chord[k], sizeof(bound_chord[k]), "%s", chord);
            goto stored;
        }
    if (nbound < 256) {
        snprintf(bound_chord[nbound], sizeof(bound_chord[0]), "%s", chord);
        bound_cmd[nbound++] = found;
    }
stored:;
    wchar_t path[ED_PATH];
    swprintf_s(path, ED_PATH, L"%ls\\editor\\shortcuts.ini", ed.root);
    FILE *f = _wfopen(path, L"wb");
    if (f) {
        for (int k = 0; k < nbound; ++k)
            fprintf(f, "%s=%s\n", bound_chord[k], commands[bound_cmd[k]].name);
        fclose(f);
    }
    con_print("%s now runs %s (restart the editor to see it in the menus)", chord, name);
}

void cmd_load_keys(void)
{
    wchar_t path[ED_PATH];
    swprintf_s(path, ED_PATH, L"%ls\\editor\\shortcuts.ini", ed.root);
    FILE *f = _wfopen(path, L"rb");
    if (!f)
        return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        char *eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq = 0;
        char *name = eq + 1;
        name[strcspn(name, "\r\n")] = 0;
        for (int i = 0; i < command_count; ++i)
            if (!strcmp(commands[i].name, name) && nbound < 256) {
                snprintf(bound_chord[nbound], sizeof(bound_chord[0]), "%s", line);
                bound_cmd[nbound++] = i;
            }
    }
    fclose(f);
}

BOOL cmd_key(const char *chord)
{
    for (int k = 0; k < nbound; ++k)
        if (!strcmp(bound_chord[k], chord)) {
            commands[bound_cmd[k]].run("");
            return TRUE;
        }
    for (int i = 0; i < command_count; ++i) {
        if (!commands[i].key || strcmp(commands[i].key, chord))
            continue;
        if (key_override(i))
            continue;
        commands[i].run("");
        return TRUE;
    }
    return FALSE;
}

void cmd_exec(const char *line)
{
    char name[48];
    while (*line == ' ')
        ++line;
    if (!*line)
        return;
    int n = 0;
    while (line[n] && line[n] != ' ' && n < 47) {
        name[n] = line[n];
        ++n;
    }
    name[n] = 0;
    const char *arg = line + n;
    while (*arg == ' ')
        ++arg;
    for (int i = 0; i < command_count; ++i)
        if (!_stricmp(commands[i].name, name)) {
            commands[i].run(arg);
            return;
        }
    con_print("unknown command '%s' (help lists them)", name);
}

void cmd_run_script(const char *path)
{
    wchar_t wide[ED_PATH], full[ED_PATH];
    MultiByteToWideChar(CP_UTF8, 0, path, -1, wide, ED_PATH);
    if (wcschr(wide, L':'))
        wcscpy_s(full, ED_PATH, wide);
    else
        swprintf_s(full, ED_PATH, L"%ls\\editor\\scripts\\%ls", ed.root, wide);
    FILE *f = _wfopen(full, L"rb");
    if (!f) {
        con_print("script not found: %s (scripts live in editor\\scripts)", path);
        return;
    }
    char line[256];
    int n = 0;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!line[0] || line[0] == '#')
            continue;
        con_print("> %s", line);
        cmd_exec(line);
        ++n;
    }
    fclose(f);
    con_print("script finished: %d commands", n);
}

/* ---------- the world check ---------- */

int lint_count;
Lint *lint;
static int lint_cap;

static void lint_add(int object, int severity, const char *format, ...)
{
    if (lint_count == lint_cap) {
        lint_cap = lint_cap ? lint_cap * 2 : 256;
        lint = realloc(lint, (size_t)lint_cap * sizeof(Lint));
    }
    if (!lint || lint_count >= 5000)
        return;
    va_list args;
    va_start(args, format);
    vsnprintf(lint[lint_count].text, sizeof(lint[0].text), format, args);
    va_end(args);
    lint[lint_count].object = object;
    lint[lint_count].severity = severity;
    ++lint_count;
}

static int order_by_pos(const void *a, const void *b)
{
    const Obj *x = &ed.obj[*(const int *)a], *y = &ed.obj[*(const int *)b];
    if (x->block != y->block)
        return x->block < y->block ? -1 : 1;
    if (x->model != y->model)
        return x->model < y->model ? -1 : 1;
    if (x->weenie != y->weenie)
        return x->weenie < y->weenie ? -1 : 1;
    if (x->pos.x != y->pos.x)
        return x->pos.x < y->pos.x ? -1 : 1;
    if (x->pos.y != y->pos.y)
        return x->pos.y < y->pos.y ? -1 : 1;
    return 0;
}

static int *duplicate_pairs(int *count)
{
    int *order = malloc((size_t)(ed.nobj + 1) * sizeof(int)), n = 0;
    int *dupes = malloc((size_t)(ed.nobj + 1) * sizeof(int));
    *count = 0;
    if (!order || !dupes) {
        free(order);
        free(dupes);
        return NULL;
    }
    for (int i = 0; i < ed.nobj; ++i)
        if (obj_live(&ed.obj[i]) && ed.obj[i].source != SRC_MARK && ed.obj[i].source != SRC_ENC)
            order[n++] = i;
    qsort(order, (size_t)n, sizeof(int), order_by_pos);
    for (int i = 1; i < n; ++i) {
        const Obj *a = &ed.obj[order[i - 1]], *b = &ed.obj[order[i]];
        if (a->block == b->block && a->model == b->model && a->weenie == b->weenie && fabsf(a->pos.x - b->pos.x) < 0.02f &&
            fabsf(a->pos.y - b->pos.y) < 0.02f && fabsf(a->pos.z - b->pos.z) < 0.02f)
            dupes[(*count)++] = order[i];
    }
    free(order);
    return dupes;
}

void validate_run(void)
{
    lint_count = 0;
    int missing_models = 0, outside = 0, buried = 0, floating = 0, scaled = 0, unnamed_class = 0;
    for (int i = 0; i < ed.nobj; ++i) {
        const Obj *o = &ed.obj[i];
        if (!obj_live(o) || o->source == SRC_MARK)
            continue;
        V3 w = obj_world(o);
        if (w.x < 0 || w.y < 0 || w.x >= 2040 * CELL_METERS || w.y >= 2040 * CELL_METERS) {
            lint_add(i, 2, "outside the world: %s", o->name);
            ++outside;
            continue;
        }
        if (o->source == SRC_ENC) {
            if (!weenie_find(o->weenie))
                lint_add(i, 1, "spawn of an unknown class %u", o->weenie);
            continue;
        }
        if (o->model && !mesh_get(o->model)) {
            if (missing_models++ < 200)
                lint_add(i, 1, "model %08x cannot be read: %s", o->model, o->name);
        }
        if (o->source == SRC_DB && !weenie_find(o->weenie) && unnamed_class++ < 100)
            lint_add(i, 2, "class %u is not in the database: %s", o->weenie, o->name);
        float z;
        if (terrain_sample(w.x, w.y, &z)) {
            if (w.z < z - 2.5f && buried++ < 150)
                lint_add(i, 1, "%.1f m below the ground: %s", z - w.z, o->name);
            else if (w.z > z + 60.0f && floating++ < 100)
                lint_add(i, 0, "%.0f m above the ground: %s", w.z - z, o->name);
        }
        if (fabsf(o->scale - 1.0f) > 0.001f && scaled++ < 100)
            lint_add(i, 1, "scale %.2f will not be exported (the game stores none): %s", o->scale, o->name);
        if (o->source == SRC_DB && o->parent) {
            BOOL found = FALSE;
            for (int k = 0; k < ed.nobj && !found; ++k)
                found = ed.obj[k].guid == o->parent && obj_live(&ed.obj[k]);
            if (!found)
                lint_add(i, 2, "linked to a parent (%u) that is gone: %s", o->parent, o->name);
        }
    }
    int dupes_n;
    int *dupes = duplicate_pairs(&dupes_n);
    for (int i = 0; dupes && i < dupes_n && i < 300; ++i)
        lint_add(dupes[i], 1, "duplicate at the same place: %s", ed.obj[dupes[i]].name);
    free(dupes);
    /* classes in the database that nothing places */
    int *used_class = calloc((size_t)(ed.nweenie + 1), sizeof(int));
    int unused = 0;
    if (used_class) {
        for (int i = 0; i < ed.nobj; ++i)
            if (ed.obj[i].source == SRC_DB || ed.obj[i].source == SRC_ENC) {
                const Weenie *w = weenie_find(ed.obj[i].weenie);
                if (w)
                    used_class[w - ed.weenie] = 1;
            }
        for (int i = 0; i < ed.nweenie; ++i)
            unused += !used_class[i] && ed.weenie[i].setup;
        free(used_class);
    }
    /* landblocks with heights the table cannot say */
    int odd = 0;
    for (int i = 0; i < ed.nblocks; ++i) {
        const Block *b = &ed.blocks[i];
        for (int k = 0; k < VERTS && !odd; ++k)
            if (b->terrain[k] >> 2 & 31 && ((b->terrain[k] >> 2) & 31) >= ed.region.nterrain)
                ++odd;
    }
    if (odd)
        lint_add(-1, 2, "some landblocks use a ground type that is not in the region");
    lint_add(-1, 0, "%d placed classes are never used (informational)", unused);
    lint_add(-1, 0, "%d objects checked, %d models unreadable, %d outside the world, %d buried", ed.nobj, missing_models, outside, buried);
    con_print("check finished: %d findings", lint_count);
}

void validate_fix_duplicates(void)
{
    int n;
    int *dupes = duplicate_pairs(&n);
    int removed = 0;
    for (int i = 0; dupes && i < n; ++i) {
        if (!obj_pickable(&ed.obj[dupes[i]]) || ed.obj[dupes[i]].source == SRC_BUILDING)
            continue;
        obj_remove(dupes[i]);
        ++removed;
    }
    free(dupes);
    if (removed)
        undo_commit("Remove duplicates");
    con_print("%d duplicate objects removed (instances merged into one)", removed);
}

void validate_fix_below_ground(void)
{
    int lifted = 0;
    for (int i = 0; i < ed.nobj; ++i) {
        Obj *o = &ed.obj[i];
        if (!obj_live(o) || o->source == SRC_MARK || o->source == SRC_ENC || o->source == SRC_BUILDING)
            continue;
        V3 w = obj_world(o);
        float z;
        if (terrain_sample(w.x, w.y, &z) && w.z < z - 2.5f) {
            w.z = z;
            obj_set_world(o, w);
            ++lifted;
        }
    }
    if (lifted)
        undo_commit("Lift buried objects");
    con_print("%d objects lifted to the ground", lifted);
}

void stats_text(char *out, size_t cap)
{
    int counts[6] = {0};
    for (int i = 0; i < ed.nobj; ++i)
        if (obj_live(&ed.obj[i]))
            ++counts[ed.obj[i].source % 6];
    snprintf(out, cap, "%d landblocks (%d x %d of the world), %d static records\n%d placed by the server, %d static, %d buildings, %d added, %d markers, %d spawn cells\n%d classes, %d ground types, %d weather groups",
             ed.nblocks, 255, 255, ed.ninfo, counts[0], counts[1], counts[2], counts[3], counts[4], counts[5], ed.nweenie, ed.region.nterrain,
             ed.region.nweather);
}

/* ---------- the feature list ---------- */

Feature *features;
int nfeatures;

BOOL features_load(void)
{
    wchar_t path[ED_PATH];
    swprintf_s(path, ED_PATH, L"%ls\\editor\\features.tsv", ed.root);
    FILE *f = _wfopen(path, L"rb");
    if (!f)
        return FALSE;
    char line[512];
    int cap = 160;
    features = calloc((size_t)cap, sizeof(Feature));
    while (features && nfeatures < cap && fgets(line, sizeof(line), f)) {
        char *col[5];
        int c = 0;
        line[strcspn(line, "\r\n")] = 0;
        for (char *p = line; c < 5;) {
            col[c++] = p;
            char *tab = strchr(p, '\t');
            if (!tab)
                break;
            *tab = 0;
            p = tab + 1;
        }
        if (c < 5 || atoi(col[0]) <= 0)
            continue;
        Feature *ft = &features[nfeatures++];
        ft->number = atoi(col[0]);
        snprintf(ft->area, sizeof(ft->area), "%s", col[1]);
        snprintf(ft->name, sizeof(ft->name), "%s", col[2]);
        snprintf(ft->status, sizeof(ft->status), "%s", col[3]);
        snprintf(ft->note, sizeof(ft->note), "%s", col[4]);
    }
    fclose(f);
    return nfeatures > 0;
}
