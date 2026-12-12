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

    return 0;
}

static int fs_open(const char *path, struct fuse_file_info *fi)
{
    return 0;
}

static int fs_read(const char *path, char *buf, size_t size, off_t offset, struct fuse_file_info *fi)
{
    return 0;
}

static int fs_readdir(const char *path, void *buf, fuse_fill_dir_t filler, off_t offset, struct fuse_file_info *fi)
{
    return 0;
}

static int fs_write(const char *path, const char *buf, size_t size, off_t offset, struct fuse_file_info *fi)
{
    return 0;
}

static int fs_create(const char *path, mode_t mode, struct fuse_file_info *fi)
{
    return -ENOSYS;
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
    return -ENOSYS;
}

static int fs_rmdir(const char *path)
{
    return -ENOSYS;
}

static int fs_rename(const char *from, const char *to)
{
    return -ENOSYS;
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
