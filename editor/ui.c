/* The window: an OpenGL surface with a native menu bar, and an immediate-mode interface drawn on
   it. This file holds the window, the input, the text and the basic widgets, and the frame loop. */
#include "app.h"
#include <GL/gl.h>
#include <commdlg.h>
#include <stdarg.h>
#include <time.h>

#ifndef WGL_SWAP_INTERVAL
typedef BOOL (WINAPI *SwapIntervalFn)(int);
#endif

int win_w = 1600, win_h = 900;
float ui_scale = 1.0f;
UiMouse mouse;
int ui_mods;
BOOL wheel_used;
Pane panes[4];
int active_pane;
BOOL project_dirty;
wchar_t project_path[ED_PATH];
int asset_drag;
uint32_t asset_drag_id;
BOOL asset_drag_weenie;
Camera bookmark[10];
BOOL bookmark_set[10];

static HWND hwnd;
static HDC hdc;
static HGLRC hrc;
static BOOL running = TRUE, shot_mode, smoke_mode, smoke_input, window_active = TRUE;
static int smoke_failures, smoke_nobj, smoke_undo, smoke_gx, smoke_gy;
static float smoke_z;
static wchar_t shot_path[ED_PATH];
static char shot_script[1024];
static int shot_frames = 10;
static HMENU menu_bar;
static BOOL keys_down[256];
static DWORD last_tick;
static float fps_smooth = 60.0f;
static char toast_text[160];
static DWORD toast_until;
static char status_text[200];
static char shot_request[ED_PATH];
static DWORD autosave_at;

/* ---------- text ---------- */

typedef struct { float u0, v0, u1, v1; int w; } Glyph;
static Glyph glyph[256];
static unsigned font_texture;
static int font_h;

static void font_build(void)
{
    int px = S(15);
    HFONT font = CreateFontW(-px, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                             ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HDC dc = CreateCompatibleDC(NULL);
    SelectObject(dc, font);
    TEXTMETRICW tm;
    GetTextMetricsW(dc, &tm);
    font_h = tm.tmHeight + 2;
    const int atlas = 512;
    BITMAPINFO bi = {{sizeof(BITMAPINFOHEADER), atlas, -atlas, 1, 32, BI_RGB}};
    unsigned *bits = NULL;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    SelectObject(dc, bmp);
    memset(bits, 0, (size_t)atlas * atlas * 4);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, 0xffffff);
    int x = 1, y = 1;
    for (int c = 32; c < 256; ++c) {
        if (c >= 127 && c < 160)
            continue;
        wchar_t ch = (wchar_t)c;
        SIZE size;
        GetTextExtentPoint32W(dc, &ch, 1, &size);
        if (x + size.cx + 2 > atlas) {
            x = 1;
            y += font_h + 1;
        }
        TextOutW(dc, x, y, &ch, 1);
        glyph[c] = (Glyph){(float)x / atlas, (float)y / atlas, (float)(x + size.cx) / atlas, (float)(y + font_h) / atlas, size.cx};
        x += size.cx + 2;
    }
    GdiFlush();
    unsigned char *alpha = malloc((size_t)atlas * atlas);
    for (int i = 0; i < atlas * atlas; ++i)
        alpha[i] = (unsigned char)((bits[i] >> 8) & 255);
    glGenTextures(1, &font_texture);
    glBindTexture(GL_TEXTURE_2D, font_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA, atlas, atlas, 0, GL_ALPHA, GL_UNSIGNED_BYTE, alpha);
    free(alpha);
    DeleteObject(bmp);
    DeleteDC(dc);
    DeleteObject(font);
}

static void set_color(uint32_t c)
{
    glColor4ub((c >> 16) & 255, (c >> 8) & 255, c & 255, c >> 24);
}

int ui_text_w(const char *text)
{
    int w = 0;
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p)
        w += glyph[*p].w;
    return w;
}

void ui_text_at(int x, int y, uint32_t color, const char *text)
{
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, font_texture);
    set_color(color);
    glBegin(GL_QUADS);
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        const Glyph *gl = &glyph[*p];
        if (*p > 32 && gl->w) {
            glTexCoord2f(gl->u0, gl->v0); glVertex2f((float)x, (float)y);
            glTexCoord2f(gl->u1, gl->v0); glVertex2f((float)(x + gl->w), (float)y);
            glTexCoord2f(gl->u1, gl->v1); glVertex2f((float)(x + gl->w), (float)(y + font_h));
            glTexCoord2f(gl->u0, gl->v1); glVertex2f((float)x, (float)(y + font_h));
        }
        x += gl->w;
    }
    glEnd();
    glDisable(GL_TEXTURE_2D);
}

void ui_text_clipped(int x, int y, int max_w, uint32_t color, const char *text)
{
    char buf[256];
    snprintf(buf, sizeof(buf), "%s", text);
    if (ui_text_w(buf) > max_w) {
        int n = (int)strlen(buf);
        while (n > 1 && ui_text_w(buf) + ui_text_w("...") > max_w)
            buf[--n] = 0;
        strcat_s(buf, sizeof(buf), "...");
    }
    ui_text_at(x, y, color, buf);
}

void ui_fill(int x, int y, int w, int h, uint32_t color)
{
    set_color(color);
    glBegin(GL_QUADS);
    glVertex2f((float)x, (float)y);
    glVertex2f((float)(x + w), (float)y);
    glVertex2f((float)(x + w), (float)(y + h));
    glVertex2f((float)x, (float)(y + h));
    glEnd();
}

void ui_frame(int x, int y, int w, int h, uint32_t color)
{
    set_color(color);
    glBegin(GL_LINE_LOOP);
    glVertex2f(x + 0.5f, y + 0.5f);
    glVertex2f(x + w - 0.5f, y + 0.5f);
    glVertex2f(x + w - 0.5f, y + h - 0.5f);
    glVertex2f(x + 0.5f, y + h - 0.5f);
    glEnd();
}

/* A picture (an OpenGL texture) drawn in a rectangle. */
void ui_image(int x, int y, int w, int h, unsigned gl_texture)
{
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, gl_texture);
    glColor4f(1, 1, 1, 1);
    glBegin(GL_QUADS);
    glTexCoord2f(0, 0); glVertex2f((float)x, (float)y);
    glTexCoord2f(1, 0); glVertex2f((float)(x + w), (float)y);
    glTexCoord2f(1, 1); glVertex2f((float)(x + w), (float)(y + h));
    glTexCoord2f(0, 1); glVertex2f((float)x, (float)(y + h));
    glEnd();
    glDisable(GL_TEXTURE_2D);
}

void ui_line(float x0, float y0, float x1, float y1, uint32_t color)
{
    set_color(color);
    glBegin(GL_LINES);
    glVertex2f(x0, y0);
    glVertex2f(x1, y1);
    glEnd();
}

static BOOL clip_active(void);
static void clip_reapply(void);

void ui_mode_2d(void)
{
    glViewport(0, 0, win_w, win_h);
    glDisable(GL_SCISSOR_TEST);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, win_w, win_h, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_LIGHTING);
    glDisable(GL_FOG);
    glDisable(GL_CULL_FACE);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glLineWidth(1.0f);
    if (clip_active())
        clip_reapply();
}

/* ---------- clipping, layout ---------- */

static Rect clip_stack[8];
static int nclip;
static Rect clip_now = {0, 0, 100000, 100000};

static void clip_apply(void)
{
    Rect r = clip_now;
    glEnable(GL_SCISSOR_TEST);
    glScissor(r.x < 0 ? 0 : r.x, win_h - (r.y + r.h), r.w < 0 ? 0 : r.w, r.h < 0 ? 0 : r.h);
}

static BOOL clip_active(void) { return clip_now.w < 100000; }
static void clip_reapply(void) { clip_apply(); }

void ui_clip_push(Rect r)
{
    if (nclip < 8)
        clip_stack[nclip++] = clip_now;
    int x0 = max(r.x, clip_now.x), y0 = max(r.y, clip_now.y);
    int x1 = min(r.x + r.w, clip_now.x + clip_now.w), y1 = min(r.y + r.h, clip_now.y + clip_now.h);
    clip_now = (Rect){x0, y0, max(x1 - x0, 0), max(y1 - y0, 0)};
    clip_apply();
}

