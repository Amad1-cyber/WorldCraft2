/* Updating the game world. WorldCraft2 keeps your edits apart from the game until you ask for this: the
   game's cell.dat and portal.dat and the chosen server world's database are then changed.
   Every update is backed up first, refuses to run while the game is open, can be taken back, and never
   goes near the online world. */
#include "app.h"
#include <tlhelp32.h>
#include <time.h>

/* ---------- small helpers ---------- */

static void stamp_text(char *out, size_t cap)
{
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    snprintf(out, cap, "%04d%02d%02d-%02d%02d%02d", tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday, tm->tm_hour, tm->tm_min, tm->tm_sec);
}

BOOL game_running(void)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return FALSE;
    PROCESSENTRY32W entry = {sizeof(entry)};
    BOOL found = FALSE;
    for (BOOL more = Process32FirstW(snap, &entry); more && !found; more = Process32NextW(snap, &entry))
        found = !_wcsicmp(entry.szExeFile, L"client.exe") || !_wcsicmp(entry.szExeFile, L"acclient.exe");
    CloseHandle(snap);
    return found;
}

static BOOL file_unchanged(const wchar_t *path, const FILETIME *time, DWORD size)
{
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &fa))
        return FALSE;
    return fa.nFileSizeLow == size && CompareFileTime(&fa.ftLastWriteTime, time) == 0;
}

/* Copies src over dst by way of a temporary file beside dst, so dst is never left half written. */
static BOOL replace_file(const wchar_t *src, const wchar_t *dst)
{
    wchar_t temp[ED_PATH];
    swprintf_s(temp, ED_PATH, L"%ls.worldcraft2-new", dst);
    if (!CopyFileW(src, temp, FALSE))
        return FALSE;
    WIN32_FILE_ATTRIBUTE_DATA a, b;
    if (!GetFileAttributesExW(src, GetFileExInfoStandard, &a) || !GetFileAttributesExW(temp, GetFileExInfoStandard, &b) ||
        a.nFileSizeLow != b.nFileSizeLow) {
        DeleteFileW(temp);
        return FALSE;
    }
    SetFileAttributesW(dst, FILE_ATTRIBUTE_NORMAL);
    if (!MoveFileExW(temp, dst, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp);
        return FALSE;
    }
    return TRUE;
}

/* A made world keeps its own backups, so one world's files are never restored over another's. */
static void backups_dir(wchar_t *out)
{
    if (ed.world_folder[0]) {
        swprintf_s(out, ED_PATH, L"%ls\\backups", ed.world_folder);
    } else {
        swprintf_s(out, ED_PATH, L"%ls\\editor", ed.root);
        CreateDirectoryW(out, NULL);
        swprintf_s(out, ED_PATH, L"%ls\\editor\\backups", ed.root);
    }
    CreateDirectoryW(out, NULL);
}

static BOOL world_server_busy(char *report, size_t cap)
{
    MadeWorld w;
    if (!ed.world_folder[0] || !made_world_read(ed.world_folder, &w) || !world_server_running(&w))
        return FALSE;
    snprintf(report, cap, "this world's server is running: stop it first (World tab)");
    return TRUE;
}

/* A made world's server reads its own copy of the game files; it gets the new one too, and writes a fresh
   list of its records at the next start. */
static BOOL server_copy(const wchar_t *file, const wchar_t *from)
{
    if (!ed.world_folder[0])
        return TRUE;
    wchar_t data[ED_PATH], to[ED_PATH], pattern[ED_PATH];
    swprintf_s(data, ED_PATH, L"%ls\\server\\Bin\\ServerModes\\Release\\Data", ed.world_folder);
    if (GetFileAttributesW(data) == INVALID_FILE_ATTRIBUTES)
        return TRUE;        /* game files only */
    swprintf_s(to, ED_PATH, L"%ls\\%ls", data, file);
    if (!replace_file(from, to))
        return FALSE;
    swprintf_s(pattern, ED_PATH, L"%ls\\manifests\\%.*ls-*.manifest", data, (int)(wcslen(file) - 4), file);
    WIN32_FIND_DATAW found;
    HANDLE h = FindFirstFileW(pattern, &found);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            swprintf_s(to, ED_PATH, L"%ls\\manifests\\%ls", data, found.cFileName);
            DeleteFileW(to);
        } while (FindNextFileW(h, &found));
        FindClose(h);
    }
    return TRUE;
}

