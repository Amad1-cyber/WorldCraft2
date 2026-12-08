/* Recording: WorldCraft2.exe --record script.rec video.mp4 plays a script in an offscreen window and writes
   what it shows as an H.264 video with Windows' own encoder (Media Foundation), with captions and a drawn
   mouse pointer. It makes tutorials and fly-throughs without recording the screen. Like the other test modes
   it does not sign in and cannot change the game. Script lines (times in seconds, positions in the 1280x720
   window):

     wait 2                       move 400 300 1.5          press / release / click (add "right")
     drag 600 300 1.5             orbit 90 0 4              fly 1 0 3 (forward, sideways)
     zoom 3 1                     look 30 -5 2              cmd <any editor command>
     key ctrl+z                   caption <text>            title <heading>|<line>
     wheel -4 (scroll a panel)    quality 70 (first line, instead of bitrate)
     still picture.bmp            (a picture without captions)
     say <narration>              speaks voice\say-001.wav, say-002.wav ... beside the script (make-voice.ps1
                                  makes them with Windows' own voice); listen 0.5 waits for it to finish
     mark x y w h <label>         a highlight box with a label (mark alone removes it)
     chapter <heading>            picture <file.bmp>        bitrate 900000 (first line)                     */
#define COBJMACROS
#include "app.h"
#include <objbase.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <codecapi.h>   /* the encoder settings; their identifiers come from strmiids.lib */
#include <GL/gl.h>

#define GL_BGRA_ 0x80E1

enum { FPS = 30, BITRATE = 2200000, RATE = 44100, PER_FRAME = RATE / FPS };

BOOL recording;

typedef struct { char kind[10]; char text[200]; float a, b, c; int button; } Step;
static Step *steps;
static int nsteps, step_at, step_frame, step_frames;
static float from_x, from_y;
static char caption[200], title[200], subtitle[200];
static wchar_t still_name[ED_PATH];
static int ripple;
static IMFSinkWriter *writer;
static DWORD stream;
static LONGLONG clock_100ns;
static unsigned big_texture;
static struct { float u0, v0, u1, v1; int w; } big[2][256];
static int big_h[2];
static BYTE *pixels;
static int video_w, video_h;
static UINT32 bitrate = BITRATE, quality;     /* quality 1-100 instead of a bitrate */
static wchar_t script_dir[ED_PATH];
static DWORD audio_stream;
static BOOL with_audio;
static short *voice;          /* the line being spoken */
static int voice_n, voice_at; /* its samples, and how far it has played */
static int voices;
static int mark_x, mark_y, mark_w, mark_h;
static char mark_label[96], chapter[96];
static unsigned picture_tex;
static int picture_w, picture_h;
static int frames_done;

/* ---------- the script ---------- */

static float word_float(const char **p, float fallback)
{
    while (**p == ' ')
        ++*p;
    char *end;
    float v = (float)strtod(*p, &end);
    if (end == *p)
        return fallback;
    *p = end;
    return v;
}

