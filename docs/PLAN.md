# Plan de implementación

## Funciones FUSE

| Función                         | Para qué                                         | ¿Obligatoria?       | Quién                                 |
| ------------------------------- | ------------------------------------------------ | ------------------- | ------------------------------------- |
| `getattr`                       | `stat`, `ls -l`, todo lo usa                     | Sí                  | B                                     |
| `readdir`                       | listar directorios                               | Sí                  | B                                     |
| `mkdir` / `rmdir`               | crear/borrar directorios                         | Sí                  | B                                     |
| `rename`                        | renombrar/mover ficheros y directorios           | Sí                  | B                                     |
| `utimens`                       | `touch` sobre un fichero existente               | Sí (en la práctica) | B                                     |
| `create`                        | crear ficheros                                   | Sí                  | A                                     |
| `open` / `release`              | pueden ser casi vacías (comprobar que existe)    | Sí                  | A                                     |
| `read` / `write`                | contenido de ficheros                            | Sí                  | A                                     |
| `truncate`                      | `echo x > f` sobre fichero existente (`O_TRUNC`) | Sí (en la práctica) | A                                     |
| `unlink`                        | borrar ficheros                                  | Sí                  | A                                     |
| `statfs`                        | `df`                                             | Opcional            | A                                     |
| `chmod` / `chown`               | permisos/propietarios                            | Opcional            | B                                     |
| `link` / `symlink` / `readlink` | enlaces                                          | Opcional            | A (`link`), B (`symlink`, `readlink`) |

## Reparto

Primero, **juntos**, acordar las cabeceras de las funciones auxiliares (aunque cada uno implemente las suyas):

- **A – capa de bloques/inodos:** `read_inode`, `write_inode`, `alloc_block`/`free_block`, `alloc_inode`/`free_inode` (actualizan bitmap + contadores del superbloque), `inode_get_block(inode, n, alloc)` (traduce bloque lógico→físico, directo o indirecto).
- **B – capa de directorios:** `path_to_inode(path)`, `split_parent(path, &parent, &name)`, `dir_lookup`, `dir_add_entry`, `dir_remove_entry`, `dir_is_empty`.

Luego cada uno implementa sus operaciones FUSE de la tabla.

## Ideas para las partes difíciles

- **Acceso al disco:** hacer `mmap` de **toda** la imagen (≈128 MB) y tratar los bloques como punteros (`disk + n * BLOCK_SIZE`). Evita mezclar `fseek/fread` con `mmap` y simplifica todo. `msync` en `destroy`.
- **Concurrencia:** FUSE es multihilo por defecto; montar con `-s` o usar un mutex global.
- **Resolución de rutas:** recorrer la ruta con `strtok_r` sobre una copia, buscando cada componente en el directorio actual. No hace falta construir un array de tokens.
- **`write` con offset:** bucle bloque a bloque: `blk = offset / BLOCK_SIZE`, `off = offset % BLOCK_SIZE`, copiar `min(BLOCK_SIZE - off, restante)`; pedir el bloque con `alloc = true`. Actualizar `size` si crece. Límite: 12 + 1024 bloques (≈4 MB) → `EFBIG`.
- **`truncate`:** liberar los bloques por encima del nuevo tamaño y el bloque indirecto si ya no se usa. Si crece, basta con cambiar `size` (huecos = ceros).
- **Directorios:** entrada libre = `inode == 0`. Si no queda hueco, asignar otro bloque y `size += BLOCK_SIZE`.
- **Contadores de enlaces:** `mkdir` → hijo `links = 2`, padre `links++`. `rmdir` → padre `links--`; fallar con `ENOTEMPTY` si hay algo más que `.` y `..`. `unlink` → `links--` y liberar inodo + bloques al llegar a 0.
- **`rename`** (la más delicada):
  - Si el destino existe: fichero → se borra; directorio → solo si está vacío.
  - Si se mueve un directorio entre padres: actualizar su entrada `..` y los `links` de ambos padres.
  - Prohibir mover un directorio dentro de sí mismo (`EINVAL`).
- **Symlinks:** guardar la ruta destino en un bloque de datos (`mode = S_IFLNK`).

## Revisión de `mkfs.c`

Correcto: tamaños de structs (superbloque 4096, inodo 128, entrada 256), bitmaps, contadores libres y raíz con `.` y `..`.

Problemas / mejoras:

1. **Incoherencia en números de bloque:** `mkfs` guarda `block[0] = DATA_BLOCKS_START` (absoluto), pero `read_block` en `filesystem.c` suma `DATA_BLOCKS_START` otra vez. Usar siempre **absolutos** (así `0` puede seguir significando "sin bloque"); el bitmap sí es relativo (`bit i` ↔ bloque `DATA_BLOCKS_START + i`).
2. Añadir `_Static_assert(sizeof(struct fs_inode) == INODE_SIZE, ...)` (y para superbloque y `fs_dir_entry`) en `filesystem.h`.
3. Escribir 32 768 bloques vacíos uno a uno es lento: basta `ftruncate(fd, total_blocks * BLOCK_SIZE)`.

## Problemas ya visibles en `filesystem.c`

- `fopen(..., "rw")` no es válido → `"r+"`.
- `mmap` con `sizeof(puntero)`; `inode_bitmap` con `PROT_READ | PROT_READ`.
- Ruta `"disk.img"` fija y `argv` se pasa entero a `fuse_main` → FUSE tomaría `disk.img` como punto de montaje. Leer `argv[1]` y quitarlo antes de llamar a `fuse_main`.
- `split_path` no compila; usar `<errno.h>` en vez de `<asm-generic/errno-base.h>`.
- `getattr` debe rellenar también `st_atime/st_mtime/st_ctime` y `st_ino`; `st_blocks` va en unidades de 512 B (`blocks_count * 8`).