void ui_clip_pop(void)
{
    if (nclip)
        clip_now = clip_stack[--nclip];
    if (nclip == 0 && clip_now.w >= 100000)
        glDisable(GL_SCISSOR_TEST);
    else
        clip_apply();
}

BOOL ui_inside(Rect r, int x, int y)
{
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

static BOOL modal_open;

BOOL ui_hover(Rect r)
{
    return !modal_open && ui_inside(r, mouse.x, mouse.y) && ui_inside(clip_now, mouse.x, mouse.y);
}

static struct { int x, y, w; } L;
static const int GAP = 3;

void lay_begin(int x, int y, int w)
{
    L.x = x;
    L.y = y;
    L.w = w;
}

Rect lay_row(int h)
{
    Rect r = {L.x, L.y, L.w, h};
    L.y += h + S(GAP);
    return r;
}

int lay_y(void) { return L.y; }
void lay_skip(int h) { L.y += h; }

Rect lay_cols(Rect r, int i, int n)
{
    int gap = S(4), w = (r.w - (n - 1) * gap) / n;
    return (Rect){r.x + i * (w + gap), r.y, i == n - 1 ? r.w - i * (w + gap) : w, r.h};
}

/* A paragraph, wrapped to the panel's width. */
void lay_text(const char *text, uint32_t color)
{
    int max_w = L.w - S(8);
    const char *p = text;
    while (*p) {
        char line[256];
        int n = 0, brk = -1;
        for (;;) {
            if (!p[n] || n >= 250 || p[n] == '\n') {
                brk = n;
                break;
            }
            line[n] = p[n];
            line[n + 1] = 0;
            if (p[n] == ' ')
                brk = n;
            if (ui_text_w(line) > max_w) {
                if (brk <= 0)
                    brk = n > 0 ? n : 1;
                break;
            }
            ++n;
        }
        snprintf(line, sizeof(line), "%.*s", brk, p);
        Rect r = lay_row(font_h + S(2));
        ui_text_at(r.x + S(4), r.y, color, line);
        p += brk;
        while (*p == ' ' || *p == '\n')
            ++p;
    }
}

void lay_header(const char *text)
{
    Rect r = lay_row(S(20));
    ui_fill(r.x, r.y + S(2), r.w, r.h - S(2), 0xff262d38);
    ui_text_at(r.x + S(6), r.y + S(3), UI_ACCENT, text);
}

/* ---------- widgets ---------- */

static unsigned active_id, focus_id;
int ui_nav_key;
static char edit_buf[64];
static int edit_len, edit_caret;
static char typed[64];
static int ntyped;
static int keyq[32];
static int nkeyq;
static unsigned tip_id;
static DWORD tip_since;

static unsigned id_of(const char *text)
{
    unsigned h = 2166136261u;
    for (const char *p = text; *p; ++p)
        h = (h ^ (unsigned char)*p) * 16777619u;
    return h ? h : 1;
}

BOOL ui_focus_active(void) { return focus_id != 0; }
void ui_focus_set(const char *id) { focus_id = id ? id_of(id) : 0; edit_caret = 1 << 20; }
void ui_focus_clear(void) { focus_id = 0; }
void ui_text_chars(char *out, int *n) { memcpy(out, typed, (size_t)ntyped); *n = ntyped; }

int ui_key_pop(void)
{
    if (!nkeyq)
        return 0;
    int k = keyq[0];
    memmove(keyq, keyq + 1, (size_t)(--nkeyq) * sizeof(int));
    return k;
}

void ui_tooltip(Rect r, const char *text)
{
    if (!ui_hover(r) || !text || !*text)
        return;
    unsigned id = id_of(text) ^ (unsigned)r.x ^ ((unsigned)r.y << 12);
    if (id != tip_id) {
        tip_id = id;
        tip_since = GetTickCount();
    }
    if (GetTickCount() - tip_since > 450 && !mouse.down[0]) {
        int w = ui_text_w(text) + S(12), x = min(mouse.x + S(14), win_w - w - 4), y = mouse.y + S(18);
        ui_clip_push((Rect){0, 0, win_w, win_h});
        ui_fill(x, y, w, font_h + S(6), 0xf0101319);
        ui_frame(x, y, w, font_h + S(6), UI_LINE);
        ui_text_at(x + S(6), y + S(3), UI_TEXT, text);
        ui_clip_pop();
    }
}

BOOL ui_button(Rect r, const char *label, BOOL on)
{
    BOOL hov = ui_hover(r), clicked = hov && mouse.pressed[0];
    uint32_t bg = on ? UI_ACCENT_DARK : hov ? UI_HOT : UI_RAISED;
    ui_fill(r.x, r.y, r.w, r.h, bg);
    ui_frame(r.x, r.y, r.w, r.h, on ? UI_ACCENT : UI_LINE);
    int tw = ui_text_w(label);
    ui_text_clipped(r.x + max((r.w - tw) / 2, S(3)), r.y + (r.h - font_h) / 2, r.w - S(4), on ? 0xfffff0c0 : UI_TEXT, label);
    if (clicked)
        mouse.pressed[0] = FALSE;
    return clicked;
}

BOOL ui_check(Rect r, const char *label, BOOL *v)
{
    BOOL hov = ui_hover(r), clicked = hov && mouse.pressed[0];
    int b = min(r.h - S(6), S(14));
    ui_fill(r.x + S(2), r.y + (r.h - b) / 2, b, b, hov ? UI_HOT : UI_RAISED);
    ui_frame(r.x + S(2), r.y + (r.h - b) / 2, b, b, *v ? UI_ACCENT : UI_LINE);
    if (*v)
        ui_fill(r.x + S(5), r.y + (r.h - b) / 2 + S(3), b - S(6), b - S(6), UI_ACCENT);
    ui_text_clipped(r.x + b + S(8), r.y + (r.h - font_h) / 2, r.w - b - S(10), UI_TEXT, label);
    if (clicked) {
        *v = !*v;
        mouse.pressed[0] = FALSE;
    }
    return clicked;
}

BOOL ui_cycle(Rect r, const char *label, int *v, const char *const *names, int n)
{
    BOOL hov = ui_hover(r), changed = FALSE;
    ui_fill(r.x, r.y, r.w, r.h, hov ? UI_HOT : UI_RAISED);
    ui_frame(r.x, r.y, r.w, r.h, UI_LINE);
    char text[160];
    snprintf(text, sizeof(text), "%s%s%s", label, *label ? ": " : "", *v >= 0 && *v < n ? names[*v] : "-");
    ui_text_clipped(r.x + S(6), r.y + (r.h - font_h) / 2, r.w - S(20), UI_TEXT, text);
    ui_text_at(r.x + r.w - S(14), r.y + (r.h - font_h) / 2, UI_DIM, "\xbb");
    if (hov && mouse.pressed[0]) {
        *v = (*v + 1) % n;
        changed = TRUE;
        mouse.pressed[0] = FALSE;
    } else if (hov && mouse.pressed[1]) {
        *v = (*v + n - 1) % n;
        changed = TRUE;
        mouse.pressed[1] = FALSE;
    } else if (hov && mouse.wheel && !wheel_used) {
        *v = (*v + n + (mouse.wheel > 0 ? -1 : 1)) % n;
        changed = TRUE;
        wheel_used = TRUE;
    }
    return changed;
}

BOOL ui_slider(Rect r, const char *label, float *v, float lo, float hi, const char *fmt)
{
    unsigned id = id_of(label) ^ (unsigned)r.y * 31u;
    BOOL hov = ui_hover(r), changed = FALSE;
    if (hov && mouse.pressed[0]) {
        active_id = id;
        mouse.pressed[0] = FALSE;
    }
    if (active_id == id) {
        if (mouse.down[0]) {
            float t = clampf((float)(mouse.x - r.x) / (float)r.w, 0, 1);
            float nv = lo + (hi - lo) * t;
            if (nv != *v) {
                *v = nv;
                changed = TRUE;
            }
        } else {
            active_id = 0;
        }
    }
    if (hov && mouse.wheel && !wheel_used) {
        *v = clampf(*v + (hi - lo) * 0.02f * (mouse.wheel > 0 ? 1 : -1), lo, hi);
        changed = TRUE;
        wheel_used = TRUE;
    }
    float t = clampf((*v - lo) / (hi - lo), 0, 1);
    ui_fill(r.x, r.y, r.w, r.h, UI_RAISED);
    ui_fill(r.x, r.y, (int)(r.w * t), r.h, hov || active_id == id ? 0xff5a4a22 : 0xff433919);
    ui_frame(r.x, r.y, r.w, r.h, UI_LINE);
    char val[48], text[160];
    snprintf(val, sizeof(val), fmt, *v);
    snprintf(text, sizeof(text), "%s", label);
    ui_text_clipped(r.x + S(6), r.y + (r.h - font_h) / 2, r.w - ui_text_w(val) - S(16), UI_TEXT, text);
    ui_text_at(r.x + r.w - ui_text_w(val) - S(6), r.y + (r.h - font_h) / 2, UI_ACCENT, val);
    return changed;
}

BOOL ui_text_field(Rect r, const char *idtext, char *buf, int cap)
{
    unsigned id = id_of(idtext);
    BOOL hov = ui_hover(r), entered = FALSE;
    if (hov && mouse.pressed[0]) {
        focus_id = id;
        edit_caret = (int)strlen(buf);
        mouse.pressed[0] = FALSE;
    } else if (mouse.pressed[0] && focus_id == id && !hov) {
        focus_id = 0;
    }
    BOOL focused = focus_id == id;
    ui_fill(r.x, r.y, r.w, r.h, focused ? 0xff10141a : UI_RAISED);
    ui_frame(r.x, r.y, r.w, r.h, focused ? UI_ACCENT : UI_LINE);
    int len = (int)strlen(buf);
    if (focused) {
        if (edit_caret > len)
            edit_caret = len;
        for (int i = 0; i < ntyped; ++i) {
            char c = typed[i];
            if (c >= 32 && c < 127 && len + 1 < cap) {
                memmove(buf + edit_caret + 1, buf + edit_caret, (size_t)(len - edit_caret + 1));
                buf[edit_caret++] = c;
                ++len;
            }
        }
        int k;
        while ((k = ui_key_pop()) != 0) {
            if (k == VK_BACK && edit_caret > 0) {
                memmove(buf + edit_caret - 1, buf + edit_caret, (size_t)(len - edit_caret + 1));
                --edit_caret;
                --len;
            } else if (k == VK_DELETE && edit_caret < len) {
                memmove(buf + edit_caret, buf + edit_caret + 1, (size_t)(len - edit_caret));
                --len;
            } else if (k == VK_LEFT && edit_caret > 0) {
                --edit_caret;
            } else if (k == VK_RIGHT && edit_caret < len) {
                ++edit_caret;
            } else if (k == VK_HOME) {
                edit_caret = 0;
            } else if (k == VK_END) {
                edit_caret = len;
            } else if (k == VK_RETURN) {
                entered = TRUE;
            } else if (k == VK_ESCAPE) {
                focus_id = 0;
            } else if (k == VK_UP || k == VK_DOWN || k == VK_PRIOR || k == VK_NEXT) {
                ui_nav_key = k;
            }
        }
    }
    ui_clip_push(r);
    ui_text_at(r.x + S(6), r.y + (r.h - font_h) / 2, UI_TEXT, buf);
    if (focused && ((GetTickCount() / 450) & 1)) {
        char head[128];
        snprintf(head, sizeof(head), "%.*s", edit_caret, buf);
        int cx = r.x + S(6) + ui_text_w(head);
        ui_fill(cx, r.y + S(3), S(1) + 1, r.h - S(6), UI_ACCENT);
    }
    ui_clip_pop();
    return entered;
}

BOOL ui_number(Rect r, const char *label, float *v, float step, const char *fmt)
{
    unsigned id = id_of(label) ^ (unsigned)r.y * 17u;
    BOOL hov = ui_hover(r), changed = FALSE;
    BOOL editing = focus_id == id;
    if (hov && mouse.dbl && !editing) {
        focus_id = id;
        snprintf(edit_buf, sizeof(edit_buf), fmt, *v);
        edit_len = (int)strlen(edit_buf);
        edit_caret = edit_len;
        editing = TRUE;
        mouse.pressed[0] = FALSE;
    }
    if (!editing) {
        if (hov && mouse.pressed[0]) {
            active_id = id;
            mouse.pressed[0] = FALSE;
        }
        if (active_id == id) {
            if (mouse.down[0]) {
                if (mouse.dx) {
                    *v += mouse.dx * step * ((ui_mods & 1) ? 0.1f : (ui_mods & 2) ? 10.0f : 1.0f);
                    changed = TRUE;
                }
            } else {
                active_id = 0;
            }
        }
        if (hov && mouse.wheel && !wheel_used) {
            *v += step * 5.0f * (mouse.wheel > 0 ? 1 : -1);
            changed = TRUE;
            wheel_used = TRUE;
        }
    }
    ui_fill(r.x, r.y, r.w, r.h, editing ? 0xff10141a : hov || active_id == id ? UI_HOT : UI_RAISED);
    ui_frame(r.x, r.y, r.w, r.h, editing ? UI_ACCENT : UI_LINE);
    if (editing) {
        if (ui_text_field(r, label, edit_buf, sizeof(edit_buf))) {
            *v = (float)atof(edit_buf);
            changed = TRUE;
            focus_id = 0;
        } else if (focus_id != id) {
            /* clicked away: keep what was typed */
            *v = (float)atof(edit_buf);
            changed = TRUE;
        }
    } else {
        char val[48];
        snprintf(val, sizeof(val), fmt, *v);
        ui_text_clipped(r.x + S(6), r.y + (r.h - font_h) / 2, r.w - ui_text_w(val) - S(14), UI_DIM, label);
        ui_text_at(r.x + r.w - ui_text_w(val) - S(6), r.y + (r.h - font_h) / 2, UI_TEXT, val);
    }
    return changed;
}

void ui_label(Rect r, uint32_t color, const char *text)
{
    ui_text_clipped(r.x + S(4), r.y + (r.h - font_h) / 2, r.w - S(6), color, text);
}

int ui_list(Rect r, int count, int *scroll, int selected, int row_h, RowFn row, void *context)
{
    int visible = max(r.h / row_h, 1), clicked = -1;
    BOOL hov = ui_hover(r);
    int max_scroll = max(count - visible, 0);
    if (hov && mouse.wheel && !wheel_used) {
        *scroll -= mouse.wheel > 0 ? 3 : -3;
        wheel_used = TRUE;
    }
    *scroll = *scroll < 0 ? 0 : *scroll > max_scroll ? max_scroll : *scroll;
    ui_fill(r.x, r.y, r.w, r.h, 0xff12161c);
    ui_clip_push(r);
    int body = r.w - (count > visible ? S(8) : 0);
    for (int k = 0; k < visible + 1 && *scroll + k < count; ++k) {
        int i = *scroll + k;
        Rect rr = {r.x, r.y + k * row_h, body, row_h};
        BOOL h = hov && ui_inside(rr, mouse.x, mouse.y);
        if (h && mouse.pressed[0]) {
            clicked = i;
            mouse.pressed[0] = FALSE;
        }
        row(rr, i, h, i == selected, context);
    }
    if (count > visible) {
        int bar = max(r.h * visible / count, S(16)), at = (r.h - bar) * (*scroll) / max_scroll;
        ui_fill(r.x + r.w - S(6), r.y + at, S(5), bar, 0xff4a5568);
    }
    ui_clip_pop();
    ui_frame(r.x, r.y, r.w, r.h, UI_LINE);
    return clicked;
}

void scroll_begin(Rect area, int *scroll)
{
    ui_clip_push(area);
    lay_begin(area.x + S(6), area.y + S(4) - *scroll, area.w - S(12) - S(6));
}

void scroll_end(Rect area, int *scroll)
{
    int content = lay_y() - (area.y + S(4) - *scroll);
    int max_scroll = max(content - area.h + S(8), 0);
    if (ui_inside(area, mouse.x, mouse.y) && mouse.wheel && !wheel_used && !modal_open) {
        *scroll -= mouse.wheel > 0 ? S(54) : -S(54);
        wheel_used = TRUE;
    }
    *scroll = *scroll < 0 ? 0 : *scroll > max_scroll ? max_scroll : *scroll;
    if (max_scroll > 0) {
        int bar = max(area.h * area.h / (content + S(8)), S(20)), at = (area.h - bar) * (*scroll) / max_scroll;
        ui_fill(area.x + area.w - S(5), area.y + at, S(4), bar, 0xff4a5568);
    }
    ui_clip_pop();
}

/* ---------- messages, toasts, status ---------- */

static char con_buf[128][160];
int con_lines;

void con_print(const char *format, ...)
{
    char line[300];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    if (con_lines == 128) {
        memmove(con_buf[0], con_buf[1], sizeof(con_buf[0]) * 127);
        --con_lines;
    }
    snprintf(con_buf[con_lines++], sizeof(con_buf[0]), "%s", line);
    ed_log("%s", line);
}

void con_clear(void) { con_lines = 0; }
const char *con_line(int i) { return i >= 0 && i < con_lines ? con_buf[i] : ""; }

void status_set(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(status_text, sizeof(status_text), format, args);
    va_end(args);
}

void app_toast(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(toast_text, sizeof(toast_text), format, args);
    va_end(args);
    toast_until = GetTickCount() + 3500;
    con_print("%s", toast_text);
}

void app_quit(void) { PostMessageW(hwnd, WM_CLOSE, 0, 0); }
HWND app_window(void) { return hwnd; }
void app_request_redraw(void) {}

BOOL app_confirm(const wchar_t *text)
{
    return MessageBoxW(hwnd, text, L"WorldCraft2", MB_OKCANCEL | MB_ICONQUESTION) == IDOK;
}

/* For changes to the game itself: the safe button is the default. */
BOOL auto_yes;   /* --yes together with --root: answers the update questions itself, for trying updates on a copy */

BOOL app_confirm_danger(const wchar_t *text)
{
    if (auto_yes) {
        con_print("(confirmed automatically)");
        return TRUE;
    }
    return MessageBoxW(hwnd, text, L"WorldCraft2: change the game world", MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2) == IDOK;
}

wchar_t app_options[512];

/* Starts a fresh WorldCraft2 (so it reads the updated world) and closes this one. */
void app_relaunch(void)
{
    project_dirty = FALSE;
    if (shot_mode || auto_yes) {
        running = FALSE;
        return;
    }
    game_relaunch(app_options);
    app_quit();
}

void app_title_changed(void)
{
    if (!hwnd)
        return;
    wchar_t title[ED_PATH + 64];
    const wchar_t *name = project_path[0] ? wcsrchr(project_path, L'\\') : NULL;
    wchar_t world[80], user[40];
    MultiByteToWideChar(CP_UTF8, 0, ed.world_label, -1, world, 80);
    MultiByteToWideChar(CP_UTF8, 0, ed.user, -1, user, 40);
    swprintf_s(title, ED_PATH + 64, L"WorldCraft2 - %ls (%ls%ls) - %ls%ls", world, user, ed.role == ROLE_EDITOR ? L", side editor" : L"",
               name ? name + 1 : L"untitled", project_dirty ? L" *" : L"");
    SetWindowTextW(hwnd, title);
}

/* ---------- screenshots ---------- */

void app_screenshot(const char *name)
{
    wchar_t dir[ED_PATH], path[ED_PATH], wide[160];
    export_dir(dir, ED_PATH, "shots");
    if (name && *name)
        MultiByteToWideChar(CP_UTF8, 0, name, -1, wide, 160);
    else {
        time_t now = time(NULL);
        struct tm *tm = localtime(&now);
        swprintf_s(wide, 160, L"shot-%04d%02d%02d-%02d%02d%02d.bmp", tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday, tm->tm_hour,
                   tm->tm_min, tm->tm_sec);
    }
    if (wcschr(wide, L'\\') || wcschr(wide, L':'))
        wcscpy_s(path, ED_PATH, wide);
    else
        swprintf_s(path, ED_PATH, L"%ls\\%ls", dir, wide);
    BYTE *pixels = malloc((size_t)win_w * win_h * 3);
    if (!pixels)
        return;
    glReadBuffer(GL_BACK);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, win_w, win_h, GL_RGB, GL_UNSIGNED_BYTE, pixels);
    if (bmp_write(path, pixels, win_w, win_h, TRUE))
        app_toast("screenshot saved: %ls", path);
    else
        app_toast("could not write the screenshot");
    free(pixels);
}