static BOOL load_script(const wchar_t *path)
{
    FILE *f = _wfopen(path, L"rb");
    if (!f)
        return FALSE;
    char line[256];
    int cap = 0;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *p = line;
        while (*p == ' ')
            ++p;
        if (!*p || *p == '#')
            continue;
        if (nsteps == cap) {
            cap = cap ? cap * 2 : 128;
            Step *grown = realloc(steps, (size_t)cap * sizeof(Step));
            if (!grown)
                break;
            steps = grown;
        }
        Step *s = &steps[nsteps++];
        memset(s, 0, sizeof(*s));
        int n = (int)strcspn(p, " ");
        snprintf(s->kind, sizeof(s->kind), "%.*s", n, p);
        const char *rest = p + n;
        while (*rest == ' ')
            ++rest;
        snprintf(s->text, sizeof(s->text), "%s", rest);
        s->button = strstr(rest, "right") ? 1 : 0;
        if (!strcmp(s->kind, "bitrate") || !strcmp(s->kind, "quality")) {
            if (s->kind[0] == 'b')
                bitrate = (UINT32)strtoul(rest, NULL, 10);
            else
                quality = (UINT32)strtoul(rest, NULL, 10);
            --nsteps;
            continue;
        }
        if (!strcmp(s->kind, "say"))
            with_audio = TRUE;
        const char *q = rest;
        if (!strcmp(s->kind, "move") || !strcmp(s->kind, "drag")) {
            s->a = word_float(&q, 0);
            s->b = word_float(&q, 0);
            s->c = word_float(&q, 1);
        } else if (!strcmp(s->kind, "orbit") || !strcmp(s->kind, "look") || !strcmp(s->kind, "fly")) {
            s->a = word_float(&q, 0);
            s->b = word_float(&q, 0);
            s->c = word_float(&q, 1);
        } else if (!strcmp(s->kind, "zoom")) {
            s->a = word_float(&q, 1);
            s->c = word_float(&q, 1);
        } else if (!strcmp(s->kind, "wait")) {
            s->c = word_float(&q, 1);
        } else if (!strcmp(s->kind, "wheel")) {
            s->a = word_float(&q, -1);
        } else if (!strcmp(s->kind, "listen")) {
            s->c = word_float(&q, 0.3f);
        }
    }
    fclose(f);
    return nsteps > 0;
}

/* ---------- the video file ---------- */

