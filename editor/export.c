/* Files: the project (your edits, kept apart from the game), autosave and crash recovery, the export
   (a modified copy of cell.dat and portal.dat plus a SQL file for the server's database), and the
   heightmap and map images. Nothing here ever writes into the game folder or a database. */
#include "app.h"
#include <time.h>
#include <stdarg.h>

static const char magic[8] = {'A', 'C', '1', 'E', 'P', 'R', 'J', '2'};

void export_dir(wchar_t *out, size_t cap, const char *sub)
{
    wchar_t wide[64];
    MultiByteToWideChar(CP_UTF8, 0, sub, -1, wide, 64);
    swprintf_s(out, cap, L"%ls\\editor", ed.root);
    CreateDirectoryW(out, NULL);
    CreateDirectoryW(ed.out_dir, NULL);     /* editor\out, or the out folder of a made world */
    swprintf_s(out, cap, L"%ls\\%ls", ed.out_dir, wide);
    CreateDirectoryW(out, NULL);
}

static void clean_name(const char *in, char *out, size_t cap)
{
    size_t n = 0;
    for (const char *p = in; *p && n + 1 < cap; ++p)
        if (isalnum((unsigned char)*p) || *p == '-' || *p == '_')
            out[n++] = *p;
    if (!n)
        snprintf(out, cap, "export");
    else
        out[n] = 0;
}

BOOL bmp_write(const wchar_t *path, const BYTE *rgb, int w, int h, BOOL bottom_up)
{
    FILE *f = _wfopen(path, L"wb");
    if (!f)
        return FALSE;
    int stride = (w * 3 + 3) & ~3;
    BITMAPFILEHEADER fh = {0x4d42, (DWORD)(54 + stride * h), 0, 0, 54};
    BITMAPINFOHEADER ih = {sizeof(ih), w, h, 1, 24, BI_RGB, (DWORD)(stride * h), 2835, 2835, 0, 0};
    fwrite(&fh, 1, sizeof(fh), f);
    fwrite(&ih, 1, sizeof(ih), f);
    BYTE *row = calloc((size_t)stride, 1);
    for (int y = 0; row && y < h; ++y) {
        const BYTE *src = rgb + (size_t)(bottom_up ? y : h - 1 - y) * w * 3;
        for (int x = 0; x < w; ++x) {
            row[x * 3] = src[x * 3 + 2];
            row[x * 3 + 1] = src[x * 3 + 1];
            row[x * 3 + 2] = src[x * 3];
        }
        fwrite(row, 1, (size_t)stride, f);
    }
    free(row);
    fclose(f);
    return TRUE;
}

/* ---------- png (stored blocks, so no compressor is needed) ---------- */

static uint32_t crc_table[256];

static uint32_t crc32_of(uint32_t crc, const BYTE *data, size_t n)
{
    if (!crc_table[1])
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k)
                c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
            crc_table[i] = c;
        }
    crc = ~crc;
    for (size_t i = 0; i < n; ++i)
        crc = crc_table[(crc ^ data[i]) & 255] ^ (crc >> 8);
    return ~crc;
}

static void png_chunk(FILE *f, const char *type, const BYTE *data, uint32_t n)
{
    BYTE head[8] = {(BYTE)(n >> 24), (BYTE)(n >> 16), (BYTE)(n >> 8), (BYTE)n, (BYTE)type[0], (BYTE)type[1], (BYTE)type[2], (BYTE)type[3]};
    fwrite(head, 1, 8, f);
    if (n)
        fwrite(data, 1, n, f);
    uint32_t crc = crc32_of(0, (const BYTE *)type, 4);
    crc = crc32_of(crc, data, n);
    BYTE tail[4] = {(BYTE)(crc >> 24), (BYTE)(crc >> 16), (BYTE)(crc >> 8), (BYTE)crc};
    fwrite(tail, 1, 4, f);
}

