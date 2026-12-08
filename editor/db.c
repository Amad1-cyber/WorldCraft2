/* The world database, reached by running the database's own command-line client for each query, so no
   passwords live in this program. Placed objects and their classes come from here. Edits go out as a SQL
   file; it is run (db_exec_file) only by Update game world and Restore. */
#include "ed.h"

static int db_state = -1; /* -1 unknown, 0 not reachable, 1 reachable */

static BOOL join(wchar_t *out, const wchar_t *a, const wchar_t *b)
{
    return swprintf_s(out, ED_PATH, L"%ls\\%ls", a, b) > 0;
}

/* The database client and the login options file of the chosen world; dir is where the client runs. */
static BOOL db_files(wchar_t *exe, wchar_t *ini, wchar_t *dir)
{
    if (!ed.db_port || !ed.db_ini[0])
        return FALSE; /* a world without a server database */
    if (ed.db_client[0])
        wcscpy_s(exe, ED_PATH, ed.db_client);
    else if (!join(exe, ed.root, L"local-server\\mariadb\\bin\\mariadb.exe"))
        return FALSE;
    wcscpy_s(ini, ED_PATH, ed.db_ini);
    wcscpy_s(dir, ED_PATH, ini);
    wchar_t *slash = wcsrchr(dir, L'\\');
    if (slash)
        *slash = 0;
    return GetFileAttributesW(exe) != INVALID_FILE_ATTRIBUTES && GetFileAttributesW(ini) != INVALID_FILE_ATTRIBUTES;
}

BOOL db_query(const char *sql, char **text, size_t *length)
{
    wchar_t exe[ED_PATH], ini[ED_PATH], command[4096], dir[ED_PATH];
    if (!db_files(exe, ini, dir))
        return FALSE;
    wchar_t wide_sql[3072];
    if (MultiByteToWideChar(CP_UTF8, 0, sql, -1, wide_sql, 3072) <= 0)
        return FALSE;
    if (swprintf_s(command, 4096,
                   L"\"%ls\" --defaults-extra-file=\"%ls\" -h 127.0.0.1 -P %d --protocol=TCP -B -N "
                   L"--connect-timeout=4 %hs -e \"%ls\"",
                   exe, ini, ed.db_port, ed.world_db[0] ? ed.world_db : "ac1999_world_release", wide_sql) < 0)
        return FALSE;
    SECURITY_ATTRIBUTES inherit = {sizeof(inherit), NULL, TRUE};
    HANDLE read_end = NULL, write_end = NULL;
    if (!CreatePipe(&read_end, &write_end, &inherit, 1 << 20))
        return FALSE;
    SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                             OPEN_EXISTING, 0, NULL);
    STARTUPINFOW startup = {.cb = sizeof(startup), .dwFlags = STARTF_USESTDHANDLES, .hStdInput = nul,
                            .hStdOutput = write_end, .hStdError = nul};
    PROCESS_INFORMATION process;
    BOOL started = CreateProcessW(exe, command, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, dir, &startup, &process);
    CloseHandle(write_end);
    if (nul != INVALID_HANDLE_VALUE)
        CloseHandle(nul);
    if (!started) {
        CloseHandle(read_end);
        return FALSE;
    }
    size_t used = 0, cap = 1 << 16;
    char *buffer = malloc(cap);
    DWORD got;
    while (buffer && ReadFile(read_end, buffer + used, (DWORD)(cap - used - 1), &got, NULL) && got) {
        used += got;
        if (cap - used < 4096) {
            char *grown = realloc(buffer, cap * 2);
            if (!grown)
                break;
            buffer = grown;
            cap *= 2;
        }
    }
    CloseHandle(read_end);
    DWORD code = 1;
    if (WaitForSingleObject(process.hProcess, 20000) == WAIT_OBJECT_0)
        GetExitCodeProcess(process.hProcess, &code);
    else
        TerminateProcess(process.hProcess, 1);
    CloseHandle(process.hProcess);
    CloseHandle(process.hThread);
    if (!buffer || code != 0) {
        free(buffer);
        return FALSE;
    }
    buffer[used] = 0;
    *text = buffer;
    *length = used;
    return TRUE;
}

BOOL db_ready(void)
{
    if (db_state < 0) {
        char *text = NULL;
        size_t n = 0;
        db_state = db_query("SELECT 1", &text, &n) ? 1 : 0;
        free(text);
    }
    return db_state == 1;
}

/* Calls row for each line with its tab-separated columns. */
typedef void (*RowFn)(char **column, int count, void *context);

static void each_row(char *text, RowFn row, void *context)
{
    for (char *line = text; line && *line;) {
        char *next = strchr(line, '\n');
        if (next)
            *next++ = 0;
        size_t n = strlen(line);
        if (n && line[n - 1] == '\r')
            line[n - 1] = 0;
        char *column[16];
        int count = 0;
        for (char *p = line; count < 16;) {
            column[count++] = p;
            char *tab = strchr(p, '\t');
            if (!tab)
                break;
            *tab = 0;
            p = tab + 1;
        }
        if (*line || count > 1)
            row(column, count, context);
        line = next;
    }
}

