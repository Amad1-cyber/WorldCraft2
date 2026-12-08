/* Create your own world: a name, how wide and long the land is and what it looks like, where new players
   start, and the server it belongs to. It is made in a folder of its own, from a copy of your game files and,
   for a server, of the server kit in local-server. Your other worlds are only read. */
#include "app.h"
#include <shlobj.h>
#include <dwmapi.h>
#include <ctype.h>

wchar_t worlds_home[ED_PATH];

/* ---------- files ---------- */

static BOOL exists(const wchar_t *path)
{
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

/* Links to other folders are never followed (cloud placeholders are ordinary files here). */
static BOOL is_link(const WIN32_FIND_DATAW *d)
{
    return (d->dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
           (d->dwReserved0 == IO_REPARSE_TAG_MOUNT_POINT || d->dwReserved0 == IO_REPARSE_TAG_SYMLINK);
}

/* What a copy of the game or server folder leaves behind: the player's pictures, logs, the old server's
   settings, and the archives (the new world writes its own). */
static BOOL left_out(const wchar_t *name)
{
    static const wchar_t *const names[] = {L"Screenshots", L"Logs", L"server.cfg", L"cell.dat", L"portal.dat"};
    for (int i = 0; i < (int)ARRAYSIZE(names); ++i)
        if (!_wcsicmp(name, names[i]))
            return TRUE;
    const wchar_t *dot = wcsrchr(name, L'.');
    return dot && (!_wcsicmp(dot, L".manifest") || !_wcsicmp(dot, L".log") || !_wcsicmp(dot, L".dmp"));
}

static BOOL copy_tree(const wchar_t *from, const wchar_t *to)
{
    if (!CreateDirectoryW(to, NULL) && GetLastError() != ERROR_ALREADY_EXISTS)
        return FALSE;
    wchar_t pattern[ED_PATH], a[ED_PATH], b[ED_PATH];
    swprintf_s(pattern, ED_PATH, L"%ls\\*", from);
    WIN32_FIND_DATAW d;
    HANDLE h = FindFirstFileW(pattern, &d);
    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    BOOL ok = TRUE;
    do {
        if (!wcscmp(d.cFileName, L".") || !wcscmp(d.cFileName, L"..") || left_out(d.cFileName) || is_link(&d))
            continue;
        swprintf_s(a, ED_PATH, L"%ls\\%ls", from, d.cFileName);
        swprintf_s(b, ED_PATH, L"%ls\\%ls", to, d.cFileName);
        if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            ok = copy_tree(a, b);
        else
            ok = CopyFileW(a, b, FALSE) && SetFileAttributesW(b, FILE_ATTRIBUTE_NORMAL);
    } while (ok && FindNextFileW(h, &d));
    FindClose(h);
    return ok;
}

/* Only ever used on a world folder made a moment ago, when making it failed. */
static void delete_tree(const wchar_t *folder)
{
    wchar_t pattern[ED_PATH], path[ED_PATH];
    swprintf_s(pattern, ED_PATH, L"%ls\\*", folder);
    WIN32_FIND_DATAW d;
    HANDLE h = FindFirstFileW(pattern, &d);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(d.cFileName, L".") || !wcscmp(d.cFileName, L".."))
                continue;
            swprintf_s(path, ED_PATH, L"%ls\\%ls", folder, d.cFileName);
            if (is_link(&d)) {
                RemoveDirectoryW(path);
                DeleteFileW(path);
            } else if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                delete_tree(path);
            } else {
                SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(path);
            }
        } while (FindNextFileW(h, &d));
        FindClose(h);
    }
    RemoveDirectoryW(folder);
}

static BOOL write_text(const wchar_t *path, const char *text)
{
    FILE *f = _wfopen(path, L"wb");
    if (!f)
        return FALSE;
    BOOL ok = fputs(text, f) >= 0;
    return !fclose(f) && ok;
}

/* ---------- names and ports ---------- */

static void default_home(void)
{
    if (worlds_home[0])
        return;
    wchar_t local[ED_PATH];
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", local, ED_PATH))
        swprintf_s(local, ED_PATH, L"%ls\\editor", ed.root);
    swprintf_s(worlds_home, ED_PATH, L"%ls\\WorldCraft2\\worlds", local);
}

static BOOL key_taken(const char *key)
{
    wchar_t ini[ED_PATH], section[32], label[8], folder[ED_PATH];
    swprintf_s(ini, ED_PATH, L"%ls\\editor\\worlds.ini", ed.root);
    swprintf_s(section, 32, L"world:%hs", key);
    GetPrivateProfileStringW(section, L"label", L"", label, 8, ini);
    swprintf_s(folder, ED_PATH, L"%ls\\%hs", worlds_home, key);
    return label[0] || exists(folder) || !_stricmp(key, "lan") || !_stricmp(key, "files") || !_stricmp(key, "online");
}

/* A short name for the folder and the list, made from the world's name. */
static void make_key(const char *name, char *key, size_t cap)
{
    char base[16];
    int n = 0;
    for (const char *p = name; *p && n < 12; ++p)     /* 12 and "-99" fit the list's 15 */
        if (isalnum((unsigned char)*p))
            base[n++] = (char)tolower((unsigned char)*p);
        else if (n && base[n - 1] != '-')
            base[n++] = '-';
    while (n && base[n - 1] == '-')
        --n;
    base[n] = 0;
    if (!n)
        strcpy_s(base, sizeof(base), "world");
    snprintf(key, cap, "%s", base);
    for (int i = 2; key_taken(key) && i < 100; ++i)
        snprintf(key, cap, "%s-%d", base, i);
}

/* Is the port (or, for a game port, the one after it) used by something running or by another made world? */
static BOOL port_taken(int port, BOOL game)
{
    static World list[MOST_WORLDS];
    int n = worlds_list(list, MOST_WORLDS);
    for (int i = 0; i < n; ++i) {
        MadeWorld w;
        if (game && list[i].folder[0] && made_world_read(list[i].folder, &w) && abs(w.port - port) < 2)
            return TRUE;
        if (!game && list[i].db_port == port)
            return TRUE;
    }
    if (game)
        return udp_open_here(port) || udp_open_here(port + 1) || abs(port - 9110) < 2 || abs(port - 19110) < 2;
    return tcp_open_here(port) || port == 33910 || port == 33911;
}

