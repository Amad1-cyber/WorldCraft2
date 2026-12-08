/* Sign-in. WorldCraft2 asks which game server world to work on, and for a user name and password, before it
   opens. There are two kinds of user. An admin does everything, including updating the game and its server
   database. A side editor edits, saves and exports, but cannot change the game: an admin applies the work (File,
   Merge another saved world). The name shows in the title bar and in every backup of an update.

   Each copy of WorldCraft2 has its own users in editor\account.ini: the first start creates the admin, and an
   admin adds side editors (with a short PIN). Only salted, deliberately slow hashes are kept there (PBKDF2 with
   SHA-256), never a password. "Keep this computer activated" leaves editor\activation.dat, a keyed hash tied to
   the user, this computer and the Windows user, so only the world is asked until the computer is deactivated
   (File, Deactivate this computer). This is a lock on the editor's door, not a defence against someone who can
   already change files on the disk. */
#include "app.h"
#include <bcrypt.h>

enum { ROUNDS = 200000, MOST_TRIES = 5, ADMIN_PASSWORD = 8, EDITOR_PIN = 4, MOST_USERS = 8 };

typedef struct {
    char user[32];
    int role;
    BYTE salt[16], hash[32];
    ULONG rounds;
} Account;

/* ---------- hashing ---------- */

static void lower(char *s)
{
    for (; *s; ++s)
        *s = (char)tolower((unsigned char)*s);
}

/* the user name (in lower case) and the password, hashed together */
static BOOL slow_hash(const char *user, const char *password, const BYTE salt[16], ULONG rounds, BYTE out[32])
{
    char name[32], text[200];
    snprintf(name, sizeof(name), "%s", user);
    lower(name);
    int n = snprintf(text, sizeof(text), "%s:%s", name, password);
    BCRYPT_ALG_HANDLE alg = NULL;
    if (n <= 0 || n >= (int)sizeof(text) || BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, BCRYPT_ALG_HANDLE_HMAC_FLAG) != 0)
        return FALSE;
    NTSTATUS status = BCryptDeriveKeyPBKDF2(alg, (PUCHAR)text, (ULONG)n, (PUCHAR)salt, 16, rounds, out, 32, 0);
    BCryptCloseAlgorithmProvider(alg, 0);
    SecureZeroMemory(text, sizeof(text));
    return status == 0;
}

static BOOL same(const BYTE *a, const BYTE *b, int n)
{
    BYTE diff = 0;
    for (int i = 0; i < n; ++i)
        diff |= (BYTE)(a[i] ^ b[i]);
    return diff == 0;
}

/* ---------- this copy's users ---------- */

static void account_path(wchar_t *out)
{
    swprintf_s(out, ED_PATH, L"%ls\\editor\\account.ini", ed.root);
}

static BOOL from_hex(const wchar_t *text, BYTE *out, int n)
{
    if ((int)wcslen(text) != n * 2)
        return FALSE;
    for (int i = 0; i < n; ++i) {
        unsigned v;
        if (swscanf_s(text + i * 2, L"%2x", &v) != 1)
            return FALSE;
        out[i] = (BYTE)v;
    }
    return TRUE;
}

static int accounts_load(Account *out)
{
    wchar_t path[ED_PATH], names[1024];
    account_path(path);
    DWORD got = GetPrivateProfileSectionNamesW(names, 1024, path);
    int n = 0;
    for (const wchar_t *s = names; got && *s && n < MOST_USERS; s += wcslen(s) + 1) {
        if (_wcsnicmp(s, L"user:", 5))
            continue;
        Account *a = &out[n];
        memset(a, 0, sizeof(*a));
        wchar_t salt[40], hash[72], role[16];
        GetPrivateProfileStringW(s, L"salt", L"", salt, 40, path);
        GetPrivateProfileStringW(s, L"hash", L"", hash, 72, path);
        GetPrivateProfileStringW(s, L"role", L"editor", role, 16, path);
        a->rounds = GetPrivateProfileIntW(s, L"rounds", ROUNDS, path);
        a->role = _wcsicmp(role, L"admin") ? ROLE_EDITOR : ROLE_ADMIN;
        if (a->rounds >= 1000 && from_hex(salt, a->salt, 16) && from_hex(hash, a->hash, 32) &&
            WideCharToMultiByte(CP_UTF8, 0, s + 5, -1, a->user, sizeof(a->user), NULL, NULL) > 1)
            ++n;
    }
    return n;
}