static void weenie_row(char **c, int n, void *context)
{
    (void)context;
    if (n < 5)
        return;
    Weenie *grown = realloc(ed.weenie, (size_t)(ed.nweenie + 1) * sizeof(Weenie));
    if (!grown)
        return;
    ed.weenie = grown;
    Weenie *w = &ed.weenie[ed.nweenie++];
    memset(w, 0, sizeof(*w));
    w->id = (uint32_t)strtoul(c[0], NULL, 10);
    w->type = (uint32_t)strtoul(c[2], NULL, 10);
    w->setup = (uint32_t)strtoul(c[3], NULL, 10);
    snprintf(w->klass, sizeof(w->klass), "%s", c[1]);
    snprintf(w->name, sizeof(w->name), "%s", strcmp(c[4], "NULL") ? c[4] : c[1]);
}

BOOL db_load_weenies(void)
{
    char *text = NULL;
    size_t n = 0;
    if (!db_query("SELECT w.class_Id, w.class_Name, w.type, IFNULL(s.value, 0), IFNULL(n.value, w.class_Name) "
                  "FROM weenie w LEFT JOIN weenie_properties_d_i_d s ON s.object_Id = w.class_Id AND s.type = 1 "
                  "LEFT JOIN weenie_properties_string n ON n.object_Id = w.class_Id AND n.type = 1",
                  &text, &n))
        return FALSE;
    each_row(text, weenie_row, NULL);
    free(text);
    weenies_sort();
    return TRUE;
}

static void instance_row(char **c, int n, void *context)
{
    (void)context;
    if (n < 11)
        return;
    Obj o = {0};
    o.slot = n > 11 ? (uint16_t)(atoi(c[11]) & 1) : 0;   /* a database object keeps its is_Link_Child bit here */
    o.guid = (uint32_t)strtoul(c[0], NULL, 10);
    o.block = (uint16_t)strtoul(c[1], NULL, 10);
    o.weenie = (uint32_t)strtoul(c[2], NULL, 10);
    o.cell = (uint16_t)(strtoul(c[3], NULL, 10) & 0xffff);
    o.pos = v3((float)atof(c[4]), (float)atof(c[5]), (float)atof(c[6]));
    o.rot = qnorm(q4((float)atof(c[7]), (float)atof(c[8]), (float)atof(c[9]), (float)atof(c[10])));
    o.scale = 1.0f;
    o.source = SRC_DB;
    const Weenie *w = weenie_find(o.weenie);
    o.model = w ? w->setup : 0;
    snprintf(o.name, sizeof(o.name), "%s", w ? w->name : "unknown");
    if (o.guid >= ed.next_guid)
        ed.next_guid = o.guid + 1;
    obj_add(&o);
}

/* guid -> index of that database object, so links are applied in one pass */
static int *by_guid;
static int by_guid_cap;

static unsigned guid_slot(uint32_t guid)
{
    unsigned slot = (guid * 2654435761u) & (unsigned)(by_guid_cap - 1);
    while (by_guid[slot] >= 0 && ed.obj[by_guid[slot]].guid != guid)
        slot = (slot + 1) & (unsigned)(by_guid_cap - 1);
    return slot;
}

static void link_row(char **c, int n, void *context)
{
    (void)context;
    if (n < 2)
        return;
    uint32_t parent = (uint32_t)strtoul(c[0], NULL, 10), child = (uint32_t)strtoul(c[1], NULL, 10);
    int at = by_guid[guid_slot(child)];
    if (at >= 0)
        ed.obj[at].parent = parent;
}

static void index_guids(void)
{
    by_guid_cap = 1024;
    while (by_guid_cap < ed.nobj * 2 + 16)
        by_guid_cap *= 2;
    by_guid = malloc((size_t)by_guid_cap * sizeof(int));
    if (!by_guid)
        return;
    memset(by_guid, 0xff, (size_t)by_guid_cap * sizeof(int));
    for (int i = 0; i < ed.nobj; ++i)
        if (ed.obj[i].source == SRC_DB)
            by_guid[guid_slot(ed.obj[i].guid)] = i;
}

