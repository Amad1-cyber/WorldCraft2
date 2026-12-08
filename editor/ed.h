/* WorldCraft2. A native Windows editor for the October 1999 Asheron's Call world: its terrain
   (cell.dat landblocks), static objects and buildings (landblock info records), the server's placed
   objects (read from the world database, exported back as SQL), the sky and weather tables and the
   scenery rules (portal.dat). Edits stay apart from the game: saves and exports go under editor\out, and
   only Update game world (game.c), asked for and confirmed, changes the game. */
#ifndef AC1EDIT_H
#define AC1EDIT_H

#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <wchar.h>
#include "../dat.h"

#define ED_PATH 1024
#define BLOCK_METERS 192.0f
#define CELL_METERS 24.0f
#define PI_F 3.14159265f
#define RAD(d) ((d) * PI_F / 180.0f)
#define DEG(r) ((r) * 180.0f / PI_F)

enum { ROLE_ADMIN = 0, ROLE_EDITOR = 1 };   /* who is signed in */

enum { VERTS = 81, MAX_TYPES = 32, MAX_GROUPS = 16, MAX_BANDS = 16, MAX_LAYERS = 16, MAX_INFOS = 64,
       MAX_BUILDINGS = 24, MAX_SCENE_TYPES = 256, NAME_LEN = 44, TAG_LEN = 24 };

/* ---------- math ---------- */

typedef struct { float x, y, z; } V3;
typedef struct { float w, x, y, z; } Q4;