/* In the test modes there was no sign-in, so they may only change a copy of the game with its own scratch database,
   or a world made into the folder named with --worlds-dir. */
BOOL game_may_change(char *report, size_t cap)
{
    if (ed.role == ROLE_EDITOR) {
        snprintf(report, cap, "%s is a side editor: save or export your work, and an admin applies it (File, Merge another saved world).", ed.user);
        return FALSE;
    }
    size_t home = wcslen(worlds_home);
    BOOL test_world = home && ed.world_folder[0] && !_wcsnicmp(ed.world_folder, worlds_home, home) && ed.world_folder[home] == L'\\';
    if (!ed.test_mode || (ed.sandbox && (test_world || (ed.world_db_forced && _stricmp(ed.world_db, "ac1999_world_release")))))
        return TRUE;
    snprintf(report, cap, "the test modes cannot change the game: open WorldCraft2 normally and sign in");
    return FALSE;
}

static BOOL write_manifest(const wchar_t *dir, const char *status, BOOL cell, BOOL portal, BOOL db, const char *world, const char *schema,
                           const char *edits)
{
    wchar_t path[ED_PATH];
    swprintf_s(path, ED_PATH, L"%ls\\manifest.txt", dir);
    FILE *f = _wfopen(path, L"wb");
    if (!f)
        return FALSE;
    fprintf(f, "status=%s\ncell=%d\nportal=%d\ndatabase=%d\nworld=%s\nschema=%s\nuser=%s\nedits=%s\n", status, cell, portal, db, world, schema, ed.user,
            edits ? edits : "");
    fclose(f);
    return TRUE;
}

/* ---------- what an update would do ---------- */

void game_plan(char *out, size_t cap)
{
    EditCounts c;
    edit_counts(&c);
    BOOL cell = c.blocks || c.stat_changed || c.stat_added || c.stat_removed || c.bldg_changed;
    char a[220] = "", b[260] = "";
    if (cell || c.sky)
        snprintf(a, sizeof(a), "%s%s%s", cell ? "cell.dat" : "", cell && c.sky ? " and " : "", c.sky ? "portal.dat (sky)" : "");
    if (c.db_changed || c.db_added || c.db_removed || c.enc_added || c.enc_removed)
        snprintf(b, sizeof(b), "%d objects changed, %d added, %d removed, %d spawn cells added, %d removed", c.db_changed, c.db_added, c.db_removed,
                 c.enc_added, c.enc_removed);
    snprintf(out, cap, "%s%s%s%s", a[0] ? "client files: " : "", a, a[0] && b[0] ? "; " : "", b[0] ? b : "");
    if (!a[0] && !b[0])
        snprintf(out, cap, "nothing to update: the game world matches the editor");
    (void)b;
}

/* ---------- backups ---------- */

static BOOL manifest_flag(const char *text, const char *key)
{
    char want[32];
    snprintf(want, sizeof(want), "%s=1", key);
    return strstr(text, want) != NULL;
}

/* The value of a "key=value" line of a manifest. */
static void manifest_value(const char *text, const char *key, char *out, size_t cap, const char *fallback)
{
    char want[32];
    snprintf(want, sizeof(want), "\n%s=", key);
    const char *at = strstr(text, want);
    if (!at) {
        snprintf(out, cap, "%s", fallback);
        return;
    }
    at += strlen(want);
    snprintf(out, cap, "%.*s", (int)strcspn(at, "\r\n"), at);
}

