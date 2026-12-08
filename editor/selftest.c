/* A check of the editor's own data layer that needs no window: WorldCraft2.exe --selftest. */
#include "ed.h"
#include "app.h"

static int failures;

static BOOL selftest_put(Dat *dat, WriteList *list, uint32_t id, const BYTE *data, uint32_t size)
{
    BYTE *copy = malloc(size);
    if (list->n == list->cap) {
        int more = list->cap ? list->cap * 2 : 512;
        Written *grown = realloc(list->w, (size_t)more * sizeof(Written));
        if (!grown) {
            free(copy);
            return FALSE;
        }
        list->w = grown;
        list->cap = more;
    }
    if (!copy || !dat_put(dat, id, data, size)) {
        free(copy);
        return FALSE;
    }
    memcpy(copy, data, size);
    list->w[list->n++] = (Written){id, size, copy};
    return TRUE;
}

static void check(BOOL ok, const char *what)
{
    ed_log("%s: %s", ok ? "ok  " : "FAIL", what);
    failures += !ok;
}

int app_selftest(const wchar_t *command_line)
{
    (void)command_line;
    DeleteFileA(ed.log_path);
    DWORD start = GetTickCount();
    BOOL loaded = world_load();
    check(loaded, "the world loads");
    if (!loaded)
        return 1;
    ed_log("loaded in %lu ms", GetTickCount() - start);
    check(!ed.damaged, "the game's directories are in order");
    const wchar_t *dump = wcsstr(command_line, L"--dump-scenery");
    if (dump) {
        unsigned id = (unsigned)wcstoul(dump + 15, NULL, 16);
        Block *b = block_find(id >> 8 & 255, id & 255);
        if (b) {
            int n = 0;
            const void *list = scenery_get(b, &n);
            ed_log("scenery of landblock %04X: %d plants, road width %.1f m", id, n, ed.region.road_width);
            struct { uint32_t model; int count; } hist[64] = {{0}};
            int nh = 0;
            for (int i = 0; i < n; ++i) {
                uint32_t model;
                V3 at;
                float scale;
                Q4 rot;
                scenery_item(list, i, &model, &at, &scale, &rot);
                int k = 0;
                while (k < nh && hist[k].model != model)
                    ++k;
                if (k == nh && nh < 64)
                    hist[nh++].model = model;
                if (k < 64)
                    ++hist[k].count;
            }
            for (int k = 0; k < nh; ++k)
                ed_log("  model %08x x %d", hist[k].model, hist[k].count);
            for (uint32_t k = 0; k < ed.region.nscene_types; ++k) {
                const BYTE *rec = ed.region.raw + ed.region.scene_type_at[k];
                uint32_t count = word(rec + 4);
                char ids[200] = "";
                for (uint32_t s = 0; s < count && s < 8; ++s)
                    snprintf(ids + strlen(ids), sizeof(ids) - strlen(ids), "%08x ", word(rec + 8 + s * 4));
                ed_log("scene type %2u: sound %u, %u scenes: %s", k, word(rec), count, ids);
            }
            scenery_dump(18);
            int shown = 0;
            for (int i = 0; i < 8 && shown < 12; ++i)
                for (int j = 0; j < 8 && shown < 12; j += 3) {
                    uint16_t w = b->terrain[i * 9 + j];
                    int type = (w >> 2) & 31, slot = (w >> 11) & 31;
                    uint32_t st = type < ed.region.nterrain ? ed.region.terrain[type].scene[slot] : 999;
                    uint32_t scenes = st < ed.region.nscene_types ? word(ed.region.raw + ed.region.scene_type_at[st] + 4) : 0;
                    ed_log("  cell %d,%d: ground %s slot %d -> scene type %u with %u scenes", i, j, terrain_name(type), slot, st, scenes);
                    ++shown;
                }
        }
    }
    if (wcsstr(command_line, L"--dump-region")) {
        const Region *r = &ed.region;
        ed_log("region %08x: %u bytes, ground types end at %u", ed.region_id, r->size, r->terrain_end);
        for (uint32_t at = r->terrain_end; at < r->size && at < r->terrain_end + 4096; at += 32) {
            char line[200] = "";
            for (uint32_t k = 0; k < 32 && at + k < r->size; ++k)
                snprintf(line + strlen(line), sizeof(line) - strlen(line), "%02x%s", r->raw[at + k], k % 4 == 3 ? " " : "");
            ed_log("%6u: %s", at, line);
        }
    }
    check(ed.nblocks > 100, "landblocks with terrain were found");
    check(ed.ninfo >= 5, "static object records were found");
    ed_log("%d landblocks, %d static records, region parse of the software sky: %s", ed.nblocks, ed.ninfo,
           ed.region_soft.raw ? "ok" : "failed");
    check(ed.region.nterrain >= 20 && ed.region.nweather >= 5, "terrain types and weather groups were found");
    check(ed.region.table[0] == 0.0f && ed.region.table[255] > 600.0f, "the height table runs from 0 up");
    BOOL round_trip = TRUE;
    for (int i = 0; i < 256; ++i)
        round_trip = round_trip && table_index(table_height(i)) == i;
    check(round_trip, "every height number maps to itself and back");
    for (int i = 0; i < ed.region.nterrain; ++i)
        ed_log("terrain type %2d: %-18s color %08x slot0 scene type %u", i, ed.region.terrain[i].name,
               ed.region.terrain[i].color, ed.region.terrain[i].scene[0]);
    /* the game's own tables: ground textures, blend masks, and the cell cut and scenery recipes */
    check(ed.ground.ok && ed.ground.ndesc >= 33 && ed.ground.ncorner == 4 && ed.ground.nside == 1 && ed.ground.nroad == 3, "the ground texture tables were read");
    check(ground_desc(32) != NULL && ground_desc(1) != NULL, "the road and grass textures are named");
    int diagonals = 0;
    for (int i = 0; i < 64; ++i)
        diagonals += cell_split(0xa9, 0xb4, i % 8, i / 8);
    check(diagonals > 10 && diagonals < 54, "the cell cuts are a mixture, as the game's are");
    Block *forest = block_find(0xac, 0xb5);
    int plants = 0;
    if (forest)
        scenery_get(forest, &plants);
    ed_log("scenery in landblock ACB5: %d plants", plants);
    check(plants > 20, "the scenery recipe plants a forest where the data says so");
    Weather *w = &ed.region.weather[0];
    ed_log("weather 0 '%s' chance %.1f, %d bands", w->name, w->chance, w->nbands);
    for (int i = 0; i < w->nbands; ++i)
        ed_log("  band %.2f sun %.2f heading %.3f pitch %.3f ambient %.2f fog %.0f-%.0f sun %08x amb %08x fog %08x mode %u",
               w->band[i].begin, w->band[i].sun, w->band[i].heading, w->band[i].pitch, w->band[i].ambient,
               w->band[i].fog_min, w->band[i].fog_max, w->band[i].sun_color, w->band[i].ambient_color,
               w->band[i].fog_color, w->band[i].fog_mode);
    Block *b = &ed.blocks[0];
    float z = 0;
    check(terrain_sample(b->x * BLOCK_METERS + 10, b->y * BLOCK_METERS + 10, &z), "land can be sampled inside a block");
    ed_log("block %04x: first height %u, sample z %.2f", b->id, b->height[0], z);
    int counts[4] = {0}, shown = 0, good = 0, bad = 0;
    DWORD mesh_start = GetTickCount();
    for (int i = 0; i < ed.nobj; ++i) {
        ++counts[ed.obj[i].source & 3];
        if (ed.obj[i].model && shown < 4000) {
            ++shown;
            Mesh *m = mesh_get(ed.obj[i].model);
            m ? ++good : ++bad;
        }
    }
    ed_log("objects: %d from the database, %d static, %d buildings; meshes: %d drawn, %d not (%lu ms)", counts[0],
           counts[1], counts[2], good, bad, GetTickCount() - mesh_start);
    check(counts[1] + counts[2] > 100, "static objects and buildings were read");
    check(good > 0, "meshes can be built");
    int textured = 0, cutouts = 0, hulls = 0, seen = 0;
    for (int i = 0; i < ed.nobj && seen < 4000; ++i) {
        Mesh *m = ed.obj[i].model ? mesh_get(ed.obj[i].model) : NULL;
        if (!m)
            continue;
        ++seen;
        hulls += m->hull;
        BOOL tex = FALSE, clip = FALSE;
        for (int k = 0; k < m->nbatch; ++k) {
            tex = tex || m->batch[k].tex != 0;
            clip = clip || m->batch[k].clip != 0;
        }
        textured += tex;
        cutouts += clip;
    }
    ed_log("of %d objects: %d models with textures, %d with cut-outs, %d drawn from their collision shape", seen, textured, cutouts, hulls);
    check(textured > seen * 3 / 4, "most models are drawn with their textures");
    /* writing: grow, shrink and add many records in a copy of each archive, then check every record.
       cell.dat's directory pages cover several small blocks, which once broke exactly this. */
    for (int which = 0; which < 2; ++which) {
        const Dat *original = which ? &ed.portal : &ed.cell;
        Dat copy = *original;
        copy.image = malloc(original->capacity);
        uint32_t *ids = NULL, count = 0;
        WriteList list = {0};
        BOOL ok = copy.image && dat_ids(original, 0, 0xffffffffu, &ids, &count);
        if (ok) {
            memcpy(copy.image, original->image, original->used);
            uint32_t stride = count / 700 + 1, changed = 0, added = 0;
            BYTE data[512];
            for (uint32_t i = 0; i < count && ok; i += stride) {
                uint32_t n = 16 + (i / stride % 37) * 12;
                for (uint32_t k = 0; k < n; ++k)
                    data[k] = (BYTE)(ids[i] + k);
                ok = selftest_put(&copy, &list, ids[i], data, n);
                changed += ok;
            }
            for (uint32_t k = 0; k < 400 && ok; ++k) {
                uint32_t id = which ? 0x13aa0000u + k * 7 : (k * 157u % 400u) << 16 | 0x7f00u;
                Entry e;
                if (dat_find(original, id, &e))
                    continue;
                for (uint32_t j = 0; j < 40; ++j)
                    data[j] = (BYTE)(k + j);
                ok = selftest_put(&copy, &list, id, data, 40);
                added += ok;
            }
            char problem[200] = "";
            BOOL sound = ok && archive_check(&copy, original, &list, problem, sizeof(problem));
            ed_log("writing %s: %u records rewritten at new sizes, %u added: %s %s", which ? "portal.dat" : "cell.dat", changed, added,
                   sound ? "every record checks out" : "BROKEN", problem);
            check(sound, which ? "a changed portal.dat is intact" : "a changed cell.dat is intact");
        } else {
            check(FALSE, "the archive could be copied");
        }
        writes_free(&list);
        free(ids);
        free(copy.image);
    }
    /* Create your own world, in memory: nothing is written to disk */
    for (int shape = 0; shape < LAND_SHAPES; ++shape) {
        LandPlan plan = {.width = 6 + shape * 3, .length = 5 + shape * 2, .shape = shape, .ground = shape % GROUND_KINDS,
                         .seed = 99u + (uint32_t)shape, .start_x = -1e7f, .start_y = -1e7f};
        BOOL found = land_default_start(&plan);
        Dat cell = ed.cell, portal = ed.portal;
        cell.image = malloc(ed.cell.capacity);
        portal.image = malloc(ed.portal.capacity);
        WriteList cells = {0}, portals = {0};
        char problem[200] = "";
        BOOL ok = found && cell.image && portal.image;
        if (ok) {
            memcpy(cell.image, ed.cell.image, ed.cell.used);
            memcpy(portal.image, ed.portal.image, ed.portal.used);
            float rise = land_height_at(&plan, plan.start_x, plan.start_y), x = 0, y = 0, at = 0;
            ok = land_write_cells(&plan, &cell, &ed.cell, &cells) && archive_check(&cell, &ed.cell, &cells, problem, sizeof(problem)) &&
                 land_write_start(&portal, &portals, plan.start_x, plan.start_y, rise + 0.005f) &&
                 archive_check(&portal, &ed.portal, &portals, problem, sizeof(problem)) && land_read_start(&portal, &x, &y, &at) &&
                 fabsf(x - plan.start_x) < 0.01f && fabsf(y - plan.start_y) < 0.01f && rise > 1.0f;
            int x0, y0, x1, y1;
            land_area(&plan, &x0, &y0, &x1, &y1);
            uint32_t size = 0;
            BYTE *far_block = dat_get(&cell, 0x0000ffffu, &size);     /* far from the land: deep sea at sea level */
            ok = ok && far_block && size == 252 && !word(far_block + 4) && far_block[8 + 162] == 0 &&
                 ((far_block[8] >> 2) & 31) == 20;
            free(far_block);
            ed_log("a new world %d x %d, shape %d: start %.0f,%.0f at %.1f m, %d records written: %s %s", plan.width,
                   plan.length, shape, plan.start_x, plan.start_y, rise, cells.n, ok ? "checks out" : "BROKEN", problem);
        }
        check(ok, "a new world can be made, every record intact");
        writes_free(&cells);
        writes_free(&portals);
        free(cell.image);
        free(portal.image);
    }
    ed_log("database: %s", ed.have_db ? "reachable" : "not reachable (static objects only)");
    world_free();
    return failures ? 1 : 0;
}
