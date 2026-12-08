#ifndef AC1MOD_DAT_H
#define AC1MOD_DAT_H

#include <windows.h>
#include <stdint.h>

/* An October 1999 portal.dat held in memory: records are chains of 1024-byte blocks,
   found through a B-tree directory whose root is named in the header. */
enum { DAT_HEADER = 0x12c, DAT_BRANCHES = 62, DAT_ENTRY = 12, DAT_NODE = 984,
       DAT_LIMIT = 512 * 1024 * 1024 };

typedef struct {
    BYTE *image;
    uint32_t block, used, capacity;
} Dat;

typedef struct {
    uint32_t head, size, node, index;
} Entry;

uint32_t word(const BYTE *data);
void put_word(BYTE *data, uint32_t value);

BOOL dat_load(Dat *dat, const wchar_t *path);
BOOL dat_save(Dat *dat, const wchar_t *path);
void dat_free(Dat *dat);

BOOL dat_valid(const Dat *dat, uint32_t position);
/* Copy a chain out of, or back into, the blocks that already hold it. */
BOOL dat_read(const Dat *dat, uint32_t head, BYTE *out, uint32_t length);
BOOL dat_write(Dat *dat, uint32_t head, const BYTE *data, uint32_t length);

BOOL dat_find(const Dat *dat, uint32_t id, Entry *entry);
/* A malloc'd copy of a record, or NULL. */
BYTE *dat_get(const Dat *dat, uint32_t id, uint32_t *size);
/* Replace a record (a new chain when it grows or shrinks) or add one that does not exist yet. */
BOOL dat_put(Dat *dat, uint32_t id, const BYTE *data, uint32_t size);
/* Every id the directory holds from low to high, in order, as a list the caller frees. */
BOOL dat_ids(const Dat *dat, uint32_t low, uint32_t high, uint32_t **ids, uint32_t *count);

#endif
