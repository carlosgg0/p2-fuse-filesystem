#include "filesystem.h"
#define FUSE_USE_VERSION 26

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <fuse.h>

#include "fs_core.h"

struct fs_state *fs(void)
{
    return (struct fs_state *)fuse_get_context()->private_data;
}

// Devuelve el número de bloque físico del bloque lógico n del inodo, o 0 si no está asignado
uint32_t inode_block(const struct fs_inode *inode, uint32_t n)
{
    if (n < DIRECT_BLOCKS) {
        return inode->block[n];
    }

    n -= DIRECT_BLOCKS;
    if (n >= BLOCK_SIZE / sizeof(uint32_t) || inode->block[INDIRECT_BLOCK_IDX] == 0) {
        return 0;
    }

    uint32_t *indirect = (uint32_t *)(fs()->disk + inode->block[INDIRECT_BLOCK_IDX] * BLOCK_SIZE);
    return indirect[n];
}

// Busca name en el directorio dir. Devuelve su número de inodo, o 0 si no existe
uint32_t dir_lookup(const struct fs_inode *dir, const char *name)
{
    struct fs_dir_entry *entry = find_dir_entry(dir, name);

    if (entry == NULL) {
        return 0;
    }

    return entry->inode;   
}

// Devuelve un puntero al inodo correspondiente o NULL si no existe
struct fs_inode *path_to_inode(const char *path)
{
    struct fs_inode *inode = &fs()->inodes[ROOT_INODE];

    char *path_copy = strdup(path);
    if (path_copy == NULL) {
        return NULL;
    }

    char *saveptr;
    for (char *name = strtok_r(path_copy, "/", &saveptr); name != NULL; name = strtok_r(NULL, "/", &saveptr)) {
        if (!S_ISDIR(inode->mode)) {
            inode = NULL;
            break;
        }

        uint32_t inode_number = dir_lookup(inode, name);
        if (inode_number == 0) {
            inode = NULL;
            break;
        }

        inode = &fs()->inodes[inode_number];
    }

    free(path_copy);
    return inode;
}

static void bitmap_set(uint8_t *bitmap, uint32_t i) {
    bitmap[i / 8] |= (1 << (i % 8));
}

static void bitmap_clear(uint8_t *bitmap, uint32_t i) {
    bitmap[i / 8] &= ~(1 << (i % 8));
}

static int32_t bitmap_find_free(uint8_t *bitmap, uint32_t ntotal)
{
    uint32_t i;
    for (i = 0; i < ntotal && bitmap[i / 8] & (1 << (i % 8)); i++) {}

    if (i == ntotal) return -1;

    return i;
}

// Marca el inodo como usado dentro del bitmap de inodos y devuelve su índice
uint32_t alloc_inode(void)
{
    int32_t i = bitmap_find_free(fs()->inode_bitmap, fs()->sb->total_inodes);

    if (i < 0) return 0;
    
    bitmap_set(fs()->inode_bitmap, i);

    fs()->sb->free_inodes_count--;

    return i;
}

// Marca el bloque como usado dentro del bitmap de datos y devuelve su índice
uint32_t alloc_block(void)
{
    int32_t i = bitmap_find_free(fs()->data_bitmap, fs()->sb->total_blocks - DATA_BLOCKS_START);

    if (i < 0) return 0;

    bitmap_set(fs()->data_bitmap, i);

    fs()->sb->free_blocks_count--;

    uint32_t block = DATA_BLOCKS_START + i;
    memset(fs()->disk + block * BLOCK_SIZE, 0, BLOCK_SIZE);

    return block;
}

void free_inode(uint32_t ino)
{
    bitmap_clear(fs()->inode_bitmap, ino);
    fs()->sb->free_inodes_count++;
}

void free_block(uint32_t block)
{
    bitmap_clear(fs()->data_bitmap, block - DATA_BLOCKS_START);
    fs()->sb->free_blocks_count++;
}

// Asigna el bloque físico block al bloque lógico n del inodo.
// Reserva el bloque indirecto si hace falta.
int inode_set_block(struct fs_inode *inode, uint32_t n, uint32_t block)
{
    if (n < DIRECT_BLOCKS) {
        inode->block[n] = block;
        return 0;
    }

    n -= DIRECT_BLOCKS;
    if (n >= BLOCK_SIZE / sizeof(uint32_t)) {
        return -EFBIG;
    }

    if (inode->block[INDIRECT_BLOCK_IDX] == 0) {
        uint32_t indirect_block = alloc_block();
        if (indirect_block == 0) {
            return -ENOSPC;
        }
        inode->block[INDIRECT_BLOCK_IDX] = indirect_block;
    }

    uint32_t *indirect = (uint32_t *)(fs()->disk + inode->block[INDIRECT_BLOCK_IDX] * BLOCK_SIZE);
    indirect[n] = block;
    return 0;
}

void init_inode(struct fs_inode *in, mode_t mode)
{
    memset(in, 0, sizeof(struct fs_inode));

    in->blocks_count = 0;
    in->size = 0;
    in->links_count = 1;

    time_t now = time(NULL);
    in->ctime = now;
    in->atime = now;
    in->mtime = now;

    in->mode = mode;
    in->uid = fuse_get_context()->uid;
    in->gid = fuse_get_context()->gid;
}

