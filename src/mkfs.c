#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include "filesystem.h"

static void initialize_superblock(struct fs_superblock *sb)
{
    sb->magic = FS_MAGIC;
    sb->block_size = BLOCK_SIZE;
    // Número máximo permitido por el bitmap de bloques
    sb->total_blocks = BLOCK_SIZE * 8;
    sb->total_inodes = INODE_TABLE_BLOCKS * INODES_PER_BLOCK;
    sb->free_blocks_count = sb->total_blocks - DATA_BLOCKS_START - 1;
    // Los inodos 0 y 1 no se usan y el directorio raíz
    sb->free_inodes_count = sb->total_inodes - 3;         
    sb->inode_bitmap_block = INODE_BITMAP_BLOCK;
    sb->data_bitmap_block = DATA_BITMAP_BLOCK;
    sb->inode_table_block = INODE_TABLE_START;
    sb->data_blocks_start = DATA_BLOCKS_START;
}

static void write_block(FILE *file, void *block_buf, uint32_t block_number)
{
    if (fseek(file, block_number * BLOCK_SIZE, SEEK_SET) < 0) {
        perror("fseek");
        exit(EXIT_FAILURE);
    }

    if (fwrite(block_buf, BLOCK_SIZE, 1, file) < 1) {
        perror("fwrite");
        exit(EXIT_FAILURE);
    }
}

static void write_inode(FILE *file, struct fs_inode *inode, uint32_t inode_number)
{
    if (fseek(file, INODE_TABLE_START * BLOCK_SIZE + inode_number * INODE_SIZE, SEEK_SET) < 0) {
        perror("fseek");
        exit(EXIT_FAILURE);
    }

    if (fwrite(inode, sizeof(struct fs_inode), 1, file) < 1) {
        perror("fwrite");
        exit(EXIT_FAILURE);
    }
}

int main(int argc, char *argv[])
{
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <filename>\n", argv[0]);
        exit(EXIT_FAILURE);
    }

    char *filename = argv[1];
    
    FILE *disk_image = fopen(filename, "w");
    if (disk_image == NULL) {
        perror("fopen");
        exit(EXIT_FAILURE);
    }

    // SUPERBLOQUE
    struct fs_superblock superblock = {0}; 
    initialize_superblock(&superblock);
    write_block(disk_image, &superblock, SUPERBLOCK_BLOCK);

    // BITMAP DE INODOS
    uint8_t inode_bitmap[BLOCK_SIZE] = {0};
    inode_bitmap[0] = 0x7;
    write_block(disk_image, inode_bitmap, INODE_BITMAP_BLOCK);
    
    // BITMAP DE BLOQUES
    // El bit n es el bloque absoluto n: se marcan los metadatos (0..34) y el
    // primer bloque del raíz (35). Como total_blocks = BLOCK_SIZE * 8, no
    // quedan bits por encima de total_blocks que marcar.
    uint8_t data_bitmap[BLOCK_SIZE] = {0};
    for (uint32_t block = 0; block <= DATA_BLOCKS_START; block++) {
        data_bitmap[block / 8] |= (1 << (block % 8));
    }
    write_block(disk_image, data_bitmap, DATA_BITMAP_BLOCK);

    // TRES PRIMEROS INODOS (0, 1 y el directorio raíz)
    struct fs_inode inode = {0};

    write_inode(disk_image, &inode, 0);
    write_inode(disk_image, &inode, 1);

    // El inodo del directorio raíz
    inode.mode = S_IFDIR | 0755; 
    inode.links_count = 2;          // . y ..
    inode.uid = getuid();
    inode.gid = getgid();
    inode.size = BLOCK_SIZE;

    time_t now = time(NULL);
    inode.atime = now;
    inode.mtime = now;
    inode.ctime = now;

    inode.block[0] = DATA_BLOCKS_START;
    inode.blocks_count = 1;

    write_inode(disk_image, &inode, ROOT_INODE);

    // EL PRIMER BLOQUE CONTIENE LOS DIR_ENTRIEs DE LA RAÍZ
    struct fs_dir_entry entries[DIR_ENTRIES_PER_BLOCK] = {0};

    entries[0].inode = ROOT_INODE;
    strcpy(entries[0].name, ".");
    entries[1].inode = ROOT_INODE;
    strcpy(entries[1].name, "..");

    write_block(disk_image, entries, DATA_BLOCKS_START);


    // ESCRIBIR EL RESTO DE BLOQUES EN BLANCO
    uint8_t empty_block[BLOCK_SIZE] = {0};
    for (uint32_t block = DATA_BLOCKS_START + 1; block < superblock.total_blocks; block++) {
        write_block(disk_image, empty_block, block);
    }
    
    if (fclose(disk_image)) {
        perror("fclose");
        exit(EXIT_FAILURE);
    }

    return 0;
}