/* ---------- the frame ---------- */

static void pane_layout(Rect view)
{
    if (g.layout == 0) {
        panes[0].x = view.x; panes[0].y = view.y; panes[0].w = view.w; panes[0].h = view.h;
        panes[0].kind = panes[0].cam.kind;
        for (int i = 1; i < 4; ++i)
            panes[i].w = panes[i].h = 0;
        return;
    }
    int hw = view.w / 2, hh = view.h / 2;
    for (int i = 0; i < 4; ++i) {
        panes[i].x = view.x + (i % 2) * hw + (i % 2);
        panes[i].y = view.y + (i / 2) * hh + (i / 2);
        panes[i].w = hw - 1;
        panes[i].h = hh - 1;
    }
    panes[0].cam.kind = 0;
    panes[1].cam.kind = 1;
    panes[2].cam.kind = 2;
    panes[3].cam.kind = 3;
}

static const char *const kind_names[] = {"Perspective", "Top", "Front", "Side"};

static void pane_overlay(const Pane *p, int index)
{
    ui_mode_2d();
    ui_clip_push((Rect){p->x, p->y, p->w, p->h});
    /* labels over the world */
    if (g.labels || nsel < 40) {
        for (int i = 0; i < ed.nobj; ++i) {
            const Obj *o = &ed.obj[i];
            BOOL show = (o->flags & OF_SELECTED) || i == hover_obj || (g.labels && o->source == SRC_MARK);
            if (!show || !obj_live(o))
                continue;
            float sx, sy;
            if (view_project(p, obj_world(o), &sx, &sy) && sx > p->x && sx < p->x + p->w && sy > p->y && sy < p->y + p->h) {
                int w = ui_text_w(o->name) + S(8);
                ui_fill((int)sx - w / 2, (int)sy - S(22), w, font_h + S(2), 0xb0101319);
                ui_text_at((int)sx - w / 2 + S(4), (int)sy - S(21), (o->flags & OF_SELECTED) ? UI_ACCENT : UI_TEXT, o->name);
            }
        }
    }
    tool_draw_2d(p);
    if (g.safe_frame) {
        static const float ratio[] = {0, 16.0f / 9.0f, 4.0f / 3.0f, 1.0f, 21.0f / 9.0f};
        float r = ratio[g.safe_frame % 5], pr = (float)p->w / p->h;
        int w = (int)(pr > r ? p->h * r : p->w), h = (int)(pr > r ? p->h : p->w / r);
        int x = p->x + (p->w - w) / 2, y = p->y + (p->h - h) / 2;
        ui_fill(p->x, p->y, p->w, y - p->y, 0x90000000);
        ui_fill(p->x, y + h, p->w, p->y + p->h - y - h, 0x90000000);
        ui_fill(p->x, y, x - p->x, h, 0x90000000);
        ui_fill(x + w, y, p->x + p->w - x - w, h, 0x90000000);
        ui_frame(x, y, w, h, 0xffffff80);
        ui_frame(x + w / 10, y + h / 10, w * 8 / 10, h * 8 / 10, 0x80ffff80);
    }
    char label[96];
    snprintf(label, sizeof(label), "%s%s", kind_names[p->cam.kind], g.layout && index == active_pane ? "  (active)" : "");
    ui_text_at(p->x + S(8), p->y + S(6), 0xd0ffffff, label);
    if (g.walk)
        ui_text_at(p->x + S(8), p->y + S(6) + font_h, UI_GOOD, "PLAY MODE: WASD walk, Space jump, F5 or Esc to eject");
    if (g.stats && index == 0) {
        char s[160];
        int y = p->y + S(6) + (g.walk ? font_h * 2 : font_h);
        snprintf(s, sizeof(s), "%.0f fps  %.1f ms render", fps_smooth, stat_frame_ms);
        ui_text_at(p->x + S(8), y, UI_TEXT, s);
        snprintf(s, sizeof(s), "%d landblocks, %.0fk triangles, %d objects drawn", stat_blocks, stat_triangles / 1000.0f, stat_objects);
        ui_text_at(p->x + S(8), y + font_h, UI_TEXT, s);
        snprintf(s, sizeof(s), "%d lists built this frame, %d meshes, %d undo steps", stat_lists_built, 0, undo_count());
        ui_text_at(p->x + S(8), y + font_h * 2, UI_DIM, s);
    }
    ui_clip_pop();
}