// Busca el directorio padre de path. Guarda su inodo en *parent y el nombre
// del último componente en name_out
int lookup_parent(const char *path, struct fs_inode **parent, char *name_out)
{
    char *copy = strdup(path);
    if (copy == NULL) {
        return -ENOMEM;
    }

    char *slash = strrchr(copy, '/');
    char *name = slash + 1;

    if (strlen(name) > MAX_FILENAME_LEN) {
        free(copy);
        return -ENAMETOOLONG;
    }
    strcpy(name_out, name);

    *slash = '\0';
    const char *parent_path = (slash == copy) ? "/" : copy;

    struct fs_inode *parent_inode = path_to_inode(parent_path);
    free(copy);

    if (parent_inode == NULL) {
        return -ENOENT;
    }
    if (!S_ISDIR(parent_inode->mode)) {
        return -ENOTDIR;
    }

    *parent = parent_inode;
    return 0;
}

// Añade una entrada al directorio dir
int add_dir_entry(struct fs_inode *dir, const char *name, uint32_t ino)
{
    if (!S_ISDIR(dir->mode)) {
        return -ENOTDIR;
    }
    if (strlen(name) > MAX_FILENAME_LEN) {
        return -ENAMETOOLONG;
    }

    struct fs_dir_entry *slot = NULL;
    uint32_t nblocks = inode_nblocks(dir);

    // Buscamos entrada libre en los bloques existentes
    for (uint32_t i = 0; i < nblocks && slot == NULL; i++) {
        uint32_t block = inode_block(dir, i);
        if (block == 0) {
            continue;
        }

        struct fs_dir_entry *entries = (struct fs_dir_entry *)(fs()->disk + block * BLOCK_SIZE);
        for (uint32_t j = 0; j < DIR_ENTRIES_PER_BLOCK; j++) {
            if (entries[j].inode == 0) {
                slot = &entries[j];
                break;
            }
        }
    }

    if (slot == NULL) {
        uint32_t block = alloc_block();
        if (block == 0) {
            return -ENOSPC;
        }

        int err = inode_set_block(dir, nblocks, block);
        if (err) {
            free_block(block);
            return err;
        }

        dir->size += BLOCK_SIZE;
        dir->blocks_count++;
        slot = (struct fs_dir_entry *)(fs()->disk + block * BLOCK_SIZE);
    }

    memset(slot, 0, sizeof(struct fs_dir_entry));
    slot->inode = ino;
    strcpy(slot->name, name);

    time_t now = time(NULL);
    dir->mtime = now;
    dir->ctime = now;

    return 0;
}

int remove_dir_entry(struct fs_inode *dir, const char *name)
{
    struct fs_dir_entry *entry = find_dir_entry(dir, name);
    if (entry == NULL) {
        return -ENOENT;
    }

    memset(entry, 0, sizeof(struct fs_dir_entry));

    time_t now = time(NULL);
    dir->mtime = now;
    dir->ctime = now;
    
    return 0;
}

struct fs_dir_entry *find_dir_entry(const struct fs_inode *dir, const char *name){
    uint32_t nblocks = inode_nblocks(dir);

    for(uint32_t i = 0; i < nblocks; i++){
        uint32_t block = inode_block(dir, i);
        if(block == 0){
            continue;
        }

        struct fs_dir_entry *entries = (struct fs_dir_entry *)(fs()->disk + block * BLOCK_SIZE);

        for(uint32_t j = 0; j < DIR_ENTRIES_PER_BLOCK; j++){
            if(entries[j].inode != 0 && strcmp(entries[j].name, name) == 0){
                return &entries[j];
            }
        }
    }

    return NULL;
}

bool dir_is_empty(const struct fs_inode *dir){
    uint32_t nblocks = inode_nblocks(dir);

    for (uint32_t i = 0; i < nblocks; i++) {
        uint32_t block = inode_block(dir, i);
        if (block == 0) {
            continue;
        }

        const struct fs_dir_entry *entries = (const struct fs_dir_entry *)(fs()->disk + block * BLOCK_SIZE);

        for (uint32_t j = 0; j < DIR_ENTRIES_PER_BLOCK; j++) {
            if (entries[j].inode != 0 && strcmp(entries[j].name, ".") != 0 && strcmp(entries[j].name, "..") != 0) {
                return false;
            }
        }
    }

    return true;
}

uint32_t inode_nblocks(const struct fs_inode *inode)
{
    return (inode->size + BLOCK_SIZE - 1) / BLOCK_SIZE;
}

// Libera el inodo y todos sus bloques. Si es un directorio, descuenta también
// el enlace ".." que tenía hacia parent.
// La entrada de directorio que apuntaba al inodo se debe eliminar aparte.
void destroy_inode(struct fs_inode *parent, struct fs_inode *inode)
{
    if (S_ISDIR(inode->mode)) {
        parent->links_count--;
    }

    uint32_t nblocks = inode_nblocks(inode);
    for (uint32_t i = 0; i < nblocks; i++) {
        uint32_t block = inode_block(inode, i);
        if (block != 0) {
            free_block(block);
        }
    }

    if (inode->block[INDIRECT_BLOCK_IDX] != 0) {
        free_block(inode->block[INDIRECT_BLOCK_IDX]);
    }

    memset(inode, 0, sizeof(*inode));
    free_inode((uint32_t)(inode - fs()->inodes));
}