int game_backups(Backup *out, int max)
{
    wchar_t dir[ED_PATH], pattern[ED_PATH];
    backups_dir(dir);
    swprintf_s(pattern, ED_PATH, L"%ls\\update-*", dir);
    WIN32_FIND_DATAW data;
    HANDLE h = FindFirstFileW(pattern, &data);
    int n = 0;
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    do {
        if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || n >= max)
            continue;
        Backup *b = &out[n];
        memset(b, 0, sizeof(*b));
        swprintf_s(b->dir, ED_PATH, L"%ls\\%ls", dir, data.cFileName);
        WideCharToMultiByte(CP_UTF8, 0, data.cFileName, -1, b->name, sizeof(b->name), NULL, NULL);
        wchar_t path[ED_PATH];
        swprintf_s(path, ED_PATH, L"%ls\\manifest.txt", b->dir);
        FILE *f = _wfopen(path, L"rb");
        char text[1024] = "";
        if (f) {
            size_t got = fread(text, 1, sizeof(text) - 1, f);
            text[got] = 0;
            fclose(f);
        }
        b->cell = manifest_flag(text, "cell");
        b->portal = manifest_flag(text, "portal");
        b->db_applied = manifest_flag(text, "database");
        manifest_value(text, "world", b->world, sizeof(b->world), "lan");
        manifest_value(text, "schema", b->schema, sizeof(b->schema), "ac1999_world_release");
        b->restored = strstr(text, "status=restored") != NULL;
        b->done = strstr(text, "status=done") != NULL || b->restored;
        swprintf_s(path, ED_PATH, L"%ls\\world_revert.sql", b->dir);
        b->revert = GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
        const char *name = strchr(b->name, '-');
        snprintf(b->when, sizeof(b->when), "%s", name ? name + 1 : b->name);
        ++n;
    } while (FindNextFileW(h, &data));
    FindClose(h);
    /* newest first */
    for (int i = 0; i < n / 2; ++i) {
        Backup t = out[i];
        out[i] = out[n - 1 - i];
        out[n - 1 - i] = t;
    }
    return n;
}

/* ---------- the update ---------- */

static BOOL innodb_tables(void)
{
    char *text = NULL;
    size_t n = 0;
    if (!db_query("SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME IN "
                  "('landblock_instance','landblock_instance_link','encounter') AND ENGINE = 'InnoDB'",
                  &text, &n))
        return FALSE;
    BOOL ok = text && atoi(text) == 3;
    free(text);
    return ok;
}