static inline V3 v3(float x, float y, float z) { V3 v = {x, y, z}; return v; }
static inline V3 vadd(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline V3 vsub(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline V3 vmul(V3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
static inline float vdot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline V3 vcross(V3 a, V3 b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
static inline float vlen(V3 a) { return sqrtf(vdot(a, a)); }
static inline V3 vnorm(V3 a) { float l = vlen(a); return l > 1e-9f ? vmul(a, 1.0f / l) : v3(0, 0, 1); }
static inline float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }

static inline Q4 q4(float w, float x, float y, float z) { Q4 q = {w, x, y, z}; return q; }
static inline Q4 qmul(Q4 a, Q4 b)
{
    return q4(a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
              a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w);
}
static inline Q4 qconj(Q4 a) { return q4(a.w, -a.x, -a.y, -a.z); }
static inline Q4 qnorm(Q4 a)
{
    float l = sqrtf(a.w * a.w + a.x * a.x + a.y * a.y + a.z * a.z);
    return l > 1e-9f ? q4(a.w / l, a.x / l, a.y / l, a.z / l) : q4(1, 0, 0, 0);
}
static inline Q4 qaxis(V3 axis, float angle)
{
    float s = sinf(angle * 0.5f);
    V3 a = vnorm(axis);
    return q4(cosf(angle * 0.5f), a.x * s, a.y * s, a.z * s);
}
static inline V3 qrot(Q4 q, V3 v)
{
    V3 u = v3(q.x, q.y, q.z), t = vmul(vcross(u, v), 2.0f);
    return vadd(vadd(v, vmul(t, q.w)), vcross(u, t));
}
/* Yaw about Z, then pitch about Y, then roll about X (degrees). */
Q4 q_from_euler(float yaw, float pitch, float roll);
void q_to_euler(Q4 q, float *yaw, float *pitch, float *roll);

/* ---------- the region: height table, terrain types, sky and weather ---------- */

typedef struct {
    char name[32];
    uint32_t color;
    uint32_t scene[32];
} TerrainType;

typedef struct {
    float begin, sun, ambient, fog_min, fog_max, heading, pitch;
    uint32_t sun_color, ambient_color, fog_color, fog_mode;
    uint32_t at; /* where the 44 bytes sit in the region record */
} Band;

typedef struct {
    char name[32];
    float chance;
    uint32_t chance_at;
    int nbands;
    Band band[MAX_BANDS];
} Weather;

typedef struct {
    BYTE *raw;
    uint32_t size;
    float table[256];
    int nterrain;
    TerrainType terrain[MAX_TYPES];
    int nweather;
    Weather weather[MAX_GROUPS];
    uint32_t nscene_types, scene_type_at[MAX_SCENE_TYPES];
    uint32_t terrain_end;   /* where the list of ground types ends in the record: the ground texture tables follow */
    float road_width;       /* meters either side of a road's line where the game plants nothing */
} Region;

/* ---------- the ground textures (the region's TexMerge tables) ---------- */

typedef struct { uint32_t code, tex; } AlphaMap;
typedef struct {
    uint32_t type, tex, tiling, max_bright, min_bright, max_sat, min_sat, max_hue, min_hue, detail_tiling, detail_tex;
} GroundDesc;
typedef struct {
    BOOL ok;
    uint32_t base_size;
    int ncorner, nside, nroad, ndesc;
    AlphaMap corner[8], side[8], road[8];
    GroundDesc desc[48];
} Ground;

/* ---------- the land ---------- */

typedef struct {
    uint16_t id; /* x << 8 | y */
    uint8_t x, y;
    uint8_t height[VERTS];    /* index into the region's height table; vertex (i, j) is at i * 9 + j */
    uint16_t terrain[VERTS];  /* bits 0-1 road, 2-6 terrain type, 11-15 scene slot */
    uint32_t flags;
    BYTE raw[272];            /* the record as loaded: the rest of it is kept when saved */
    uint32_t raw_size;
    BYTE sh_height[VERTS];    /* the last committed state, for undo */
    uint16_t sh_terrain[VERTS];
    BOOL stale;               /* the drawing needs rebuilding */
    BOOL created;             /* a landblock added by the editor */
    unsigned list;            /* OpenGL display list, full detail */
    unsigned list_far;        /* the same land at a quarter of the detail */
    uint32_t built;           /* the shading the lists were made for */
    float zmin, zmax;
    void *scenery;            /* the trees, rocks and plants the game would grow here (scenery.c) */
    int nscenery;
} Block;

/* ---------- placed things ---------- */

enum { SRC_DB = 0, SRC_STATIC = 1, SRC_BUILDING = 2, SRC_NEW = 3, SRC_MARK = 4, SRC_ENC = 5 };
enum { OF_DELETED = 1, OF_HIDDEN = 2, OF_LOCKED = 4, OF_SELECTED = 8 };

typedef struct {
    uint32_t guid;      /* database guid, or a number the editor made up */
    uint32_t weenie;    /* database object class, 0 for static things */
    uint32_t model;     /* 0x01.. graphics object or 0x02.. setup */
    uint16_t block;
    uint16_t cell;
    V3 pos;
    Q4 rot;
    float scale;
    uint8_t source, layer;
    uint16_t flags;
    uint32_t parent;    /* guid of the object this one is linked under, 0 for none */
    uint16_t slot;      /* position in its landblock record, for statics */
    uint16_t group;     /* objects sharing a group number are selected together */
    char name[NAME_LEN];
    char tag[TAG_LEN];
} Obj;

typedef struct {
    uint32_t id, setup, type;
    char name[NAME_LEN];
    char klass[40];
} Weenie;

/* One landblock info record as loaded: static objects, then buildings, each kept as raw bytes. */
typedef struct {
    uint16_t block;
    uint32_t cells;
    uint32_t nobjects;
    int nbuildings;
    struct { uint32_t at, size; } building[MAX_BUILDINGS];
    uint32_t tail_at;   /* what follows the buildings */
    BYTE *raw;
    uint32_t size;
    BOOL created;
} Info;

/* ---------- meshes ---------- */

/* The triangles of a mesh that share one surface of the game. */
typedef struct {
    uint32_t tex, pal;  /* texture and palette, 0 for a plain color */
    uint8_t clip;       /* a cut-out: leaves, hair, grates */
    uint8_t rgb[3];     /* the average (or plain) color */
    int first, count;   /* vertices */
} Batch;

typedef struct Mesh {
    uint32_t id;
    int nvert;          /* three per triangle */
    float *pos, *nrm;
    uint8_t *col;       /* red, green, blue for each vertex */
    float *uv;          /* two for each vertex */
    Batch *batch;
    int nbatch;
    BOOL hull;          /* drawn from the collision shape: no drawing data was found */
    V3 bmin, bmax;
    BOOL bad;
    unsigned list, list_flat, list_plain;
    struct Mesh *next;
} Mesh;

Mesh *mesh_get(uint32_t id);
void mesh_free_all(void);

/* ---------- everything the editor holds ---------- */

typedef struct {
    V3 pos;             /* meters, world */
    float yaw, pitch;   /* degrees; yaw 0 looks along +Y (north), pitch 0 is level */
    float fov, speed;
    float dist;         /* orbit distance, or the half-height of an orthographic view in meters */
    V3 target;          /* what an orbit turns about */
    int kind;           /* 0 perspective, 1 top, 2 front, 3 side */
} Camera;

typedef struct {
    wchar_t root[ED_PATH];
    wchar_t cell_path[ED_PATH], portal_path[ED_PATH], out_dir[ED_PATH];
    Dat cell, portal;
    BOOL have_cell, have_portal, have_db;
    Region region;              /* the sky and weather the Direct3D game reads (0x130f0000) */
    Region region_soft;         /* the software renderer's (0x13000000): same land, its own sky */
    Ground ground;              /* ground textures, blend masks and detail textures of the Direct3D region */
    uint32_t region_id;
    Block **at;         /* 65536 entries by landblock number */
    Block *blocks;
    int nblocks, cap_blocks;
    Info *info;
    int ninfo, cap_info;
    Obj *obj, *shadow, *base;   /* current, last committed (for undo), as loaded (for saving the edits) */
    int nobj, cap_obj, nshadow, nbase;
    BYTE *region_base;          /* the region record as loaded */
    uint32_t region_base_size;
    Weenie *weenie;
    int nweenie;
    uint32_t next_guid;
    char layer_name[MAX_LAYERS][24];
    uint32_t layer_color[MAX_LAYERS];
    BOOL layer_visible[MAX_LAYERS], layer_locked[MAX_LAYERS];
    int nlayers;
    char log_path[ED_PATH];
    int nenc_loaded;
    char world_db[48];          /* the world database's name on the LAN server */
    BOOL sandbox;               /* --root named a game folder other than the real one */
    wchar_t game_dir[ED_PATH];  /* the folder with cell.dat and portal.dat */
    wchar_t base_game[ED_PATH]; /* the game folder new worlds are made from */
    wchar_t world_folder[ED_PATH];  /* a world made with Create your own world, or empty */
    int db_port;                /* the chosen world's database, on this computer */
    wchar_t db_ini[ED_PATH];    /* the options file that holds its login (WorldCraft2 never reads it itself) */
    wchar_t db_client[ED_PATH]; /* the mariadb or mysql program that talks to it */
    char world_key[16], world_label[72];
    BOOL world_live, world_update, world_db_forced;
    char user[32];              /* who is signed in */
    int role;                   /* ROLE_ADMIN, or ROLE_EDITOR: a side editor who cannot change the game */
    BOOL test_mode;             /* --shot or --smoke: no sign-in, so only a copy of the game may be changed */
    BOOL damaged;               /* an archive's directory is out of order: restore it before changing anything */
    FILETIME cell_time, portal_time;   /* the game files as they were when read */
    DWORD cell_size, portal_size;
} Ed;

extern Ed ed;

/* ---------- logging ---------- */
void ed_log(const char *format, ...);

/* ---------- world.c ---------- */
BOOL world_load(void);
void world_free(void);
Block *block_find(int bx, int by);
Block *block_create(int bx, int by, int terrain_type, int height_index);
float table_height(int index);
int table_index(float z);
float block_vertex_z(const Block *b, int i, int j);
BOOL terrain_sample(float gx, float gy, float *z);
V3 terrain_normal(float gx, float gy);
BOOL terrain_vertex(int gx, int gy, Block **b, int *i, int *j);
int cell_split(int bx, int by, int cx, int cy);
const char *terrain_name(int type);
Obj *obj_add(const Obj *o);
const Weenie *weenie_find(uint32_t id);
V3 obj_world(const Obj *o);
void obj_set_world(Obj *o, V3 world);
int terrain_type_of(const Block *b, int i);
int vertex_owners(int gx, int gy, Block **out, int *index);
void weenies_sort(void);
void region_dword_set(uint32_t at, uint32_t value);

/* db.c */
BOOL db_ready(void);
const GroundDesc *ground_desc(int type);
BOOL db_query(const char *sql, char **text, size_t *length);
BOOL db_load_weenies(void);
BOOL db_load_instances(void);
BOOL db_load_encounters(void);
BOOL db_exec_file(const wchar_t *file, char *errors, size_t cap);

/* mesh.c uses the world's portal.dat */

#endif
