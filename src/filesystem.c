#include <stddef.h>
#define FUSE_USE_VERSION 26

#include "filesystem.h"

#include <stdio.h>
#include <fuse/fuse.h>
#include <fuse.h>

static int fs_getattr(const char *path, struct stat *stbuf)
{
    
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

static struct fuse_operations fs_operations = {
    .getattr = fs_getattr,
    .open = fs_open,
    .read = fs_read,
    .readdir = fs_readdir,
    .write = fs_write
};


int main(int argc, char *argv[])
{
    return fuse_main(argc, argv, &fs_operations, );
}