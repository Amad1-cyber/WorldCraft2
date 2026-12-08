/* The worlds WorldCraft2 can open: the game files on their own, or with a game server's world database.
   The list lives in editor\worlds.ini, written on the first start; a server is added there by hand, and
   Create your own world adds its own. WorldCraft2 never reads a database password itself: it hands the
   world's MariaDB options file to the database client. */
#include "app.h"

static void ini_path(wchar_t *out)
{
    swprintf_s(out, ED_PATH, L"%ls\\editor\\worlds.ini", ed.root);
}

static void write_defaults(const wchar_t *path)
{
    wchar_t dir[ED_PATH];
    swprintf_s(dir, ED_PATH, L"%ls\\editor", ed.root);
    CreateDirectoryW(dir, NULL);
    FILE *f = _wfopen(path, L"wb");
    if (!f)
        return;
    fputs("; The worlds WorldCraft2 can open. Paths are relative to the WorldCraft2 folder, or complete.\r\n"
          ";\r\n"
          "; A server world needs: db_admin, a MariaDB options file holding the database login\r\n"
          "; ([client] user=... password=...); db_client, the mariadb.exe or mysql.exe program; db_port; and schema,\r\n"
          "; the world database's name. It appears in the list when its db_admin file exists. update=0 keeps its\r\n"
          "; database read-only (the SQL is only saved as a file). live=1 marks a world other people play on: it asks\r\n"
          "; before opening, and twice before writing.\r\n\r\n"
          "[world:files]\r\nlabel=Game files only (no server database)\r\n\r\n"
          "[world:lan]\r\nlabel=LAN world\r\ndb_port=33910\r\ndb_admin=local-server\\database-admin.ini\r\n"
          "db_client=local-server\\mariadb\\bin\\mariadb.exe\r\nschema=ac1999_world_release\r\nlive=0\r\nupdate=1\r\n\r\n"
          "[settings]\r\nlast=lan\r\n",
          f);
    fclose(f);
}

static void wide_to_utf8(const wchar_t *in, char *out, size_t cap)
{
    WideCharToMultiByte(CP_UTF8, 0, in, -1, out, (int)cap, NULL, NULL);
}

/* A path from the list: complete as it is, or relative to the WorldCraft2 folder; %NAMES% are filled in. */
static void full_path(const wchar_t *in, wchar_t *out)
{
    wchar_t expanded[ED_PATH];
    DWORD n = ExpandEnvironmentStringsW(in, expanded, ED_PATH);
    if (n && n <= ED_PATH)
        in = expanded;
    if (!in[0])
        out[0] = 0;
    else if (wcschr(in, L':') || (in[0] == L'\\' && in[1] == L'\\'))
        wcscpy_s(out, ED_PATH, in);
    else    /* local-server is the server kit, normally beside the rest */
        swprintf_s(out, ED_PATH, L"%ls\\%ls", _wcsnicmp(in, L"local-server", 12) ? ed.root : server_home, in);
}

/* How a path is written in the list: under the user's local app data it is named that way, so a user name
   with letters the list's code page lacks still works. */
static void list_path(const wchar_t *path, wchar_t *out)
{
    wchar_t local[ED_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local, ED_PATH);
    if (n && n < ED_PATH && !_wcsnicmp(path, local, n) && path[n] == L'\\')
        swprintf_s(out, ED_PATH, L"%%LOCALAPPDATA%%%ls", path + n);
    else
        wcscpy_s(out, ED_PATH, path);
}

/* The worlds that can be opened here, in the order of the file. */
int worlds_list(World *out, int max)
{
    wchar_t path[ED_PATH];
    ini_path(path);
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
        write_defaults(path);
    wchar_t names[2048];
    DWORD got = GetPrivateProfileSectionNamesW(names, 2048, path);
    int n = 0;
    for (const wchar_t *s = names; got && *s && n < max; s += wcslen(s) + 1) {
        if (_wcsnicmp(s, L"world:", 6))
            continue;
        World *w = &out[n];
        memset(w, 0, sizeof(*w));
        wide_to_utf8(s + 6, w->key, sizeof(w->key));
        wchar_t label[72], admin[ED_PATH], client[ED_PATH], schema[48], folder[ED_PATH];
        GetPrivateProfileStringW(s, L"label", s + 6, label, 72, path);
        GetPrivateProfileStringW(s, L"db_admin", L"", admin, ED_PATH, path);
        GetPrivateProfileStringW(s, L"db_client", L"local-server\\mariadb\\bin\\mariadb.exe", client, ED_PATH, path);
        GetPrivateProfileStringW(s, L"schema", L"ac1999_world_release", schema, 48, path);
        GetPrivateProfileStringW(s, L"folder", L"", folder, ED_PATH, path);
        wide_to_utf8(label, w->label, sizeof(w->label));
        wide_to_utf8(schema, w->schema, sizeof(w->schema));
        w->db_port = (int)GetPrivateProfileIntW(s, L"db_port", 0, path);
        w->live = GetPrivateProfileIntW(s, L"live", 0, path) != 0;
        w->update = GetPrivateProfileIntW(s, L"update", 1, path) != 0;
        full_path(admin, w->db_ini);
        full_path(client, w->db_client);
        full_path(folder, w->folder);
        /* no database at all: only the game files */
        w->available = !admin[0] || (w->db_port > 0 && GetFileAttributesW(w->db_ini) != INVALID_FILE_ATTRIBUTES);
        if (!admin[0])
            w->db_port = 0;
        if (w->folder[0]) {     /* a made world is listed while its game files are there */
            wchar_t cell[ED_PATH];
            swprintf_s(cell, ED_PATH, L"%ls\\client\\cell.dat", w->folder);
            w->available = w->available && GetFileAttributesW(cell) != INVALID_FILE_ATTRIBUTES;
        }
        if (w->available)
            ++n;
    }
    return n;
}