static void ac_coords(float x, float y, char *out, size_t cap)
{
    float ns = (y / CELL_METERS - 1019.5f) / 10.0f, ew = (x / CELL_METERS - 1019.5f) / 10.0f;
    snprintf(out, cap, "%.1f%c, %.1f%c", fabsf(ns), ns >= 0 ? 'N' : 'S', fabsf(ew), ew >= 0 ? 'E' : 'W');
}

static void draw_status(Rect r)
{
    ui_fill(r.x, r.y, r.w, r.h, 0xff12161c);
    ui_frame(r.x, r.y, r.w, 1, UI_LINE);
    char left[256], right[256];
    if (*status_text && GetTickCount() < toast_until + 2000)
        snprintf(left, sizeof(left), "%s", status_text);
    else
        snprintf(left, sizeof(left), "%s: %s", tool_name(g.tool), tool_hint(g.tool));
    ui_text_clipped(r.x + S(8), r.y + (r.h - font_h) / 2, r.w * 55 / 100, UI_DIM, left);
    if (cursor_valid) {
        char ac[48];
        ac_coords(cursor_world.x, cursor_world.y, ac, sizeof(ac));
        int bx = (int)(cursor_world.x / BLOCK_METERS), by = (int)(cursor_world.y / BLOCK_METERS);
        int cx = (int)((cursor_world.x - bx * BLOCK_METERS) / CELL_METERS), cy = (int)((cursor_world.y - by * BLOCK_METERS) / CELL_METERS);
        snprintf(right, sizeof(right), "x %.1f  y %.1f  z %.1f   %s   block %02X%02X cell %d,%d   %d selected", cursor_world.x,
                 cursor_world.y, cursor_world.z, ac, bx, by, cx, cy, nsel);
    } else {
        snprintf(right, sizeof(right), "%d selected", nsel);
    }
    ui_text_at(r.x + r.w - ui_text_w(right) - S(8), r.y + (r.h - font_h) / 2, UI_TEXT, right);
}