int new_world_port(void)
{
    for (int port = 9120; port < 9600; port += 10)
        if (!port_taken(port, TRUE))
            return port;
    return 9120;
}

/* ---------- the database ---------- */

static BOOL run_sql(const wchar_t *admin, const wchar_t *folder, const char *sql, const wchar_t *log)
{
    wchar_t file[ED_PATH], exe[ED_PATH], args[2 * ED_PATH];
    swprintf_s(file, ED_PATH, L"%ls\\setup.sql", folder);
    server_files(L"mariadb\\bin\\mariadb.exe", exe);
    swprintf_s(args, 2 * ED_PATH, L"--defaults-file=\"%ls\" --skip-ssl", admin);
    BOOL ok = write_text(file, sql) && run_hidden(exe, args, folder, file, NULL, log, 120000);
    DeleteFileW(file);
    return ok;
}

/* The creature, item and spell definitions come from the LAN world's database (only read), which is started
   for the moment it takes when it is not already running. */
static BOOL dump_definitions(const wchar_t *folder, const wchar_t *to, const wchar_t *log, char *problem, size_t cap)
{
    wchar_t ini[ED_PATH], admin[ED_PATH], data[ED_PATH], exe[ED_PATH], args[2 * ED_PATH];
    server_files(L"database.ini", ini);
    server_files(L"database-admin.ini", admin);
    server_files(L"database", data);
    server_files(L"mariadb\\bin\\mariadb-dump.exe", exe);
    int port = (int)GetPrivateProfileIntW(L"mysqld", L"port", 33910, ini);
    BOOL started = FALSE;
    if (!tcp_open_here(port)) {
        wchar_t lan_log[ED_PATH];
        swprintf_s(lan_log, ED_PATH, L"%ls\\lan-database.log", folder);
        started = database_start(ini, data, port, lan_log);
        if (!started) {
            snprintf(problem, cap, "the LAN world's database did not start, so its creature and item definitions cannot be copied");
            return FALSE;
        }
    }
    swprintf_s(args, 2 * ED_PATH, L"--defaults-file=\"%ls\" --skip-ssl --single-transaction --databases ac1999_world_release", admin);
    BOOL ok = run_hidden(exe, args, folder, NULL, to, log, 900000);
    if (started)
        database_stop(admin);
    if (!ok)
        snprintf(problem, cap, "the definitions could not be copied from the LAN world's database (setup.log says why)");
    return ok;
}

/* A MariaDB of the world's own: it holds a copy of the definitions with no creatures or objects placed, and
   gets the characters of whoever plays there. */
static BOOL make_database(const wchar_t *folder, int port, const char *game_password, Progress progress, void *context,
                          char *problem, size_t cap)
{
    wchar_t ini[ED_PATH], data[ED_PATH], admin[ED_PATH], log[ED_PATH], dblog[ED_PATH], exe[ED_PATH], args[4 * ED_PATH];
    wchar_t content[ED_PATH];
    swprintf_s(ini, ED_PATH, L"%ls\\database.ini", folder);
    swprintf_s(data, ED_PATH, L"%ls\\database", folder);
    swprintf_s(admin, ED_PATH, L"%ls\\database-admin.ini", folder);
    swprintf_s(log, ED_PATH, L"%ls\\setup.log", folder);
    swprintf_s(dblog, ED_PATH, L"%ls\\database.log", folder);
    swprintf_s(content, ED_PATH, L"%ls\\definitions.sql", folder);
    char root_password[64], text[600];
    if (!random_secret(root_password, sizeof(root_password))) {
        snprintf(problem, cap, "no random password could be made");
        return FALSE;
    }
    snprintf(text, sizeof(text),
             "[mysqld]\r\nbind-address=127.0.0.1\r\nskip-name-resolve\r\nperformance-schema=OFF\r\ninnodb-buffer-pool-size=96M\r\n"
             "character-set-server=utf8mb4\r\ncollation-server=utf8mb4_general_ci\r\nport=%d\r\n", port);
    if (!write_text(ini, text)) {
        snprintf(problem, cap, "the database settings could not be written");
        return FALSE;
    }
    progress(context, "Making the world's database...");
    server_files(L"mariadb\\bin\\mariadb-install-db.exe", exe);
    swprintf_s(args, 4 * ED_PATH, L"--datadir=\"%ls\" --port=%d --password=%hs --config=\"%ls\"", data, port, root_password, ini);
    BOOL installed = run_hidden(exe, args, folder, NULL, log, log, 300000);
    SecureZeroMemory(args, sizeof(args));
    snprintf(text, sizeof(text), "[client]\r\nuser=root\r\npassword=%s\r\nhost=127.0.0.1\r\nport=%d\r\nprotocol=tcp\r\n",
             root_password, port);
    BOOL ok = installed && write_text(admin, text);
    SecureZeroMemory(text, sizeof(text));
    if (!ok || !database_start(ini, data, port, dblog)) {
        snprintf(problem, cap, "the world's database could not be made (setup.log and database.log say why)");
        return FALSE;
    }
    snprintf(text, sizeof(text),
             "CREATE DATABASE IF NOT EXISTS `ac1999_shard_release`;\n"
             "CREATE USER 'wc2'@'127.0.0.1' IDENTIFIED BY '%s';\n"
             "GRANT SELECT ON `ac1999_world_release`.* TO 'wc2'@'127.0.0.1';\n"
             "GRANT ALL ON `ac1999_shard_release`.* TO 'wc2'@'127.0.0.1';\n",
             game_password);
    ok = run_sql(admin, folder, text, log);
    SecureZeroMemory(text, sizeof(text));
    if (!ok)
        snprintf(problem, cap, "the world's database accounts could not be made (setup.log says why)");
    if (ok) {
        progress(context, "Copying the creature, item and spell definitions...");
        ok = dump_definitions(folder, content, log, problem, cap);
    }
    if (ok) {
        progress(context, "Loading them into the new world (about a minute)...");
        server_files(L"mariadb\\bin\\mariadb.exe", exe);
        swprintf_s(args, 4 * ED_PATH, L"--defaults-file=\"%ls\" --skip-ssl", admin);
        ok = run_hidden(exe, args, folder, content, log, log, 1800000) &&
             run_sql(admin, folder,
                     "USE `ac1999_world_release`;\n"
                     "DELETE FROM landblock_instance_link;\n"
                     "DELETE FROM landblock_instance;\n"
                     "DELETE FROM encounter;\n",
                     log);
        if (!ok)
            snprintf(problem, cap, "the definitions could not be loaded (setup.log says why)");
    }
    DeleteFileW(content);
    database_stop(admin);
    return ok;
}

