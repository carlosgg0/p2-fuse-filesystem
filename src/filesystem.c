#include <asm-generic/errno-base.h>
#define FUSE_USE_VERSION 26

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <stdio.h>
#include <fuse.h>
#include <stdbool.h>
#include <sys/mman.h>

#include "filesystem.h"

struct fs_state {
    int fd;
    uint8_t *disk;
    struct fs_superblock *sb;
    uint8_t *inode_bitmap;
    uint8_t *data_bitmap;
    struct fs_inode *inodes;
};

static struct fs_state *fs(void)
{
    return (struct fs_state *)fuse_get_context()->private_data;
}

// Devuelve el número de bloque físico del bloque lógico n del inodo, o 0 si no está asignado
static uint32_t inode_block(const struct fs_inode *inode, uint32_t n)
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
static uint32_t dir_lookup(const struct fs_inode *dir, const char *name)
{
    uint32_t nblocks = dir->size / BLOCK_SIZE;

    for (uint32_t i = 0; i < nblocks; i++) {
        uint32_t block = inode_block(dir, i);
        if (block == 0) {
            continue;
        }

        struct fs_dir_entry *entries = (struct fs_dir_entry *)(fs()->disk + block * BLOCK_SIZE);
        for (uint32_t j = 0; j < DIR_ENTRIES_PER_BLOCK; j++) {
            if (entries[j].inode != 0 && strcmp(entries[j].name, name) == 0) {
                return entries[j].inode;
            }
        }
    }

    return 0;
}

// Devuelve un puntero al inodo correspondiente o NULL si no existe
static struct fs_inode *path_to_inode(const char *path)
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
static uint32_t alloc_inode(void)
{
    int32_t i = bitmap_find_free(fs()->inode_bitmap, fs()->sb->total_inodes);

    if (i < 0) return 0;
    
    bitmap_set(fs()->inode_bitmap, i);

    fs()->sb->free_inodes_count--;

    return i;
}

// Marca el bloque como usado dentro del bitmap de datos y devuelve su índice
static uint32_t alloc_block(void)
{
    int32_t i = bitmap_find_free(fs()->data_bitmap, fs()->sb->total_blocks - DATA_BLOCKS_START);

    if (i < 0) return 0;

    bitmap_set(fs()->data_bitmap, i);

    fs()->sb->free_blocks_count--;

    uint32_t block = DATA_BLOCKS_START + i;
    memset(fs()->disk + block * BLOCK_SIZE, 0, BLOCK_SIZE);

    return block;
}

static void free_inode(uint32_t ino)
{
    bitmap_clear(fs()->inode_bitmap, ino);
    fs()->sb->free_inodes_count++;
}

static void free_block(uint32_t block)
{
    bitmap_clear(fs()->data_bitmap, block - DATA_BLOCKS_START);
    fs()->sb->free_blocks_count++;
}

// Asigna el bloque físico block al bloque lógico n del inodo.
// Reserva el bloque indirecto si hace falta.
static int inode_set_block(struct fs_inode *inode, uint32_t n, uint32_t block)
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

