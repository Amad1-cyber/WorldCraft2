/* Running a world of your own: its database, its game server and the game that plays on it. Everything
   lives in the world's folder; the server kit it is made from is local-server beside WorldCraft2. Only
   processes that belong to the world are ever stopped. */
#include "app.h"
#include <winsock2.h>
#include <iphlpapi.h>
#include <bcrypt.h>

wchar_t server_home[ED_PATH];           /* the folder holding local-server */
static HANDLE server_process;           /* the server this WorldCraft2 started, while it may be starting */

/* ---------- ports ---------- */

static DWORD udp_owner(int port)
{
    DWORD size = 0, owner = 0;
    GetExtendedUdpTable(NULL, &size, FALSE, AF_INET, UDP_TABLE_OWNER_PID, 0);
    MIB_UDPTABLE_OWNER_PID *t = size ? malloc(size) : NULL;
    if (t && GetExtendedUdpTable(t, &size, FALSE, AF_INET, UDP_TABLE_OWNER_PID, 0) == NO_ERROR)
        for (DWORD i = 0; i < t->dwNumEntries && !owner; ++i)
            if (ntohs((u_short)t->table[i].dwLocalPort) == port)
                owner = t->table[i].dwOwningPid;
    free(t);
    return owner;
}

BOOL udp_open_here(int port)
{
    return udp_owner(port) != 0;
}

static DWORD tcp_owner(int port)
{
    DWORD size = 0, owner = 0;
    GetExtendedTcpTable(NULL, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0);
    MIB_TCPTABLE_OWNER_PID *t = size ? malloc(size) : NULL;
    if (t && GetExtendedTcpTable(t, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0) == NO_ERROR)
        for (DWORD i = 0; i < t->dwNumEntries && !owner; ++i)
            if (ntohs((u_short)t->table[i].dwLocalPort) == port)
                owner = t->table[i].dwOwningPid;
    free(t);
    return owner;
}

BOOL tcp_open_here(int port)
{
    return tcp_owner(port) != 0;
}

/* ---------- programs ---------- */

void server_files(const wchar_t *name, wchar_t *out)
{
    swprintf_s(out, ED_PATH, L"%ls\\local-server\\%ls", server_home, name);
}

BOOL server_kit_ready(void)
{
    static const wchar_t *const need[] = {L"Server\\Bin\\GDLEnhanced.exe", L"Server\\Bin\\ServerModes\\Release\\Data",
                                          L"mariadb\\bin\\mariadbd.exe", L"mariadb\\bin\\mariadb-install-db.exe",
                                          L"mariadb\\bin\\mariadb-dump.exe", L"mariadb\\bin\\mariadb-admin.exe",
                                          L"mariadb\\bin\\mariadb.exe", L"database.ini", L"database-admin.ini"};
    wchar_t path[ED_PATH];
    for (int i = 0; i < (int)ARRAYSIZE(need); ++i) {
        server_files(need[i], path);
        if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
            return FALSE;
    }
    return TRUE;
}

static HANDLE std_file(const wchar_t *path, BOOL writing)
{
    SECURITY_ATTRIBUTES inherit = {sizeof(inherit), NULL, TRUE};
    if (!path)
        return CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, NULL);
    if (!writing)
        return CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, &inherit, OPEN_EXISTING, 0, NULL);
    return CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
}

/* Runs a command-line program without a window, its input taken from a file and its output and messages
   added to files, and waits for it. TRUE when it ended well. */
