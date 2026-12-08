#include "dat.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MOST = DAT_BRANCHES - 1, ROOT_AT = DAT_HEADER + 28, SIZE_AT = DAT_HEADER + 8,
       HEADROOM = 48 * 1024 * 1024 };

typedef struct {
    uint32_t branch[DAT_BRANCHES];
    uint32_t count;
    struct { uint32_t id, head, size; } entry[MOST];
} Node;

_Static_assert(sizeof(Node) == DAT_NODE, "directory node layout");

uint32_t word(const BYTE *data)
{
    uint32_t value;
    memcpy(&value, data, sizeof(value));
    return value;
}

void put_word(BYTE *data, uint32_t value)
{
    memcpy(data, &value, sizeof(value));
}

BOOL dat_load(Dat *dat, const wchar_t *path)
{
    *dat = (Dat){0};
    FILE *file = NULL;
    if (_wfopen_s(&file, path, L"rb"))
        return FALSE;
    BOOL ok = FALSE;
    long length = !fseek(file, 0, SEEK_END) ? ftell(file) : -1;
    if (length >= 1024 && length <= DAT_LIMIT - HEADROOM && !fseek(file, 0, SEEK_SET)) {
        dat->used = (uint32_t)length;
        dat->capacity = dat->used + HEADROOM;
        dat->image = malloc(dat->capacity);
        if (dat->image && fread(dat->image, 1, dat->used, file) == dat->used) {
            const BYTE *header = dat->image + DAT_HEADER;
            dat->block = word(header + 4);
            /* portal.dat has 1024-byte blocks, cell.dat 256-byte ones */
            ok = word(header) == 0x5442 && (dat->block == 1024 || dat->block == 256) &&
                 word(header + 8) == dat->used && !(dat->used % dat->block);
        }
    }
    fclose(file);
    if (!ok)
        dat_free(dat);
    return ok;
}

BOOL dat_save(Dat *dat, const wchar_t *path)
{
    FILE *file = NULL;
    if (_wfopen_s(&file, path, L"wb"))
        return FALSE;
    put_word(dat->image + SIZE_AT, dat->used);
    BOOL ok = fwrite(dat->image, 1, dat->used, file) == dat->used;
    return !fclose(file) && ok;
}

void dat_free(Dat *dat)
{
    free(dat->image);
    *dat = (Dat){0};
}

BOOL dat_valid(const Dat *dat, uint32_t position)
{
    return position != 0 && position < dat->used && position % dat->block == 0;
}

BOOL dat_read(const Dat *dat, uint32_t head, BYTE *out, uint32_t length)
{
    while (length) {
        if (!dat_valid(dat, head))
            return FALSE;
        uint32_t count = min(length, dat->block - 4);
        memcpy(out, dat->image + head + 4, count);
        out += count;
        length -= count;
        head = word(dat->image + head);
    }
    return TRUE;
}

BOOL dat_write(Dat *dat, uint32_t head, const BYTE *data, uint32_t length)
{
    while (length) {
        if (!dat_valid(dat, head))
            return FALSE;
        uint32_t count = min(length, dat->block - 4);
        memcpy(dat->image + head + 4, data, count);
        data += count;
        length -= count;
        head = word(dat->image + head);
    }
    return TRUE;
}

/* A new chain at the end of the archive. */
static BOOL append(Dat *dat, const BYTE *data, uint32_t length, uint32_t *head)
{
    uint32_t payload = dat->block - 4;
    uint64_t needed = (uint64_t)dat->used + (uint64_t)((length + payload - 1) / payload) * dat->block;
    if (!length || needed > DAT_LIMIT)
        return FALSE;
    if (needed > dat->capacity) {
        uint32_t capacity = (uint32_t)min((uint64_t)DAT_LIMIT, needed + HEADROOM);
        BYTE *grown = realloc(dat->image, capacity);
        if (!grown)
            return FALSE;
        dat->image = grown;
        dat->capacity = capacity;
    }
    *head = dat->used;
    for (uint32_t at = 0; at < length;) {
        uint32_t chunk = min(length - at, payload);
        BYTE *block = dat->image + dat->used;
        dat->used += dat->block;
        memset(block, 0, dat->block);
        put_word(block, at + chunk < length ? dat->used : 0);
        memcpy(block + 4, data + at, chunk);
        at += chunk;
    }
    return TRUE;
}

static BOOL load_node(const Dat *dat, uint32_t position, Node *node)
{
    return dat_read(dat, position, (BYTE *)node, sizeof(*node)) && node->count <= MOST;
}

static BOOL save_node(Dat *dat, uint32_t position, const Node *node)
{
    return dat_write(dat, position, (const BYTE *)node, sizeof(*node));
}

static uint32_t place(const Node *node, uint32_t id)
{
    uint32_t i = 0;
    while (i < node->count && node->entry[i].id < id)
        ++i;
    return i;
}

BOOL dat_find(const Dat *dat, uint32_t id, Entry *found)
{
    uint32_t position = word(dat->image + ROOT_AT);
    Node node;
    for (unsigned depth = 0; depth < 12 && load_node(dat, position, &node); ++depth) {
        uint32_t i = place(&node, id);
        if (i < node.count && node.entry[i].id == id) {
            *found = (Entry){node.entry[i].head, node.entry[i].size, position,
                             DAT_BRANCHES * 4 + 4 + i * DAT_ENTRY};
            return TRUE;
        }
        if (!node.branch[0])
            return FALSE;
        position = node.branch[i];
    }
    return FALSE;
}