static void init_inode(struct fs_inode *in, mode_t mode)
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
static int lookup_parent(const char *path, struct fs_inode **parent, char *name_out)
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
static int add_dir_entry(struct fs_inode *dir, const char *name, uint32_t ino)
{
    if (!S_ISDIR(dir->mode)) {
        return -ENOTDIR;
    }
    if (strlen(name) > MAX_FILENAME_LEN) {
        return -ENAMETOOLONG;
    }

    struct fs_dir_entry *slot = NULL;
    uint32_t nblocks = dir->size / BLOCK_SIZE;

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

static int remove_dir_entry(struct fs_inode *dir, const char *name){
    uint32_t nblocks = dir->size / BLOCK_SIZE;

    for (uint32_t i = 0; i < nblocks; i++){
        uint32_t block = inode_block(dir, i);
        if (block == 0){
            continue;
        }

        struct fs_dir_entry *entries = (struct fs_dir_entry *)(fs()->disk + block * BLOCK_SIZE);

        for (uint32_t j = 0; j < DIR_ENTRIES_PER_BLOCK; j++) {
            if (entries[j].inode != 0 && strcmp(entries[j].name, name) == 0){
                memset(&entries[j], 0, sizeof(entries[j]));

                time_t now = time(NULL);
                dir->mtime = now;
                dir->ctime = now;
                return 0;
            }
        }
    }

    return -ENOENT;
}

static struct fs_dir_entry *find_dir_entry(const struct fs_inode *dir, const char *name){
    uint32_t nblocks = dir->size / BLOCK_SIZE;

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

static bool dir_is_empty(const struct fs_inode *dir){
    uint32_t nblocks = dir->size / BLOCK_SIZE;

    for(uint32_t i = 0; i < nblocks; i++){
        uint32_t block = inode_block(dir, i);
        if(block == 0){
            continue;
        }

        const struct fs_dir_entry *entries = (const struct fs_dir_entry *)(fs()->disk + block * BLOCK_SIZE);

        for(uint32_t j = 0; j < DIR_ENTRIES_PER_BLOCK; j++){
            if(entries[j].inode != 0 && strcmp(entries[j].name, ".") != 0 && strcmp(entries[j].name, "..") != 0){
                return false;
            }
        }
    }

    return true;
}



// ---- FUSE_OPERATIONS ----


static int fs_getattr(const char *path, struct stat *stbuf)
{
    struct fs_inode *inode = path_to_inode(path);
    
    if (inode == NULL) {
        return -ENOENT;
    }

    memset(stbuf, 0, sizeof(struct stat));

    stbuf->st_mode = inode->mode;
    stbuf->st_nlink = inode->links_count;
    stbuf->st_uid = inode->uid;
    stbuf->st_gid = inode->gid;
    stbuf->st_size = inode->size;
    stbuf->st_blocks = inode->blocks_count;
    stbuf->st_atime = inode->atime;
    stbuf->st_mtime = inode->mtime;
    stbuf->st_ctime = inode->ctime;

    return 0;
}

static int fs_open(const char *path, struct fuse_file_info *fi)
{
    struct fs_inode *inode = path_to_inode(path);

    if (inode == NULL) {
        return -ENOENT;
    } 

    return 0;
}

static int fs_read(const char *path, char *buf, size_t size, off_t offset, struct fuse_file_info *fi)
{
    struct fs_inode *inode = path_to_inode(path);
    if (inode == NULL) {
        return -ENOENT;
    }
    if (S_ISDIR(inode->mode)) {
        return -EISDIR;
    }
    if (offset >= inode->size) {
        return 0;
    }
    if (size > inode->size - offset) {
        size = inode->size - offset;
    }

    size_t done = 0;
    size_t i = offset / BLOCK_SIZE; // En qué bloque se empieza
    
    while (done < size) {

        size_t off = (done + offset) % BLOCK_SIZE;
        
        size_t chunk = BLOCK_SIZE - off;
        if (chunk > size - done) {
            chunk = size - done;
        }

        uint32_t block = inode_block(inode, i);

        if (block == 0) {
            memset(buf + done, 0, chunk);
        } else {
            memcpy(buf + done, fs()->disk + (block * BLOCK_SIZE) + off, chunk);
        }

        done += chunk;
        i++;
    }

    return done;
}

static int fs_readdir(const char *path, void *buf, fuse_fill_dir_t filler, off_t offset, struct fuse_file_info *fi)
{
    struct fs_inode *dir = path_to_inode(path);
    if (dir == NULL)
        return -ENOENT;

    if (!S_ISDIR(dir->mode))
        return -ENOTDIR;

    uint32_t nblocks = dir->size / BLOCK_SIZE;
    struct fs_dir_entry *entries = NULL;

    for (uint32_t i = 0; i < nblocks; i++) {
        uint32_t block = inode_block(dir, i);
        if (block == 0)
            continue;

        entries = (struct fs_dir_entry *)(fs()->disk + block * BLOCK_SIZE);
        
        for (uint32_t j = 0; j < DIR_ENTRIES_PER_BLOCK; j++) {
            if (entries[j].inode == 0) 
                continue;
            if (filler(buf, entries[j].name, NULL, 0)) 
                return -ENOMEM;
        }
    }

    return 0;
}

static int fs_write(const char *path, const char *buf, size_t size, off_t offset, struct fuse_file_info *fi)
{
    struct fs_inode *inode = path_to_inode(path);
    if (inode == NULL) {
        return -ENOENT;
    }
    if (S_ISDIR(inode->mode)) {
        return -EISDIR;
    }
    if (size == 0) {
        return 0;
    }

    const off_t max_size = (off_t)(DIRECT_BLOCKS + BLOCK_SIZE / sizeof(uint32_t)) * BLOCK_SIZE;
    if (offset >= max_size) {
        return -EFBIG;
    }

    int err = 0;
    size_t done = 0;
    uint32_t i = offset / BLOCK_SIZE; // bloque en el que se empieza

    while (done < size) {
        size_t off = (done + offset) % BLOCK_SIZE;

        // Lo que queda de bloque o lo que queda por escribir
        size_t chunk = BLOCK_SIZE - off;
        if (chunk > size - done) {
            chunk = size - done;
        }

        uint32_t block = inode_block(inode, i);
        if (block == 0) {
            block = alloc_block();
            if (block == 0) {
                err = -ENOSPC;
                break;
            }

            err = inode_set_block(inode, i, block);
            if (err) {
                free_block(block);
                break;
            }
            inode->blocks_count++;
        }

        memcpy(fs()->disk + block * BLOCK_SIZE + off, buf + done, chunk);

        done += chunk;
        i++;
    }

    if (done == 0) {
        return err;
    }

    if (offset + done > inode->size) {
        inode->size = offset + done;
    }

    time_t now = time(NULL);
    inode->mtime = now;
    inode->ctime = now;

    return done;
}

static int fs_create(const char *path, mode_t mode, struct fuse_file_info *fi)
{
    char name[MAX_FILENAME_LEN + 1];
    struct fs_inode *parent;

    int err = lookup_parent(path, &parent, name);
    if (err) {
        return err;
    }

    if (dir_lookup(parent, name) != 0) {
        return -EEXIST;
    }

    uint32_t ino = alloc_inode();
    if (ino == 0) {
        return -ENOSPC;
    }

    init_inode(&fs()->inodes[ino], mode);

    err = add_dir_entry(parent, name, ino);
    if (err) {
        free_inode(ino);
        return err;
    }

    fi->fh = ino;
    return 0;
}

static int fs_release(const char *path, struct fuse_file_info *fi)
{
    return 0;
}

static int fs_truncate(const char *path, off_t size)
{
    return -ENOSYS;
}

static int fs_unlink(const char *path)
{
    return -ENOSYS;
}

static int fs_mkdir(const char *path, mode_t mode)
{
    char name[MAX_FILENAME_LEN + 1];
    struct fs_inode *parent;

    int err = lookup_parent(path, &parent, name);
    if(err){
        return err;
    }

    if(name[0] == '\0' || dir_lookup(parent, name) != 0){
        return -EEXIST;
    }

    uint32_t ino = alloc_inode();
    if(ino == 0){
        return -ENOSPC;
    }

    uint32_t block = alloc_block();
    if(block == 0){
        free_inode(ino);
        return -ENOSPC;
    }

    struct fs_inode *inode = &fs()->inodes[ino];
    init_inode(inode, S_IFDIR | (mode & 07777));

    inode->links_count = 2;
    inode->size = BLOCK_SIZE;
    inode->blocks_count = 1;
    inode->block[0] = block;

    struct fs_dir_entry *entries = (struct fs_dir_entry *)(fs()->disk + block * BLOCK_SIZE);

    entries[0].inode = ino;
    strcpy(entries[0].name, ".");

    entries[1].inode = (uint32_t)(parent - fs()->inodes);
    strcpy(entries[1].name, "..");

    err = add_dir_entry(parent, name, ino);
    if(err){
        free_block(block);
        free_inode(ino);
        return err;
    }

    parent->links_count++;
    return 0;
}

static int fs_rmdir(const char *path)
{
    if(strcmp(path, "/") == 0){
        return -EBUSY;
    }

    char name[MAX_FILENAME_LEN + 1];
    struct fs_inode *parent;

    int err = lookup_parent(path, &parent, name);
    if(err){
        return err;
    }

    uint32_t ino = dir_lookup(parent, name);
    if(ino == 0){
        return -ENOENT;
    }

    struct fs_inode *inode = &fs()->inodes[ino];
    if(!S_ISDIR(inode->mode)){
        return -ENOTDIR;
    }

    uint32_t nblocks = inode->size / BLOCK_SIZE;

    if(!dir_is_empty(inode)){
        return -ENOTEMPTY;
    }

    err = remove_dir_entry(parent, name);
    if(err){
        return err;
    }

    parent->links_count--;

    for(uint32_t i = 0; i < nblocks; i++){
        uint32_t block = inode_block(inode, i);
        if(block != 0){
            free_block(block);
        }
    }

    if(inode->block[INDIRECT_BLOCK_IDX] != 0){
        free_block(inode->block[INDIRECT_BLOCK_IDX]);
    }

    memset(inode, 0, sizeof(*inode));
    free_inode(ino);

    return 0;
}

static int fs_rename(const char *from, const char *to)
{
    if(strcmp(from, "/") == 0 || strcmp(to, "/") == 0){
        return -EBUSY;
    }

    char from_name[MAX_FILENAME_LEN + 1];
    char to_name[MAX_FILENAME_LEN + 1];
    struct fs_inode *from_parent;
    struct fs_inode *to_parent;

    int err = lookup_parent(from, &from_parent, from_name);
    if(err){
        return err;
    }

    struct fs_dir_entry *from_entry = find_dir_entry(from_parent, from_name);
    if(from_entry == NULL){
        return -ENOENT;
    }

    uint32_t from_ino = from_entry->inode;

    err = lookup_parent(to, &to_parent, to_name);
    if(err){
        return err;
    }

    struct fs_dir_entry *to_entry = find_dir_entry(to_parent, to_name);
    uint32_t to_ino = to_entry != NULL ? to_entry->inode : 0;

    if(from_ino == to_ino){
        return 0;
    }

    if(from_parent == to_parent && to_ino == 0){
        strcpy(from_entry->name, to_name);

        time_t now = time(NULL);
        from_parent->mtime = now;
        from_parent->ctime = now;
        fs()->inodes[from_ino].ctime = now;

        return 0;
    }

    struct fs_inode *inode = &fs()->inodes[from_ino];
    if(to_ino != 0){
        const struct fs_inode *target = &fs()->inodes[to_ino];

        if(S_ISDIR(inode->mode)){
            if(!S_ISDIR(target->mode)){
                return -ENOTDIR;
            }
            if(!dir_is_empty(target)){
                return -ENOTEMPTY;
            }
        }else if(S_ISDIR(target->mode)){
            return -EISDIR;
        }
    }

    struct fs_dir_entry *puntopunto = NULL;

    if(S_ISDIR(inode->mode)){
        uint32_t ancestor = (uint32_t)(to_parent - fs()->inodes);

        while(ancestor != ROOT_INODE){
            if(ancestor == from_ino){
                return -EINVAL;
            }

            ancestor = dir_lookup(&fs()->inodes[ancestor], "..");
            if(ancestor == 0){
                return -EIO;
            }
        }

        puntopunto = find_dir_entry(inode, "..");
        if(puntopunto == NULL){
            return -EIO;
        }
    }
    
    if(to_entry == NULL){
        err = add_dir_entry(to_parent, to_name, from_ino);
        if(err){
            return err;
        }
    }else{
        to_entry->inode = from_ino;
    }

    memset(from_entry, 0, sizeof(*from_entry));

    if(puntopunto != NULL && from_parent != to_parent){
        puntopunto->inode = (uint32_t)(to_parent - fs()->inodes);
        from_parent->links_count--;
        to_parent->links_count++;
    }

    time_t now = time(NULL);
    from_parent->mtime = now;
    from_parent->ctime = now;
    to_parent->mtime = now;
    to_parent->ctime = now;
    inode->ctime = now;

    if(to_ino != 0){
        struct fs_inode *target = &fs()->inodes[to_ino];

        if(S_ISDIR(target->mode)){
            to_parent->links_count--;
            target->links_count = 0;
        }else{
            target->links_count--;
        }

        if(target->links_count == 0){
            uint32_t nblocks = target->size / BLOCK_SIZE;
            if(target->size % BLOCK_SIZE != 0){
                nblocks ++;
            }

            for(uint32_t i = 0; i < nblocks; i++){
                uint32_t block = inode_block(target, i);
                if(block != 0){
                    free_block(block);
                }
            }

            if(target->block[INDIRECT_BLOCK_IDX] != 0){
                free_block(target->block[INDIRECT_BLOCK_IDX]);
            }

            memset(target, 0, sizeof(*target));
            free_inode(to_ino);
        }else{
            target->ctime = now;
        }
    }

    return 0;
}

static int fs_utimens(const char *path, const struct timespec tv[2])
{
    return -ENOSYS;
}

/* Opcionales */

static int fs_statfs(const char *path, struct statvfs *stbuf)
{
    return -ENOSYS;
}

static int fs_chmod(const char *path, mode_t mode)
{
    return -ENOSYS;
}

static int fs_chown(const char *path, uid_t uid, gid_t gid)
{
    return -ENOSYS;
}

static int fs_link(const char *from, const char *to)
{
    return -ENOSYS;
}

static int fs_symlink(const char *target, const char *linkpath)
{
    return -ENOSYS;
}

static int fs_readlink(const char *path, char *buf, size_t size)
{
    return -ENOSYS;
}

static struct fuse_operations fs_operations = {
    .getattr  = fs_getattr,
    .open     = fs_open,
    .read     = fs_read,
    .readdir  = fs_readdir,
    .write    = fs_write,
    .create   = fs_create,
    .release  = fs_release,
    .truncate = fs_truncate,
    .unlink   = fs_unlink,
    .mkdir    = fs_mkdir,
    .rmdir    = fs_rmdir,
    .rename   = fs_rename,
    .utimens  = fs_utimens,
    .statfs   = fs_statfs,
    .chmod    = fs_chmod,
    .chown    = fs_chown,
    .link     = fs_link,
    .symlink  = fs_symlink,
    .readlink = fs_readlink,
};


int main(int argc, char *argv[])
{
    if (argc < 3) {
        fprintf(stderr, "Usage: %s <disk_image> <mount_point> [fuse options]\n", argv[0]);
        exit(EXIT_FAILURE);
    }

    int fd = open(argv[1], O_RDWR);
    if (fd < 0) {
        perror("open");
        exit(EXIT_FAILURE);
    }

    struct stat st;
    if (fstat(fd, &st) < 0) {
        perror("fstat");
        exit(EXIT_FAILURE);
    }

    uint8_t *disk = mmap(NULL, st.st_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (disk == MAP_FAILED) {
        perror("mmap");
        exit(EXIT_FAILURE);
    }

    struct fs_superblock *sb = (struct fs_superblock *)disk;
    if (sb->magic != FS_MAGIC) {
        fprintf(stderr, "%s: not a valid filesystem image\n", argv[1]);
        exit(EXIT_FAILURE);
    }

    struct fs_state state = {
        .fd = fd,
        .disk = disk,
        .sb = sb,
        .inode_bitmap = disk + sb->inode_bitmap_block * BLOCK_SIZE,
        .data_bitmap = disk + sb->data_bitmap_block * BLOCK_SIZE,
        .inodes = (struct fs_inode *)(disk + sb->inode_table_block * BLOCK_SIZE),
    };

    // Argumentos para FUSE: se quita la imagen y se fuerza un solo hilo (-s)
    char *fuse_argv[argc + 1];
    int fuse_argc = 0;

    fuse_argv[fuse_argc++] = argv[0];
    for (int i = 2; i < argc; i++) {
        fuse_argv[fuse_argc++] = argv[i];
    }
    fuse_argv[fuse_argc++] = "-s";
    fuse_argv[fuse_argc] = NULL;

    int ret = fuse_main(fuse_argc, fuse_argv, &fs_operations, &state);

    msync(disk, st.st_size, MS_SYNC);
    munmap(disk, st.st_size);
    close(fd);

    return ret;
}
