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
#include <sys/mman.h>

#include "fs_core.h"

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
    stbuf->st_blocks = (blkcnt_t)inode->blocks_count * (BLOCK_SIZE / 512); // en unidades de 512 bytes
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
    // offset < size aquí, así que la resta es positiva
    size_t remaining = (size_t)(inode->size - offset);
    if (size > remaining) {
        size = remaining;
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

    uint32_t nblocks = inode_nblocks(dir);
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
    // Los descriptores abiertos no poseen recursos que haya que liberar
    (void)path;
    (void)fi;
    return 0;
}

static int fs_truncate(const char *path, off_t size)
{
    struct fs_inode *inode = path_to_inode(path);
    if(inode == NULL){
        return -ENOENT;
    }
    if(S_ISDIR(inode->mode)){
        return -EISDIR;
    }
    if(size < 0){
        return -EINVAL;
    }

    const off_t max_size = (off_t)(DIRECT_BLOCKS + BLOCK_SIZE / sizeof(uint32_t)) * BLOCK_SIZE;

    if(size > max_size){
        return -EFBIG;
    }

    uint32_t old_blocks = inode_nblocks(inode);
    uint32_t new_size = (uint32_t)size;
    uint32_t new_blocks = (new_size + BLOCK_SIZE - 1) / BLOCK_SIZE;
    
    uint32_t tail = new_size % BLOCK_SIZE;

    if(new_size < inode->size && tail != 0){
        uint32_t block = inode_block(inode, new_blocks - 1);
        if(block != 0){
            memset(fs()->disk + block * BLOCK_SIZE + tail, 0, BLOCK_SIZE - tail);
        }
    }

    for(uint32_t i = new_blocks; i < old_blocks; i++){
        uint32_t block = inode_block(inode, i);
        if(block == 0){
            continue;
        }

        inode_set_block(inode, i, 0);
        free_block(block);
        inode->blocks_count--;
    }

    uint32_t indirect_block = inode->block[INDIRECT_BLOCK_IDX];

    if(indirect_block != 0 && size < inode->size){
        const uint32_t *indirect = (const uint32_t *)(fs()->disk + indirect_block * BLOCK_SIZE);
        bool empty = true;

        for(uint32_t i = 0; i < BLOCK_SIZE / sizeof(*indirect); i++){
            if(indirect[i] != 0){
                empty = false;
                break;
            }
        }

        if(empty){
            inode->block[INDIRECT_BLOCK_IDX] = 0;
            free_block(indirect_block);
        }
    }

    inode->size = new_size;

    time_t now = time(NULL);
    inode->mtime = now;
    inode->ctime = now;

    return 0;
}

static int fs_unlink(const char *path)
{
    struct fs_inode *inode = path_to_inode(path);
    if (inode == NULL) {
        return -ENOENT;
    }
    if (S_ISDIR(inode->mode)) {
        return -EISDIR;
    }

    char name[MAX_FILENAME_LEN + 1];
    struct fs_inode *parent;
    
    int err = lookup_parent(path, &parent, name);
    if (err) {
        return err;
    }
    
    err = remove_dir_entry(parent, name);
    if (err) {
        return err;
    }

    inode->links_count--;

    if (inode->links_count == 0) {
        destroy_inode(inode);
    } else {
        inode->ctime = time(NULL);
    }

    return 0;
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
    if (strcmp(path, "/") == 0) {
        return -EBUSY;
    }

    char name[MAX_FILENAME_LEN + 1];
    struct fs_inode *parent;

    int err = lookup_parent(path, &parent, name);
    if (err) {
        return err;
    }

    uint32_t ino = dir_lookup(parent, name);
    if (ino == 0) {
        return -ENOENT;
    }

    struct fs_inode *inode = &fs()->inodes[ino];

    if (!S_ISDIR(inode->mode)) {
        return -ENOTDIR;
    }

    if (!dir_is_empty(inode)) {
        return -ENOTEMPTY;
    }

    err = remove_dir_entry(parent, name);
    if (err) {
        return err;
    }

    parent->links_count--;
    destroy_inode(inode);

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

        if (S_ISDIR(target->mode)) {
            to_parent->links_count--;
            destroy_inode(target);
        } else if (--target->links_count == 0) {
            destroy_inode(target);
        } else {
            target->ctime = now;
        }
    }

    return 0;
}