static BOOL over_viewport(Rect view, int x, int y)
{
    return ui_inside(view, x, y) && !modal_open;
}

static void camera_input(Rect view, float dt)
{
    if (modal_open || focus_id)
        return;
    Pane *hot = NULL;
    int hot_i = 0;
    for (int i = 0; i < (g.layout ? 4 : 1); ++i)
        if (ui_inside((Rect){panes[i].x, panes[i].y, panes[i].w, panes[i].h}, mouse.x, mouse.y)) {
            hot = &panes[i];
            hot_i = i;
        }
    static BOOL rmb_pane_valid;
    static int rmb_pane;
    static BOOL dragging_orbit;
    if (hot && over_viewport(view, mouse.x, mouse.y)) {
        if (mouse.pressed[0] || mouse.pressed[1] || mouse.pressed[2])
            active_pane = hot_i;
        if (mouse.pressed[1]) {
            rmb_pane_valid = TRUE;
            rmb_pane = hot_i;
        }
        if (mouse.wheel && !wheel_used) {
            if (mouse.down[1])
                hot->cam.speed = clampf(hot->cam.speed * (mouse.wheel > 0 ? 1.25f : 0.8f), 4.0f, 6000.0f);
            else if (hot->cam.kind == 0 && (ui_mods & 2) == 0) {
                /* zoom toward what is under the mouse */
                view_zoom(&hot->cam, (float)mouse.wheel);
            } else {
                view_zoom(&hot->cam, (float)mouse.wheel);
            }
            wheel_used = TRUE;
        }
    }
    if (!mouse.down[1])
        rmb_pane_valid = FALSE;
    Pane *cam_pane = rmb_pane_valid ? &panes[rmb_pane] : hot;
    if (mouse.down[1] && rmb_pane_valid) {
        Camera *c = &panes[rmb_pane].cam;
        if (c->kind)
            view_pan(c, (float)mouse.dx * c->dist * 2.0f / (float)max(panes[rmb_pane].h, 1), (float)mouse.dy * -c->dist * 2.0f / (float)max(panes[rmb_pane].h, 1));
        else if (mouse.dx || mouse.dy)
            view_look(c, mouse.dx * 0.22f, -mouse.dy * 0.22f);
    }
    if (mouse.down[2] && hot) {
        Camera *c = &hot->cam;
        float scale = c->kind ? c->dist * 2.0f / (float)max(hot->h, 1) : fmaxf(vlen(vsub(c->target, c->pos)), 10.0f) * 0.0016f;
        view_pan(c, (float)mouse.dx * scale, (float)mouse.dy * -scale);
    }
    /* alt + left button: orbit */
    if (mouse.pressed[0] && (ui_mods & 4) && hot && hot->cam.kind == 0) {
        dragging_orbit = TRUE;
        V3 o, d, hit;
        if (view_ray(hot, mouse.x, mouse.y, &o, &d) && view_ground(o, d, &hit))
            hot->cam.target = hit;
        mouse.pressed[0] = FALSE;
    }
    if (dragging_orbit) {
        if (mouse.down[0] && hot)
            view_orbit(&hot->cam, mouse.dx * 0.3f, -mouse.dy * 0.3f);
        else
            dragging_orbit = FALSE;
    }
    /* flying */
    Pane *fly = cam_pane ? cam_pane : &panes[active_pane];
    BOOL fly_keys = (mouse.down[1] || g.walk) && fly->cam.kind == 0 && !recording; /* a recording never reads the keyboard */
    if (fly_keys) {
        float f = (GetAsyncKeyState('W') < 0) - (GetAsyncKeyState('S') < 0), s = (GetAsyncKeyState('D') < 0) - (GetAsyncKeyState('A') < 0);
        float up = (GetAsyncKeyState('E') < 0) - (GetAsyncKeyState('Q') < 0);
        float boost = (GetAsyncKeyState(VK_SHIFT) < 0) ? 4.0f : (GetAsyncKeyState(VK_CONTROL) < 0) ? 0.25f : 1.0f;
        if (g.walk)
            view_walk_step(&fly->cam, dt * boost, f, s, GetAsyncKeyState(VK_SPACE) < 0);
        else if (f || s || up)
            view_fly(&fly->cam, dt * boost, f, s, up);
    }
}