static HRESULT video_type(IMFMediaType **out, const GUID *subtype)
{
    HRESULT hr = MFCreateMediaType(out);
    if (FAILED(hr))
        return hr;
    IMFMediaType_SetGUID(*out, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    IMFMediaType_SetGUID(*out, &MF_MT_SUBTYPE, subtype);
    IMFMediaType_SetUINT32(*out, &MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    IMFMediaType_SetUINT64(*out, &MF_MT_FRAME_SIZE, (UINT64)video_w << 32 | (UINT32)video_h);
    IMFMediaType_SetUINT64(*out, &MF_MT_FRAME_RATE, (UINT64)FPS << 32 | 1);
    IMFMediaType_SetUINT64(*out, &MF_MT_PIXEL_ASPECT_RATIO, (UINT64)1 << 32 | 1);
    return S_OK;
}

static IMFMediaType *audio_type(const GUID *subtype)
{
    IMFMediaType *t = NULL;
    if (FAILED(MFCreateMediaType(&t)))
        return NULL;
    IMFMediaType_SetGUID(t, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
    IMFMediaType_SetGUID(t, &MF_MT_SUBTYPE, subtype);
    IMFMediaType_SetUINT32(t, &MF_MT_AUDIO_SAMPLES_PER_SECOND, RATE);
    IMFMediaType_SetUINT32(t, &MF_MT_AUDIO_NUM_CHANNELS, 1);
    IMFMediaType_SetUINT32(t, &MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    return t;
}

/* one mono AAC track for the narration */
static BOOL audio_open(void)
{
    IMFMediaType *out = audio_type(&MFAudioFormat_AAC), *in = audio_type(&MFAudioFormat_PCM);
    BOOL ok = out && in;
    if (ok) {
        IMFMediaType_SetUINT32(out, &MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 12000);
        IMFMediaType_SetUINT32(in, &MF_MT_AUDIO_BLOCK_ALIGNMENT, 2);
        IMFMediaType_SetUINT32(in, &MF_MT_AUDIO_AVG_BYTES_PER_SECOND, RATE * 2);
        ok = SUCCEEDED(IMFSinkWriter_AddStream(writer, out, &audio_stream)) &&
             SUCCEEDED(IMFSinkWriter_SetInputMediaType(writer, audio_stream, in, NULL));
    }
    if (out)
        IMFMediaType_Release(out);
    if (in)
        IMFMediaType_Release(in);
    return ok;
}

static BOOL video_open(const wchar_t *path)
{
    if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED)) || FAILED(MFStartup(MF_VERSION, MFSTARTUP_FULL)) ||
        FAILED(MFCreateSinkWriterFromURL(path, NULL, NULL, &writer)))
        return FALSE;
    IMFMediaType *out = NULL, *in = NULL;
    BOOL ok = SUCCEEDED(video_type(&out, &MFVideoFormat_H264));
    if (ok) {
        IMFMediaType_SetUINT32(out, &MF_MT_AVG_BITRATE, bitrate);
        IMFMediaType_SetUINT32(out, &MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
    }
    ok = ok && SUCCEEDED(IMFSinkWriter_AddStream(writer, out, &stream)) && SUCCEEDED(video_type(&in, &MFVideoFormat_RGB32));
    if (ok)
        IMFMediaType_SetUINT32(in, &MF_MT_DEFAULT_STRIDE, (UINT32)(video_w * 4)); /* top row first */
    /* a screen recording is mostly still text: keyframes ten seconds apart, and bits where the picture changes */
    IMFAttributes *settings = NULL;
    if (ok && SUCCEEDED(MFCreateAttributes(&settings, 4))) {
        if (quality) {
            IMFAttributes_SetUINT32(settings, &CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_Quality);
            IMFAttributes_SetUINT32(settings, &CODECAPI_AVEncCommonQuality, quality);
        } else {
            IMFAttributes_SetUINT32(settings, &CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_PeakConstrainedVBR);
            IMFAttributes_SetUINT32(settings, &CODECAPI_AVEncCommonMeanBitRate, bitrate);
            IMFAttributes_SetUINT32(settings, &CODECAPI_AVEncCommonMaxBitRate, bitrate * 4);
        }
        IMFAttributes_SetUINT32(settings, &CODECAPI_AVEncMPVGOPSize, FPS * 10);
    }
    ok = ok && SUCCEEDED(IMFSinkWriter_SetInputMediaType(writer, stream, in, settings));
    if (settings)
        IMFAttributes_Release(settings);
    if (ok && with_audio)
        ok = audio_open();
    ok = ok && SUCCEEDED(IMFSinkWriter_BeginWriting(writer));
    if (out)
        IMFMediaType_Release(out);
    if (in)
        IMFMediaType_Release(in);
    return ok;
}

static BOOL video_frame(const BYTE *bottom_up)
{
    DWORD size = (DWORD)(video_w * video_h * 4);
    IMFMediaBuffer *buffer = NULL;
    IMFSample *sample = NULL;
    BYTE *data = NULL;
    BOOL ok = SUCCEEDED(MFCreateMemoryBuffer(size, &buffer)) && SUCCEEDED(IMFMediaBuffer_Lock(buffer, &data, NULL, NULL));
    if (ok) {
        for (int y = 0; y < video_h; ++y)
            memcpy(data + (size_t)y * video_w * 4, bottom_up + (size_t)(video_h - 1 - y) * video_w * 4, (size_t)video_w * 4);
        IMFMediaBuffer_Unlock(buffer);
        IMFMediaBuffer_SetCurrentLength(buffer, size);
    }
    ok = ok && SUCCEEDED(MFCreateSample(&sample)) && SUCCEEDED(IMFSample_AddBuffer(sample, buffer));
    if (ok) {
        IMFSample_SetSampleTime(sample, clock_100ns);
        IMFSample_SetSampleDuration(sample, 10000000 / FPS);
        ok = SUCCEEDED(IMFSinkWriter_WriteSample(writer, stream, sample));
        clock_100ns += 10000000 / FPS;
    }
    if (sample)
        IMFSample_Release(sample);
    if (buffer)
        IMFMediaBuffer_Release(buffer);
    return ok;
}

/* the narration that goes with the frame just written */
static void audio_frame(void)
{
    if (!with_audio)
        return;
    IMFMediaBuffer *buffer = NULL;
    IMFSample *sample = NULL;
    BYTE *data = NULL;
    if (SUCCEEDED(MFCreateMemoryBuffer(PER_FRAME * 2, &buffer)) && SUCCEEDED(IMFMediaBuffer_Lock(buffer, &data, NULL, NULL))) {
        short *out = (short *)data;
        for (int i = 0; i < PER_FRAME; ++i)
            out[i] = voice && voice_at < voice_n ? voice[voice_at++] : 0;
        IMFMediaBuffer_Unlock(buffer);
        IMFMediaBuffer_SetCurrentLength(buffer, PER_FRAME * 2);
        if (SUCCEEDED(MFCreateSample(&sample)) && SUCCEEDED(IMFSample_AddBuffer(sample, buffer))) {
            IMFSample_SetSampleTime(sample, (LONGLONG)frames_done * PER_FRAME * 10000000 / RATE);
            IMFSample_SetSampleDuration(sample, (LONGLONG)PER_FRAME * 10000000 / RATE);
            IMFSinkWriter_WriteSample(writer, audio_stream, sample);
        }
    }
    if (sample)
        IMFSample_Release(sample);
    if (buffer)
        IMFMediaBuffer_Release(buffer);
}

/* Reads a 16-bit mono 44.1 kHz WAV (what make-voice.ps1 writes). */
static void speak(int number)
{
    wchar_t path[ED_PATH];
    swprintf_s(path, ED_PATH, L"%ls\\voice\\say-%03d.wav", script_dir, number);
    free(voice);
    voice = NULL;
    voice_n = voice_at = 0;
    FILE *f = _wfopen(path, L"rb");
    if (!f) {
        ed_log("record: no narration file say-%03d.wav (run make-voice.ps1)", number);
        return;
    }
    BYTE head[12], chunk[8];
    uint32_t channels = 0, rate = 0, bits = 0;
    if (fread(head, 1, 12, f) == 12 && !memcmp(head, "RIFF", 4)) {
        while (fread(chunk, 1, 8, f) == 8) {
            uint32_t size = word(chunk + 4);
            if (!memcmp(chunk, "fmt ", 4) && size >= 16) {
                BYTE fmt[16];
                if (fread(fmt, 1, 16, f) != 16)
                    break;
                channels = fmt[2];
                rate = word(fmt + 4);
                bits = fmt[14];
                fseek(f, (long)(size - 16 + (size & 1)), SEEK_CUR);
            } else if (!memcmp(chunk, "data", 4) && channels == 1 && rate == RATE && bits == 16) {
                voice = malloc(size);
                if (voice)
                    voice_n = (int)(fread(voice, 1, size, f) / 2);
                break;
            } else {
                fseek(f, (long)(size + (size & 1)), SEEK_CUR);
            }
        }
    }
    fclose(f);
}

/* A picture (24-bit BMP) shown over the middle of the view, such as the sign-in window. */
static void picture_load(const char *name)
{
    if (picture_tex)
        glDeleteTextures(1, &picture_tex);
    picture_tex = 0;
    if (!*name)
        return;
    wchar_t wide[200], path[ED_PATH];
    MultiByteToWideChar(CP_UTF8, 0, name, -1, wide, 200);
    swprintf_s(path, ED_PATH, L"%ls\\%ls", script_dir, wide);
    FILE *f = _wfopen(path, L"rb");
    if (!f) {
        ed_log("record: picture %s not found", name);
        return;
    }
    BYTE head[54];
    if (fread(head, 1, 54, f) == 54 && head[0] == 'B' && head[28] == 24) {
        picture_w = (int)word(head + 18);
        picture_h = (int)word(head + 22);
        int stride = (picture_w * 3 + 3) & ~3;
        BYTE *rows = picture_w > 0 && picture_h > 0 && picture_w <= 4096 && picture_h <= 4096 ? malloc((size_t)stride * picture_h) : NULL;
        if (rows && !fseek(f, (long)word(head + 10), SEEK_SET) && fread(rows, 1, (size_t)stride * picture_h, f) == (size_t)stride * picture_h) {
            /* a BMP stores the bottom row first; the picture is drawn from its first row downwards */
            BYTE *swap = malloc((size_t)stride);
            for (int y = 0; swap && y < picture_h / 2; ++y) {
                BYTE *a = rows + (size_t)y * stride, *b = rows + (size_t)(picture_h - 1 - y) * stride;
                memcpy(swap, a, (size_t)stride);
                memcpy(a, b, (size_t)stride);
                memcpy(b, swap, (size_t)stride);
            }
            free(swap);
            glGenTextures(1, &picture_tex);
            glBindTexture(GL_TEXTURE_2D, picture_tex);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, picture_w, picture_h, 0, 0x80E0 /* BGR */, GL_UNSIGNED_BYTE, rows);
        }
        free(rows);
    }
    fclose(f);
}

/* ---------- large text ---------- */

static void big_font(void)
{
    const int atlas = 1024;
    HDC dc = CreateCompatibleDC(NULL);
    BITMAPINFO bi = {{sizeof(BITMAPINFOHEADER), atlas, -atlas, 1, 32, BI_RGB}};
    unsigned *bits = NULL;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    SelectObject(dc, bmp);
    memset(bits, 0, (size_t)atlas * atlas * 4);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, 0xffffff);
    int x = 1, y = 1;
    static const int sizes[2] = {26, 64};
    for (int f = 0; f < 2; ++f) {
        HFONT font = CreateFontW(-sizes[f], 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        HGDIOBJ old = SelectObject(dc, font);
        TEXTMETRICW tm;
        GetTextMetricsW(dc, &tm);
        big_h[f] = tm.tmHeight;
        if (x > 1) {
            x = 1;
            y += big_h[0] + 2;
        }
        for (int c = 32; c < 256; ++c) {
            if (c >= 127 && c < 160)
                continue;
            wchar_t ch = (wchar_t)c;
            SIZE s;
            GetTextExtentPoint32W(dc, &ch, 1, &s);
            if (x + s.cx + 2 > atlas) {
                x = 1;
                y += big_h[f] + 2;
            }
            TextOutW(dc, x, y, &ch, 1);
            big[f][c].u0 = (float)x / atlas;
            big[f][c].v0 = (float)y / atlas;
            big[f][c].u1 = (float)(x + s.cx) / atlas;
            big[f][c].v1 = (float)(y + big_h[f]) / atlas;
            big[f][c].w = s.cx;
            x += s.cx + 3;
        }
        SelectObject(dc, old);
        DeleteObject(font);
        y += big_h[f] + 2;
        x = 1;
    }
    GdiFlush();
    unsigned char *alpha = malloc((size_t)atlas * atlas);
    for (int i = 0; alpha && i < atlas * atlas; ++i)
        alpha[i] = (unsigned char)((bits[i] >> 8) & 255);
    glGenTextures(1, &big_texture);
    glBindTexture(GL_TEXTURE_2D, big_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA, atlas, atlas, 0, GL_ALPHA, GL_UNSIGNED_BYTE, alpha);
    free(alpha);
    DeleteObject(bmp);
    DeleteDC(dc);
}

static int big_width(int f, const char *text)
{
    int w = 0;
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p)
        w += big[f][*p].w;
    return w;
}

