#ifndef FILE_SYSTEM_H
#define FILE_SYSTEM_H

#include <stdint.h>

#define FS_MAGIC            0xEF53      
#define BLOCK_SIZE          4096        
#define MAX_FILENAME_LEN    251         

#define SUPERBLOCK_BLOCK    0           // Superbloque
#define INODE_BITMAP_BLOCK  1           // Bitmap de inodos
#define DATA_BITMAP_BLOCK   2           // Bitmap de bloques de datos
#define INODE_TABLE_START   3           // Inicio tabla de inodos
#define INODE_TABLE_BLOCKS  32          // 32 bloques * 32 inodos/bloque = 1024 inodos
#define DATA_BLOCKS_START   (INODE_TABLE_START + INODE_TABLE_BLOCKS) // Bloque 35


#define INODE_SIZE          128         // Tamaño del inodo 
#define INODES_PER_BLOCK    (BLOCK_SIZE / INODE_SIZE) 
#define ROOT_INODE          2           // El directorio '/' es el inodo 2


#define DIRECT_BLOCKS       12          // 12 * 4 KB = 48 KB directos
#define INDIRECT_BLOCK_IDX  12          // puntero indirecto simple (+4 MB)
#define TOTAL_BLOCK_PTRS    13          // 12 directos + 1 indirecto simple

#define DIR_ENTRY_SIZE          256
#define DIR_ENTRIES_PER_BLOCK   (BLOCK_SIZE / DIR_ENTRY_SIZE)

struct fs_superblock {
    uint32_t magic;                     // FS_MAGIC (0xEF53)
    uint32_t block_size;
    uint32_t total_blocks;
    uint32_t total_inodes;     
    
    uint32_t free_blocks_count;
    uint32_t free_inodes_count;
    
    uint32_t inode_bitmap_block;
    uint32_t data_bitmap_block;
    uint32_t inode_table_block;
    uint32_t data_blocks_start;
    
    uint8_t  padding[4056];
}; 


struct fs_inode {
    uint16_t mode;                      // Tipo de archivo y permisos
    uint16_t links_count;               // hard links
    uint32_t uid;
    uint32_t gid;
    uint32_t size;                      // Tamaño en bytes
    
    uint64_t atime;                     // Último acceso
    uint64_t mtime;                     // Última modificación
    uint64_t ctime;                     // Último cambio de metadatos/inodo
    
    uint32_t blocks_count;              // Número de bloques de 4KB asignados a este inodo
    uint32_t block[TOTAL_BLOCK_PTRS];   // [0..11] directos, [12] indirecto simple (0 = libre)
    
    uint8_t  padding[32];               // Relleno para llegar a 128 bytes
};


struct fs_dir_entry {
    uint32_t inode;                         // Número de inodo (0 indica entrada libre/borrada)
    char     name[MAX_FILENAME_LEN + 1];    // Nombre del archivo terminado en '\0'
};

#endif // FILE_SYSTEM_H