BOOL run_hidden(const wchar_t *exe, const wchar_t *args, const wchar_t *folder, const wchar_t *input,
                const wchar_t *output, const wchar_t *messages, DWORD wait_ms)
{
    wchar_t command[5 * ED_PATH];
    if (swprintf_s(command, 5 * ED_PATH, L"\"%ls\" %ls", exe, args) < 0)
        return FALSE;
    HANDLE in = std_file(input, FALSE), out = std_file(output, TRUE), errors = std_file(messages, TRUE);
    STARTUPINFOW startup = {.cb = sizeof(startup), .dwFlags = STARTF_USESTDHANDLES, .hStdInput = in, .hStdOutput = out,
                            .hStdError = errors};
    PROCESS_INFORMATION process;
    DWORD code = 1;
    if (in != INVALID_HANDLE_VALUE && out != INVALID_HANDLE_VALUE &&
        CreateProcessW(exe, command, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, folder, &startup, &process)) {
        if (WaitForSingleObject(process.hProcess, wait_ms) == WAIT_OBJECT_0)
            GetExitCodeProcess(process.hProcess, &code);
        else
            TerminateProcess(process.hProcess, 1);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
    CloseHandle(in);
    CloseHandle(out);
    CloseHandle(errors);
    SecureZeroMemory(command, sizeof(command));     /* a password may have been on it */
    return code == 0;
}

/* Starts a MariaDB of its own, without a window, and waits until it listens. */
BOOL database_start(const wchar_t *ini, const wchar_t *data, int port, const wchar_t *log)
{
    if (tcp_open_here(port))
        return FALSE;
    wchar_t exe[ED_PATH], command[4 * ED_PATH];
    server_files(L"mariadb\\bin\\mariadbd.exe", exe);
    swprintf_s(command, 4 * ED_PATH, L"\"%ls\" --defaults-file=\"%ls\" --datadir=\"%ls\" --console", exe, ini, data);
    HANDLE in = std_file(NULL, FALSE), out = std_file(log, TRUE);
    STARTUPINFOW startup = {.cb = sizeof(startup), .dwFlags = STARTF_USESTDHANDLES, .hStdInput = in, .hStdOutput = out,
                            .hStdError = out};
    PROCESS_INFORMATION process;
    BOOL ok = FALSE;
    if (CreateProcessW(exe, command, NULL, NULL, TRUE, CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP, NULL, NULL, &startup, &process)) {
        for (int i = 0; i < 360 && !ok; ++i) {
            if (WaitForSingleObject(process.hProcess, 250) == WAIT_OBJECT_0)
                break;          /* it gave up: the log says why */
            ok = tcp_open_here(port);
        }
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
    CloseHandle(in);
    CloseHandle(out);
    return ok;
}

/* Asks it to shut down, and waits until the program has gone, so its files are free again. */
void database_stop(const wchar_t *admin_ini)
{
    wchar_t exe[ED_PATH], args[2 * ED_PATH];
    int port = (int)GetPrivateProfileIntW(L"client", L"port", 0, admin_ini);
    DWORD pid = port ? tcp_owner(port) : 0;
    HANDLE database = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : NULL;
    server_files(L"mariadb\\bin\\mariadb-admin.exe", exe);
    swprintf_s(args, 2 * ED_PATH, L"--defaults-file=\"%ls\" --skip-ssl shutdown", admin_ini);
    BOOL asked = run_hidden(exe, args, NULL, NULL, NULL, NULL, 30000);
    if (database) {
        if (asked)
            WaitForSingleObject(database, 90000);
        CloseHandle(database);
    }
}

BOOL random_secret(char *out, size_t cap)
{
    BYTE raw[24];
    if (cap < 2 * sizeof(raw) + 1 || BCryptGenRandom(NULL, raw, sizeof(raw), BCRYPT_USE_SYSTEM_PREFERRED_RNG))
        return FALSE;
    for (int i = 0; i < (int)sizeof(raw); ++i)
        snprintf(out + 2 * i, 3, "%02x", raw[i]);
    return TRUE;
}

/* ---------- a made world's own settings (world.ini in its folder) ---------- */

static float ini_float(const wchar_t *path, const wchar_t *key)
{
    wchar_t text[32];
    GetPrivateProfileStringW(L"world", key, L"0", text, 32, path);
    return (float)wcstod(text, NULL);
}

BOOL made_world_read(const wchar_t *folder, MadeWorld *w)
{
    memset(w, 0, sizeof(*w));
    wchar_t path[ED_PATH], text[40];
    swprintf_s(path, ED_PATH, L"%ls\\world.ini", folder);
    if (!folder[0] || GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
        return FALSE;
    GetPrivateProfileStringW(L"world", L"name", L"World", text, 40, path);
    WideCharToMultiByte(CP_UTF8, 0, text, -1, w->name, sizeof(w->name), NULL, NULL);
    w->width = (int)GetPrivateProfileIntW(L"world", L"width", 0, path);
    w->length = (int)GetPrivateProfileIntW(L"world", L"length", 0, path);
    w->port = (int)GetPrivateProfileIntW(L"world", L"port", 0, path);
    w->db_port = (int)GetPrivateProfileIntW(L"world", L"db_port", 0, path);
    w->server = GetPrivateProfileIntW(L"world", L"server", 0, path) != 0;
    w->network = GetPrivateProfileIntW(L"world", L"network", 0, path) != 0;
    w->start_x = ini_float(path, L"start_x");
    w->start_y = ini_float(path, L"start_y");
    w->start_z = ini_float(path, L"start_z");
    GetPrivateProfileStringW(L"world", L"account", L"", text, 32, path);
    WideCharToMultiByte(CP_UTF8, 0, text, -1, w->account, sizeof(w->account), NULL, NULL);
    return TRUE;
}

static void ini_number(const wchar_t *path, const wchar_t *key, double v)
{
    wchar_t text[32];
    swprintf_s(text, 32, L"%.7g", v);
    WritePrivateProfileStringW(L"world", key, text, path);
}

void made_world_write(const wchar_t *folder, const MadeWorld *w)
{
    wchar_t path[ED_PATH], text[40];
    swprintf_s(path, ED_PATH, L"%ls\\world.ini", folder);
    MultiByteToWideChar(CP_UTF8, 0, w->name, -1, text, 40);
    WritePrivateProfileStringW(L"world", L"name", text, path);
    ini_number(path, L"width", w->width);
    ini_number(path, L"length", w->length);
    ini_number(path, L"port", w->port);
    ini_number(path, L"db_port", w->db_port);
    ini_number(path, L"server", w->server);
    ini_number(path, L"network", w->network);
    ini_number(path, L"start_x", w->start_x);
    ini_number(path, L"start_y", w->start_y);
    ini_number(path, L"start_z", w->start_z);
    MultiByteToWideChar(CP_UTF8, 0, w->account, -1, text, 40);
    WritePrivateProfileStringW(L"world", L"account", text, path);
}

/* ---------- the open world ---------- */

static MadeWorld open_world;
static int open_state = -1;     /* -1 not read yet */

const MadeWorld *made_world_open(void)
{
    if (open_state < 0)
        open_state = made_world_read(ed.world_folder, &open_world);
    return open_state ? &open_world : NULL;
}

void made_world_changed(void)
{
    open_state = -1;
}

/* ---------- the game server ---------- */

BOOL world_server_running(const MadeWorld *w)
{
    return w->server && udp_open_here(w->port);
}

/* Is the program holding the port this world's own server? */
static BOOL our_server(const wchar_t *folder, DWORD pid)
{
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return FALSE;
    wchar_t image[ED_PATH];
    DWORD n = ED_PATH;
    BOOL ours = QueryFullProcessImageNameW(process, 0, image, &n) && !_wcsnicmp(image, folder, wcslen(folder)) &&
                image[wcslen(folder)] == L'\\';
    CloseHandle(process);
    return ours;
}

BOOL world_server_start(const wchar_t *folder, const MadeWorld *w, char *report, size_t cap)
{
    if (!w->server) {
        snprintf(report, cap, "%s was made as game files only: it has no server", w->name);
        return FALSE;
    }
    DWORD owner = udp_owner(w->port);
    if (owner) {
        BOOL ours = our_server(folder, owner);
        snprintf(report, cap, ours ? "the server of %s is already running" : "another program is using the game port of %s", w->name);
        return ours;
    }
    wchar_t ini[ED_PATH], data[ED_PATH], log[ED_PATH], exe[ED_PATH], bin[ED_PATH], command[2 * ED_PATH], title[96];
    swprintf_s(ini, ED_PATH, L"%ls\\database.ini", folder);
    swprintf_s(data, ED_PATH, L"%ls\\database", folder);
    swprintf_s(log, ED_PATH, L"%ls\\database.log", folder);
    if (!tcp_open_here(w->db_port) && !database_start(ini, data, w->db_port, log)) {
        snprintf(report, cap, "the database of %s did not start (database.log in its folder says why)", w->name);
        return FALSE;
    }
    swprintf_s(bin, ED_PATH, L"%ls\\server\\Bin", folder);
    swprintf_s(exe, ED_PATH, L"%ls\\GDLEnhanced.exe", bin);
    swprintf_s(command, 2 * ED_PATH, L"\"%ls\" -c server.cfg", exe);
    swprintf_s(title, 96, L"%hs - AC1 server, port %d", w->name, w->port);
    STARTUPINFOW startup = {.cb = sizeof(startup), .lpTitle = title, .dwFlags = STARTF_USESHOWWINDOW, .wShowWindow = SW_SHOWMINNOACTIVE};
    PROCESS_INFORMATION process;
    if (!CreateProcessW(exe, command, NULL, NULL, FALSE, CREATE_NEW_CONSOLE, NULL, bin, &startup, &process)) {
        snprintf(report, cap, "the server of %s could not be started (error %lu)", w->name, GetLastError());
        return FALSE;
    }
    CloseHandle(process.hThread);
    if (server_process)
        CloseHandle(server_process);
    server_process = process.hProcess;
    snprintf(report, cap, "starting the server of %s on port %d (its window is on the taskbar)", w->name, w->port);
    return TRUE;
}

/* Ctrl+C in the server's own window, which the server answers by saving and closing. */
BOOL world_server_stop(const wchar_t *folder, const MadeWorld *w, char *report, size_t cap)
{
    DWORD pid = udp_owner(w->port);
    if (!pid) {
        snprintf(report, cap, "the server of %s is not running", w->name);
        return TRUE;
    }
    if (!our_server(folder, pid)) {
        snprintf(report, cap, "the program on port %d is not this world's server, so it is left alone", w->port);
        return FALSE;
    }
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
    FreeConsole();
    BOOL sent = AttachConsole(pid);
    if (sent) {
        SetConsoleCtrlHandler(NULL, TRUE);
        sent = GenerateConsoleCtrlEvent(CTRL_C_EVENT, 0);
        FreeConsole();
    }
    BOOL ended = sent && process && WaitForSingleObject(process, 20000) == WAIT_OBJECT_0;
    SetConsoleCtrlHandler(NULL, FALSE);
    if (process)
        CloseHandle(process);
    snprintf(report, cap, ended ? "the server of %s is stopped" : "the server of %s did not stop: close its window", w->name);
    return ended;
}

BOOL world_play(const wchar_t *folder, const MadeWorld *w, const wchar_t *account, const wchar_t *password, char *report,
                size_t cap)
{
    const wchar_t *check[2] = {account, password};
    for (int k = 0; k < 2; ++k) {
        const wchar_t *v = check[k];
        BOOL ok = *v && *v != L'-';
        for (; *v; ++v)
            ok = ok && *v >= 33 && *v <= 126 && !wcschr(L":\"\\", *v);
        if (!ok) {
            snprintf(report, cap, "use letters, digits and symbols without spaces, colons, quotes or backslashes");
            return FALSE;
        }
    }
    if (!world_server_running(w)) {
        snprintf(report, cap, "start the server of %s first", w->name);
        return FALSE;
    }
    wchar_t exe[ED_PATH], dir[ED_PATH], command[2 * ED_PATH];
    swprintf_s(dir, ED_PATH, L"%ls\\client", folder);
    swprintf_s(exe, ED_PATH, L"%ls\\client.exe", dir);
    swprintf_s(command, 2 * ED_PATH, L"\"%ls\" -h 127.0.0.1 -p %d -a %ls:%ls", exe, w->port, account, password);
    STARTUPINFOW startup = {sizeof(startup)};
    PROCESS_INFORMATION process;
    BOOL started = CreateProcessW(exe, command, NULL, NULL, FALSE, 0, NULL, dir, &startup, &process);
    SecureZeroMemory(command, sizeof(command));
    if (!started) {
        snprintf(report, cap, "the game could not be started (error %lu): is client.exe in the world's client folder?",
                 GetLastError());
        return FALSE;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    snprintf(report, cap, "the game is starting on %s", w->name);
    return TRUE;
}

/* ---------- the open world's database ---------- */

/* A made world's database is started for the editor when it is not running yet. */
void world_database_open(void)
{
    if (!ed.world_folder[0] || !ed.db_port || tcp_open_here(ed.db_port))
        return;
    wchar_t ini[ED_PATH], data[ED_PATH], log[ED_PATH];
    swprintf_s(ini, ED_PATH, L"%ls\\database.ini", ed.world_folder);
    swprintf_s(data, ED_PATH, L"%ls\\database", ed.world_folder);
    swprintf_s(log, ED_PATH, L"%ls\\database.log", ed.world_folder);
    if (!database_start(ini, data, ed.db_port, log))
        ed_log("the world's database did not start");
}

/* Is the database on the port the one in this folder? It writes its process number there while it runs. */
static BOOL our_database(const wchar_t *folder, int port)
{
    wchar_t pattern[ED_PATH], path[ED_PATH];
    swprintf_s(pattern, ED_PATH, L"%ls\\database\\*.pid", folder);
    WIN32_FIND_DATAW found;
    HANDLE h = FindFirstFileW(pattern, &found);
    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    FindClose(h);
    swprintf_s(path, ED_PATH, L"%ls\\database\\%ls", folder, found.cFileName);
    FILE *f = _wfopen(path, L"rb");
    unsigned long pid = 0;
    BOOL ours = f && fscanf_s(f, "%lu", &pid) == 1 && pid && pid == tcp_owner(port);
    if (f)
        fclose(f);
    return ours;
}

/* On leaving a made world: stop its database, unless its server is starting or running on it. */
void world_database_close(void)
{
    MadeWorld w;
    if (!made_world_read(ed.world_folder, &w) || !w.db_port || world_server_running(&w) ||
        (server_process && WaitForSingleObject(server_process, 0) == WAIT_TIMEOUT))
        return;
    if (our_database(ed.world_folder, w.db_port))
        database_stop(ed.db_ini);
}

/* Lets other computers on the network join, or only this one: the server's bind address, read when it
   starts. */
BOOL world_set_network(BOOL on, char *report, size_t cap)
{
    MadeWorld w;
    if (!made_world_read(ed.world_folder, &w) || !w.server) {
        snprintf(report, cap, "this world has no server");
        return FALSE;
    }
    wchar_t path[ED_PATH], made[ED_PATH];
    swprintf_s(path, ED_PATH, L"%ls\\server\\Bin\\server.cfg", ed.world_folder);
    swprintf_s(made, ED_PATH, L"%ls.new", path);
    FILE *in = _wfopen(path, L"rb"), *out = in ? _wfopen(made, L"wb") : NULL;
    BOOL ok = out != NULL, found = FALSE;
    char line[512];
    while (ok && fgets(line, sizeof(line), in)) {
        if (!strncmp(line, "bind_ip=", 8)) {
            found = TRUE;
            ok = fprintf(out, "bind_ip=%s\r\n", on ? "0.0.0.0" : "127.0.0.1") > 0;
        } else {
            ok = fputs(line, out) >= 0;
        }
    }
    SecureZeroMemory(line, sizeof(line));       /* the settings hold the database password */
    if (in)
        fclose(in);
    if (out)
        ok = !fclose(out) && ok;
    ok = ok && found && MoveFileExW(made, path, MOVEFILE_REPLACE_EXISTING);
    if (!ok) {
        DeleteFileW(made);
        snprintf(report, cap, "the server's settings could not be changed");
        return FALSE;
    }
    w.network = on;
    made_world_write(ed.world_folder, &w);
    made_world_changed();
    snprintf(report, cap, "%s from the next server start%s", on ? "others on your network can join" : "only this computer can join",
             on ? " (allow it if Windows asks)" : "");
    return TRUE;
}

/* ---------- moving the start of the open world ---------- */

BOOL world_set_start(float x, float y, char *report, size_t cap)
{
    MadeWorld w;
    if (!made_world_read(ed.world_folder, &w)) {
        snprintf(report, cap, "only a world made with Create your own world has a start that can be set here");
        return FALSE;
    }
    if (!game_may_change(report, cap))
        return FALSE;
    if (world_server_running(&w) || game_running()) {
        snprintf(report, cap, "close the game and stop this world's server first");
        return FALSE;
    }
    float z;
    Block *b = block_find((int)floorf(x / BLOCK_METERS), (int)floorf(y / BLOCK_METERS));
    if (!b || !terrain_sample(x, y, &z) || z < 1.0f) {
        snprintf(report, cap, "that spot is in the sea: point at dry land");
        return FALSE;
    }
    Dat portal = {0}, before = {0};
    WriteList list = {0};
    wchar_t made[ED_PATH], server[ED_PATH];
    swprintf_s(made, ED_PATH, L"%ls.new", ed.portal_path);
    swprintf_s(server, ED_PATH, L"%ls\\server\\Bin\\ServerModes\\Release\\Data\\portal.dat", ed.world_folder);
    char problem[256] = "";
    BOOL ok = dat_load(&portal, ed.portal_path) && dat_load(&before, ed.portal_path) &&
              land_write_start(&portal, &list, x, y, z + 0.005f) &&
              save_checked(&portal, made, &before, &list, problem, sizeof(problem));
    writes_free(&list);
    dat_free(&portal);
    dat_free(&before);
    ok = ok && MoveFileExW(made, ed.portal_path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!ok) {
        DeleteFileW(made);
        snprintf(report, cap, "the start could not be written %s", problem);
        return FALSE;
    }
    /* keep the editor's copy in step, so a later update still sees the files as it read them */
    dat_free(&ed.portal);
    dat_load(&ed.portal, ed.portal_path);
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (GetFileAttributesExW(ed.portal_path, GetFileExInfoStandard, &fa)) {
        ed.portal_time = fa.ftLastWriteTime;
        ed.portal_size = fa.nFileSizeLow;
    }
    BOOL served = !w.server || CopyFileW(ed.portal_path, server, FALSE);
    w.start_x = x;
    w.start_y = y;
    w.start_z = z + 0.005f;
    made_world_write(ed.world_folder, &w);
    made_world_changed();
    snprintf(report, cap, served ? "new characters now start here" : "the start was set, but the server's copy could not be updated");
    return served;
}