static void big_text(int f, int x, int y, uint32_t color, const char *text)
{
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, big_texture);
    glColor4ub((color >> 16) & 255, (color >> 8) & 255, color & 255, color >> 24);
    glBegin(GL_QUADS);
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        int w = big[f][*p].w;
        glTexCoord2f(big[f][*p].u0, big[f][*p].v0); glVertex2i(x, y);
        glTexCoord2f(big[f][*p].u1, big[f][*p].v0); glVertex2i(x + w, y);
        glTexCoord2f(big[f][*p].u1, big[f][*p].v1); glVertex2i(x + w, y + big_h[f]);
        glTexCoord2f(big[f][*p].u0, big[f][*p].v1); glVertex2i(x, y + big_h[f]);
        x += w;
    }
    glEnd();
    glDisable(GL_TEXTURE_2D);
}

/* ---------- playing ---------- */

BOOL record_open(const wchar_t *script, const wchar_t *video, int w, int h)
{
    video_w = w & ~1;
    video_h = h & ~1;
    wchar_t full[ED_PATH];
    GetFullPathNameW(script, ED_PATH, full, NULL);
    wchar_t *slash = wcsrchr(full, L'\\');
    if (slash)
        *slash = 0;
    wcscpy_s(script_dir, ED_PATH, full);
    pixels = malloc((size_t)video_w * video_h * 4);
    if (!pixels || !load_script(script) || !video_open(video)) {
        ed_log("recording could not start (script or video file)");
        return FALSE;
    }
    big_font();
    recording = TRUE;
    return TRUE;
}