BOOL game_update(BOOL want_files, BOOL want_db, char *report, size_t cap)
{
    EditCounts c;
    edit_counts(&c);
    BOOL cell_changed = c.blocks || c.stat_changed || c.stat_added || c.stat_removed || c.bldg_changed;
    BOOL db_changed = c.db_changed || c.db_added || c.db_removed || c.enc_added || c.enc_removed;
    if (!game_may_change(report, cap))
        return FALSE;
    want_files = want_files && (cell_changed || c.sky);
    want_db = want_db && db_changed;
    if (want_db && !ed.world_update) {
        if (!want_files) {
            snprintf(report, cap, "%s is read-only here: its database is not written. Export world files writes the SQL for whoever runs that server.",
                     ed.world_label);
            return FALSE;
        }
        want_db = FALSE;
    }
    if (!want_files && !want_db) {
        snprintf(report, cap, "nothing to update: there are no edits for the parts you chose");
        return FALSE;
    }
    if (ed.damaged) {
        snprintf(report, cap, "cell.dat is damaged: restore it first (World tab, Earlier updates)");
        return FALSE;
    }
    if (game_running()) {
        snprintf(report, cap, "the game is running: close it first, then update");
        return FALSE;
    }
    if (want_files && world_server_busy(report, cap))
        return FALSE;
    if (want_files &&
        (!file_unchanged(ed.cell_path, &ed.cell_time, ed.cell_size) || !file_unchanged(ed.portal_path, &ed.portal_time, ed.portal_size))) {
        snprintf(report, cap, "the game's files changed since WorldCraft2 read them (another program changed them): restart WorldCraft2 first");
        return FALSE;
    }
    if (want_db) {
        if (!ed.have_db) {
            snprintf(report, cap, "the database of %s is not running: start that world and try again", ed.world_label);
            return FALSE;
        }
        if (!innodb_tables()) {
            snprintf(report, cap, "the world tables are not all InnoDB, so the update could not be undone cleanly: not applied");
            return FALSE;
        }
    }
    if (undo_pending())
        undo_commit("Edit");
    char stamp[32], name[64], edits[600];
    stamp_text(stamp, sizeof(stamp));
    snprintf(name, sizeof(name), "update-%s", stamp);
    bake_report(edits, sizeof(edits));

    /* 1. write the new files to a staging folder */
    ExportInfo ex;
    char exported[1500];
    if (!export_world_ex(name, &ex, exported, sizeof(exported))) {
        snprintf(report, cap, "the new files could not be written: %s", exported);
        return FALSE;
    }
    BOOL put_cell = want_files && (ex.blocks || ex.infos), put_portal = want_files && ex.portal;
    BOOL put_db = want_db;
    if (want_files && !put_cell && !put_portal)
        want_files = FALSE;
    if (!put_cell && !put_portal && !put_db) {
        snprintf(report, cap, "nothing to update");
        return FALSE;
    }

    /* 2. back up everything that is about to change */
    wchar_t root[ED_PATH], backup[ED_PATH], path[ED_PATH], from[ED_PATH];
    backups_dir(root);
    swprintf_s(backup, ED_PATH, L"%ls\\%hs", root, name);
    CreateDirectoryW(backup, NULL);
    BOOL ok = TRUE;
    if (put_cell) {
        swprintf_s(path, ED_PATH, L"%ls\\cell.dat", backup);
        ok = ok && CopyFileW(ed.cell_path, path, FALSE);
    }
    if (put_portal) {
        swprintf_s(path, ED_PATH, L"%ls\\portal.dat", backup);
        ok = ok && CopyFileW(ed.portal_path, path, FALSE);
    }
    swprintf_s(from, ED_PATH, L"%ls\\world_revert.sql", ex.dir);
    swprintf_s(path, ED_PATH, L"%ls\\world_revert.sql", backup);
    CopyFileW(from, path, FALSE);
    swprintf_s(from, ED_PATH, L"%ls\\world_edits.sql", ex.dir);
    swprintf_s(path, ED_PATH, L"%ls\\world_edits.sql", backup);
    CopyFileW(from, path, FALSE);
    swprintf_s(path, ED_PATH, L"%ls\\project-before.ac1proj", backup);
    project_save(path);
    if (!ok) {
        snprintf(report, cap, "the backup could not be made, so nothing was changed (is there room on the disk?)");
        write_manifest(backup, "failed", 0, 0, 0, ed.world_key, ed.world_db, edits);
        return FALSE;
    }
    write_manifest(backup, "started", put_cell, put_portal, put_db, ed.world_key, ed.world_db, edits);

    /* 3. the database first: it applies as one transaction or not at all */
    char problem[1024] = "";
    BOOL db_done = FALSE;
    if (put_db) {
        swprintf_s(path, ED_PATH, L"%ls\\world_edits.sql", ex.dir);
        if (!db_exec_file(path, problem, sizeof(problem))) {
            snprintf(report, cap, "the database refused the update, and nothing was changed: %s", problem);
            write_manifest(backup, "failed", put_cell, put_portal, 0, ed.world_key, ed.world_db, edits);
            return FALSE;
        }
        db_done = TRUE;
    }

    /* 4. the client files, one at a time, putting back what was replaced if one fails */
    BOOL cell_done = FALSE, portal_done = FALSE;
    if (put_cell) {
        swprintf_s(from, ED_PATH, L"%ls\\cell.dat", ex.dir);
        cell_done = replace_file(from, ed.cell_path);
    }
    if ((!put_cell || cell_done) && put_portal) {
        swprintf_s(from, ED_PATH, L"%ls\\portal.dat", ex.dir);
        portal_done = replace_file(from, ed.portal_path);
    }
    if ((put_cell && !cell_done) || (put_portal && !portal_done)) {
        if (cell_done) {
            swprintf_s(from, ED_PATH, L"%ls\\cell.dat", backup);
            replace_file(from, ed.cell_path);
        }
        if (db_done) {
            swprintf_s(path, ED_PATH, L"%ls\\world_revert.sql", backup);
            db_exec_file(path, problem, sizeof(problem));
        }
        snprintf(report, cap, "a game file could not be replaced (is it open or read-only?): everything was put back as it was");
        write_manifest(backup, "failed", 0, 0, 0, ed.world_key, ed.world_db, edits);
        return FALSE;
    }
    write_manifest(backup, "done", put_cell, put_portal, put_db, ed.world_key, ed.world_db, edits);
    BOOL served = (!put_cell || server_copy(L"cell.dat", ed.cell_path)) && (!put_portal || server_copy(L"portal.dat", ed.portal_path));
    snprintf(report, cap, "game world updated: %s%s%s%s. The originals are in %s\\%s%s",
             put_cell ? "cell.dat " : "", put_portal ? "portal.dat " : "", put_db ? "the database of " : "", put_db ? ed.world_label : "",
             ed.world_folder[0] ? "the world's backups folder" : "editor\\backups", name,
             served ? "" : ". The server's copy of the files could not be replaced: stop the server and update again");
    /* what was left out is not lost: the whole set of new files and SQL stays in the export folder */
    BOOL left_cell = (cell_changed || c.sky) && !put_cell && !put_portal, left_db = db_changed && !put_db;
    if (left_cell || left_db) {
        size_t n = strlen(report);
        snprintf(report + n, cap - n, "\n\nNot applied: %s%s%s. Those edits are kept in editor\\out\\export\\%s.",
                 left_cell ? "the client files" : "", left_cell && left_db ? " and " : "", left_db ? "the database changes (world_edits.sql)" : "", name);
    }
    return TRUE;
}