/* ---------- making it ---------- */

static BOOL write_dats(const NewWorld *w, const wchar_t *client, Progress progress, void *context, char *problem, size_t cap)
{
    wchar_t from[ED_PATH], to[ED_PATH];
    Dat made = {0}, before = {0};
    WriteList list = {0};
    char why[300] = "";
    progress(context, "Shaping the land and the sea around it...");
    swprintf_s(from, ED_PATH, L"%ls\\cell.dat", ed.base_game);
    swprintf_s(to, ED_PATH, L"%ls\\cell.dat", client);
    BOOL ok = dat_load(&made, from) && dat_load(&before, from) && land_write_cells(&w->land, &made, &before, &list);
    if (ok) {
        progress(context, "Checking every record of the new land...");
        ok = save_checked(&made, to, &before, &list, why, sizeof(why));
    }
    writes_free(&list);
    dat_free(&made);
    dat_free(&before);
    if (!ok) {
        snprintf(problem, cap, "the new cell.dat could not be written %s", why);
        return FALSE;
    }
    progress(context, "Setting where new characters start...");
    swprintf_s(from, ED_PATH, L"%ls\\portal.dat", ed.base_game);
    swprintf_s(to, ED_PATH, L"%ls\\portal.dat", client);
    float z = land_height_at(&w->land, w->land.start_x, w->land.start_y) + 0.005f;
    ok = dat_load(&made, from) && dat_load(&before, from) &&
         land_write_start(&made, &list, w->land.start_x, w->land.start_y, z) &&
         save_checked(&made, to, &before, &list, why, sizeof(why));
    writes_free(&list);
    dat_free(&made);
    dat_free(&before);
    if (!ok)
        snprintf(problem, cap, "the new portal.dat could not be written %s", why);
    return ok;
}

static BOOL make_server(const NewWorld *w, int db_port, Progress progress, void *context, char *problem, size_t cap)
{
    wchar_t kit[ED_PATH], server[ED_PATH], from[ED_PATH], to[ED_PATH];
    progress(context, "Setting up the world's game server...");
    server_files(L"Server", kit);
    swprintf_s(server, ED_PATH, L"%ls\\server", w->folder);
    if (!copy_tree(kit, server)) {
        snprintf(problem, cap, "the server could not be copied from local-server");
        return FALSE;
    }
    static const wchar_t *const dats[] = {L"cell.dat", L"portal.dat"};
    for (int i = 0; i < 2; ++i) {
        swprintf_s(from, ED_PATH, L"%ls\\client\\%ls", w->folder, dats[i]);
        swprintf_s(to, ED_PATH, L"%ls\\Bin\\ServerModes\\Release\\Data\\%ls", server, dats[i]);
        if (!CopyFileW(from, to, FALSE)) {
            snprintf(problem, cap, "the server's copy of %ls could not be made", dats[i]);
            return FALSE;
        }
    }
    swprintf_s(to, ED_PATH, L"%ls\\Bin\\Logs", server);
    CreateDirectoryW(to, NULL);
    char password[64], text[900];
    if (!random_secret(password, sizeof(password))) {
        snprintf(problem, cap, "no random password could be made");
        return FALSE;
    }
    if (!make_database(w->folder, db_port, password, progress, context, problem, cap))
        return FALSE;
    snprintf(text, sizeof(text),
             "# Made by WorldCraft2 for the world %s\r\n"
             "server_mode=release\r\nworld_name=%s\r\nbind_ip=%s\r\nbind_port=%d\r\n"
             "database_host=127.0.0.1\r\ndatabase_port=%d\r\ndatabase_user=wc2\r\ndatabase_password=%s\r\n"
             "world_database_name=ac1999_world_release\r\nshard_database_name=ac1999_shard_release\r\n"
             "auto_create_accounts=1\r\nmax_accounts_per_ip=0\r\nmax_sessions_per_ip=0\r\n",
             w->name, w->name, w->network ? "0.0.0.0" : "127.0.0.1", w->port, db_port, password);
    swprintf_s(to, ED_PATH, L"%ls\\Bin\\server.cfg", server);
    BOOL ok = write_text(to, text);
    SecureZeroMemory(text, sizeof(text));
    SecureZeroMemory(password, sizeof(password));
    if (!ok)
        snprintf(problem, cap, "the server's settings could not be written");
    return ok;
}