BOOL db_load_instances(void)
{
    /* every placement out of doors: an object in a dungeon needs that dungeon's cell geometry to be seen */
    static const char instances[] =
        "SELECT guid, landblock, weenie_Class_Id, obj_Cell_Id, origin_X, origin_Y, origin_Z, angles_W, angles_X, "
        "angles_Y, angles_Z, CAST(is_Link_Child AS UNSIGNED) FROM landblock_instance WHERE (obj_Cell_Id & 65535) < 256";
    static const char links[] =
        "SELECT parent_GUID, child_GUID FROM landblock_instance_link WHERE parent_GUID IN "
        "(SELECT guid FROM landblock_instance WHERE (obj_Cell_Id & 65535) < 256)";
    char *text = NULL;
    size_t n = 0;
    if (!db_query(instances, &text, &n))
        return FALSE;
    each_row(text, instance_row, NULL);
    free(text);
    index_guids();
    if (by_guid && db_query(links, &text, &n)) {
        each_row(text, link_row, NULL);
        free(text);
    }
    free(by_guid);
    by_guid = NULL;
    return TRUE;
}

/* Creature spawns: the game places them per 24 m cell, not at a point. Each becomes an object at the
   middle of its cell, so it can be drawn, selected and moved like anything else. */
static void encounter_row(char **c, int n, void *context)
{
    (void)context;
    if (n < 4)
        return;
    Obj o = {0};
    o.block = (uint16_t)strtoul(c[0], NULL, 10);
    o.weenie = (uint32_t)strtoul(c[1], NULL, 10);
    int cx = atoi(c[2]), cy = atoi(c[3]);
    o.cell = (uint16_t)((cx & 15) << 4 | (cy & 15));
    o.pos = v3((cx + 0.5f) * CELL_METERS, (cy + 0.5f) * CELL_METERS, 0);
    o.rot = q4(1, 0, 0, 0);
    o.scale = 1.0f;
    o.source = SRC_ENC;
    o.guid = 0x0e000000u | (uint32_t)(ed.nenc_loaded++ & 0xffffff);
    const Weenie *w = weenie_find(o.weenie);
    snprintf(o.name, sizeof(o.name), "spawn %s", w ? w->name : "unknown");
    obj_add(&o);
}

BOOL db_load_encounters(void)
{
    char *text = NULL;
    size_t n = 0;
    if (!db_query("SELECT landblock, weenie_Class_Id, cell_X, cell_Y FROM encounter", &text, &n))
        return FALSE;
    each_row(text, encounter_row, NULL);
    free(text);
    return TRUE;
}

/* Runs a SQL file through the database client, reading it from standard input. Used only for the updates
   the person asked for, never in the background. errors receives the client's message when it fails. */
BOOL db_exec_file(const wchar_t *file, char *errors, size_t cap)
{
    wchar_t exe[ED_PATH], ini[ED_PATH], command[4096], dir[ED_PATH];
    if (errors && cap)
        errors[0] = 0;
    if (!db_files(exe, ini, dir)) {
        if (errors && cap)
            snprintf(errors, cap, "the database client or its options file was not found");
        return FALSE;
    }
    if (swprintf_s(command, 4096, L"\"%ls\" --defaults-extra-file=\"%ls\" -h 127.0.0.1 -P %d --protocol=TCP --connect-timeout=4 %hs", exe,
                   ini, ed.db_port, ed.world_db[0] ? ed.world_db : "ac1999_world_release") < 0)
        return FALSE;
    SECURITY_ATTRIBUTES inherit = {sizeof(inherit), NULL, TRUE};
    HANDLE in = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ, &inherit, OPEN_EXISTING, 0, NULL);
    if (in == INVALID_HANDLE_VALUE) {
        if (errors && cap)
            snprintf(errors, cap, "the SQL file could not be opened");
        return FALSE;
    }
    HANDLE read_end = NULL, write_end = NULL;
    if (!CreatePipe(&read_end, &write_end, &inherit, 1 << 16)) {
        CloseHandle(in);
        return FALSE;
    }
    SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW startup = {.cb = sizeof(startup), .dwFlags = STARTF_USESTDHANDLES, .hStdInput = in, .hStdOutput = write_end, .hStdError = write_end};
    PROCESS_INFORMATION process;
    BOOL started = CreateProcessW(exe, command, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, dir, &startup, &process);
    CloseHandle(write_end);
    CloseHandle(in);
    if (!started) {
        CloseHandle(read_end);
        if (errors && cap)
            snprintf(errors, cap, "the database client could not be started");
        return FALSE;
    }
    char text[1024];
    size_t used = 0;
    DWORD got;
    while (ReadFile(read_end, text + used, (DWORD)(sizeof(text) - used - 1), &got, NULL) && got) {
        used += got;
        if (used >= sizeof(text) - 1)
            used = sizeof(text) - 2;
    }
    text[used] = 0;
    CloseHandle(read_end);
    DWORD code = 1;
    if (WaitForSingleObject(process.hProcess, 180000) == WAIT_OBJECT_0)
        GetExitCodeProcess(process.hProcess, &code);
    else
        TerminateProcess(process.hProcess, 1);
    CloseHandle(process.hProcess);
    CloseHandle(process.hThread);
    if (code != 0 && errors && cap)
        snprintf(errors, cap, "%s", text[0] ? text : "the database client reported an error");
    return code == 0;
}