static void frame(float dt)
{
    RECT rc;
    GetClientRect(hwnd, &rc);
    win_w = max(rc.right, 320);
    win_h = max(rc.bottom, 240);
    glViewport(0, 0, win_w, win_h);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0.06f, 0.07f, 0.09f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    nclip = 0;
    clip_now = (Rect){0, 0, 100000, 100000};
    wheel_used = FALSE;
    modal_open = ui_palette_open();
    /* layout of the window */
    int tool_w = S(128), dock_w = S(352), top_h = S(40), bottom_h = S(24), console_h = S(28);
    Rect toolbar = {0, 0, tool_w, win_h - bottom_h - console_h};
    Rect options = {tool_w, 0, win_w - tool_w - dock_w, top_h};
    Rect dock = {win_w - dock_w, 0, dock_w, win_h - bottom_h - console_h};
    Rect view = {tool_w, top_h, win_w - tool_w - dock_w, win_h - top_h - bottom_h - console_h};
    Rect console = {0, win_h - bottom_h - console_h, win_w, console_h};
    Rect status = {0, win_h - bottom_h, win_w, bottom_h};
    pane_layout(view);

    /* cameras and tools */
    if (g.tod_play)
        g.tod = fmodf(g.tod + g.tod_speed * dt, 1.0f);
    camera_input(view, dt);
    int npanes = g.layout ? 4 : 1;
    BOOL over_any = FALSE;
    for (int i = 0; i < npanes; ++i) {
        Pane *p = &panes[i];
        Rect pr = {p->x, p->y, p->w, p->h};
        if (!ui_inside(pr, mouse.x, mouse.y) || modal_open)
            continue;
        over_any = TRUE;
        if (!(mouse.down[1] || mouse.down[2]) && !ui_focus_active() && !(ui_mods & 4 && mouse.down[0] && g.tool == TL_SELECT && FALSE)) {
            if (mouse.pressed[0] && !(ui_mods & 4 && p->cam.kind == 0 && FALSE) && !asset_drag) {
                active_pane = i;
                tool_press(p, mouse.x, mouse.y, 0, ui_mods);
            }
        }
        if (!mouse.pressed[0] && mouse.down[0] && tool_busy() && (mouse.dx || mouse.dy) && i == active_pane)
            tool_drag(p, mouse.x, mouse.y, ui_mods);
        if (!mouse.down[0])
            tool_hover(p, mouse.x, mouse.y, ui_mods);
        if (mouse.released[0] && asset_drag) {
            tool_drop_asset(p, mouse.x, mouse.y, asset_drag_id, asset_drag_weenie);
            asset_drag = 0;
        }
    }
    if (!over_any && !mouse.down[0])
        cursor_valid = FALSE;
    if (tool_busy() && mouse.down[0] && !over_any)
        tool_drag(&panes[active_pane], mouse.x, mouse.y, ui_mods);
    if (mouse.released[0] && tool_busy())
        tool_release(&panes[active_pane], mouse.x, mouse.y, 0, ui_mods);
    if (mouse.released[0])
        asset_drag = 0;
    tool_update(dt);

    /* the world */
    for (int i = 0; i < npanes; ++i) {
        view_render(&panes[i]);
        pane_overlay(&panes[i], i);
    }
    ui_mode_2d();
    if (g.layout) {
        ui_fill(view.x, view.y + view.h / 2, view.w, 1, UI_LINE);
        ui_fill(view.x + view.w / 2, view.y, 1, view.h, UI_LINE);
    }
    if (g.minimap && !g.layout) {
        int ms = S(190);
        ui_clip_push(view);
        map_draw(view.x + view.w - ms - S(8), view.y + view.h - ms - S(8), ms, ms, &panes[active_pane].cam);
        ui_clip_pop();
    }
    /* the interface */
    ui_mode_2d();
    ui_fill(toolbar.x, toolbar.y, toolbar.w, toolbar.h, UI_PANEL);
    ui_fill(options.x, options.y, options.w, options.h, UI_PANEL);
    ui_fill(dock.x, dock.y, dock.w, dock.h, UI_PANEL);
    ui_frame(view.x - 1, view.y - 1, view.w + 2, view.h + 2, 0xff000000);
    ui_toolbar(toolbar);
    ui_options_bar(options);
    ui_dock(dock);
    ui_console_draw(console);
    draw_status(status);
    if (asset_drag) {
        char text[64];
        snprintf(text, sizeof(text), "%s %08x", asset_drag_weenie ? "class" : "model", asset_drag_id);
        ui_fill(mouse.x + S(10), mouse.y + S(10), ui_text_w(text) + S(12), font_h + S(4), 0xe0202830);
        ui_text_at(mouse.x + S(16), mouse.y + S(12), UI_ACCENT, text);
    }
    ui_palette_draw();
    if (GetTickCount() < toast_until) {
        int w = ui_text_w(toast_text) + S(24);
        int x = view.x + (view.w - w) / 2, y = view.y + view.h - S(70);
        ui_fill(x, y, w, font_h + S(12), 0xe0141a22);
        ui_frame(x, y, w, font_h + S(12), UI_ACCENT);
        ui_text_at(x + S(12), y + S(6), UI_TEXT, toast_text);
    }
    ui_after_frame();
}

/* ---------- window procedure ---------- */

static int mods_now(void)
{
    return ((GetKeyState(VK_SHIFT) < 0) ? 1 : 0) | ((GetKeyState(VK_CONTROL) < 0) ? 2 : 0) | ((GetKeyState(VK_MENU) < 0) ? 4 : 0);
}

static void chord_for(int vk, char *out, size_t cap)
{
    char key[24] = "";
    if (vk >= 'A' && vk <= 'Z')
        snprintf(key, sizeof(key), "%c", vk + 32);
    else if (vk >= '0' && vk <= '9')
        snprintf(key, sizeof(key), "%c", vk);
    else if (vk >= VK_F1 && vk <= VK_F12)
        snprintf(key, sizeof(key), "f%d", vk - VK_F1 + 1);
    else {
        switch (vk) {
        case VK_DELETE: strcpy_s(key, sizeof(key), "delete"); break;
        case VK_ESCAPE: strcpy_s(key, sizeof(key), "escape"); break;
        case VK_RETURN: strcpy_s(key, sizeof(key), "enter"); break;
        case VK_HOME: strcpy_s(key, sizeof(key), "home"); break;
        case VK_END: strcpy_s(key, sizeof(key), "end"); break;
        case VK_OEM_3: strcpy_s(key, sizeof(key), "`"); break;
        case VK_OEM_4: strcpy_s(key, sizeof(key), "["); break;
        case VK_OEM_6: strcpy_s(key, sizeof(key), "]"); break;
        case VK_OEM_PLUS: strcpy_s(key, sizeof(key), "="); break;
        case VK_OEM_MINUS: strcpy_s(key, sizeof(key), "-"); break;
        case VK_SPACE: strcpy_s(key, sizeof(key), "space"); break;
        case VK_TAB: strcpy_s(key, sizeof(key), "tab"); break;
        case VK_UP: strcpy_s(key, sizeof(key), "up"); break;
        case VK_DOWN: strcpy_s(key, sizeof(key), "down"); break;
        case VK_LEFT: strcpy_s(key, sizeof(key), "left"); break;
        case VK_RIGHT: strcpy_s(key, sizeof(key), "right"); break;
        case VK_NUMPAD1: strcpy_s(key, sizeof(key), "num1"); break;
        case VK_NUMPAD3: strcpy_s(key, sizeof(key), "num3"); break;
        case VK_NUMPAD5: strcpy_s(key, sizeof(key), "num5"); break;
        case VK_NUMPAD7: strcpy_s(key, sizeof(key), "num7"); break;
        default: break;
        }
    }
    if (!*key) {
        out[0] = 0;
        return;
    }
    int m = mods_now();
    snprintf(out, cap, "%s%s%s%s", (m & 2) ? "ctrl+" : "", (m & 4) ? "alt+" : "", (m & 1) ? "shift+" : "", key);
}

static void menu_build(void)
{
    menu_bar = CreateMenu();
    const char *seen[16];
    HMENU popup[16];
    int nseen = 0;
    for (int i = 0; i < command_count; ++i) {
        if (!commands[i].menu)
            continue;
        int k = 0;
        while (k < nseen && strcmp(seen[k], commands[i].menu))
            ++k;
        if (k == nseen && nseen < 16) {
            seen[nseen] = commands[i].menu;
            popup[nseen] = CreatePopupMenu();
            wchar_t wide[48];
            MultiByteToWideChar(CP_UTF8, 0, commands[i].menu, -1, wide, 48);
            AppendMenuW(menu_bar, MF_POPUP, (UINT_PTR)popup[nseen], wide);
            ++nseen;
        }
        if (k >= nseen)
            continue;
        if (!strcmp(commands[i].label, "-")) {
            AppendMenuW(popup[k], MF_SEPARATOR, 0, NULL);
            continue;
        }
        char text[160];
        const char *key = cmd_key_for(commands[i].name);
        snprintf(text, sizeof(text), "%s%s%s", commands[i].label, key && *key ? "\t" : "", key && *key ? key : "");
        wchar_t wide[200];
        MultiByteToWideChar(CP_UTF8, 0, text, -1, wide, 200);
        AppendMenuW(popup[k], MF_STRING, 5000 + i, wide);
    }
    SetMenu(hwnd, menu_bar);
}