static void button(int b, BOOL down)
{
    mouse.down[b] = down;
    if (down) {
        mouse.pressed[b] = TRUE;
        ripple = 14;
    } else {
        mouse.released[b] = TRUE;
    }
}

static void point(float x, float y)
{
    mouse.dx = (int)x - mouse.x;
    mouse.dy = (int)y - mouse.y;
    mouse.x = (int)x;
    mouse.y = (int)y;
}

/* Does the next bit of the script before a frame is drawn. FALSE when the script has ended. */
BOOL record_before(void)
{
    ui_mods = 0;
    mouse.dx = mouse.dy = 0;
    while (step_at < nsteps) {
        Step *s = &steps[step_at];
        if (!step_frame) {
            step_frames = (int)(s->c * FPS + 0.5f);
            from_x = (float)mouse.x;
            from_y = (float)mouse.y;
        }
        float t = step_frames > 0 ? (float)(step_frame + 1) / step_frames : 1.0f;
        float smooth = t * t * (3 - 2 * t);
        Camera *c = &panes[0].cam;
        BOOL done = FALSE;
        if (!strcmp(s->kind, "wait")) {
            done = ++step_frame >= step_frames;
        } else if (!strcmp(s->kind, "move")) {
            point(from_x + (s->a - from_x) * smooth, from_y + (s->b - from_y) * smooth);
            done = ++step_frame >= step_frames;
        } else if (!strcmp(s->kind, "drag")) {
            if (!step_frame)
                button(s->button, TRUE);
            else
                point(from_x + (s->a - from_x) * smooth, from_y + (s->b - from_y) * smooth);
            done = ++step_frame > step_frames;
            if (done)
                button(s->button, FALSE);
        } else if (!strcmp(s->kind, "orbit") || !strcmp(s->kind, "look")) {
            float per = 1.0f / (step_frames > 0 ? step_frames : 1);
            if (!strcmp(s->kind, "orbit"))
                view_orbit(c, s->a * per, s->b * per);
            else
                view_look(c, s->a * per, s->b * per);
            done = ++step_frame >= step_frames;
        } else if (!strcmp(s->kind, "fly")) {
            view_fly(c, 1.0f / FPS, s->a, s->b, 0);
            done = ++step_frame >= step_frames;
        } else if (!strcmp(s->kind, "zoom")) {
            view_zoom(c, s->a / (step_frames > 0 ? step_frames : 1));
            done = ++step_frame >= step_frames;
        } else if (!strcmp(s->kind, "wheel")) {
            /* the mouse wheel where the pointer is: a list or panel scrolls, one notch every few frames */
            int notches = (int)fabsf(s->a);
            if (step_frame % 5 == 0 && step_frame / 5 < notches)
                mouse.wheel = s->a > 0 ? 1 : -1;
            done = ++step_frame >= notches * 5;
        } else if (!strcmp(s->kind, "press")) {
            button(s->button, TRUE);
            done = TRUE;
        } else if (!strcmp(s->kind, "release")) {
            button(s->button, FALSE);
            done = TRUE;
        } else if (!strcmp(s->kind, "click")) {
            if (!step_frame) {
                button(s->button, TRUE);
                ++step_frame;
                return TRUE;
            }
            button(s->button, FALSE);
            done = TRUE;
        } else if (!strcmp(s->kind, "cmd")) {
            cmd_exec(s->text);
            done = TRUE;
        } else if (!strcmp(s->kind, "key")) {
            cmd_key(s->text);
            done = TRUE;
        } else if (!strcmp(s->kind, "caption")) {
            snprintf(caption, sizeof(caption), "%s", s->text);
            done = TRUE;
        } else if (!strcmp(s->kind, "title")) {
            char *bar = strchr(s->text, '|');
            snprintf(title, sizeof(title), "%.*s", bar ? (int)(bar - s->text) : (int)strlen(s->text), s->text);
            snprintf(subtitle, sizeof(subtitle), "%s", bar ? bar + 1 : "");
            done = TRUE;
        } else if (!strcmp(s->kind, "say")) {
            speak(++voices);
            done = TRUE;
        } else if (!strcmp(s->kind, "listen")) {
            ++step_frame;
            done = !voice || voice_at >= voice_n ? step_frame >= step_frames + 1 : FALSE;
            if (voice && voice_at < voice_n)
                step_frame = 0;
        } else if (!strcmp(s->kind, "mark")) {
            const char *q = s->text;
            mark_x = (int)word_float(&q, -1);
            mark_y = (int)word_float(&q, 0);
            mark_w = (int)word_float(&q, 0);
            mark_h = (int)word_float(&q, 0);
            while (*q == ' ')
                ++q;
            snprintf(mark_label, sizeof(mark_label), "%s", mark_x >= 0 ? q : "");
            done = TRUE;
        } else if (!strcmp(s->kind, "chapter")) {
            snprintf(chapter, sizeof(chapter), "%s", s->text);
            done = TRUE;
        } else if (!strcmp(s->kind, "picture")) {
            picture_load(s->text);
            done = TRUE;
        } else if (!strcmp(s->kind, "still")) {
            MultiByteToWideChar(CP_UTF8, 0, s->text, -1, still_name, ED_PATH);
            done = TRUE;
        } else {
            ed_log("record: unknown step '%s'", s->kind);
            done = TRUE;
        }
        if (done) {
            ++step_at;
            step_frame = 0;
        }
        /* steps that take no time run together; the others end this frame's turn */
        if (!done || strcmp(s->kind, "cmd") == 0 || strcmp(s->kind, "wait") == 0 || strcmp(s->kind, "move") == 0 || strcmp(s->kind, "drag") == 0 ||
            strcmp(s->kind, "orbit") == 0 || strcmp(s->kind, "look") == 0 || strcmp(s->kind, "fly") == 0 || strcmp(s->kind, "zoom") == 0 ||
            strcmp(s->kind, "press") == 0 || strcmp(s->kind, "release") == 0 || strcmp(s->kind, "click") == 0 || strcmp(s->kind, "key") == 0 ||
            strcmp(s->kind, "still") == 0 || strcmp(s->kind, "listen") == 0 || strcmp(s->kind, "wheel") == 0)
            return TRUE;
    }
    return FALSE;
}