static int account_find(const Account *list, int n, const char *user)
{
    for (int i = 0; i < n; ++i)
        if (!_stricmp(list[i].user, user))
            return i;
    return -1;
}

static BOOL account_save(const Account *a)
{
    wchar_t dir[ED_PATH], path[ED_PATH], section[48], text[80];
    swprintf_s(dir, ED_PATH, L"%ls\\editor", ed.root);
    CreateDirectoryW(dir, NULL);
    account_path(path);
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
        FILE *f = _wfopen(path, L"wb");
        if (!f)
            return FALSE;
        fputs("; WorldCraft2's users for this copy: hashes only. Delete this file to start again.\r\n", f);
        fclose(f);
    }
    wchar_t name[32];
    MultiByteToWideChar(CP_UTF8, 0, a->user, -1, name, 32);
    swprintf_s(section, 48, L"user:%ls", name);
    BOOL ok = WritePrivateProfileStringW(section, L"role", a->role == ROLE_ADMIN ? L"admin" : L"editor", path);
    for (int i = 0; i < 16; ++i)
        swprintf_s(text + i * 2, 80 - i * 2, L"%02x", a->salt[i]);
    ok = ok && WritePrivateProfileStringW(section, L"salt", text, path);
    for (int i = 0; i < 32; ++i)
        swprintf_s(text + i * 2, 80 - i * 2, L"%02x", a->hash[i]);
    ok = ok && WritePrivateProfileStringW(section, L"hash", text, path);
    swprintf_s(text, 80, L"%lu", a->rounds);
    return ok && WritePrivateProfileStringW(section, L"rounds", text, path);
}

static BOOL account_matches(const Account *a, const wchar_t *password)
{
    char p[96];
    if (!WideCharToMultiByte(CP_UTF8, 0, password, -1, p, sizeof(p), NULL, NULL))
        return FALSE;
    BYTE got[32];
    BOOL ok = slow_hash(a->user, p, a->salt, a->rounds, got) && same(got, a->hash, 32);
    SecureZeroMemory(p, sizeof(p));
    SecureZeroMemory(got, sizeof(got));
    return ok;
}