BOOL new_world_create(NewWorld *w, Progress progress, void *context, char *problem, size_t cap)
{
    default_home();
    wchar_t cell[ED_PATH], portal[ED_PATH];
    swprintf_s(cell, ED_PATH, L"%ls\\cell.dat", ed.base_game);
    swprintf_s(portal, ED_PATH, L"%ls\\portal.dat", ed.base_game);
    if (!w->name[0]) {
        snprintf(problem, cap, "give the world a name");
        return FALSE;
    }
    if (w->land.width < LAND_SMALLEST || w->land.width > LAND_LARGEST || w->land.length < LAND_SMALLEST ||
        w->land.length > LAND_LARGEST) {
        snprintf(problem, cap, "the width and length are from %d to %d landblocks", LAND_SMALLEST, LAND_LARGEST);
        return FALSE;
    }
    if (!land_start_ok(&w->land, w->land.start_x, w->land.start_y)) {
        snprintf(problem, cap, "choose a start on dry land");
        return FALSE;
    }
    if (!exists(cell) || !exists(portal)) {
        snprintf(problem, cap, "the game files to start from are not there");
        return FALSE;
    }
    if (w->server && !server_kit_ready()) {
        snprintf(problem, cap, "a server needs the server kit (the local-server folder); choose game files only");
        return FALSE;
    }
    if (w->server && (w->port < 1024 || w->port > 65000 || port_taken(w->port, TRUE))) {
        snprintf(problem, cap, "game port %d is in use or not allowed: choose another, such as %d", w->port, new_world_port());
        return FALSE;
    }
    make_key(w->name, w->key, sizeof(w->key));
    swprintf_s(w->folder, ED_PATH, L"%ls\\%hs", worlds_home, w->key);
    ULARGE_INTEGER room = {0};
    SHCreateDirectoryExW(NULL, worlds_home, NULL);
    if (GetDiskFreeSpaceExW(worlds_home, &room, NULL, NULL) && room.QuadPart < (w->server ? 1200ull : 300ull) << 20) {
        snprintf(problem, cap, "there is not enough room on the disk (about %s is needed)", w->server ? "1.2 GB" : "300 MB");
        return FALSE;
    }
    if (!CreateDirectoryW(w->folder, NULL)) {
        snprintf(problem, cap, "the world's folder could not be made");
        return FALSE;
    }
    wchar_t client[ED_PATH], from[ED_PATH], to[ED_PATH];
    swprintf_s(client, ED_PATH, L"%ls\\client", w->folder);
    progress(context, "Copying the game files...");
    BOOL ok = copy_tree(ed.base_game, client);
    if (!ok)
        snprintf(problem, cap, "the game files could not be copied");
    /* the 1999 client needs ZTicketC.dll beside it */
    swprintf_s(to, ED_PATH, L"%ls\\ZTicketC.dll", client);
    swprintf_s(from, ED_PATH, L"%ls\\ZTicketC.dll", server_home);
    if (ok && !exists(to) && exists(from))
        CopyFileW(from, to, TRUE);
    ok = ok && write_dats(w, client, progress, context, problem, cap);
    int db_port = 0;
    if (ok && w->server) {
        for (db_port = 33920; db_port < 34900 && port_taken(db_port, FALSE); ++db_port) {}
        ok = make_server(w, db_port, progress, context, problem, cap);
    }
    if (ok) {
        MadeWorld made = {0};
        snprintf(made.name, sizeof(made.name), "%s", w->name);
        made.width = w->land.width;
        made.length = w->land.length;
        made.server = w->server;
        made.network = w->server && w->network;
        made.port = w->server ? w->port : 0;
        made.db_port = db_port;
        made.start_x = w->land.start_x;
        made.start_y = w->land.start_y;
        made.start_z = land_height_at(&w->land, w->land.start_x, w->land.start_y) + 0.005f;
        made_world_write(w->folder, &made);
        ok = world_register(w->key, w->name, w->folder, db_port);
        if (!ok)
            snprintf(problem, cap, "the world could not be added to the list (editor\\worlds.ini)");
    }
    if (!ok) {
        ed_log("create world %s failed: %s", w->key, problem);
        wchar_t setup[ED_PATH], keep[ED_PATH];
        swprintf_s(setup, ED_PATH, L"%ls\\setup.log", w->folder);
        swprintf_s(keep, ED_PATH, L"%ls\\editor\\create-world.log", ed.root);
        CopyFileW(setup, keep, FALSE);
        delete_tree(w->folder);     /* the half-made folder made above */
        return FALSE;
    }
    world_remember(w->key);
    ed_log("made the world %s (%d x %d landblocks, %s)", w->key, w->land.width, w->land.length,
           w->server ? "with a server" : "game files only");
    progress(context, "Done.");
    return TRUE;
}

/* ---------- the window ---------- */

enum { NW_NAME = 200, NW_WIDTH, NW_LENGTH, NW_LAND, NW_GROUND, NW_SHAPE, NW_SERVER, NW_FILES, NW_PORT, NW_NETWORK,
       NW_SIZE, NW_START, NW_STATUS, NW_ACCOUNT, NW_PASSWORD };
#define WM_PROGRESS (WM_APP + 21)
#define WM_FINISHED (WM_APP + 22)

typedef struct {
    NewWorld *w;
    HWND win, name, width, length, land, ground, shape, server, files, port, network, size, start, status;
    HFONT font, big;
    int s;                      /* percent of 96 dpi */
    RECT map;
    uint32_t *image;
    int side;                   /* the preview is square */
    BOOL done, ok, busy, filling;
    HANDLE worker;
    char problem[600];
} Maker;

