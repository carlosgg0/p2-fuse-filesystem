#ifndef FILE_SYSTEM_H
#define FILE_SYSTEM_H

#include <stdint.h>

#define FS_MAGIC            0xEF53      
#define BLOCK_SIZE          4096        
#define MAX_FILENAME_LEN    251         

#define SUPERBLOCK_BLOCK    0           // Bloque 0: Superbloque
#define INODE_BITMAP_BLOCK  1           // Bloque 1: Bitmap de inodos
#define DATA_BITMAP_BLOCK   2           // Bloque 2: Bitmap de bloques de datos
#define INODE_TABLE_START   3           // Bloque 3: Inicio tabla de inodos
#define INODE_TABLE_BLOCKS  32          // 32 bloques * 32 inodos/bloque = 1024 inodos
#define DATA_BLOCKS_START   (INODE_TABLE_START + INODE_TABLE_BLOCKS) // Bloque 35


#define INODE_SIZE          128         // Tamaño fijo de cada inodo en bytes
#define INODES_PER_BLOCK    (BLOCK_SIZE / INODE_SIZE) // 32 inodos por bloque
#define ROOT_INODE          2           // El directorio raíz '/' siempre es el inodo 2


#define DIRECT_BLOCKS       12          // 12 * 4 KB = 48 KB directos
#define INDIRECT_BLOCK_IDX  12          // Índice 12: puntero indirecto simple (+4 MB)
#define TOTAL_BLOCK_PTRS    13          // 12 directos + 1 indirecto simple


struct fs_superblock {
    uint32_t magic;                 // FS_MAGIC (0xEF53)
    uint32_t block_size;            // Tamaño del bloque (4096)
    uint32_t total_blocks;          // Número total de bloques en la imagen de disco
    uint32_t total_inodes;          // Número total de inodos (ej. 1024)
    
    uint32_t free_blocks_count;     // Bloques de datos libres (útil para statfs)
    uint32_t free_inodes_count;     // Inodos libres (útil para statfs)
    
    uint32_t inode_bitmap_block;    // Bloque donde empieza el bitmap de inodos (1)
    uint32_t data_bitmap_block;     // Bloque donde empieza el bitmap de datos (2)
    uint32_t inode_table_block;     // Bloque donde empieza la tabla de inodos (3)
    uint32_t data_blocks_start;     // Primer bloque de datos (35)
    
    uint8_t  padding[4056];         // Relleno hasta completar los 4096 bytes
}; 


struct fs_inode {
    uint16_t mode;                  // Tipo de archivo (S_IFREG, S_IFDIR, S_IFLNK) + permisos (0755, 0644)
    uint16_t links_count;           // Contador de enlaces duros (hard links)
    uint32_t uid;                   // ID del usuario propietario
    uint32_t gid;                   // ID del grupo propietario
    uint32_t size;                  // Tamaño del archivo en bytes
    
    uint64_t atime;                 // Último acceso (timestamp UNIX)
    uint64_t mtime;                 // Última modificación de contenido
    uint64_t ctime;                 // Último cambio de metadatos/inodo
    
    uint32_t blocks_count;          // Número de bloques de 4KB asignados a este inodo
    uint32_t block[TOTAL_BLOCK_PTRS]; // [0..11] directos, [12] indirecto simple (0 = libre)
    
    uint8_t  padding[32];           // Relleno hasta completar exactamente 128 bytes
};


struct fs_dir_entry {
    uint32_t inode;                 // Número de inodo (0 indica entrada libre/borrada)
    char     name[MAX_FILENAME_LEN + 1]; // Nombre del archivo terminado en '\0'
};

#endif // FILE_SYSTEM_H