BOOL world_register(const char *key, const char *label, const wchar_t *folder, int db_port)
{
    wchar_t path[ED_PATH], section[32], wide[72], listed[ED_PATH], value[ED_PATH], number[16];
    ini_path(path);
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
        write_defaults(path);
    swprintf_s(section, 32, L"world:%hs", key);
    MultiByteToWideChar(CP_UTF8, 0, label, -1, wide, 72);
    list_path(folder, listed);
    BOOL ok = WritePrivateProfileStringW(section, L"label", wide, path) &&
              WritePrivateProfileStringW(section, L"folder", listed, path);
    if (db_port) {
        swprintf_s(value, ED_PATH, L"%ls\\database-admin.ini", listed);
        swprintf_s(number, 16, L"%d", db_port);
        ok = ok && WritePrivateProfileStringW(section, L"db_admin", value, path) &&
             WritePrivateProfileStringW(section, L"db_port", number, path) &&
             WritePrivateProfileStringW(section, L"db_client", L"local-server\\mariadb\\bin\\mariadb.exe", path) &&
             WritePrivateProfileStringW(section, L"schema", L"ac1999_world_release", path);
    }
    ok = ok && WritePrivateProfileStringW(section, L"live", L"0", path) && WritePrivateProfileStringW(section, L"update", L"1", path);
    return ok;
}

void world_last_key(char *out, size_t cap)
{
    wchar_t path[ED_PATH], key[16];
    ini_path(path);
    GetPrivateProfileStringW(L"settings", L"last", L"lan", key, 16, path);
    wide_to_utf8(key, out, cap);
}

void world_remember(const char *key)
{
    wchar_t path[ED_PATH], wide[16];
    ini_path(path);
    MultiByteToWideChar(CP_UTF8, 0, key, -1, wide, 16);
    WritePrivateProfileStringW(L"settings", L"last", wide, path);
}

/* A made world has its own game files, and keeps its saves, exports and backups with them. */
static void use_world_folder(const wchar_t *folder)
{
    wcscpy_s(ed.world_folder, ED_PATH, folder);
    if (folder[0]) {
        swprintf_s(ed.game_dir, ED_PATH, L"%ls\\client", folder);
        swprintf_s(ed.out_dir, ED_PATH, L"%ls\\out", folder);
    } else {
        wcscpy_s(ed.game_dir, ED_PATH, ed.base_game);
        swprintf_s(ed.out_dir, ED_PATH, L"%ls\\editor\\out", ed.root);
    }
    swprintf_s(ed.cell_path, ED_PATH, L"%ls\\cell.dat", ed.game_dir);
    swprintf_s(ed.portal_path, ED_PATH, L"%ls\\portal.dat", ed.game_dir);
}

/* Makes the editor work on this world: which database it reads, and whether it may write it. */
BOOL world_apply(const char *key)
{
    static World list[MOST_WORLDS];
    int n = worlds_list(list, MOST_WORLDS);
    for (int i = 0; i < n; ++i) {
        if (_stricmp(list[i].key, key))
            continue;
        const World *w = &list[i];
        use_world_folder(w->folder);
        ed.db_port = w->db_port;
        wcscpy_s(ed.db_ini, ED_PATH, w->db_ini);
        wcscpy_s(ed.db_client, ED_PATH, w->db_client);
        if (!ed.world_db_forced)
            snprintf(ed.world_db, sizeof(ed.world_db), "%s", w->schema);
        snprintf(ed.world_key, sizeof(ed.world_key), "%s", w->key);
        snprintf(ed.world_label, sizeof(ed.world_label), "%s", w->label);
        ed.world_live = w->live;
        ed.world_update = w->update;
        return TRUE;
    }
    return FALSE;
}