static LRESULT CALLBACK wnd_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_SIZE:
        return 0;
    case WM_CLOSE:
        if (project_dirty && !shot_mode) {
            int r = MessageBoxW(h, L"There are changes that are not saved. Save them to a project first?", L"WorldCraft2",
                                MB_YESNOCANCEL | MB_ICONQUESTION);
            if (r == IDCANCEL)
                return 0;
            if (r == IDYES)
                cmd_exec("save");
            if (r == IDYES && project_dirty)
                return 0;
        }
        running = FALSE;
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    case WM_ACTIVATE:
        window_active = LOWORD(wp) != WA_INACTIVE;
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_COMMAND:
        if (LOWORD(wp) >= 5000 && LOWORD(wp) < 5000 + command_count)
            commands[LOWORD(wp) - 5000].run("");
        return 0;
    case WM_MOUSEMOVE:
        mouse.dx += (short)LOWORD(lp) - mouse.x;
        mouse.dy += (short)HIWORD(lp) - mouse.y;
        mouse.x = (short)LOWORD(lp);
        mouse.y = (short)HIWORD(lp);
        return 0;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK:
        SetCapture(h);
        mouse.down[0] = mouse.pressed[0] = TRUE;
        mouse.dbl = msg == WM_LBUTTONDBLCLK;
        mouse.x = (short)LOWORD(lp);
        mouse.y = (short)HIWORD(lp);
        return 0;
    case WM_LBUTTONUP:
        mouse.down[0] = FALSE;
        mouse.released[0] = TRUE;
        if (!mouse.down[1] && !mouse.down[2])
            ReleaseCapture();
        return 0;
    case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK:
        SetCapture(h);
        mouse.down[1] = mouse.pressed[1] = TRUE;
        mouse.x = (short)LOWORD(lp);
        mouse.y = (short)HIWORD(lp);
        return 0;
    case WM_RBUTTONUP:
        mouse.down[1] = FALSE;
        mouse.released[1] = TRUE;
        if (!mouse.down[0] && !mouse.down[2])
            ReleaseCapture();
        return 0;
    case WM_MBUTTONDOWN:
        SetCapture(h);
        mouse.down[2] = mouse.pressed[2] = TRUE;
        return 0;
    case WM_MBUTTONUP:
        mouse.down[2] = FALSE;
        mouse.released[2] = TRUE;
        if (!mouse.down[0] && !mouse.down[1])
            ReleaseCapture();
        return 0;
    case WM_MOUSEWHEEL:
        mouse.wheel += GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1 : -1;
        return 0;
    case WM_CHAR:
        if (wp >= 32 && wp < 127 && ntyped < (int)sizeof(typed))
            typed[ntyped++] = (char)wp;
        return 0;
    case WM_SYSKEYDOWN: case WM_KEYDOWN: {
        int vk = (int)wp;
        keys_down[vk & 255] = TRUE;
        if (ui_palette_open() || ui_console_open() || focus_id) {
            if (nkeyq < 32)
                keyq[nkeyq++] = vk;
            if (vk == VK_ESCAPE && ui_palette_open())
                ui_palette_toggle();
            if (vk == VK_OEM_3 && ui_console_open())
                ui_console_toggle();
            return 0;
        }
        char chord[48];
        chord_for(vk, chord, sizeof(chord));
        if (chord[0] && cmd_key(chord))
            return 0;
        if (msg == WM_SYSKEYDOWN)
            return DefWindowProcW(h, msg, wp, lp);
        return 0;
    }
    case WM_KEYUP: case WM_SYSKEYUP:
        keys_down[wp & 255] = FALSE;
        return msg == WM_SYSKEYUP ? DefWindowProcW(h, msg, wp, lp) : 0;
    case WM_KILLFOCUS:
        memset(mouse.down, 0, sizeof(mouse.down));
        return 0;
    case WM_DPICHANGED:
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

void ui_after_frame(void)
{
    memset(mouse.pressed, 0, sizeof(mouse.pressed));
    memset(mouse.released, 0, sizeof(mouse.released));
    mouse.dx = mouse.dy = 0;
    mouse.wheel = 0;
    mouse.dbl = FALSE;
    ntyped = 0;
    nkeyq = 0;
    ui_nav_key = 0;
    ui_mods = mods_now();
    if (!mouse.down[0] && active_id)
        active_id = 0;
    if (!mouse.down[0] && !focus_id)
        active_id = 0;
    /* commit property edits after the mouse is up */
    if (!mouse.down[0] && !mouse.down[1] && undo_pending() && !tool_busy())
        undo_commit("Edit");
}

/* ---------- starting up ---------- */

static BOOL gl_create(void)
{
    hdc = GetDC(hwnd);
    PIXELFORMATDESCRIPTOR pfd = {sizeof(pfd), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32, 0,
                                 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 24, 8, 0, PFD_MAIN_PLANE, 0, 0, 0, 0};
    int format = ChoosePixelFormat(hdc, &pfd);
    if (!format || !SetPixelFormat(hdc, format, &pfd))
        return FALSE;
    hrc = wglCreateContext(hdc);
    if (!hrc || !wglMakeCurrent(hdc, hrc))
        return FALSE;
    SwapIntervalFn swap = (SwapIntervalFn)wglGetProcAddress("wglSwapIntervalEXT");
    if (swap)
        swap(shot_mode ? 0 : 1);
    return TRUE;
}

static void cameras_init(void)
{
    for (int i = 0; i < 4; ++i) {
        view_reset(&panes[i].cam);
        panes[i].cam.kind = i;
        panes[i].cam.dist = i ? 900.0f : 600.0f;
    }
    /* Holtburg, the usual first stop; a made world starts where its players do */
    V3 town = v3(32544.0f, 34640.0f, 0);
    const MadeWorld *made = made_world_open();
    if (made)
        town = v3(made->start_x, made->start_y, 0);
    terrain_sample(town.x, town.y, &town.z);
    Camera *c = &panes[0].cam;
    c->yaw = 205.0f;
    c->pitch = -22.0f;
    c->target = town;
    view_focus(c, town, 90.0f);
    for (int i = 1; i < 4; ++i) {
        panes[i].cam.pos = town;
        panes[i].cam.target = town;
    }
    panes[1].cam.dist = 600.0f;
}

/* One command line argument, in quotes if it holds spaces; returns where the next one starts. */
static const wchar_t *next_argument(const wchar_t *at, wchar_t *out)
{
    while (*at == L' ')
        ++at;
    wchar_t stop = L' ';
    if (*at == L'"') {
        stop = L'"';
        ++at;
    }
    int n = 0;
    while (*at && *at != stop && n < ED_PATH - 1)
        out[n++] = *at++;
    out[n] = 0;
    return *at ? at + 1 : at;
}

static void smoke_check(BOOL ok, const char *what)
{
    ed_log("%s: %s", ok ? "ok  " : "FAIL", what);
    smoke_failures += !ok;
}

/* Drives the real window with messages, as a person would: places an object with the Place tool, raises the
   land with a brush, undoes both. */
static void smoke_script(int frame)
{
    Pane *p = &panes[0];
    LPARAM centre = MAKELPARAM(p->x + p->w / 2, p->y + p->h / 2);
    switch (frame) {
    case 6:
        cmd_exec("tool place");
        cmd_exec("set model 16780842");
        smoke_nobj = ed.nobj;
        smoke_undo = undo_count();
        PostMessageW(hwnd, WM_MOUSEMOVE, 0, centre);
        break;
    case 8: PostMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, centre); break;
    case 9: PostMessageW(hwnd, WM_LBUTTONUP, 0, centre); break;
    case 12:
        smoke_check(ed.nobj == smoke_nobj + 1 && undo_count() == smoke_undo + 1, "a click with the Place tool placed one object and one undo step");
        smoke_check(ed.nobj > 0 && ed.obj[ed.nobj - 1].model == 0x01000e2au, "the placed object is the chosen model");
        undo_undo();
        smoke_check(ed.nobj == smoke_nobj, "undo took it away");
        undo_redo();
        smoke_check(ed.nobj == smoke_nobj + 1, "redo brought it back");
        undo_undo();
        cmd_exec("tool raise");
        smoke_z = cursor_valid ? cursor_world.z : -1;
        PostMessageW(hwnd, WM_MOUSEMOVE, 0, centre);
        break;
    case 14:
        smoke_check(cursor_valid, "the mouse over the land gives a point on the ground");
        smoke_gx = (int)(cursor_world.x / CELL_METERS + 0.5f);
        smoke_gy = (int)(cursor_world.y / CELL_METERS + 0.5f);
        smoke_z = terrain_vz(smoke_gx, smoke_gy);
        smoke_undo = undo_position();
        PostMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, centre);
        break;
    case 40: PostMessageW(hwnd, WM_LBUTTONUP, 0, centre); break;
    case 43: {
        float z = terrain_vz(smoke_gx, smoke_gy);
        ed_log("raise brush: height %.1f before, %.1f after", smoke_z, z);
        smoke_check(z > smoke_z + 0.5f, "holding the Raise brush lifted the land");
        smoke_check(undo_position() == smoke_undo + 1, "the whole stroke is one undo step");
        undo_undo();
        smoke_check(fabsf(terrain_vz(smoke_gx, smoke_gy) - smoke_z) < 0.01f, "undo put the land back");
        cmd_exec("tool select");
        break;
    }
    case 46:
        ed_log("input smoke test: %d failures", smoke_failures);
        project_dirty = FALSE;
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
        break;
    default:
        break;
    }
}