BYTE *dat_get(const Dat *dat, uint32_t id, uint32_t *size)
{
    Entry entry;
    if (!dat_find(dat, id, &entry) || !entry.size || entry.size > 8 * 1024 * 1024)
        return NULL;
    BYTE *record = malloc(entry.size);
    if (record && dat_read(dat, entry.head, record, entry.size)) {
        *size = entry.size;
        return record;
    }
    free(record);
    return NULL;
}

/* Split the full child under parent->branch[i], moving its middle entry up. */
static BOOL split(Dat *dat, uint32_t parent_at, Node *parent, uint32_t i)
{
    enum { MIDDLE = MOST / 2 };
    uint32_t left_at = parent->branch[i], right_at;
    Node left, right = {0};
    if (!load_node(dat, left_at, &left) || left.count != MOST)
        return FALSE;
    right.count = MOST - MIDDLE - 1;
    memcpy(right.entry, left.entry + MIDDLE + 1, right.count * sizeof(right.entry[0]));
    if (left.branch[0])
        memcpy(right.branch, left.branch + MIDDLE + 1, (right.count + 1) * sizeof(right.branch[0]));
    memmove(parent->entry + i + 1, parent->entry + i, (parent->count - i) * sizeof(parent->entry[0]));
    memmove(parent->branch + i + 2, parent->branch + i + 1, (parent->count - i) * sizeof(parent->branch[0]));
    parent->entry[i] = left.entry[MIDDLE];
    ++parent->count;
    left.count = MIDDLE;
    memset(left.entry + MIDDLE, 0, (MOST - MIDDLE) * sizeof(left.entry[0]));
    if (left.branch[0])
        memset(left.branch + MIDDLE + 1, 0, (DAT_BRANCHES - MIDDLE - 1) * sizeof(left.branch[0]));
    if (!append(dat, (const BYTE *)&right, sizeof(right), &right_at))
        return FALSE;
    parent->branch[i + 1] = right_at;
    return save_node(dat, left_at, &left) && save_node(dat, parent_at, parent);
}

static BOOL insert(Dat *dat, uint32_t id, uint32_t head, uint32_t size)
{
    uint32_t position = word(dat->image + ROOT_AT);
    Node node;
    if (!load_node(dat, position, &node))
        return FALSE;
    if (node.count == MOST) {
        Node root = {0};
        uint32_t root_at;
        root.branch[0] = position;
        if (!append(dat, (const BYTE *)&root, sizeof(root), &root_at) || !split(dat, root_at, &root, 0))
            return FALSE;
        put_word(dat->image + ROOT_AT, root_at);
        position = root_at;
        node = root;
    }
    for (unsigned depth = 0; depth < 12; ++depth) {
        uint32_t i = place(&node, id);
        if (i < node.count && node.entry[i].id == id)
            return FALSE;
        if (!node.branch[0]) {
            memmove(node.entry + i + 1, node.entry + i, (node.count - i) * sizeof(node.entry[0]));
            node.entry[i].id = id;
            node.entry[i].head = head;
            node.entry[i].size = size;
            ++node.count;
            return save_node(dat, position, &node);
        }
        Node child;
        if (!load_node(dat, node.branch[i], &child))
            return FALSE;
        if (child.count == MOST) {
            if (!split(dat, position, &node, i))
                return FALSE;
            if (node.entry[i].id == id)
                return FALSE;
            if (id > node.entry[i].id)
                ++i;
        }
        position = node.branch[i];
        if (!load_node(dat, position, &node))
            return FALSE;
    }
    return FALSE;
}

typedef struct {
    uint32_t *id;
    uint32_t count, capacity, low, high;
} Listing;

static BOOL list_node(const Dat *dat, uint32_t position, unsigned depth, Listing *list)
{
    Node node;
    if (depth >= 12 || !load_node(dat, position, &node))
        return FALSE;
    for (uint32_t i = 0; i <= node.count; ++i) {
        if (node.branch[0] && !list_node(dat, node.branch[i], depth + 1, list))
            return FALSE;
        if (i == node.count || node.entry[i].id < list->low || node.entry[i].id > list->high)
            continue;
        if (list->count == list->capacity) {
            uint32_t capacity = list->capacity ? list->capacity * 2 : 1024;
            uint32_t *grown = realloc(list->id, capacity * sizeof(*grown));
            if (!grown)
                return FALSE;
            list->id = grown;
            list->capacity = capacity;
        }
        list->id[list->count++] = node.entry[i].id;
    }
    return TRUE;
}

BOOL dat_ids(const Dat *dat, uint32_t low, uint32_t high, uint32_t **ids, uint32_t *count)
{
    Listing list = {.low = low, .high = high};
    if (!list_node(dat, word(dat->image + ROOT_AT), 0, &list)) {
        free(list.id);
        return FALSE;
    }
    *ids = list.id;
    *count = list.count;
    return TRUE;
}

BOOL dat_put(Dat *dat, uint32_t id, const BYTE *data, uint32_t size)
{
    Entry entry;
    uint32_t head;
    if (dat_find(dat, id, &entry)) {
        if (size == entry.size)
            return dat_write(dat, entry.head, data, size);
        if (!append(dat, data, size, &head))
            return FALSE;
        /* The directory node is read and written through its chain: in cell.dat (256-byte blocks) a node
           covers four blocks, so its entries cannot be poked in place. */
        Node node;
        if (!load_node(dat, entry.node, &node))
            return FALSE;
        uint32_t i = (entry.index - (DAT_BRANCHES * 4 + 4)) / DAT_ENTRY;
        if (i >= node.count || node.entry[i].id != id)
            return FALSE;
        node.entry[i].head = head;
        node.entry[i].size = size;
        return save_node(dat, entry.node, &node);
    }
    return append(dat, data, size, &head) && insert(dat, id, head, size);
}