static HWND control(HWND parent, const wchar_t *kind, const wchar_t *text, DWORD style, int x, int y, int w, int h, int id,
                    HFONT font, int s)
{
    HWND c = CreateWindowExW(!_wcsicmp(kind, L"EDIT") ? WS_EX_CLIENTEDGE : 0, kind, text, WS_CHILD | WS_VISIBLE | style,
                             x * s / 100, y * s / 100, w * s / 100, h * s / 100, parent, (HMENU)(INT_PTR)id,
                             GetModuleHandleW(NULL), NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
    return c;
}

static void set_text(HWND h, const char *text)
{
    wchar_t wide[700];
    MultiByteToWideChar(CP_UTF8, 0, text, -1, wide, 700);
    SetWindowTextW(h, wide);
}

static int number_of(HWND h)
{
    wchar_t text[16];
    GetWindowTextW(h, text, 16);
    return _wtoi(text);
}

/* The fields into the plan; letters the server and the list cannot carry are left out of the name. */
static void read_fields(Maker *m)
{
    NewWorld *w = m->w;
    wchar_t name[64];
    GetWindowTextW(m->name, name, 64);
    int n = 0;
    for (const wchar_t *p = name; *p && n < (int)sizeof(w->name) - 1; ++p)
        if (iswascii(*p) && (iswalnum(*p) || wcschr(L" -_'.", *p)))
            w->name[n++] = (char)*p;
    while (n && w->name[n - 1] == ' ')
        --n;
    w->name[n] = 0;
    w->land.width = max(LAND_SMALLEST, min(number_of(m->width), LAND_LARGEST));
    w->land.length = max(LAND_SMALLEST, min(number_of(m->length), LAND_LARGEST));
    w->land.shape = max(0, (int)SendMessageW(m->land, CB_GETCURSEL, 0, 0));
    w->land.ground = max(0, (int)SendMessageW(m->ground, CB_GETCURSEL, 0, 0));
    w->server = SendMessageW(m->server, BM_GETCHECK, 0, 0) == BST_CHECKED;
    w->network = SendMessageW(m->network, BM_GETCHECK, 0, 0) == BST_CHECKED;
    w->port = number_of(m->port);
}

static void map_scale(const Maker *m, float *cx, float *cy, float *span)
{
    int x0, y0, x1, y1;
    land_area(&m->w->land, &x0, &y0, &x1, &y1);
    *cx = (x0 + x1) * 0.5f;
    *cy = (y0 + y1) * 0.5f;
    *span = (float)max(x1 - x0, y1 - y0) * 1.08f;      /* as land_preview draws it */
}

static void start_text(Maker *m)
{
    const LandPlan *p = &m->w->land;
    float ns = (p->start_y / CELL_METERS - 1019.5f) / 10.0f, ew = (p->start_x / CELL_METERS - 1019.5f) / 10.0f;
    char text[200];
    snprintf(text, sizeof(text), "Players start at %.1f%c, %.1f%c, %.0f m above the sea.\nClick the map to move it.",
             fabsf(ns), ns >= 0 ? 'N' : 'S', fabsf(ew), ew >= 0 ? 'E' : 'W', land_height_at(p, p->start_x, p->start_y));
    set_text(m->start, text);
}

static void refresh(Maker *m)
{
    if (m->filling)
        return;
    read_fields(m);
    LandPlan *p = &m->w->land;
    if (!land_start_ok(p, p->start_x, p->start_y))
        land_default_start(p);
    char text[96];
    snprintf(text, sizeof(text), "%.1f km east to west, %.1f km south to north", p->width * 0.192f, p->length * 0.192f);
    set_text(m->size, text);
    HCURSOR old = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
    if (m->image)
        land_preview(p, m->image, m->side, m->side);
    SetCursor(old);
    start_text(m);
    InvalidateRect(m->win, &m->map, FALSE);
}

static void paint_map(Maker *m, HDC dc)
{
    if (!m->image)
        return;
    BITMAPINFO bi = {{sizeof(BITMAPINFOHEADER), m->side, -m->side, 1, 32, BI_RGB}};
    SetDIBitsToDevice(dc, m->map.left, m->map.top, m->side, m->side, 0, 0, 0, m->side, m->image, &bi, DIB_RGB_COLORS);
    float cx, cy, span;
    map_scale(m, &cx, &cy, &span);
    int px = m->map.left + (int)(((m->w->land.start_x / CELL_METERS - cx) / span + 0.5f) * m->side);
    int py = m->map.top + (int)(((cy - m->w->land.start_y / CELL_METERS) / span + 0.5f) * m->side);
    int r = 8 * m->s / 100;
    HGDIOBJ old_brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    for (int pass = 0; pass < 2; ++pass) {      /* a dark edge, then red */
        HPEN pen = CreatePen(PS_SOLID, (pass ? 2 : 5) * m->s / 100, pass ? RGB(255, 64, 48) : RGB(20, 20, 20));
        HGDIOBJ old = SelectObject(dc, pen);
        Ellipse(dc, px - r, py - r, px + r + 1, py + r + 1);
        MoveToEx(dc, px - r * 3 / 2, py, NULL);
        LineTo(dc, px + r * 3 / 2, py);
        MoveToEx(dc, px, py - r * 3 / 2, NULL);
        LineTo(dc, px, py + r * 3 / 2);
        SelectObject(dc, old);
        DeleteObject(pen);
    }
    SelectObject(dc, old_brush);
}

static void click_map(Maker *m, int px, int py)
{
    float cx, cy, span;
    map_scale(m, &cx, &cy, &span);
    float x = (cx + ((px - m->map.left + 0.5f) / m->side - 0.5f) * span) * CELL_METERS;
    float y = (cy - ((py - m->map.top + 0.5f) / m->side - 0.5f) * span) * CELL_METERS;
    if (!land_start_ok(&m->w->land, x, y)) {
        set_text(m->status, "That spot is in the sea. Click on land.");
        return;
    }
    m->w->land.start_x = x;
    m->w->land.start_y = y;
    set_text(m->status, "");
    HCURSOR old = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
    land_preview(&m->w->land, m->image, m->side, m->side);     /* the level spot moves with it */
    SetCursor(old);
    start_text(m);
    InvalidateRect(m->win, &m->map, FALSE);
}

static void enable_all(Maker *m, BOOL on)
{
    HWND list[] = {m->name, m->width, m->length, m->land, m->ground, m->shape, m->server, m->files, m->port, m->network,
                   GetDlgItem(m->win, IDOK), GetDlgItem(m->win, IDCANCEL)};
    for (int i = 0; i < (int)ARRAYSIZE(list); ++i)
        EnableWindow(list[i], on);
    if (on) {
        BOOL server = SendMessageW(m->server, BM_GETCHECK, 0, 0) == BST_CHECKED;
        EnableWindow(m->port, server);
        EnableWindow(m->network, server);
        EnableWindow(m->server, server_kit_ready());
    }
}

static void post_progress(void *context, const char *text)
{
    Maker *m = context;
    size_t n = strlen(text) + 1;
    char *copy = malloc(n);
    if (copy) {
        memcpy(copy, text, n);
        if (!PostMessageW(m->win, WM_PROGRESS, 0, (LPARAM)copy))
            free(copy);
    }
}

static DWORD WINAPI make_thread(void *context)
{
    Maker *m = context;
    BOOL ok = new_world_create(m->w, post_progress, m, m->problem, sizeof(m->problem));
    PostMessageW(m->win, WM_FINISHED, ok, 0);
    return 0;
}

static LRESULT CALLBACK maker_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    Maker *m = (Maker *)GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (msg) {
    case WM_NCCREATE:
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW *)lp)->lpCreateParams);
        break;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        if (m && m->win)
            paint_map(m, dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        POINT at = {(short)LOWORD(lp), (short)HIWORD(lp)};
        if (m && m->win && !m->busy && PtInRect(&m->map, at))
            click_map(m, at.x, at.y);
        return 0;
    }
    case WM_TIMER:
        KillTimer(h, 1);
        if (m && !m->busy)
            refresh(m);
        return 0;
    case WM_COMMAND:
        if (!m || !m->win)
            break;
        if (LOWORD(wp) == IDCANCEL && !m->busy) {
            m->done = TRUE;
        } else if (LOWORD(wp) == IDOK && !m->busy) {
            read_fields(m);
            if (!m->w->name[0]) {
                set_text(m->status, "Give the world a name (letters and digits).");
                SetFocus(m->name);
                return 0;
            }
            refresh(m);
            m->busy = TRUE;
            enable_all(m, FALSE);
            set_text(m->status, "Making your world...");
            m->worker = CreateThread(NULL, 0, make_thread, m, 0, NULL);
            if (!m->worker) {
                m->busy = FALSE;
                enable_all(m, TRUE);
                set_text(m->status, "It could not be started.");
            }
        } else if ((LOWORD(wp) == NW_WIDTH || LOWORD(wp) == NW_LENGTH) && HIWORD(wp) == EN_CHANGE) {
            if (!m->filling)
                SetTimer(h, 1, 450, NULL);
        } else if ((LOWORD(wp) == NW_LAND || LOWORD(wp) == NW_GROUND) && HIWORD(wp) == CBN_SELCHANGE) {
            refresh(m);
        } else if (LOWORD(wp) == NW_SHAPE) {
            m->w->land.seed = m->w->land.seed * 1103515245u + 12345u;
            refresh(m);
        } else if (LOWORD(wp) == NW_SERVER || LOWORD(wp) == NW_FILES) {
            enable_all(m, TRUE);
        }
        return 0;
    case WM_PROGRESS:
        if (m)
            set_text(m->status, (const char *)lp);
        free((void *)lp);
        return 0;
    case WM_FINISHED:
        if (!m)
            return 0;
        WaitForSingleObject(m->worker, INFINITE);
        CloseHandle(m->worker);
        m->busy = FALSE;
        if (wp) {
            m->ok = m->done = TRUE;
        } else {
            enable_all(m, TRUE);
            char text[700];
            snprintf(text, sizeof(text), "Not made: %s.", m->problem);
            set_text(m->status, text);
        }
        return 0;
    case WM_CLOSE:
        if (m && m->busy)
            set_text(m->status, "Still making the world: please wait.");
        else if (m)
            m->done = TRUE;
        return 0;
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static void fonts(int *s, HFONT *font, HFONT *big)
{
    UINT dpi = GetDpiForSystem();
    *s = (int)(dpi * 100 / 96);
    NONCLIENTMETRICSW ncm = {sizeof(ncm)};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi);
    *font = CreateFontIndirectW(&ncm.lfMessageFont);
    LOGFONTW large = ncm.lfMessageFont;
    large.lfHeight = large.lfHeight * 14 / 10;
    large.lfWeight = FW_SEMIBOLD;
    *big = CreateFontIndirectW(&large);
}