int app_run(HINSTANCE instance, int show, const wchar_t *command_line)
{
    (void)show;
    /* --shot file.bmp [width height] [--do "command; command"] renders and exits */
    {
        /* the options that choose which game folder and database to work on are passed to a relaunch */
        const wchar_t *keep[2] = {L"--root", L"--db-schema"};
        app_options[0] = 0;
        for (int k = 0; k < 2; ++k) {
            const wchar_t *at = wcsstr(command_line, keep[k]);
            if (!at)
                continue;
            at += wcslen(keep[k]);
            while (*at == L' ')
                ++at;
            wchar_t value[ED_PATH] = L"";
            wchar_t stop = *at == L'"' ? L'"' : L' ';
            if (*at == L'"')
                ++at;
            for (int n = 0; *at && *at != stop && n < ED_PATH - 1; ++n)
                value[n] = *at++, value[n + 1] = 0;
            wchar_t part[ED_PATH + 40];
            swprintf_s(part, ED_PATH + 40, L"%ls \"%ls\" ", keep[k], value);
            wcscat_s(app_options, 512, part);
        }
    }
    char refused[200];
    auto_yes = wcsstr(command_line, L"--yes") != NULL && ed.sandbox && ed.test_mode && game_may_change(refused, sizeof(refused));
    /* --smoke runs the ordinary start-up and shut-down (menu, session lock, autosave, closing) in a window kept off screen */
    smoke_mode = wcsstr(command_line, L"--smoke") != NULL;
    smoke_input = wcsstr(command_line, L"--smoke-input") != NULL;
    smoke_mode = smoke_mode || smoke_input;
    /* --record script.rec video.mp4 plays a script offscreen and writes a video */
    wchar_t rec_script[ED_PATH] = L"", rec_video[ED_PATH] = L"";
    const wchar_t *rec = wcsstr(command_line, L"--record");
    if (rec) {
        const wchar_t *at = next_argument(rec + 8, rec_script);
        next_argument(at, rec_video);
        shot_mode = TRUE;
        win_w = 1280;
        win_h = 720;
        shot_frames = 1 << 30;
    }
    const wchar_t *shot = wcsstr(command_line, L"--shot");
    if (shot) {
        shot_mode = TRUE;
        wchar_t file[ED_PATH] = L"";
        int w = 1600, h = 900;
        swscanf_s(shot + 6, L" %1023s %d %d", file, (unsigned)ED_PATH, &w, &h);
        wcscpy_s(shot_path, ED_PATH, file);
        win_w = clampf((float)w, 640, 4096);
        win_h = clampf((float)h, 400, 2400);
        const wchar_t *doit = wcsstr(command_line, L"--do");
        if (doit) {
            const wchar_t *q = wcschr(doit, L'"');
            if (q)
                WideCharToMultiByte(CP_UTF8, 0, q + 1, -1, shot_script, sizeof(shot_script), NULL, NULL);
            char *end = strchr(shot_script, '"');
            if (end)
                *end = 0;
        }
        const wchar_t *fr = wcsstr(command_line, L"--frames");
        if (fr)
            shot_frames = _wtoi(fr + 8);
    }
    WNDCLASSEXW wc = {sizeof(wc), CS_DBLCLKS | CS_OWNDC, wnd_proc, 0, 0, instance, LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION),
                      LoadCursorW(NULL, (LPCWSTR)IDC_ARROW), NULL, NULL, L"WorldCraft2Window", NULL};
    RegisterClassExW(&wc);
    int style = WS_OVERLAPPEDWINDOW;
    RECT rc = {0, 0, win_w, win_h};
    if (shot_mode || smoke_mode) {
        AdjustWindowRect(&rc, style, TRUE);
        hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"WorldCraft2", style, -30000, -30000,
                               rc.right - rc.left, rc.bottom - rc.top, NULL, NULL, instance, NULL);
    } else {
        hwnd = CreateWindowExW(0, wc.lpszClassName, L"WorldCraft2", style, CW_USEDEFAULT, CW_USEDEFAULT, 1600, 940, NULL, NULL,
                               instance, NULL);
    }
    if (!hwnd)
        return 1;
    ui_scale = shot_mode || smoke_mode ? 1.0f : (float)GetDpiForWindow(hwnd) / 96.0f;
    if (!gl_create()) {
        MessageBoxW(NULL, L"OpenGL could not be started.", L"WorldCraft2", MB_OK | MB_ICONERROR);
        return 1;
    }
    font_build();
    view_init();
    tools_init();
    cameras_init();
    cmd_load_keys();
    features_load();
    menu_build();
    map_rebuild();
    g.walk = FALSE;
    if (shot_mode) {
        SetWindowPos(hwnd, NULL, -30000, -30000, rc.right - rc.left, rc.bottom - rc.top, SWP_NOACTIVATE | SWP_NOZORDER);
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        char *cursor = shot_script;
        while (cursor && *cursor) {
            char *semi = strchr(cursor, ';');
            if (semi)
                *semi = 0;
            cmd_exec(cursor);
            cursor = semi ? semi + 1 : NULL;
        }
    } else {
        ShowWindow(hwnd, smoke_mode ? SW_SHOWNOACTIVATE : SW_SHOWMAXIMIZED);
        project_session_open();
        if (ed.damaged) {
            app_open_panel(6);
            MessageBoxW(hwnd,
                        L"Your game file cell.dat is damaged: its directory is out of order. An earlier WorldCraft2 had a bug that did this "
                        L"when it saved placed objects.\n\nDo not play with it. Restore it: World tab, Earlier updates, select the newest one, "
                        L"Restore. Your saved world still holds your edits, and updating again with this version writes them correctly.",
                        L"WorldCraft2: damaged game file", MB_OK | MB_ICONWARNING);
        }
        project_recover();
        app_title_changed();
        autosave_at = GetTickCount() + 60000u * (DWORD)max(g.autosave_minutes, 1);
        con_print("WorldCraft2 ready: %d landblocks, %d objects. F1 opens the command palette.", ed.nblocks, ed.nobj);
        if (!ed.have_db && ed.db_port)
            app_toast("The database of %s is not running, so its placed objects and spawn cells are not shown. Start that world, then restart.", ed.world_label);
    }
    last_tick = GetTickCount();
    int frames = 0;
    MSG msg;
    if (rec) {
        mouse.x = win_w / 2;
        mouse.y = win_h / 2;
        if (!record_open(rec_script, rec_video, win_w, win_h))
            running = FALSE;
    }
    while (running) {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT)
                running = FALSE;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!running)
            break;
        if (rec) {
            DWORD start = GetTickCount();
            if (!record_before())
                break;
            frame(1.0f / 30.0f);
            record_after();
            SwapBuffers(hdc);
            DWORD used = GetTickCount() - start;
            if (used < 33)
                Sleep(33 - used); /* keep pace with real time, so timed things behave */
            continue;
        }
        DWORD now = GetTickCount();
        float dt = clampf((now - last_tick) / 1000.0f, 0.0005f, 0.1f);
        last_tick = now;
        fps_smooth = lerpf(fps_smooth, 1.0f / dt, 0.05f);
        frame(dt);
        ++frames;
        if (smoke_input)
            smoke_script(frames);
        if (smoke_mode && !smoke_input && frames == 25) {
            /* the same path as a person closing the window */
            project_dirty = FALSE;
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
        }
        if (shot_mode && frames >= shot_frames) {
            wchar_t full[ED_PATH];
            WideCharToMultiByte(CP_UTF8, 0, shot_path, -1, (char *)full, sizeof(full), NULL, NULL);
            app_screenshot((char *)full);
            running = FALSE;
            break;
        }
        SwapBuffers(hdc);
        if (!window_active && !shot_mode)
            Sleep(60);
        if (shot_mode)
            Sleep(8);
        if (!shot_mode && project_dirty && g.autosave_minutes > 0 && now > autosave_at) {
            project_autosave();
            autosave_at = now + 60000u * (DWORD)g.autosave_minutes;
        }
    }
    if (rec)
        record_close();
    if (!shot_mode)
        project_session_close();
    view_free();
    tools_free();
    wglMakeCurrent(NULL, NULL);
    wglDeleteContext(hrc);
    ReleaseDC(hwnd, hdc);
    return smoke_failures ? 3 : 0;
}