static int fs_utimens(const char *path, const struct timespec tv[2])
{
    struct fs_inode *inode = path_to_inode(path);
    if (inode == NULL) {
        return -ENOENT;
    }

    if(tv[0].tv_nsec == UTIME_OMIT && tv[1].tv_nsec == UTIME_OMIT){
        return 0;
    }

    time_t now = time(NULL);

    if(tv[0].tv_nsec != UTIME_OMIT){
        inode->atime = tv[0].tv_nsec == UTIME_NOW ? now : tv[0].tv_sec;
    }

    if(tv[1].tv_nsec != UTIME_OMIT){
        inode->mtime = tv[1].tv_nsec == UTIME_NOW ? now : tv[1].tv_sec;
    }

    inode->ctime = now;

    return 0;
}


static int fs_statfs(const char *path, struct statvfs *stbuf)
{
    (void)path;

    const struct fs_superblock *sb = fs()->sb;

    memset(stbuf, 0, sizeof(*stbuf));

    stbuf->f_bsize = sb->block_size;
    stbuf->f_frsize = sb->block_size;
    stbuf->f_blocks = sb->total_blocks - sb->data_blocks_start;
    stbuf->f_bfree = sb->free_blocks_count;
    stbuf->f_bavail = sb->free_blocks_count;
    stbuf->f_files = sb->total_inodes - 2;
    stbuf->f_ffree = sb->free_inodes_count;
    stbuf->f_favail = sb->free_inodes_count;
    stbuf->f_namemax = MAX_FILENAME_LEN;

    return 0;
}

static int fs_chmod(const char *path, mode_t mode)
{
    struct fs_inode *inode = path_to_inode(path);
    if(inode == NULL){
        return -ENOENT;
    }

    uid_t caller_uid = fuse_get_context()->uid;
    if(caller_uid != inode->uid && caller_uid != 0){
        return -EPERM;
    }

    inode->mode = (inode->mode & S_IFMT) | (mode & 07777);
    inode->ctime = time(NULL);

    return 0;
}

static int fs_chown(const char *path, uid_t uid, gid_t gid)
{
    struct fs_inode *inode = path_to_inode(path);
    if(inode == NULL){
        return -ENOENT;
    }

    struct fuse_context *context = fuse_get_context();
    uid_t caller_uid = context->uid;
    gid_t caller_gid = context->gid;

    if(caller_uid != 0){
        if(caller_uid != inode->uid){
            return -EPERM;
        }

        if(uid != (uid_t)-1 && uid != inode->uid){
            return -EPERM;
        }

        if(gid != (gid_t)-1 && gid != inode->gid && gid != caller_gid){
            int num_groups = fuse_getgroups(0, NULL);
            if(num_groups < 0){
                return num_groups;
            }

            if(num_groups == 0){
                return -EPERM;
            }

            gid_t *groups = malloc(num_groups * sizeof(gid_t));
            if(groups == NULL){
                return -ENOMEM;
            }

            int result = fuse_getgroups(num_groups, groups);
            if(result < 0){
                free(groups);
                return result;
            }

            if(result > num_groups){
                free(groups);
                return -EAGAIN;
            }

            int found = 0;

            for(int i = 0; i < result; i++){
                if(groups[i] == gid){
                    found = 1;
                    break;
                }
            }

            free(groups);

            if(!found){
                return -EPERM;
            }
        }
    }

    if(uid != (uid_t)-1){
        inode->uid = uid;
    }

    if(gid != (gid_t)-1){
        inode->gid = gid;
    }

    if(S_ISREG(inode->mode)){
        inode->mode &= ~S_ISUID;

        if(inode->mode & S_IXGRP){
            inode->mode &= ~S_ISGID;
        }
    }

    inode->ctime = time(NULL);

    return 0;
}

static int fs_link(const char *from, const char *to)
{
    struct fs_inode *from_inode = path_to_inode(from);
    if (!from_inode) {
        return -ENOENT;
    }

    if (S_ISDIR(from_inode->mode)) {
        return -EISDIR;
    }

    struct fs_inode *parent;
    char name[MAX_FILENAME_LEN + 1];

    int err = lookup_parent(to, &parent, name);
    if (err) {
        return err;
    }

    if (dir_lookup(parent, name)) {
        return -EEXIST;
    }

    if (from_inode->links_count + 1 > UINT16_MAX) {
        return -EMLINK;
    }  

    err = add_dir_entry(parent, name, (uint32_t)(from_inode - fs()->inodes));
    if (err) {
        return err;
    }

    from_inode->links_count++;
    from_inode->ctime = time(NULL);

    return 0;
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
    .flag_utime_omit_ok = 1,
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
