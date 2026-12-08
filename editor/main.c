/* Entry point. With --selftest the editor runs without a window and checks its own data layer. */
#include "ed.h"
#include "app.h"
#include <shlobj.h>

/* The text after --name on the command line, up to the next space (or the closing quote). */
static BOOL option_value(const wchar_t *line, const wchar_t *name, wchar_t *out, size_t cap)
{
    const wchar_t *at = wcsstr(line, name);
    while (at && at[wcslen(name)] && at[wcslen(name)] != L' ')     /* --world is not the start of --worlds-dir */
        at = wcsstr(at + 1, name);
    if (!at)
        return FALSE;
    at += wcslen(name);
    while (*at == L' ')
        ++at;
    wchar_t stop = L' ';
    if (*at == L'"') {
        stop = L'"';
        ++at;
    }
    size_t n = 0;
    while (*at && *at != stop && n + 1 < cap)
        out[n++] = *at++;
    out[n] = 0;
    return n > 0;
}

static BOOL same_folder(const wchar_t *a, const wchar_t *b)
{
    BY_HANDLE_FILE_INFORMATION x, y;
    HANDLE ha = CreateFileW(a, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    HANDLE hb = CreateFileW(b, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    BOOL same = TRUE; /* when in doubt, it is the real game */
    if (ha != INVALID_HANDLE_VALUE && hb != INVALID_HANDLE_VALUE && GetFileInformationByHandle(ha, &x) && GetFileInformationByHandle(hb, &y))
        same = x.dwVolumeSerialNumber == y.dwVolumeSerialNumber && x.nFileIndexHigh == y.nFileIndexHigh && x.nFileIndexLow == y.nFileIndexLow;
    if (ha != INVALID_HANDLE_VALUE)
        CloseHandle(ha);
    if (hb != INVALID_HANDLE_VALUE)
        CloseHandle(hb);
    return same;
}

static BOOL file_in(const wchar_t *dir, const wchar_t *name)
{
    wchar_t path[ED_PATH];
    swprintf_s(path, ED_PATH, L"%ls\\%ls", dir, name);
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

/* The folder with the game's cell.dat in a WorldCraft2 folder: its compat-client folder, or itself. */
static BOOL game_in(const wchar_t *root, wchar_t *out)
{
    swprintf_s(out, ED_PATH, L"%ls\\compat-client", root);
    if (file_in(out, L"cell.dat"))
        return TRUE;
    wcscpy_s(out, ED_PATH, root);
    return file_in(out, L"cell.dat");
}

static void use_game(const wchar_t *dir)
{
    wcscpy_s(ed.base_game, ED_PATH, dir);   /* new worlds are made from it */
    wcscpy_s(ed.game_dir, ED_PATH, dir);
    swprintf_s(ed.cell_path, ED_PATH, L"%ls\\cell.dat", dir);
    swprintf_s(ed.portal_path, ED_PATH, L"%ls\\portal.dat", dir);
}

/* Asks for the game folder the first time none is found, and remembers it in editor\\game.ini. */
static BOOL choose_game_folder(void)
{
    BOOL com = SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED));
    BOOL found = FALSE;
    for (;;) {
        BROWSEINFOW info = {0};
        info.lpszTitle = L"Choose the folder that holds your October 1999 Asheron's Call cell.dat and portal.dat";
        info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        PIDLIST_ABSOLUTE item = SHBrowseForFolderW(&info);
        if (!item)
            break;
        wchar_t dir[MAX_PATH] = L"";
        BOOL ok = SHGetPathFromIDListW(item, dir);
        CoTaskMemFree(item);
        if (ok && file_in(dir, L"cell.dat") && file_in(dir, L"portal.dat")) {
            wchar_t editor[ED_PATH], ini[ED_PATH];
            swprintf_s(editor, ED_PATH, L"%ls\\editor", ed.root);
            CreateDirectoryW(editor, NULL);
            swprintf_s(ini, ED_PATH, L"%ls\\game.ini", editor);
            WritePrivateProfileStringW(L"game", L"folder", dir, ini);
            use_game(dir);
            found = TRUE;
            break;
        }
        MessageBoxW(NULL, L"That folder does not hold both cell.dat and portal.dat.", L"WorldCraft2", MB_OK | MB_ICONINFORMATION);
    }
    if (com)
        CoUninitialize();
    return found;
}

static void find_paths(const wchar_t *command_line)
{
    wchar_t exe[ED_PATH];
    GetModuleFileNameW(NULL, exe, ED_PATH);
    wchar_t *slash = wcsrchr(exe, L'\\');
    if (slash)
        *slash = 0;
    wchar_t schema[48];
    snprintf(ed.world_db, sizeof(ed.world_db), "ac1999_world_release");
    if (option_value(command_line, L"--db-schema", schema, 48)) {
        WideCharToMultiByte(CP_UTF8, 0, schema, -1, ed.world_db, sizeof(ed.world_db), NULL, NULL);
        ed.world_db_forced = TRUE;
    }
    /* where WorldCraft2 keeps its things: the folder with compat-client in it (beside the program or a little
       above, for a build in editor\\build), or else the folder of the program */
    wcscpy_s(ed.root, ED_PATH, exe);
    wchar_t up_one[ED_PATH];
    wcscpy_s(up_one, ED_PATH, exe);
    for (int up = 0; up < 3; ++up) {
        wchar_t client[ED_PATH];
        swprintf_s(client, ED_PATH, L"%ls\\compat-client", up_one);
        if (file_in(client, L"cell.dat")) {
            wcscpy_s(ed.root, ED_PATH, up_one);
            break;
        }
        wchar_t *cut = wcsrchr(up_one, L'\\');
        if (!cut)
            break;
        *cut = 0;
    }
    /* the game: compat-client, the folder itself, or the one chosen before (editor\\game.ini) */
    wchar_t game[ED_PATH];
    BOOL known = game_in(ed.root, game);
    if (!known) {
        wchar_t ini[ED_PATH], saved[ED_PATH] = L"";
        swprintf_s(ini, ED_PATH, L"%ls\\editor\\game.ini", ed.root);
        GetPrivateProfileStringW(L"game", L"folder", L"", saved, ED_PATH, ini);
        if (saved[0] && file_in(saved, L"cell.dat")) {
            wcscpy_s(game, ED_PATH, saved);
            known = TRUE;
        }
    }
    /* --root <folder> works on another copy of the game folder (used for trying updates safely) */
    wchar_t forced[ED_PATH];
    if (option_value(command_line, L"--root", forced, ED_PATH)) {
        wchar_t theirs[ED_PATH];
        game_in(forced, theirs);
        ed.sandbox = known && !same_folder(game, theirs);
        wcscpy_s(ed.root, ED_PATH, forced);
        wcscpy_s(game, ED_PATH, theirs);
    }
    use_game(game);
    /* --server-from and --worlds-dir move the server kit and the made worlds (used for trying them safely) */
    if (!option_value(command_line, L"--server-from", server_home, ED_PATH))
        wcscpy_s(server_home, ED_PATH, ed.root);
    option_value(command_line, L"--worlds-dir", worlds_home, ED_PATH);
    /* until a world is chosen, the LAN world on this computer */
    ed.db_port = 33910;
    swprintf_s(ed.db_ini, ED_PATH, L"%ls\\local-server\\database-admin.ini", server_home);
    snprintf(ed.world_key, sizeof(ed.world_key), "lan");
    snprintf(ed.world_label, sizeof(ed.world_label), "LAN world");
    ed.world_update = TRUE;
    snprintf(ed.user, sizeof(ed.user), "Admin");
    swprintf_s(ed.out_dir, ED_PATH, L"%ls\\editor\\out", ed.root);
    char log[ED_PATH];
    WideCharToMultiByte(CP_UTF8, 0, ed.root, -1, log, sizeof(log), NULL, NULL);
    snprintf(ed.log_path, sizeof(ed.log_path), "%s\\editor\\editor.log", log);
}

static void test_progress(void *context, const char *text)
{
    fprintf((FILE *)context, "%s\n", text);
    fflush((FILE *)context);
}

static int option_number(const wchar_t *line, const wchar_t *name, int fallback)
{
    wchar_t value[32];
    return option_value(line, name, value, 32) ? _wtoi(value) : fallback;
}

/* The settings of a world given on the command line, for the test modes below. */
static void world_from_options(const wchar_t *line, NewWorld *w)
{
    new_world_defaults(w);
    wchar_t name[40];
    if (option_value(line, L"--name", name, 40))
        WideCharToMultiByte(CP_UTF8, 0, name, -1, w->name, sizeof(w->name), NULL, NULL);
    w->land.width = option_number(line, L"--width", w->land.width);
    w->land.length = option_number(line, L"--length", w->land.length);
    w->land.shape = option_number(line, L"--shape", w->land.shape);
    w->land.ground = option_number(line, L"--ground", w->land.ground);
    w->land.seed = (uint32_t)option_number(line, L"--seed", 7);
    w->port = option_number(line, L"--port", w->port);
    w->network = wcsstr(line, L"--network") != NULL;
    if (wcsstr(line, L"--files-only"))
        w->server = FALSE;
    land_default_start(&w->land);
}

/* --make-world: makes a world without the window, only from a copy of the game into a folder given for it. */
static int make_world_test(const wchar_t *line)
{
    if (!ed.sandbox || !worlds_home[0])
        return 2;
    wchar_t report[ED_PATH];
    swprintf_s(report, ED_PATH, L"%ls.txt", worlds_home);
    FILE *f = _wfopen(report, L"wb");
    if (!f)
        return 2;
    NewWorld w;
    world_from_options(line, &w);
    char problem[600] = "";
    ULONGLONG began = GetTickCount64();
    BOOL ok = new_world_create(&w, test_progress, f, problem, sizeof(problem));
    fprintf(f, "%s key=%s port=%d start=%.1f,%.1f seconds=%llu %s\n", ok ? "made" : "failed", w.key, w.port, w.land.start_x,
            w.land.start_y, (GetTickCount64() - began) / 1000, problem);
    fclose(f);
    return ok ? 0 : 1;
}

/* --dialog-picture <file.bmp>: a picture of the create-world window, or with --play of the play window. */
static int picture_test(const wchar_t *line)
{
    wchar_t file[ED_PATH];
    if (!option_value(line, L"--dialog-picture", file, ED_PATH))
        return 2;
    if (wcsstr(line, L"--play")) {
        MadeWorld w;
        if (!made_world_read(ed.world_folder, &w))
            return 2;
        return play_picture(file, &w) ? 0 : 1;
    }
    NewWorld w;
    world_from_options(line, &w);
    wchar_t status[200] = L"";
    option_value(line, L"--status", status, 200);
    char text[200];
    WideCharToMultiByte(CP_UTF8, 0, status, -1, text, sizeof(text), NULL, NULL);
    return new_world_picture(file, &w, text) ? 0 : 1;
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR command_line, int show)
{
    (void)previous;
    find_paths(command_line);
    if (wcsstr(command_line, L"--selftest"))
        return app_selftest(command_line);
    /* the test modes (--shot, --smoke) never open the editor for use; opening it needs the sign-in */
    BOOL test_mode = wcsstr(command_line, L"--shot") || wcsstr(command_line, L"--record") ||
                     wcsstr(command_line, L"--make-world") || wcsstr(command_line, L"--dialog-picture") ||
                     (wcsstr(command_line, L"--smoke") && !wcsstr(command_line, L"--with-login"));
    ed.test_mode = test_mode;
    if (test_mode) {
        /* --world <key> picks the world without the sign-in (the LAN world otherwise) */
        wchar_t key[16];
        char utf[16] = "lan";
        if (option_value(command_line, L"--world", key, 16))
            WideCharToMultiByte(CP_UTF8, 0, key, -1, utf, sizeof(utf), NULL, NULL);
        world_apply(utf);
        if (wcsstr(command_line, L"--as-editor"))
            ed.role = ROLE_EDITOR; /* only takes permissions away: for testing the side editor */
    } else if (!login_ok()) {
        return 0;
    }
    if (!test_mode && !ed.world_folder[0] &&
        (!file_in(ed.game_dir, L"cell.dat") || !file_in(ed.game_dir, L"portal.dat")) && !choose_game_folder())
        return 0;
    world_database_open();      /* a made world's own database, started if need be */
    if (!world_load()) {
        MessageBoxW(NULL, L"The world could not be read. WorldCraft2 needs the October 1999 cell.dat and portal.dat. "
                          L"See editor\\editor.log.", L"WorldCraft2", MB_OK | MB_ICONERROR);
        world_database_close();
        return 1;
    }
    int result = wcsstr(command_line, L"--make-world") ? make_world_test(command_line)
                 : wcsstr(command_line, L"--dialog-picture") ? picture_test(command_line)
                 : app_run(instance, show, command_line);
    world_database_close();
    world_free();
    return result;
}
