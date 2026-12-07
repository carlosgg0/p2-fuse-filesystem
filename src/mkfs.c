#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include "filesystem.h"

int main(int argc, char *argv[])
{
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <filename>\n", argv[0]);
        exit(EXIT_FAILURE);
    }

    char *filename = argv[1];
    
    struct fs_superblock superblock = {0}; 
    superblock.magic = FS_MAGIC;
    superblock.block_size = BLOCK_SIZE;
    superblock.total_blocks = DATA_BLOCKS_START +  BLOCK_SIZE * 8;      // Número máximo permitido por el bit-map de bloques
    superblock.total_inodes = INODE_TABLE_BLOCKS * INODES_PER_BLOCK;
    superblock.free_blocks_count = superblock.total_blocks - DATA_BLOCKS_START;
    superblock.free_inodes_count = superblock.total_inodes - 3;         // Los i-nodos 0 y 1 no se usan y el directorio raíz
    
    superblock.inode_bitmap_block = INODE_BITMAP_BLOCK;
    superblock.data_bitmap_block = DATA_BITMAP_BLOCK;
    superblock.inode_table_block = INODE_TABLE_START;
    superblock.data_blocks_start = DATA_BLOCKS_START;

    FILE *disk_image = fopen(filename, "w");
    if (disk_image == NULL) {
        perror("fopen");
        exit(EXIT_FAILURE);
    }

    size_t written = fwrite(&superblock, 1, BLOCK_SIZE, disk_image);
    if (written < BLOCK_SIZE) {
        perror("fwrite");
        exit(EXIT_FAILURE);
    }

    uint8_t inode_bitmap[BLOCK_SIZE] = {0};
    
    // La convención es #bloque = 8 * Byte + i (donde i es la posición dentro del byte desde el bit menos significante)
    inode_bitmap[0] = 0x7; // 0000 0111
    
    written = fwrite(&inode_bitmap, BLOCK_SIZE, 1, disk_image);
    if (written < BLOCK_SIZE) {
        perror("fwrite");
        exit(EXIT_FAILURE);
    }
    
    uint8_t data_bitmap[BLOCK_SIZE] = {0};

    written = fwrite(&data_bitmap, BLOCK_SIZE, 1, disk_image);
    if (written < BLOCK_SIZE) {
        perror("fwrite");
        exit(EXIT_FAILURE);
    }

    struct fs_inode inode = {0};
    
    // Los dos primeros inodos que no se usan
    written = fwrite(&inode, sizeof(inode), 2, disk_image);
    if (written < 2) {
        perror("fwrite");
        exit(EXIT_FAILURE);
    }

    // El inodo del directorio raíz
    inode.mode = S_IFDIR | 0755; 
    inode.links_count = 2;          // . y ..
    inode.uid = getuid();
    inode.gid = getgid();
    inode.size = BLOCK_SIZE;



    if (fclose(disk_image)) {
        perror("fclose");
        exit(EXIT_FAILURE);
    }

    return 0;
}