/* 16-bit grayscale; samples are rows from the top. */
static BOOL png16_write(const wchar_t *path, const uint16_t *samples, int w, int h)
{
    FILE *f = _wfopen(path, L"wb");
    if (!f)
        return FALSE;
    static const BYTE sig[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    fwrite(sig, 1, 8, f);
    BYTE ihdr[13] = {(BYTE)(w >> 24), (BYTE)(w >> 16), (BYTE)(w >> 8), (BYTE)w, (BYTE)(h >> 24), (BYTE)(h >> 16), (BYTE)(h >> 8), (BYTE)h, 16, 0, 0, 0, 0};
    png_chunk(f, "IHDR", ihdr, 13);
    size_t row = 1 + (size_t)w * 2, total = row * h;
    BYTE *raw = malloc(total);
    if (!raw) {
        fclose(f);
        return FALSE;
    }
    for (int y = 0; y < h; ++y) {
        raw[y * row] = 0;
        for (int x = 0; x < w; ++x) {
            uint16_t v = samples[(size_t)y * w + x];
            raw[y * row + 1 + x * 2] = (BYTE)(v >> 8);
            raw[y * row + 2 + x * 2] = (BYTE)v;
        }
    }
    size_t blocks = (total + 65534) / 65535, z_size = 2 + total + blocks * 5 + 4;
    BYTE *z = malloc(z_size);
    if (!z) {
        free(raw);
        fclose(f);
        return FALSE;
    }
    size_t at = 0;
    z[at++] = 0x78;
    z[at++] = 0x01;
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < total; ++i) {
        a = (a + raw[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    for (size_t off = 0; off < total; off += 65535) {
        uint32_t n = (uint32_t)min((size_t)65535, total - off);
        z[at++] = off + n >= total;
        z[at++] = (BYTE)n;
        z[at++] = (BYTE)(n >> 8);
        z[at++] = (BYTE)~n;
        z[at++] = (BYTE)(~n >> 8);
        memcpy(z + at, raw + off, n);
        at += n;
    }
    uint32_t adler = b << 16 | a;
    z[at++] = (BYTE)(adler >> 24);
    z[at++] = (BYTE)(adler >> 16);
    z[at++] = (BYTE)(adler >> 8);
    z[at++] = (BYTE)adler;
    png_chunk(f, "IDAT", z, (uint32_t)at);
    png_chunk(f, "IEND", NULL, 0);
    free(z);
    free(raw);
    fclose(f);
    return TRUE;
}

/* ---------- heightmaps ---------- */

BOOL heightmap_export(const char *name, int x0, int y0, int x1, int y1, char *report, size_t cap)
{
    char clean[48];
    clean_name(name, clean, sizeof(clean));
    wchar_t dir[ED_PATH], wide[64], path[ED_PATH];
    export_dir(dir, ED_PATH, "heightmaps");
    MultiByteToWideChar(CP_UTF8, 0, clean, -1, wide, 64);
    int w = (x1 - x0 + 1) * 8 + 1, h = (y1 - y0 + 1) * 8 + 1;
    uint16_t *samples = malloc((size_t)w * h * sizeof(uint16_t));
    if (!samples) {
        snprintf(report, cap, "out of memory");
        return FALSE;
    }
    for (int row = 0; row < h; ++row)
        for (int col = 0; col < w; ++col) {
            float z = terrain_vz(x0 * 8 + col, y1 * 8 + 8 - row);
            samples[(size_t)row * w + col] = (uint16_t)clampf(z * 64.0f + 0.5f, 0, 65535);
        }
    swprintf_s(path, ED_PATH, L"%ls\\%ls.raw", dir, wide);
    FILE *f = _wfopen(path, L"wb");
    if (f) {
        fwrite(samples, sizeof(uint16_t), (size_t)w * h, f);
        fclose(f);
    }
    swprintf_s(path, ED_PATH, L"%ls\\%ls.png", dir, wide);
    BOOL png = png16_write(path, samples, w, h);
    swprintf_s(path, ED_PATH, L"%ls\\%ls.txt", dir, wide);
    f = _wfopen(path, L"wb");
    if (f) {
        fprintf(f, "heightmap of landblocks %02X%02X to %02X%02X\n%d x %d vertices, one per 24 m, north at the top\n"
                   "16-bit little-endian in the .raw, big-endian in the .png; height in meters = value / 64\n",
                x0, y0, x1, y1, w, h);
        fclose(f);
    }
    free(samples);
    snprintf(report, cap, "heightmap %dx%d written to editor\\out\\heightmaps\\%s (.raw, .png%s)", w, h, clean, png ? "" : " failed");
    return TRUE;
}

static BOOL read_file(const wchar_t *path, BYTE **data, size_t *size)
{
    FILE *f = _wfopen(path, L"rb");
    if (!f)
        return FALSE;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    *data = malloc((size_t)n + 1);
    if (!*data || fread(*data, 1, (size_t)n, f) != (size_t)n) {
        free(*data);
        fclose(f);
        return FALSE;
    }
    fclose(f);
    *size = (size_t)n;
    return TRUE;
}

BOOL heightmap_import(const wchar_t *path, int bx0, int by0, char *report, size_t cap)
{
    BYTE *data;
    size_t size;
    if (!read_file(path, &data, &size)) {
        snprintf(report, cap, "could not read the file");
        return FALSE;
    }
    int w = 0, h = 0;
    float *z = NULL;
    const wchar_t *dot = wcsrchr(path, L'.');
    if (dot && !_wcsicmp(dot, L".bmp") && size > 54 && data[0] == 'B') {
        int off = (int)word(data + 10);
        w = (int)word(data + 18);
        h = (int)word(data + 22);
        int bits = data[28] | data[29] << 8;
        BOOL top_down = h < 0;
        h = abs(h);
        int bytes = bits / 8, stride = (w * bytes + 3) & ~3;
        if ((bits != 8 && bits != 24) || w < 2 || h < 2 || (size_t)off + (size_t)stride * h > size) {
            snprintf(report, cap, "only 8 or 24 bit bitmaps are understood");
            free(data);
            return FALSE;
        }
        z = malloc((size_t)w * h * sizeof(float));
        for (int row = 0; z && row < h; ++row)
            for (int col = 0; col < w; ++col) {
                int file_row = top_down ? row : h - 1 - row; /* row 0 is the northern edge */
                z[(size_t)row * w + col] = data[off + (size_t)file_row * stride + col * bytes] * 2.0f;
            }
    } else {
        int side = (int)(sqrt((double)(size / 2)) + 0.5);
        if (side < 2 || (size_t)side * side * 2 != size) {
            snprintf(report, cap, "a .raw file must be a square of 16-bit values (this one has %zu bytes)", size);
            free(data);
            return FALSE;
        }
        w = h = side;
        z = malloc((size_t)w * h * sizeof(float));
        for (size_t i = 0; z && i < (size_t)w * h; ++i)
            z[i] = (float)(data[i * 2] | data[i * 2 + 1] << 8) / 64.0f;
    }
    free(data);
    if (!z) {
        snprintf(report, cap, "out of memory");
        return FALSE;
    }
    int x0 = bx0 * 8, y0 = by0 * 8;
    int wv = min(w, 2041 - x0), hv = min(h, 2041 - y0);
    /* the image's bottom-left pixel lands on the landblock's south-west corner */
    float *flipped = malloc((size_t)wv * hv * sizeof(float));
    for (int row = 0; flipped && row < hv; ++row)
        for (int col = 0; col < wv; ++col)
            flipped[(size_t)row * wv + col] = z[(size_t)(h - 1 - row) * w + col];
    if (flipped)
        terrain_set_heights(x0, y0, wv, hv, flipped);
    free(flipped);
    free(z);
    snprintf(report, cap, "imported %dx%d vertices at landblock %02X%02X", wv, hv, bx0, by0);
    return TRUE;
}

BOOL minimap_export(const char *name)
{
    char clean[48];
    clean_name(name, clean, sizeof(clean));
    wchar_t dir[ED_PATH], wide[64], path[ED_PATH];
    export_dir(dir, ED_PATH, "maps");
    MultiByteToWideChar(CP_UTF8, 0, clean, -1, wide, 64);
    swprintf_s(path, ED_PATH, L"%ls\\%ls.bmp", dir, wide);
    int side = 0;
    BYTE *rgb = map_rgb(&side);
    if (!rgb)
        return FALSE;
    BOOL ok = bmp_write(path, rgb, side, side, TRUE);
    free(rgb);
    return ok;
}

/* ---------- the project ---------- */

static void put(FILE *f, const void *p, size_t n) { fwrite(p, 1, n, f); }
static void put32(FILE *f, uint32_t v) { fwrite(&v, 4, 1, f); }

static BOOL block_edited(const Block *b)
{
    if (b->created)
        return TRUE;
    return memcmp(b->height, b->raw + 8 + 162, VERTS) || memcmp(b->terrain, b->raw + 8, sizeof(b->terrain));
}

static BOOL region_edited(void)
{
    return ed.region_base && ed.region_base_size == ed.region.size && memcmp(ed.region_base, ed.region.raw, ed.region.size);
}

BOOL project_save(const wchar_t *path)
{
    FILE *f = _wfopen(path, L"wb");
    if (!f)
        return FALSE;
    put(f, magic, 8);
    put32(f, (uint32_t)sizeof(Obj));
    put32(f, (uint32_t)ed.nbase);
    uint32_t nb = 0;
    for (int i = 0; i < ed.nblocks; ++i)
        nb += block_edited(&ed.blocks[i]);
    put32(f, nb);
    for (int i = 0; i < ed.nblocks; ++i) {
        const Block *b = &ed.blocks[i];
        if (!block_edited(b))
            continue;
        uint16_t id = b->id;
        put(f, &id, 2);
        uint8_t created = b->created;
        put(f, &created, 1);
        put(f, b->height, VERTS);
        put(f, b->terrain, sizeof(b->terrain));
    }
    uint32_t no = 0;
    for (int i = 0; i < ed.nbase && i < ed.nobj; ++i)
        no += obj_differs(&ed.obj[i], &ed.base[i]);
    put32(f, no);
    for (int i = 0; i < ed.nbase && i < ed.nobj; ++i)
        if (obj_differs(&ed.obj[i], &ed.base[i])) {
            put32(f, (uint32_t)i);
            Obj o = ed.obj[i];
            o.flags &= (uint16_t)~OF_SELECTED;
            put(f, &o, sizeof(o));
        }
    put32(f, (uint32_t)max(ed.nobj - ed.nbase, 0));
    for (int i = ed.nbase; i < ed.nobj; ++i) {
        Obj o = ed.obj[i];
        o.flags &= (uint16_t)~OF_SELECTED;
        put(f, &o, sizeof(o));
    }
    put32(f, region_edited() ? ed.region.size : 0);
    if (region_edited())
        put(f, ed.region.raw, ed.region.size);
    put32(f, (uint32_t)ed.nlayers);
    for (int i = 0; i < ed.nlayers; ++i) {
        put(f, ed.layer_name[i], sizeof(ed.layer_name[i]));
        put32(f, ed.layer_color[i]);
        put32(f, (uint32_t)ed.layer_visible[i] | (uint32_t)ed.layer_locked[i] << 1);
    }
    for (int i = 0; i < 10; ++i) {
        put32(f, bookmark_set[i]);
        put(f, &bookmark[i], sizeof(Camera));
    }
    put(f, &panes[0].cam, sizeof(Camera));
    put(f, &g.tod, sizeof(float));
    put32(f, (uint32_t)g.weather);
    put(f, ed.world_key, sizeof(ed.world_key));
    fclose(f);
    return TRUE;
}

static BOOL take(FILE *f, void *p, size_t n) { return fread(p, 1, n, f) == n; }

BOOL project_load(const wchar_t *path, BOOL merge)
{
    FILE *f = _wfopen(path, L"rb");
    if (!f)
        return FALSE;
    char head[8];
    uint32_t objsize, nbase, nb;
    if (!take(f, head, 8) || memcmp(head, magic, 8) || !take(f, &objsize, 4) || objsize != sizeof(Obj) || !take(f, &nbase, 4) ||
        (!merge && (int)nbase != ed.nbase) || !take(f, &nb, 4)) {
        fclose(f);
        return FALSE;
    }
    int conflicts = 0;
    if (!merge) {
        while (undo_undo()) {}
        undo_clear();
    }
    for (uint32_t i = 0; i < nb; ++i) {
        uint16_t id;
        uint8_t created, height[VERTS];
        uint16_t terrain[VERTS];
        if (!take(f, &id, 2) || !take(f, &created, 1) || !take(f, height, VERTS) || !take(f, terrain, sizeof(terrain))) {
            fclose(f);
            return FALSE;
        }
        Block *b = ed.at[id];
        if (!b && created)
            b = block_create(id >> 8, id & 255, 0, 0);
        if (!b)
            continue;
        if (merge && block_edited(b))
            ++conflicts;
        memcpy(b->height, height, VERTS);
        memcpy(b->terrain, terrain, sizeof(terrain));
        memcpy(b->sh_height, height, VERTS);
        memcpy(b->sh_terrain, terrain, sizeof(terrain));
        b->stale = TRUE;
        map_dirty_block(b);
        block_touch_around(b->x * BLOCK_METERS + 96, b->y * BLOCK_METERS + 96, 96);
    }
    uint32_t no;
    if (!take(f, &no, 4)) {
        fclose(f);
        return FALSE;
    }
    for (uint32_t i = 0; i < no; ++i) {
        uint32_t index;
        Obj o;
        if (!take(f, &index, 4) || !take(f, &o, sizeof(o))) {
            fclose(f);
            return FALSE;
        }
        int at = -1;
        if ((int)index < ed.nbase && ed.obj[index].guid == o.guid && ed.obj[index].source == o.source)
            at = (int)index;
        for (int k = 0; at < 0 && k < ed.nbase; ++k)
            if (ed.obj[k].guid == o.guid && ed.obj[k].source == o.source)
                at = k;
        if (at < 0)
            continue;
        if (merge && obj_differs(&ed.obj[at], &ed.base[at]))
            ++conflicts;
        ed.obj[at] = o;
    }
    uint32_t added;
    if (!take(f, &added, 4)) {
        fclose(f);
        return FALSE;
    }
    for (uint32_t i = 0; i < added; ++i) {
        Obj o;
        if (!take(f, &o, sizeof(o))) {
            fclose(f);
            return FALSE;
        }
        if (merge) {
            BOOL same = FALSE;
            for (int k = ed.nbase; k < ed.nobj && !same; ++k)
                same = ed.obj[k].guid == o.guid && ed.obj[k].source == o.source;
            if (same)
                continue;
        }
        obj_add(&o);
    }
    uint32_t rsize;
    if (take(f, &rsize, 4) && rsize) {
        BYTE *raw = malloc(rsize);
        if (raw && take(f, raw, rsize) && rsize == ed.region.size) {
            memcpy(ed.region.raw, raw, rsize);
            for (int wi = 0; wi < ed.region.nweather; ++wi)
                for (int bi = 0; bi < ed.region.weather[wi].nbands; ++bi) {
                    Band *bd = &ed.region.weather[wi].band[bi];
                    const BYTE *p = ed.region.raw + bd->at;
                    memcpy(&bd->begin, p, 4);
                    memcpy(&bd->sun, p + 4, 4);
                    memcpy(&bd->heading, p + 8, 4);
                    memcpy(&bd->pitch, p + 12, 4);
                    bd->sun_color = word(p + 16);
                    memcpy(&bd->ambient, p + 20, 4);
                    bd->ambient_color = word(p + 24);
                    memcpy(&bd->fog_min, p + 28, 4);
                    memcpy(&bd->fog_max, p + 32, 4);
                    bd->fog_color = word(p + 36);
                }
        }
        free(raw);
    }
    uint32_t nl;
    if (take(f, &nl, 4) && nl <= MAX_LAYERS) {
        for (uint32_t i = 0; i < nl; ++i) {
            char name[24];
            uint32_t color, bits;
            if (!take(f, name, 24) || !take(f, &color, 4) || !take(f, &bits, 4))
                break;
            if ((int)i >= ed.nlayers)
                ed.nlayers = (int)i + 1;
            memcpy(ed.layer_name[i], name, 24);
            ed.layer_color[i] = color;
            if (!merge) {
                ed.layer_visible[i] = bits & 1;
                ed.layer_locked[i] = (bits >> 1) & 1;
            }
        }
        for (int i = 0; i < 10; ++i) {
            uint32_t set;
            Camera c;
            if (!take(f, &set, 4) || !take(f, &c, sizeof(c)))
                break;
            if (!merge || set) {
                bookmark_set[i] = set;
                bookmark[i] = c;
            }
        }
        Camera cam;
        float tod;
        uint32_t weather;
        if (!merge && take(f, &cam, sizeof(cam)) && take(f, &tod, 4) && take(f, &weather, 4)) {
            panes[0].cam = cam;
            g.tod = tod;
            g.weather = (int)weather;
            char made_on[16];
            if (take(f, made_on, sizeof(made_on))) {
                made_on[15] = 0;
                if (made_on[0] && _stricmp(made_on, ed.world_key))
                    app_toast("note: this was saved on the '%s' world, and you are signed in to '%s'", made_on, ed.world_key);
            }
        }
    }
    fclose(f);
    memcpy(ed.shadow, ed.obj, (size_t)ed.nobj * sizeof(Obj));
    ed.nshadow = ed.nobj;
    sel_clear();
    objects_reindex();
    if (merge) {
        project_dirty = TRUE;
        con_print("merge finished with %d places where both projects had changed the same thing", conflicts);
    }
    return TRUE;
}

/* ---------- autosave and recovery ---------- */

static BOOL crashed_last_time;

static void session_path(wchar_t *out, const wchar_t *file)
{
    wchar_t dir[ED_PATH];
    export_dir(dir, ED_PATH, "session");
    swprintf_s(out, ED_PATH, L"%ls\\%ls", dir, file);
}

void project_session_open(void)
{
    wchar_t lock[ED_PATH];
    session_path(lock, L"running.lock");
    crashed_last_time = GetFileAttributesW(lock) != INVALID_FILE_ATTRIBUTES;
    FILE *f = _wfopen(lock, L"wb");
    if (f) {
        fprintf(f, "%lu", GetCurrentProcessId());
        fclose(f);
    }
}

void project_session_close(void)
{
    wchar_t lock[ED_PATH];
    session_path(lock, L"running.lock");
    DeleteFileW(lock);
    if (!project_dirty) {
        wchar_t autosave[ED_PATH];
        session_path(autosave, L"autosave.ac1proj");
        DeleteFileW(autosave);
    }
}

void project_autosave(void)
{
    wchar_t path[ED_PATH];
    session_path(path, L"autosave.ac1proj");
    if (undo_pending())
        undo_commit("Edit");
    if (project_save(path))
        status_set("autosaved");
}

BOOL project_recover(void)
{
    wchar_t path[ED_PATH];
    session_path(path, L"autosave.ac1proj");
    if (!crashed_last_time || GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
        return FALSE;
    if (!app_confirm(L"The editor did not close properly last time, and an autosave was kept. Open it?"))
        return FALSE;
    if (project_load(path, FALSE)) {
        project_dirty = TRUE;
        project_path[0] = 0;
        app_title_changed();
        app_toast("autosave recovered; use Save project to keep it");
        return TRUE;
    }
    return FALSE;
}

void version_save(void)
{
    wchar_t dir[ED_PATH], path[ED_PATH];
    export_dir(dir, ED_PATH, "versions");
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    swprintf_s(path, ED_PATH, L"%ls\\version-%04d%02d%02d-%02d%02d%02d.ac1proj", dir, tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday,
               tm->tm_hour, tm->tm_min, tm->tm_sec);
    if (undo_pending())
        undo_commit("Edit");
    if (project_save(path))
        app_toast("version saved in editor\\out\\versions");
    else
        app_toast("could not save a version");
}

/* ---------- what changed ---------- */

void edit_counts(EditCounts *c)
{
    memset(c, 0, sizeof(*c));
    for (int i = 0; i < ed.nblocks; ++i)
        c->blocks += block_edited(&ed.blocks[i]);
    for (int i = 0; i < ed.nobj; ++i) {
        const Obj *o = &ed.obj[i];
        BOOL is_new = i >= ed.nbase;
        BOOL changed = !is_new && obj_differs(o, &ed.base[i]);
        BOOL live = obj_live(o);
        switch (o->source) {
        case SRC_DB:
            if (is_new && live) ++c->db_added;
            else if (changed && !live) ++c->db_removed;
            else if (changed) ++c->db_changed;
            break;
        case SRC_STATIC: case SRC_NEW:
            if (is_new && live) ++c->stat_added;
            else if (changed && !live) ++c->stat_removed;
            else if (changed) ++c->stat_changed;
            break;
        case SRC_BUILDING:
            if (changed) ++c->bldg_changed;
            break;
        case SRC_ENC:
            if (is_new && live) ++c->enc_added;
            else if (changed && !live) ++c->enc_removed;
            else if (changed) { ++c->enc_added; ++c->enc_removed; }
            break;
        case SRC_MARK:
            if (live && (is_new || changed)) ++c->markers;
            break;
        default:
            break;
        }
    }
    c->sky = region_edited();
}

void bake_report(char *out, size_t cap)
{
    EditCounts c;
    edit_counts(&c);
    snprintf(out, cap,
             "edits: %d landblocks of terrain; placed objects %d changed, %d added, %d removed; static %d changed, %d added, %d removed; "
             "buildings %d moved; markers %d; spawn cells %d added, %d removed; sky %s",
             c.blocks, c.db_changed, c.db_added, c.db_removed, c.stat_changed, c.stat_added, c.stat_removed, c.bldg_changed, c.markers,
             c.enc_added, c.enc_removed, c.sky ? "edited" : "unchanged");
}

/* ---------- the export ---------- */

typedef struct { char *text; size_t n, cap; } Text;

static void tprintf(Text *t, const char *format, ...)
{
    char line[600];
    va_list args;
    va_start(args, format);
    int n = vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    if (n < 0)
        return;
    if (t->n + (size_t)n + 1 > t->cap) {
        t->cap = (t->n + (size_t)n + 1) * 2 + 4096;
        t->text = realloc(t->text, t->cap);
    }
    if (t->text) {
        memcpy(t->text + t->n, line, (size_t)n + 1);
        t->n += (size_t)n;
    }
}

static uint32_t outdoor_cell(const Obj *o)
{
    int cx = (int)clampf(o->pos.x / CELL_METERS, 0, 7), cy = (int)clampf(o->pos.y / CELL_METERS, 0, 7);
    return (uint32_t)o->block << 16 | (uint32_t)(1 + cx * 8 + cy);
}

static void write_frame(BYTE *at, const Obj *o)
{
    memcpy(at, &o->pos, 12);
    float q[4] = {o->rot.w, o->rot.x, o->rot.y, o->rot.z};
    memcpy(at + 12, q, 16);
}

/* A landblock's info record, rebuilt from the objects that are in it now. */
static BYTE *build_info(int block, uint32_t *size_out)
{
    const Info *old = NULL;
    for (int i = 0; i < ed.ninfo; ++i)
        if (ed.info[i].block == block && ed.info[i].raw)
            old = &ed.info[i];
    int n = 0;
    for (int i = 0; i < ed.nobj; ++i)
        if (ed.obj[i].block == block && obj_live(&ed.obj[i]) && (ed.obj[i].source == SRC_STATIC || ed.obj[i].source == SRC_NEW))
            ++n;
    uint32_t blob_at = old ? 12 + old->nobjects * 32 : 0;
    uint32_t blob = old ? old->size - blob_at : 4;
    uint32_t size = 12 + (uint32_t)n * 32 + blob;
    BYTE *r = calloc(size, 1);
    if (!r)
        return NULL;
    put_word(r, ((uint32_t)block << 16) | 0xfffe);
    put_word(r + 4, old ? old->cells : 0);
    put_word(r + 8, (uint32_t)n);
    uint32_t at = 12;
    for (int i = 0; i < ed.nobj; ++i) {
        const Obj *o = &ed.obj[i];
        if (o->block == block && obj_live(o) && (o->source == SRC_STATIC || o->source == SRC_NEW)) {
            put_word(r + at, o->model);
            write_frame(r + at + 4, o);
            at += 32;
        }
    }
    if (old) {
        memcpy(r + at, old->raw + blob_at, blob);
        /* buildings that were moved keep their interiors where they were: only the shell follows */
        for (int i = 0; i < ed.nobj; ++i) {
            const Obj *o = &ed.obj[i];
            if (o->source == SRC_BUILDING && o->block == block && o->slot < old->nbuildings)
                write_frame(r + at + (old->building[o->slot].at - blob_at) + 4, o);
        }
    }
    *size_out = size;
    return r;
}

/* ---- writing records, and proving the new archive is right ---- */

BOOL put_record(Dat *dat, WriteList *list, uint32_t id, const BYTE *data, uint32_t size)
{
    BYTE *copy = malloc(size ? size : 1);
    if (list->n == list->cap) {
        int more = list->cap ? list->cap * 2 : 256;
        Written *grown = realloc(list->w, (size_t)more * sizeof(Written));
        if (grown) {
            list->w = grown;
            list->cap = more;
        }
    }
    if (!copy || list->n == list->cap || !dat_put(dat, id, data, size)) {
        free(copy);
        list->failed = TRUE;
        return FALSE;
    }
    memcpy(copy, data, size);
    list->w[list->n++] = (Written){id, size, copy};
    return TRUE;
}

void writes_free(WriteList *list)
{
    for (int i = 0; i < list->n; ++i)
        free(list->w[i].data);
    free(list->w);
    memset(list, 0, sizeof(*list));
}

static int written_order(const void *a, const void *b)
{
    uint32_t x = ((const Written *)a)->id, y = ((const Written *)b)->id;
    return x < y ? -1 : x > y;
}

/* Does the record hold exactly these bytes? */
static BOOL record_is(const Dat *dat, uint32_t id, const BYTE *data, uint32_t size)
{
    Entry e;
    if (!dat_find(dat, id, &e) || e.size != size)
        return FALSE;
    if (!size)
        return TRUE;
    BYTE *r = malloc(size);
    BOOL same = r && dat_read(dat, e.head, r, size) && !memcmp(r, data, size);
    free(r);
    return same;
}

/* Every record written holds what was written, every other record is byte for byte as before, none is lost
   or invented, and the directory is still in order. The game is never given a file that fails this. */
BOOL archive_check(const Dat *made, const Dat *before, WriteList *list, char *problem, size_t cap)
{
    uint32_t *a = NULL, *b = NULL, na = 0, nb = 0;
    BOOL ok = FALSE;
    BYTE *buffer = NULL;
    uint32_t buffer_size = 0, added = 0;
    if (list->failed) {
        snprintf(problem, cap, "a record could not be written");
        return FALSE;
    }
    qsort(list->w, (size_t)list->n, sizeof(Written), written_order);
    if (!dat_ids(before, 0, 0xffffffffu, &a, &na) || !dat_ids(made, 0, 0xffffffffu, &b, &nb)) {
        snprintf(problem, cap, "the directory cannot be walked");
        goto done;
    }
    for (int i = 0; i < list->n; ++i) {
        Entry e;
        added += !dat_find(before, list->w[i].id, &e);
        if (i && list->w[i].id == list->w[i - 1].id) {
            snprintf(problem, cap, "record %08x was written twice", list->w[i].id);
            goto done;
        }
    }
    if (nb != na + added) {
        snprintf(problem, cap, "it holds %u records where %u were expected", nb, na + added);
        goto done;
    }
    for (uint32_t i = 0; i < nb; ++i) {
        uint32_t id = b[i];
        if (i && id <= b[i - 1]) {
            snprintf(problem, cap, "the directory is out of order at record %08x", id);
            goto done;
        }
        Written key = {id, 0, NULL};
        const Written *w = list->n ? bsearch(&key, list->w, (size_t)list->n, sizeof(Written), written_order) : NULL;
        if (w) {
            if (!record_is(made, id, w->data, w->size)) {
                snprintf(problem, cap, "record %08x does not hold what was written", id);
                goto done;
            }
            continue;
        }
        Entry old;
        if (!dat_find(before, id, &old)) {
            snprintf(problem, cap, "record %08x appeared from nowhere", id);
            goto done;
        }
        if (old.size > buffer_size) {
            BYTE *grown = realloc(buffer, old.size);
            if (!grown)
                goto done;
            buffer = grown;
            buffer_size = old.size;
        }
        if ((old.size && !dat_read(before, old.head, buffer, old.size)) || !record_is(made, id, buffer, old.size)) {
            snprintf(problem, cap, "record %08x changed although it was not edited", id);
            goto done;
        }
    }
    /* every record that was there is found again (the counts agree and none is invented) */
    for (uint32_t i = 0; i < na; ++i) {
        Entry e;
        if (!dat_find(made, a[i], &e)) {
            snprintf(problem, cap, "record %08x was lost", a[i]);
            goto done;
        }
    }
    ok = TRUE;
done:
    free(buffer);
    free(a);
    free(b);
    return ok;
}

/* Writes the changed archive, reads the file back from the disk and checks it; a file that fails is removed. */
BOOL save_checked(Dat *dat, const wchar_t *path, const Dat *before, WriteList *list, char *problem, size_t cap)
{
    Dat made;
    if (list->failed || !dat_save(dat, path) || !dat_load(&made, path)) {
        snprintf(problem, cap, "it could not be written");
        DeleteFileW(path);
        return FALSE;
    }
    BOOL ok = archive_check(&made, before, list, problem, cap);
    dat_free(&made);
    if (!ok)
        DeleteFileW(path);
    return ok;
}

/* ---- database statements ---- */

static uint32_t db_cell_of(const Obj *o, BOOL from_position)
{
    return from_position || o->cell == 0xffff ? outdoor_cell(o) : ((uint32_t)o->block << 16 | o->cell);
}

static void sql_insert_instance(Text *t, const Obj *o, uint32_t cell, int child)
{
    tprintf(t, "INSERT INTO landblock_instance (guid, weenie_Class_Id, obj_Cell_Id, origin_X, origin_Y, origin_Z, angles_W, angles_X, angles_Y, angles_Z, is_Link_Child) VALUES (%u, %u, %u, %.5f, %.5f, %.5f, %.7f, %.7f, %.7f, %.7f, b'%d');\n",
            o->guid, o->weenie, cell, o->pos.x, o->pos.y, o->pos.z, o->rot.w, o->rot.x, o->rot.y, o->rot.z, child);
}

static void sql_update_instance(Text *t, const Obj *o, uint32_t cell, int child)
{
    tprintf(t, "UPDATE landblock_instance SET weenie_Class_Id = %u, obj_Cell_Id = %u, origin_X = %.5f, origin_Y = %.5f, origin_Z = %.5f, angles_W = %.7f, angles_X = %.7f, angles_Y = %.7f, angles_Z = %.7f, is_Link_Child = b'%d' WHERE guid = %u;\n",
            o->weenie, cell, o->pos.x, o->pos.y, o->pos.z, o->rot.w, o->rot.x, o->rot.y, o->rot.z, child, o->guid);
}

static void sql_delete_instance(Text *t, uint32_t guid)
{
    tprintf(t, "DELETE FROM landblock_instance_link WHERE parent_GUID = %u OR child_GUID = %u;\nDELETE FROM landblock_instance WHERE guid = %u;\n", guid, guid, guid);
}

BOOL export_world_ex(const char *name, ExportInfo *info, char *report, size_t cap)
{
    char clean[48];
    clean_name(name, clean, sizeof(clean));
    memset(info, 0, sizeof(*info));
    wchar_t dir[ED_PATH], wide[64], base[ED_PATH], path[ED_PATH];
    export_dir(dir, ED_PATH, "export");
    MultiByteToWideChar(CP_UTF8, 0, clean, -1, wide, 64);
    swprintf_s(base, ED_PATH, L"%ls\\%ls", dir, wide);
    CreateDirectoryW(base, NULL);
    wcscpy_s(info->dir, ED_PATH, base);

    /* a landblock whose object record WorldCraft2 does not understand is never rewritten: that would lose
       whatever is in it */
    uint8_t *dirty = calloc(65536, 1);
    if (!dirty) {
        snprintf(report, cap, "out of memory");
        return FALSE;
    }
    for (int i = 0; i < ed.nobj; ++i) {
        const Obj *o = &ed.obj[i];
        BOOL stat = o->source == SRC_STATIC || o->source == SRC_NEW || o->source == SRC_BUILDING;
        if (!stat)
            continue;
        if (i >= ed.nbase) {
            if (obj_live(o))
                dirty[o->block] = 1;
        } else if (obj_differs(o, &ed.base[i])) {
            dirty[o->block] = 1;
            dirty[ed.base[i].block] = 1;
        }
    }
    for (int b = 0; b < 65536; ++b) {
        Entry e;
        BOOL parsed = FALSE;
        if (!dirty[b] || !dat_find(&ed.cell, ((uint32_t)b << 16) | 0xfffe, &e))
            continue;
        for (int i = 0; i < ed.ninfo && !parsed; ++i)
            parsed = ed.info[i].block == b && ed.info[i].raw;
        if (!parsed) {
            snprintf(report, cap, "landblock %04X keeps its objects in a form WorldCraft2 does not understand, so it will not rewrite it. "
                                  "Undo the objects you changed there. Nothing was written.", b);
            free(dirty);
            return FALSE;
        }
    }

    /* the terrain and the landblock records go into a copy of cell.dat */
    Dat copy = ed.cell;
    copy.image = malloc(ed.cell.capacity);
    if (!copy.image) {
        snprintf(report, cap, "out of memory");
        free(dirty);
        return FALSE;
    }
    memcpy(copy.image, ed.cell.image, ed.cell.used);
    WriteList cells = {0};
    int blocks_written = 0, infos_written = 0;
    for (int i = 0; i < ed.nblocks; ++i) {
        const Block *b = &ed.blocks[i];
        if (!block_edited(b))
            continue;
        BYTE raw[272];
        memcpy(raw, b->raw, b->raw_size);
        put_word(raw, ((uint32_t)b->id << 16) | 0xffff);
        memcpy(raw + 8, b->terrain, sizeof(b->terrain));
        memcpy(raw + 8 + 162, b->height, VERTS);
        if (put_record(&copy, &cells, ((uint32_t)b->id << 16) | 0xffff, raw, b->raw_size))
            ++blocks_written;
    }
    for (int b = 0; b < 65536; ++b) {
        if (!dirty[b])
            continue;
        uint32_t size = 0;
        BYTE *rec = build_info(b, &size);
        if (!rec)
            cells.failed = TRUE;
        else if (put_record(&copy, &cells, ((uint32_t)b << 16) | 0xfffe, rec, size))
            ++infos_written;
        free(rec);
    }
    free(dirty);
    BOOL ok = TRUE;
    char problem[200] = "";
    if (blocks_written || infos_written || cells.failed) {
        swprintf_s(path, ED_PATH, L"%ls\\cell.dat", base);
        ok = save_checked(&copy, path, &ed.cell, &cells, problem, sizeof(problem));
        info->cell_ok = ok;
    }
    free(copy.image);
    writes_free(&cells);
    if (!ok) {
        snprintf(report, cap, "the new cell.dat failed its check (%s) and was thrown away. Nothing in the game was changed.", problem);
        return FALSE;
    }
    BOOL portal_written = FALSE;
    if (region_edited()) {
        Dat pcopy = ed.portal;
        pcopy.image = malloc(ed.portal.capacity);
        WriteList regions = {0};
        if (pcopy.image) {
            memcpy(pcopy.image, ed.portal.image, ed.portal.used);
            put_record(&pcopy, &regions, ed.region_id, ed.region.raw, ed.region.size);
            swprintf_s(path, ED_PATH, L"%ls\\portal.dat", base);
            portal_written = save_checked(&pcopy, path, &ed.portal, &regions, problem, sizeof(problem));
            free(pcopy.image);
        }
        writes_free(&regions);
        if (!portal_written) {
            snprintf(report, cap, "the new portal.dat failed its check (%s) and was thrown away. Nothing in the game was changed.", problem);
            return FALSE;
        }
    }
    info->blocks = blocks_written;
    info->infos = infos_written;
    info->portal = portal_written;

    /* the server's database: a SQL file to read and run, and the file that takes it back */
    Text sql = {0}, csv = {0}, rev_del = {0}, rev_ins = {0}, rev_upd = {0};
    int n_update = 0, n_insert = 0, n_delete = 0, n_enc_add = 0, n_enc_del = 0, n_marker = 0;
    tprintf(&sql, "-- Written by WorldCraft2. Review it, then run it against the world database.\n"
                  "-- Nothing here has been applied until you run it.\nSTART TRANSACTION;\n");
    tprintf(&rev_del, "-- Takes back what world_edits.sql did.\nSTART TRANSACTION;\n");
    for (int i = 0; i < ed.nobj; ++i) {
        const Obj *o = &ed.obj[i];
        BOOL is_new = i >= ed.nbase;
        const Obj *was = is_new ? NULL : &ed.base[i];
        if (o->source == SRC_DB) {
            int child = o->parent ? 1 : (was && was->parent) ? 0 : (int)(o->slot & 1);
            if (is_new) {
                if (!obj_live(o))
                    continue;
                sql_insert_instance(&sql, o, outdoor_cell(o), child);
                if (o->parent)
                    tprintf(&sql, "INSERT INTO landblock_instance_link (parent_GUID, child_GUID) VALUES (%u, %u);\n", o->parent, o->guid);
                sql_delete_instance(&rev_del, o->guid);
                ++n_insert;
            } else if (obj_differs(o, was)) {
                if (!obj_live(o)) {
                    sql_delete_instance(&sql, o->guid);
                    sql_insert_instance(&rev_ins, was, db_cell_of(was, FALSE), (int)(was->slot & 1));
                    if (was->parent)
                        tprintf(&rev_ins, "INSERT INTO landblock_instance_link (parent_GUID, child_GUID) VALUES (%u, %u);\n", was->parent, was->guid);
                    for (int k = 0; k < ed.nbase; ++k)
                        if (ed.base[k].source == SRC_DB && ed.base[k].parent == was->guid && obj_live(&ed.obj[k]))
                            tprintf(&rev_ins, "INSERT INTO landblock_instance_link (parent_GUID, child_GUID) VALUES (%u, %u);\n", was->guid, ed.base[k].guid);
                    ++n_delete;
                } else {
                    sql_update_instance(&sql, o, outdoor_cell(o), child);
                    sql_update_instance(&rev_upd, was, db_cell_of(was, FALSE), (int)(was->slot & 1));
                    if (o->parent != was->parent) {
                        tprintf(&sql, "DELETE FROM landblock_instance_link WHERE child_GUID = %u;\n", o->guid);
                        if (o->parent)
                            tprintf(&sql, "INSERT INTO landblock_instance_link (parent_GUID, child_GUID) VALUES (%u, %u);\n", o->parent, o->guid);
                        tprintf(&rev_upd, "DELETE FROM landblock_instance_link WHERE child_GUID = %u;\n", o->guid);
                        if (was->parent)
                            tprintf(&rev_upd, "INSERT INTO landblock_instance_link (parent_GUID, child_GUID) VALUES (%u, %u);\n", was->parent, o->guid);
                    }
                    ++n_update;
                }
            }
        } else if (o->source == SRC_ENC) {
            if (!is_new && !obj_differs(o, was))
                continue;
            if (!is_new) {
                int cx = (int)(was->pos.x / CELL_METERS), cy = (int)(was->pos.y / CELL_METERS);
                tprintf(&sql, "DELETE FROM encounter WHERE landblock = %u AND cell_X = %d AND cell_Y = %d AND weenie_Class_Id = %u;\n",
                        was->block, cx, cy, was->weenie);
                tprintf(&rev_ins, "INSERT INTO encounter (landblock, weenie_Class_Id, cell_X, cell_Y) VALUES (%u, %u, %d, %d);\n",
                        was->block, was->weenie, cx, cy);
                ++n_enc_del;
            }
            if (obj_live(o)) {
                int cx = (int)(o->pos.x / CELL_METERS), cy = (int)(o->pos.y / CELL_METERS);
                tprintf(&sql, "INSERT INTO encounter (landblock, weenie_Class_Id, cell_X, cell_Y) VALUES (%u, %u, %d, %d);\n", o->block,
                        o->weenie, cx, cy);
                tprintf(&rev_del, "DELETE FROM encounter WHERE landblock = %u AND cell_X = %d AND cell_Y = %d AND weenie_Class_Id = %u;\n",
                        o->block, cx, cy, o->weenie);
                ++n_enc_add;
            }
        } else if (o->source == SRC_MARK && obj_live(o)) {
            if (!csv.n)
                tprintf(&csv, "id,kind,name,world_x,world_y,world_z,radius_m,block,tag,layer,linked_to\n");
            V3 w = obj_world(o);
            tprintf(&csv, "%u,%s,\"%s\",%.2f,%.2f,%.2f,%.1f,%04X,\"%s\",%s,%u\n", o->guid, marker_names[o->weenie < MK_COUNT ? o->weenie : 1],
                    o->name, w.x, w.y, w.z, o->scale, o->block, o->tag, ed.layer_name[o->layer & 15], o->parent);
            ++n_marker;
        }
    }
    tprintf(&sql, "COMMIT;\n-- %d instances changed, %d added, %d removed; %d spawn cells added, %d removed\n", n_update, n_insert, n_delete,
            n_enc_add, n_enc_del);
    tprintf(&rev_upd, "COMMIT;\n");
    info->upd = n_update;
    info->ins = n_insert;
    info->del = n_delete;
    info->enc_add = n_enc_add;
    info->enc_del = n_enc_del;
    info->markers = n_marker;
    swprintf_s(path, ED_PATH, L"%ls\\world_edits.sql", base);
    FILE *f = _wfopen(path, L"wb");
    if (f && sql.text) {
        fwrite(sql.text, 1, sql.n, f);
        fclose(f);
    }
    swprintf_s(path, ED_PATH, L"%ls\\world_revert.sql", base);
    f = _wfopen(path, L"wb");
    if (f) {
        if (rev_del.text)
            fwrite(rev_del.text, 1, rev_del.n, f);
        if (rev_ins.text)
            fwrite(rev_ins.text, 1, rev_ins.n, f);
        if (rev_upd.text)
            fwrite(rev_upd.text, 1, rev_upd.n, f);
        fclose(f);
    }
    if (csv.n) {
        swprintf_s(path, ED_PATH, L"%ls\\markers.csv", base);
        f = _wfopen(path, L"wb");
        if (f) {
            fwrite(csv.text, 1, csv.n, f);
            fclose(f);
        }
    }
    char edits[600];
    bake_report(edits, sizeof(edits));
    swprintf_s(path, ED_PATH, L"%ls\\README.txt", base);
    f = _wfopen(path, L"wb");
    if (f) {
        fprintf(f, "WorldCraft2 export \"%s\"\n\n%s\n\n"
                   "cell.dat: %d landblocks of terrain and %d landblock records rewritten%s.\n"
                   "%s\nworld_edits.sql: %d instances changed, %d added, %d removed; %d spawn cells added, %d removed.\n"
                   "world_revert.sql: takes those database changes back.\n"
                   "markers.csv: %d markers (editor annotations; the 1999 game has no runtime for them).\n\n"
                   "This folder is a copy. To put it into the game, use Update game world in WorldCraft2 (it backs the originals up\n"
                   "and can restore them), or copy the files over your game's own yourself and run world_edits.sql on the world database.\n",
                clean, edits, blocks_written, infos_written, blocks_written || infos_written ? "" : " (none, the land is unchanged)",
                portal_written ? "portal.dat: written with your sky edits." : "portal.dat: not written (the sky was not changed).", n_update,
                n_insert, n_delete, n_enc_add, n_enc_del, n_marker);
        fclose(f);
    }
    free(sql.text);
    free(csv.text);
    free(rev_del.text);
    free(rev_ins.text);
    free(rev_upd.text);
    snprintf(report, cap, "exported to editor\\out\\export\\%s: %d terrain landblocks, %d landblock records, %s, SQL: %d changed / %d added / %d removed, %d spawn cells added / %d removed, %d markers",
             clean, blocks_written, infos_written, portal_written ? "portal.dat" : "portal.dat unchanged", n_update, n_insert, n_delete, n_enc_add,
             n_enc_del, n_marker);
    return ok;
}

BOOL export_world(const char *name, char *report, size_t cap)
{
    ExportInfo info;
    return export_world_ex(name, &info, report, cap);
}
