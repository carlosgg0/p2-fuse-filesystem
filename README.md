# Sistema de ficheros con FUSE

Sistema de ficheros en espacio de usuario implementado con FUSE. Se compone de 
dos programas:

- `mkfs`: formatea la imagen de disco (`disk.img`) con el diseño del 
  sistema de ficheros (superbloque, bitmaps, tabla de inodos y bloques de datos).
- `filesystem`: monta la imagen en un directorio usando FUSE.

## Requisitos

- `gcc` y `make`
- Librería de desarrollo de FUSE 2 (`libfuse-dev`)

```bash
sudo apt install build-essential libfuse-dev
```

## Ejecución

Para montar:

```bash
make mount
```

1. Compila el proyecto si hace falta.
2. Crea el directorio `mount_point/`.
3. Formatea `disk.img` con `mkfs`. 
4. Monta `disk.img` en `mount_point/`.

Para desmontar:

```bash
make umount
```

Una vez desmontado, borrar ejecutables, objetos, la imagen y el punto de montaje:

```bash
make clean
```

## Estructura del código

El código fuente está organizado de la siguiente manera:

```bash
├── include
│   ├── filesystem.h  # cabeceras del diseño
│   └── fs_core.h     # declaraciones de funciones auxiliares
├── Makefile
├── README.md
└── src
    ├── filesystem.c  # operaciones FUSE
    ├── fs_core.c     # definición de funciones auxiliares
    └── mkfs.c        # formateo inicial del disco
```

### Persistencia

Para comprobar que los datos se guardan en `disk.img`, desmonta y vuelve a montar **sin formatear**:

> Así se puede hacer la prueba cruzada con el código del supergrupo

```bash
make umount
./filesystem disk.img mount_point
ls -la mount_point
```
