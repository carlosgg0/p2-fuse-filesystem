# Sistema de ficheros con FUSE

Sistema de ficheros en espacio de usuario implementado con FUSE. Se compone de 
dos programas:

- `mkfs`: formatea una imagen de disco (`disk.img`) con el diseño del 
  sistema de ficheros (superbloque, bitmaps, tabla de inodos y bloques de datos).
- `filesystem`: monta la imagen en un directorio usando FUSE.

## Requisitos

- `gcc` y `make`
- Librería de desarrollo de FUSE 2 (`libfuse-dev`)

```bash
sudo apt install build-essential libfuse-dev
```

## Compilación

```bash
make
```

Genera los ejecutables `filesystem` y `mkfs`. Solo se recompila lo que haya cambiado.

## Ejecución

```bash
make mount
```

Este comando:

1. Compila el proyecto si hace falta.
2. Crea el directorio `mount_point/`.
3. Formatea `disk.img` con `mkfs`. **El contenido anterior de la imagen se pierde en cada montaje.**
4. Monta `disk.img` en `mount_point/`.

Para desmontar:

```bash
make umount
```

Para borrar ejecutables, objetos, la imagen y el punto de montaje:

```bash
make umount   # si está montado
make clean
```

> No ejecutes `make clean` con el sistema montado: `rm -rf mount_point` actuaría a través de FUSE.

## Pruebas

Con el sistema montado (`make mount`), desde otra terminal:

```bash
# Comprobar que está montado
mount | grep mount_point
df -h mount_point

# Listar el directorio raíz
ls -la mount_point

# Crear y leer ficheros
echo "hola mundo" > mount_point/prueba.txt
cat mount_point/prueba.txt
stat mount_point/prueba.txt

# Directorios
mkdir mount_point/dir
touch mount_point/dir/a.txt
ls -la mount_point/dir

# Borrado
rm mount_point/dir/a.txt
rmdir mount_point/dir
rm mount_point/prueba.txt
```

### Persistencia

Para comprobar que los datos se guardan en `disk.img`, desmonta y vuelve a montar **sin formatear**:

```bash
make umount
./filesystem disk.img mount_point
ls -la mount_point
```

### Inspeccionar la imagen

```bash
# Superbloque (bloque 0): los primeros 4 bytes deben ser el magic 0xEF53 (53 ef 00 00, little-endian)
xxd -l 64 disk.img

# Bitmap de inodos (bloque 1) y de datos (bloque 2)
xxd -s 4096 -l 64 disk.img
xxd -s 8192 -l 64 disk.img
```

## Depuración

Si el sistema de ficheros falla o el montaje se queda bloqueado:

```bash
# Forzar el desmontaje
fusermount -u mount_point
# o, si está ocupado
fusermount -uz mount_point
```