static HWND popup(HWND owner, const wchar_t *kind, WNDPROC proc, const wchar_t *title, int width, int height, int s, void *state)
{
    HINSTANCE instance = GetModuleHandleW(NULL);
    WNDCLASSEXW wc = {sizeof(wc), 0, proc, 0, 0, instance, LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION),
                      LoadCursorW(NULL, (LPCWSTR)IDC_ARROW), (HBRUSH)(COLOR_BTNFACE + 1), NULL, kind, NULL};
    RegisterClassExW(&wc);
    UINT dpi = GetDpiForSystem();
    RECT rc = {0, 0, width * s / 100, height * s / 100};
    AdjustWindowRectExForDpi(&rc, WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_DLGMODALFRAME, dpi);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    int x = (GetSystemMetricsForDpi(SM_CXSCREEN, dpi) - w) / 2, y = (GetSystemMetricsForDpi(SM_CYSCREEN, dpi) - h) / 3;
    return CreateWindowExW(WS_EX_DLGMODALFRAME, kind, title, WS_CAPTION | WS_SYSMENU | WS_POPUP | WS_CLIPCHILDREN, x, y, w, h,
                           owner, NULL, instance, state);
}

static void modal(HWND win, HWND owner, const BOOL *done)
{
    if (owner)
        EnableWindow(owner, FALSE);
    ShowWindow(win, SW_SHOW);
    SetForegroundWindow(win);
    MSG msg;
    while (!*done && GetMessageW(&msg, NULL, 0, 0) > 0)
        if (!IsDialogMessageW(win, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    if (owner) {
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
    }
    DestroyWindow(win);
}

/* The window, filled in from m->w. */
static BOOL maker_open(Maker *m, HWND owner)
{
    fonts(&m->s, &m->font, &m->big);
    int s = m->s;
    HWND win = popup(owner, L"WorldCraft2NewWorld", maker_proc, L"WorldCraft2 - create your own world", 772, 566, s, m);
    if (!win)
        return FALSE;
    m->filling = TRUE;
    const NewWorld *w = m->w;
    control(win, L"STATIC", L"Create your own world", SS_LEFT, 20, 12, 340, 28, 0, m->big, s);
    control(win, L"STATIC", L"World name", SS_LEFT, 20, 48, 330, 18, 0, m->font, s);
    m->name = control(win, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, 20, 68, 330, 25, NW_NAME, m->font, s);
    control(win, L"STATIC", L"Size of the land, in landblocks (192 m each)", SS_LEFT, 20, 102, 330, 18, 0, m->font, s);
    control(win, L"STATIC", L"Width", SS_LEFT, 20, 126, 44, 18, 0, m->font, s);
    m->width = control(win, L"EDIT", L"", WS_TABSTOP | ES_NUMBER, 66, 122, 64, 25, NW_WIDTH, m->font, s);
    control(win, L"STATIC", L"Length", SS_LEFT, 150, 126, 48, 18, 0, m->font, s);
    m->length = control(win, L"EDIT", L"", WS_TABSTOP | ES_NUMBER, 200, 122, 64, 25, NW_LENGTH, m->font, s);
    m->size = control(win, L"STATIC", L"", SS_LEFT, 20, 152, 330, 18, NW_SIZE, m->font, s);
    control(win, L"STATIC", L"Land", SS_LEFT, 20, 180, 160, 18, 0, m->font, s);
    control(win, L"STATIC", L"Ground", SS_LEFT, 190, 180, 160, 18, 0, m->font, s);
    m->land = control(win, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST, 20, 200, 160, 200, NW_LAND, m->font, s);
    m->ground = control(win, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST, 190, 200, 160, 200, NW_GROUND, m->font, s);
    static const wchar_t *const shapes[] = {L"Rolling hills", L"Flat", L"Island", L"Mountains"};
    static const wchar_t *const grounds[] = {L"Grassland", L"Lush forest", L"Desert", L"Snow"};
    for (int i = 0; i < LAND_SHAPES; ++i)
        SendMessageW(m->land, CB_ADDSTRING, 0, (LPARAM)shapes[i]);
    for (int i = 0; i < GROUND_KINDS; ++i)
        SendMessageW(m->ground, CB_ADDSTRING, 0, (LPARAM)grounds[i]);
    SendMessageW(m->land, CB_SETCURSEL, w->land.shape, 0);
    SendMessageW(m->ground, CB_SETCURSEL, w->land.ground, 0);
    m->shape = control(win, L"BUTTON", L"Another shape", WS_TABSTOP, 20, 236, 130, 27, NW_SHAPE, m->font, s);
    control(win, L"STATIC", L"Where players start", SS_LEFT, 20, 276, 330, 18, 0, m->font, s);
    m->start = control(win, L"STATIC", L"", SS_LEFT, 20, 296, 330, 36, NW_START, m->font, s);
    control(win, L"STATIC", L"The server it belongs to", SS_LEFT, 20, 340, 330, 18, 0, m->font, s);
    BOOL kit = server_kit_ready();
    m->server = control(win, L"BUTTON", kit ? L"A new server of its own on this computer" : L"A server of its own (needs local-server)",
                        WS_TABSTOP | WS_GROUP | BS_AUTORADIOBUTTON, 20, 360, 330, 22, NW_SERVER, m->font, s);
    m->files = control(win, L"BUTTON", L"No server yet: the game files only", BS_AUTORADIOBUTTON, 20, 384, 330, 22, NW_FILES,
                       m->font, s);
    SendMessageW(w->server && kit ? m->server : m->files, BM_SETCHECK, BST_CHECKED, 0);
    control(win, L"STATIC", L"Game port", SS_LEFT | WS_GROUP, 40, 414, 70, 18, 0, m->font, s);
    m->port = control(win, L"EDIT", L"", WS_TABSTOP | ES_NUMBER, 114, 410, 70, 25, NW_PORT, m->font, s);
    m->network = control(win, L"BUTTON", L"Others on my network can join", WS_TABSTOP | BS_AUTOCHECKBOX, 40, 440, 300, 22,
                         NW_NETWORK, m->font, s);
    SendMessageW(m->network, BM_SETCHECK, w->network ? BST_CHECKED : BST_UNCHECKED, 0);
    control(win, L"STATIC", L"Players start in your world whichever town they pick. Your other worlds are not changed.",
            SS_LEFT, 380, 440, 372, 36, 0, m->font, s);
    m->status = control(win, L"STATIC", L"", SS_LEFT, 20, 480, 540, 76, NW_STATUS, m->font, s);
    control(win, L"BUTTON", L"Create world", WS_TABSTOP | BS_DEFPUSHBUTTON, 522, 520, 130, 30, IDOK, m->font, s);
    control(win, L"BUTTON", L"Cancel", WS_TABSTOP, 662, 520, 90, 30, IDCANCEL, m->font, s);
    wchar_t text[64];
    MultiByteToWideChar(CP_UTF8, 0, w->name, -1, text, 64);
    SetWindowTextW(m->name, text);
    swprintf_s(text, 64, L"%d", w->land.width);
    SetWindowTextW(m->width, text);
    swprintf_s(text, 64, L"%d", w->land.length);
    SetWindowTextW(m->length, text);
    swprintf_s(text, 64, L"%d", w->port);
    SetWindowTextW(m->port, text);
    m->side = 372 * s / 100;
    m->map.left = 380 * s / 100;
    m->map.top = 48 * s / 100;
    m->map.right = m->map.left + m->side;
    m->map.bottom = m->map.top + m->side;
    m->image = malloc((size_t)m->side * m->side * 4);
    m->win = win;
    m->filling = FALSE;
    enable_all(m, TRUE);
    refresh(m);
    SetFocus(m->name);
    return TRUE;
}

void new_world_defaults(NewWorld *w)
{
    memset(w, 0, sizeof(*w));
    snprintf(w->name, sizeof(w->name), "My World");
    w->land.width = w->land.length = 16;
    w->land.shape = LAND_HILLS;
    w->land.ground = GROUND_GRASS;
    w->land.seed = (uint32_t)GetTickCount64() * 2654435761u + 1u;
    w->land.start_x = w->land.start_y = -1e7f;
    w->server = server_kit_ready();
    w->port = new_world_port();
}

BOOL new_world_dialog(HWND owner, NewWorld *made)
{
    static Maker m;
    memset(&m, 0, sizeof(m));
    new_world_defaults(made);
    m.w = made;
    if (!maker_open(&m, owner))
        return FALSE;
    modal(m.win, owner, &m.done);
    free(m.image);
    DeleteObject(m.font);
    DeleteObject(m.big);
    return m.ok;
}

/* ---------- playing it ---------- */

typedef struct {
    HWND win, account, password, status;
    const wchar_t *folder;
    MadeWorld *w;
    BOOL done, ok;
    char *report;
    size_t cap;
} Player;

static LRESULT CALLBACK play_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    Player *p = (Player *)GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (msg) {
    case WM_NCCREATE:
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW *)lp)->lpCreateParams);
        break;
    case WM_COMMAND:
        if (!p)
            break;
        if (LOWORD(wp) == IDCANCEL) {
            p->done = TRUE;
        } else if (LOWORD(wp) == IDOK) {
            wchar_t account[32], password[32];
            GetWindowTextW(p->account, account, 32);
            GetWindowTextW(p->password, password, 32);
            if (world_play(p->folder, p->w, account, password, p->report, p->cap)) {
                WideCharToMultiByte(CP_UTF8, 0, account, -1, p->w->account, sizeof(p->w->account), NULL, NULL);
                made_world_write(p->folder, p->w);
                p->ok = p->done = TRUE;
            } else {
                set_text(p->status, p->report);
            }
            SecureZeroMemory(password, sizeof(password));
        }
        return 0;
    case WM_CLOSE:
        if (p)
            p->done = TRUE;
        return 0;
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static BOOL play_open(Player *p, HWND owner)
{
    static int s;
    static HFONT font, big;
    if (!font)
        fonts(&s, &font, &big);
    HWND win = popup(owner, L"WorldCraft2Play", play_proc, L"WorldCraft2 - play", 360, 262, s, p);
    if (!win)
        return FALSE;
    p->win = win;
    wchar_t title[80];
    swprintf_s(title, 80, L"Play %hs", p->w->name);
    control(win, L"STATIC", title, SS_LEFT, 20, 12, 320, 28, 0, big, s);
    control(win, L"STATIC", L"Game account (a new name makes a new account)", SS_LEFT, 20, 46, 320, 18, 0, font, s);
    p->account = control(win, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, 20, 66, 320, 25, NW_ACCOUNT, font, s);
    control(win, L"STATIC", L"Account password", SS_LEFT, 20, 100, 320, 18, 0, font, s);
    p->password = control(win, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD, 20, 120, 320, 25, NW_PASSWORD, font, s);
    p->status = control(win, L"STATIC", L"", SS_LEFT, 20, 154, 320, 56, 0, font, s);
    control(win, L"BUTTON", L"Play", WS_TABSTOP | BS_DEFPUSHBUTTON, 150, 218, 90, 30, IDOK, font, s);
    control(win, L"BUTTON", L"Cancel", WS_TABSTOP, 250, 218, 90, 30, IDCANCEL, font, s);
    wchar_t account[32];
    MultiByteToWideChar(CP_UTF8, 0, p->w->account[0] ? p->w->account : "player", -1, account, 32);
    SetWindowTextW(p->account, account);
    SetFocus(p->password);
    return TRUE;
}