static void arrow(float x, float y)
{
    static const float shape[7][2] = {{0, 0}, {0, 22}, {5, 17}, {9, 26}, {13, 24}, {9, 16}, {16, 16}};
    glColor4f(1, 1, 1, 1);
    glBegin(GL_POLYGON);
    glVertex2f(x, y); glVertex2f(x, y + 22); glVertex2f(x + 5, y + 17); glVertex2f(x + 9, y + 16);
    glEnd();
    glBegin(GL_POLYGON);
    glVertex2f(x, y); glVertex2f(x + 9, y + 16); glVertex2f(x + 16, y + 16);
    glEnd();
    glBegin(GL_POLYGON);
    glVertex2f(x + 5, y + 17); glVertex2f(x + 9, y + 26); glVertex2f(x + 13, y + 24); glVertex2f(x + 9, y + 16);
    glEnd();
    glColor4f(0, 0, 0, 1);
    glLineWidth(1.4f);
    glBegin(GL_LINE_LOOP);
    for (int i = 0; i < 7; ++i)
        glVertex2f(x + shape[i][0], y + shape[i][1]);
    glEnd();
    glLineWidth(1.0f);
}

static void read_frame(void)
{
    glReadBuffer(GL_BACK);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, video_w, video_h, GL_BGRA_, GL_UNSIGNED_BYTE, pixels);
}