/* A new user from the window. Returns what is wrong with it, or NULL. */
static const wchar_t *account_create(Account *a, int role, const wchar_t *user, const wchar_t *password, const wchar_t *again)
{
    char u[64], p[96];
    if (!*user || wcslen(user) > 31 || wcspbrk(user, L":[]=\r\n"))
        return L"Choose a user name of up to 31 characters, without : [ ] or =.";
    if (role == ROLE_ADMIN && wcslen(password) < ADMIN_PASSWORD)
        return L"Choose a password of at least 8 characters.";
    if (role == ROLE_EDITOR && wcslen(password) < EDITOR_PIN)
        return L"Choose a PIN of at least 4 characters.";
    if (wcscmp(password, again))
        return role == ROLE_ADMIN ? L"The two passwords are not the same." : L"The two PINs are not the same.";
    memset(a, 0, sizeof(*a));
    a->rounds = ROUNDS;
    a->role = role;
    if (WideCharToMultiByte(CP_UTF8, 0, user, -1, u, sizeof(u), NULL, NULL) <= 0 || strlen(u) > 31 ||
        !WideCharToMultiByte(CP_UTF8, 0, password, -1, p, sizeof(p), NULL, NULL))
        return L"That user name or password cannot be used.";
    Account list[MOST_USERS];
    int n = accounts_load(list);
    if (account_find(list, n, u) >= 0 || n >= MOST_USERS) {
        SecureZeroMemory(p, sizeof(p));
        return n >= MOST_USERS ? L"There is no room for more users." : L"There is a user of that name already.";
    }
    snprintf(a->user, sizeof(a->user), "%s", u);
    BOOL ok = BCryptGenRandom(NULL, a->salt, 16, BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0 && slow_hash(u, p, a->salt, a->rounds, a->hash) &&
              account_save(a);
    SecureZeroMemory(p, sizeof(p));
    return ok ? NULL : L"The user could not be saved (is the folder read-only?).";
}

/* ---------- the activation file ---------- */

static BOOL token_for_this_computer(const Account *a, BYTE out[32])
{
    wchar_t computer[MAX_COMPUTERNAME_LENGTH + 1] = L"", person[128] = L"";
    DWORD n = MAX_COMPUTERNAME_LENGTH + 1, m = 128;
    GetComputerNameW(computer, &n);
    GetUserNameW(person, &m);
    char text[400];
    snprintf(text, sizeof(text), "worldcraft2|%ls|%ls", computer, person);
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    BOOL ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, BCRYPT_ALG_HANDLE_HMAC_FLAG) == 0 &&
              BCryptCreateHash(alg, &hash, NULL, 0, (PUCHAR)a->hash, sizeof(a->hash), 0) == 0 &&
              BCryptHashData(hash, (PUCHAR)text, (ULONG)strlen(text), 0) == 0 && BCryptFinishHash(hash, out, 32, 0) == 0;
    if (hash)
        BCryptDestroyHash(hash);
    if (alg)
        BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

static void activation_path(wchar_t *out)
{
    swprintf_s(out, ED_PATH, L"%ls\\editor\\activation.dat", ed.root);
}

/* Which user this computer is activated for, or -1. */
static int activated_here(const Account *list, int n)
{
    wchar_t path[ED_PATH];
    activation_path(path);
    FILE *f = _wfopen(path, L"rb");
    if (!f)
        return -1;
    BYTE kept[32] = {0}, now[32];
    size_t got = fread(kept, 1, 32, f);
    fclose(f);
    for (int i = 0; got == 32 && i < n; ++i)
        if (token_for_this_computer(&list[i], now) && same(kept, now, 32))
            return i;
    return -1;
}

static void remember_activation(const Account *a)
{
    BYTE token[32];
    wchar_t path[ED_PATH];
    activation_path(path);
    if (!token_for_this_computer(a, token))
        return;
    FILE *f = _wfopen(path, L"wb");
    if (f) {
        fwrite(token, 1, 32, f);
        fclose(f);
    }
}

void login_deactivate(void)
{
    wchar_t path[ED_PATH];
    activation_path(path);
    DeleteFileW(path);
}

/* ---------- the window ---------- */

enum { MODE_SIGNIN, MODE_ACTIVATED, MODE_CREATE, MODE_ADD };
enum { ID_WORLD = 100, ID_USER, ID_PASS, ID_AGAIN, ID_KEEP, ID_ERROR, ID_OTHER, ID_ACTIVATE = IDOK };

typedef struct {
    HWND world, user, pass, again, keep, error;
    HFONT font, big;
    BOOL done, ok, other;
    int mode, tries;
    Account accounts[MOST_USERS];
    int naccounts, who;
    Account who_new;
    World worlds[MOST_WORLDS];
    int nworlds;
} Login;

static void world_text(const World *w, char *out, size_t cap)
{
    snprintf(out, cap, "%s%s%s%s", w->label, w->live || !w->update ? "  -  " : "", w->live ? "live" : "",
             !w->update ? (w->live ? ", read-only" : "read-only") : "");
}

/* The sign-in is right: take the chosen world and remember who is in. */
static BOOL accept(HWND h, Login *st, const Account *who)
{
    int pick = st->nworlds ? (int)SendMessageW(st->world, CB_GETCURSEL, 0, 0) : -1;
    if (pick < 0 && st->nworlds)
        pick = 0;
    if (pick >= 0) {
        const World *w = &st->worlds[pick];
        if (w->live) {
            wchar_t text[700], label[96];
            MultiByteToWideChar(CP_UTF8, 0, w->label, -1, label, 96);
            swprintf_s(text, 700,
                       L"%ls is a world other people play on.\n\nWorldCraft2 will open it %ls. Nothing is written to its database unless "
                       L"update=1 is set for it in editor\\worlds.ini, and even then it asks twice.\n\nOpen this world?",
                       label, w->update && who->role == ROLE_ADMIN ? L"for editing" : L"to look at and plan changes (read-only)");
            if (MessageBoxW(h, text, L"WorldCraft2: a live world", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
                return FALSE;
        }
        world_apply(w->key);
        world_remember(w->key);
    }
    snprintf(ed.user, sizeof(ed.user), "%s", who->user);
    ed.role = who->role;
    return TRUE;
}

static void attempt(HWND h, Login *st)
{
    wchar_t user[64], pass[96], again[96] = L"";
    GetWindowTextW(st->user, user, 64);
    GetWindowTextW(st->pass, pass, 96);
    if (st->again)
        GetWindowTextW(st->again, again, 96);
    const Account *who = NULL;
    if (st->mode == MODE_ACTIVATED) {
        who = &st->accounts[st->who];
    } else if (st->mode == MODE_CREATE || st->mode == MODE_ADD) {
        const wchar_t *wrong = account_create(&st->who_new, st->mode == MODE_ADD ? ROLE_EDITOR : ROLE_ADMIN, user, pass, again);
        if (wrong)
            SetWindowTextW(st->error, wrong);
        else
            who = &st->who_new;
    } else {
        char u[64] = "";
        WideCharToMultiByte(CP_UTF8, 0, user, -1, u, sizeof(u), NULL, NULL);
        int i = account_find(st->accounts, st->naccounts, u);
        if (i >= 0 && account_matches(&st->accounts[i], pass)) {
            who = &st->accounts[i];
        } else {
            ++st->tries;
            SetWindowTextW(st->pass, L"");
            SetWindowTextW(st->error, st->tries >= MOST_TRIES ? L"Too many tries. WorldCraft2 will close." : L"The user name or password is not right.");
            SetFocus(st->pass);
            Sleep(700);
            if (st->tries >= MOST_TRIES)
                st->done = TRUE;
        }
    }
    SecureZeroMemory(pass, sizeof(pass));
    SecureZeroMemory(again, sizeof(again));
    if (!who)
        return;
    if (st->mode == MODE_ADD) {
        st->ok = st->done = TRUE;
        return;
    }
    if (st->mode == MODE_CREATE) {
        /* a new admin stays even if the world warning is answered No: sign in with it next time */
        st->accounts[0] = st->who_new;
        st->naccounts = 1;
        st->who = 0;
        who = &st->accounts[0];
        st->mode = MODE_SIGNIN;
    }
    if (accept(h, st, who)) {
        st->ok = st->done = TRUE;
        if (st->keep && SendMessageW(st->keep, BM_GETCHECK, 0, 0) == BST_CHECKED)
            remember_activation(who);
    }
}

static LRESULT CALLBACK login_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    Login *st = (Login *)GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (msg) {
    case WM_NCCREATE:
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW *)lp)->lpCreateParams);
        break;
    case WM_CTLCOLORSTATIC:
        if (st && (HWND)lp == st->error) {
            SetTextColor((HDC)wp, RGB(190, 40, 40));
            SetBkMode((HDC)wp, TRANSPARENT);
            return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
        }
        break;
    case WM_COMMAND:
        if (!st)
            break;
        if (LOWORD(wp) == IDCANCEL)
            st->done = TRUE;
        else if (LOWORD(wp) == ID_OTHER)
            st->other = st->done = TRUE;
        else if (LOWORD(wp) == ID_ACTIVATE)
            attempt(h, st);
        return 0;
    case WM_CLOSE:
        if (st)
            st->done = TRUE;
        return 0;
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static HWND control(HWND parent, const wchar_t *kind, const wchar_t *text, DWORD style, int x, int y, int w, int h, int id, HFONT font, int s)
{
    HWND c = CreateWindowExW(kind[0] == L'E' ? WS_EX_CLIENTEDGE : 0, kind, text, WS_CHILD | WS_VISIBLE | style, x * s / 100, y * s / 100, w * s / 100,
                             h * s / 100, parent, (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
    return c;
}

/* The window in one of its four forms. TRUE when it was completed; owner is the editor's window or NULL. */
static BOOL login_dialog(Login *st, HWND owner)
{
    HINSTANCE instance = GetModuleHandleW(NULL);
    WNDCLASSEXW wc = {sizeof(wc), 0, login_proc, 0, 0, instance, LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION), LoadCursorW(NULL, (LPCWSTR)IDC_ARROW),
                      (HBRUSH)(COLOR_BTNFACE + 1), NULL, L"WorldCraft2Login", NULL};
    RegisterClassExW(&wc);
    UINT dpi = GetDpiForSystem();
    int s = (int)(dpi * 100 / 96); /* percent */
    NONCLIENTMETRICSW ncm = {sizeof(ncm)};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi);
    st->done = st->ok = st->other = FALSE;
    st->again = st->keep = st->world = NULL;
    st->nworlds = st->mode == MODE_ADD ? 0 : worlds_list(st->worlds, MOST_WORLDS);
    st->font = CreateFontIndirectW(&ncm.lfMessageFont);
    LOGFONTW large = ncm.lfMessageFont;
    large.lfHeight = large.lfHeight * 14 / 10;
    large.lfWeight = FW_SEMIBOLD;
    st->big = CreateFontIndirectW(&large);
    BOOL create = st->mode == MODE_CREATE, add = st->mode == MODE_ADD, activated = st->mode == MODE_ACTIVATED;
    int world_h = add ? 0 : 52, extra = create || add ? 52 : 0;
    int cw = 400 * s / 100, ch = (240 + world_h + extra) * s / 100;
    RECT rc = {0, 0, cw, ch};
    AdjustWindowRectExForDpi(&rc, WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_DLGMODALFRAME, dpi);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    int x = (GetSystemMetricsForDpi(SM_CXSCREEN, dpi) - w) / 2, y = (GetSystemMetricsForDpi(SM_CYSCREEN, dpi) - h) / 3;
    HWND win = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_TOPMOST, wc.lpszClassName, add ? L"WorldCraft2 - add a side editor" : L"WorldCraft2 - sign in",
                               WS_CAPTION | WS_SYSMENU | WS_POPUP, x, y, w, h, owner, NULL, instance, st);
    if (!win)
        return FALSE;
    wchar_t name[32] = L"";
    if (activated)
        MultiByteToWideChar(CP_UTF8, 0, st->accounts[st->who].user, -1, name, 32);
    control(win, L"STATIC", add ? L"Add a side editor" : create ? L"Create your WorldCraft2 sign-in" : activated ? L"WorldCraft2 is activated" : L"Sign in to WorldCraft2",
            SS_LEFT, 20, 12, 360, 28, 0, st->big, s);
    if (!add) {
        control(win, L"STATIC", L"Game server world", SS_LEFT, 20, 52, 220, 16, 0, st->font, s);
        st->world = control(win, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 20, 70, 360, 160, ID_WORLD, st->font, s);
        char last[16];
        world_last_key(last, sizeof(last));
        int pick = 0;
        for (int i = 0; i < st->nworlds; ++i) {
            char text[200];
            wchar_t wide[200];
            world_text(&st->worlds[i], text, sizeof(text));
            MultiByteToWideChar(CP_UTF8, 0, text, -1, wide, 200);
            SendMessageW(st->world, CB_ADDSTRING, 0, (LPARAM)wide);
            if (!_stricmp(st->worlds[i].key, last))
                pick = i;
        }
        SendMessageW(st->world, CB_SETCURSEL, (WPARAM)pick, 0);
    }
    int top = 52 + world_h;
    control(win, L"STATIC", L"User name", SS_LEFT, 20, top, 200, 16, 0, st->font, s);
    st->user = control(win, L"EDIT", activated ? name : create ? L"Admin" : L"", ES_AUTOHSCROLL | WS_TABSTOP, 20, top + 18, 360, 24, ID_USER, st->font, s);
    control(win, L"STATIC", create ? L"Password (at least 8 characters)" : add ? L"PIN (at least 4 characters)" : L"Password or PIN", SS_LEFT, 20, top + 50, 300, 16,
            0, st->font, s);
    st->pass = control(win, L"EDIT", activated ? L"********" : L"", ES_AUTOHSCROLL | ES_PASSWORD | WS_TABSTOP, 20, top + 68, 360, 24, ID_PASS, st->font, s);
    if (create || add) {
        control(win, L"STATIC", add ? L"The PIN again" : L"The password again", SS_LEFT, 20, top + 100, 300, 16, 0, st->font, s);
        st->again = control(win, L"EDIT", L"", ES_AUTOHSCROLL | ES_PASSWORD | WS_TABSTOP, 20, top + 118, 360, 24, ID_AGAIN, st->font, s);
    }
    int below = top + 100 + extra;
    if (activated) {
        EnableWindow(st->user, FALSE);
        EnableWindow(st->pass, FALSE);
        control(win, L"STATIC", L"Activated on this computer: no password is asked here. File, Deactivate this computer, asks again.", SS_LEFT, 20, below, 360, 34,
                0, st->font, s);
        control(win, L"BUTTON", L"Other user...", BS_PUSHBUTTON | WS_TABSTOP, 20, below + 46, 100, 28, ID_OTHER, st->font, s);
    } else if (!add) {
        st->keep = control(win, L"BUTTON", L"Keep this computer activated", BS_AUTOCHECKBOX | WS_TABSTOP, 20, below, 360, 20, ID_KEEP, st->font, s);
        SendMessageW(st->keep, BM_SETCHECK, BST_CHECKED, 0);
    }
    st->error = control(win, L"STATIC", L"", SS_LEFT, 20, below + 34, 200, 40, ID_ERROR, st->font, s);
    control(win, L"BUTTON", create || add ? L"Create" : activated ? L"Open" : L"Sign in", BS_DEFPUSHBUTTON | WS_TABSTOP, 236, below + 46, 76, 28, ID_ACTIVATE,
            st->font, s);
    control(win, L"BUTTON", L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, 318, below + 46, 62, 28, IDCANCEL, st->font, s);
    if (owner)
        EnableWindow(owner, FALSE);
    ShowWindow(win, SW_SHOW);
    SetForegroundWindow(win);
    SetFocus(activated ? st->world : create ? st->pass : st->user);
    MSG msg;
    while (!st->done && GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(win, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (owner)
        EnableWindow(owner, TRUE);
    DestroyWindow(win);
    DeleteObject(st->font);
    DeleteObject(st->big);
    return st->ok;
}

/* TRUE when the editor may open, with the world chosen and who is in recorded. */
BOOL login_ok(void)
{
    static Login st;
    memset(&st, 0, sizeof(st));
    st.naccounts = accounts_load(st.accounts);
    st.who = activated_here(st.accounts, st.naccounts);
    st.mode = !st.naccounts ? MODE_CREATE : st.who >= 0 ? MODE_ACTIVATED : MODE_SIGNIN;
    BOOL ok = login_dialog(&st, NULL);
    if (!ok && st.other) {
        st.mode = MODE_SIGNIN;
        ok = login_dialog(&st, NULL);
    }
    return ok;
}

/* An admin adds a side editor. TRUE when one was added. */
BOOL login_add_editor(HWND owner)
{
    static Login st;
    memset(&st, 0, sizeof(st));
    st.mode = MODE_ADD;
    BOOL ok = login_dialog(&st, owner);
    if (ok)
        con_print("side editor '%s' added: they sign in with their PIN", st.who_new.user);
    return ok;
}