BOOL game_restore(const Backup *b, char *report, size_t cap)
{
    if (!game_may_change(report, cap))
        return FALSE;
    if (game_running()) {
        snprintf(report, cap, "the game is running: close it first");
        return FALSE;
    }
    if ((b->cell || b->portal) && world_server_busy(report, cap))
        return FALSE;
    if (b->db_applied) {
        /* never run one world's changes backwards on another */
        if (_stricmp(b->world, ed.world_key) || _stricmp(b->schema, ed.world_db)) {
            snprintf(report, cap, "that update changed the database of the '%s' world (%s). Sign in to that world to take it back.", b->world, b->schema);
            return FALSE;
        }
        if (!ed.world_update) {
            snprintf(report, cap, "%s is read-only here, so its database cannot be taken back", ed.world_label);
            return FALSE;
        }
    }
    wchar_t from[ED_PATH];
    char problem[1024] = "";
    BOOL cell = FALSE, portal = FALSE, db = FALSE;
    if (b->db_applied && b->revert) {
        if (!ed.have_db) {
            snprintf(report, cap, "the database of %s is not running: start that world so its changes can be taken back too", ed.world_label);
            return FALSE;
        }
        swprintf_s(from, ED_PATH, L"%ls\\world_revert.sql", b->dir);
        if (!db_exec_file(from, problem, sizeof(problem))) {
            snprintf(report, cap, "the database changes could not be taken back, so nothing was restored: %s", problem);
            return FALSE;
        }
        db = TRUE;
    }
    if (b->cell) {
        swprintf_s(from, ED_PATH, L"%ls\\cell.dat", b->dir);
        cell = replace_file(from, ed.cell_path);
    }
    if (b->portal) {
        swprintf_s(from, ED_PATH, L"%ls\\portal.dat", b->dir);
        portal = replace_file(from, ed.portal_path);
    }
    if ((b->cell && !cell) || (b->portal && !portal) || (cell && !server_copy(L"cell.dat", ed.cell_path)) ||
        (portal && !server_copy(L"portal.dat", ed.portal_path))) {
        snprintf(report, cap, "a game file could not be restored (is it open or read-only?)");
        return FALSE;
    }
    write_manifest(b->dir, "restored", b->cell, b->portal, b->db_applied, b->world, b->schema, "");
    snprintf(report, cap, "restored from %s: %s%s%s%s", b->name, cell ? "cell.dat " : "", portal ? "portal.dat " : "", db ? "the database of " : "",
             db ? ed.world_label : "");
    return TRUE;
}

/* Starts WorldCraft2 again with the same options, then closes this one: after an update the new
   world is read fresh. */
void game_relaunch(const wchar_t *options)
{
    wchar_t exe[ED_PATH], command[2 * ED_PATH];
    GetModuleFileNameW(NULL, exe, ED_PATH);
    swprintf_s(command, 2 * ED_PATH, L"\"%ls\" %ls", exe, options ? options : L"");
    STARTUPINFOW startup = {sizeof(startup)};
    PROCESS_INFORMATION process;
    if (CreateProcessW(exe, command, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process)) {
        CloseHandle(process.hProcess);
        CloseHandle(process.hThread);
    }
}
