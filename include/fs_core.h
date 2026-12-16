#ifndef FS_CORE_H
#define FS_CORE_H

#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

#include "filesystem.h"

// Estado del sistema de ficheros montado
struct fs_state {
    int fd;
    uint8_t *disk;
    struct fs_superblock *sb;
    uint8_t *inode_bitmap;
    uint8_t *data_bitmap;
    struct fs_inode *inodes;
};

struct fs_state *fs(void);

uint32_t alloc_inode(void);

void free_inode(uint32_t ino);

uint32_t alloc_block(void);

void free_block(uint32_t block);

void init_inode(struct fs_inode *in, mode_t mode);

uint32_t inode_block(const struct fs_inode *inode, uint32_t n);

int inode_set_block(struct fs_inode *inode, uint32_t n, uint32_t block);

struct fs_inode *path_to_inode(const char *path);

int lookup_parent(const char *path, struct fs_inode **parent, char *name_out);

uint32_t dir_lookup(const struct fs_inode *dir, const char *name);

struct fs_dir_entry *find_dir_entry(const struct fs_inode *dir, const char *name);

int add_dir_entry(struct fs_inode *dir, const char *name, uint32_t ino);

int remove_dir_entry(struct fs_inode *dir, const char *name);

bool dir_is_empty(const struct fs_inode *dir);

uint32_t inode_nblocks(const struct fs_inode *inode);

void destroy_inode(struct fs_inode *parent, struct fs_inode *inode);

#endif