/* A picture of the editor as it is, without captions or pointer. */
static void save_still(void)
{
    read_frame();
    BYTE *rgb = malloc((size_t)video_w * video_h * 3);
    if (rgb) {
        for (int i = 0; i < video_w * video_h; ++i) {
            rgb[i * 3] = pixels[i * 4 + 2];
            rgb[i * 3 + 1] = pixels[i * 4 + 1];
            rgb[i * 3 + 2] = pixels[i * 4];
        }
        bmp_write(still_name, rgb, video_w, video_h, TRUE);
        free(rgb);
    }
    still_name[0] = 0;
}

/* Draws the captions and the pointer over the finished frame and adds it to the video. */
void record_after(void)
{
    ui_mode_2d();
    if (still_name[0])
        save_still();
    if (title[0]) {
        ui_fill(0, 0, video_w, video_h, 0xb0080a10);
        big_text(1, (video_w - big_width(1, title)) / 2, video_h / 2 - big_h[1], 0xffe8c060, title);
        big_text(0, (video_w - big_width(0, subtitle)) / 2, video_h / 2 + 16, 0xffe8ecf4, subtitle);
    } else {
        if (picture_tex) {
            int x = (video_w - 352 + 128 - picture_w) / 2, y = (video_h - picture_h) / 2 - 30;
            ui_fill(x - 10, y - 10, picture_w + 20, picture_h + 20, 0xc0000000);
            ui_image(x, y, picture_w, picture_h, picture_tex);
        }
        if (chapter[0]) {
            ui_fill(136, 48, big_width(0, chapter) + 28, big_h[0] + 12, 0xe0101420);
            ui_fill(136, 48, 5, big_h[0] + 12, 0xffe0b050);
            big_text(0, 152, 54, 0xffe8c060, chapter);
        }
        if (mark_label[0] || mark_w > 0) {
            float pulse = 0.65f + 0.35f * (float)sin(frames_done * 0.25);
            glColor4f(1.0f, 0.8f, 0.25f, pulse);
            glLineWidth(3.0f);
            glBegin(GL_LINE_LOOP);
            glVertex2i(mark_x - 3, mark_y - 3); glVertex2i(mark_x + mark_w + 3, mark_y - 3);
            glVertex2i(mark_x + mark_w + 3, mark_y + mark_h + 3); glVertex2i(mark_x - 3, mark_y + mark_h + 3);
            glEnd();
            glLineWidth(1.0f);
            if (mark_label[0]) {
                int w = big_width(0, mark_label) + 20, h = big_h[0] + 8;
                int x = mark_x < video_w / 2 ? mark_x + mark_w + 14 : mark_x - w - 14;
                int y = mark_y + mark_h / 2 - h / 2;
                if (mark_w > 300) {
                    x = mark_x + (mark_w - w) / 2;
                    y = mark_y + mark_h + 10;
                }
                y = y < 4 ? 4 : y + h > video_h - 4 ? video_h - h - 4 : y;
                ui_fill(x, y, w, h, 0xf0e0b050);
                big_text(0, x + 10, y + 4, 0xff141414, mark_label);
            }
        }
        if (mouse.x >= 0 && mouse.y >= 0) {
            if (ripple > 0) {
                float r = (15 - ripple) * 2.2f;
                glColor4f(1.0f, 0.82f, 0.3f, ripple / 15.0f);
                glLineWidth(2.5f);
                glBegin(GL_LINE_LOOP);
                for (int i = 0; i < 32; ++i)
                    glVertex2f(mouse.x + cosf(i * 0.19635f) * r, mouse.y + sinf(i * 0.19635f) * r);
                glEnd();
                glLineWidth(1.0f);
                --ripple;
            }
            arrow((float)mouse.x, (float)mouse.y);
        }
        if (caption[0]) {
            int w = big_width(0, caption) + 44, h = big_h[0] + 20;
            int x = (video_w - 352 + 128 - w) / 2, y = video_h - 130;
            if (x < 8)
                x = 8;
            ui_fill(x, y, w, h, 0xe0101420);
            ui_frame(x, y, w, h, 0xffe0b050);
            big_text(0, x + 22, y + 10, 0xfff4f6fa, caption);
        }
    }
    read_frame();
    if (!video_frame(pixels))
        ed_log("record: a frame could not be written");
    audio_frame();
    ++frames_done;
}

void record_close(void)
{
    if (writer) {
        IMFSinkWriter_Finalize(writer);
        IMFSinkWriter_Release(writer);
        writer = NULL;
        MFShutdown();
        CoUninitialize();
    }
    ed_log("video written: %.1f seconds%s", clock_100ns / 10000000.0, with_audio ? ", with narration" : "");
    free(voice);
    voice = NULL;
    free(steps);
    free(pixels);
    steps = NULL;
    pixels = NULL;
    recording = FALSE;
}