BOOL play_dialog(HWND owner, const wchar_t *folder, MadeWorld *w, char *report, size_t cap)
{
    static Player p;
    memset(&p, 0, sizeof(p));
    p.folder = folder;
    p.w = w;
    p.report = report;
    p.cap = cap;
    report[0] = 0;
    if (!play_open(&p, owner))
        return FALSE;
    modal(p.win, owner, &p.done);
    return p.ok;
}

/* ---------- pictures of the windows, for the tutorial ---------- */

static BOOL window_picture(HWND win, const wchar_t *file)
{
    for (int i = 0; i < 30; ++i) {      /* let it paint */
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(20);
    }
    RECT all, seen;
    GetWindowRect(win, &all);
    if (FAILED(DwmGetWindowAttribute(win, DWMWA_EXTENDED_FRAME_BOUNDS, &seen, sizeof(seen))))
        seen = all;
    int w = all.right - all.left, h = all.bottom - all.top;
    HDC screen = GetDC(NULL), dc = CreateCompatibleDC(screen);
    BITMAPINFO bi = {{sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB}};
    void *bits = NULL;
    HBITMAP bitmap = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    HGDIOBJ old = SelectObject(dc, bitmap);
    BOOL ok = PrintWindow(win, dc, 2 /* PW_RENDERFULLCONTENT */);
    int cw = seen.right - seen.left, ch = seen.bottom - seen.top, ox = seen.left - all.left, oy = seen.top - all.top;
    BYTE *rgb = ok && cw > 0 && ch > 0 ? malloc((size_t)cw * ch * 3) : NULL;
    if (rgb) {
        for (int y = 0; y < ch; ++y)
            for (int x = 0; x < cw; ++x) {
                const BYTE *from = (const BYTE *)bits + ((size_t)(y + oy) * w + x + ox) * 4;
                BYTE *to = rgb + ((size_t)y * cw + x) * 3;
                to[0] = from[2];
                to[1] = from[1];
                to[2] = from[0];
            }
        ok = bmp_write(file, rgb, cw, ch, FALSE);
        free(rgb);
    } else {
        ok = FALSE;
    }
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    ReleaseDC(NULL, screen);
    return ok;
}

BOOL new_world_picture(const wchar_t *file, const NewWorld *shown, const char *status)
{
    static Maker m;
    static NewWorld w;
    memset(&m, 0, sizeof(m));
    w = *shown;
    m.w = &w;
    if (!maker_open(&m, NULL))
        return FALSE;
    ShowWindow(m.win, SW_SHOWNOACTIVATE);
    if (status)
        set_text(m.status, status);
    BOOL ok = window_picture(m.win, file);
    DestroyWindow(m.win);
    free(m.image);
    return ok;
}

BOOL play_picture(const wchar_t *file, const MadeWorld *shown)
{
    static Player p;
    static MadeWorld w;
    static char report[8];
    memset(&p, 0, sizeof(p));
    w = *shown;
    p.w = &w;
    p.folder = L"";
    p.report = report;
    p.cap = sizeof(report);
    if (!play_open(&p, NULL))
        return FALSE;
    SetWindowTextW(p.password, L"secret1");
    ShowWindow(p.win, SW_SHOWNOACTIVATE);
    BOOL ok = window_picture(p.win, file);
    DestroyWindow(p.win);
    return ok;
}
