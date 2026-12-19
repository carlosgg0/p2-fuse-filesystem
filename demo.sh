#!/bin/bash
# Demo del sistema de ficheros FUSE.
# Los pasos 5 y 7 producen errores a propósito (por eso no se usa set -e).

# 0. Montar (formatea disk.img y lo monta en mount_point/)
make mount
mount | grep mount_point
cd mount_point

# 1. Estado inicial: solo . y .., y el espacio libre (statfs)
ls -la
df -h .

# 2. Ficheros: crear, leer, añadir y sobrescribir (create, write, read, truncate)
echo "Hola, clase" > hola.txt
cat hola.txt
echo "Segunda línea" >> hola.txt
cat hola.txt
echo "Sobrescrito" > hola.txt
cat hola.txt
truncate -s 5 hola.txt && cat hola.txt; echo
ls -l

# 3. Directorios: crear, anidar y mover/renombrar (mkdir, readdir, rename)
mkdir -p docs/apuntes
mv hola.txt docs/apuntes/
mv docs/apuntes docs/notas
ls -R

# 4. Fichero grande: pasa de 48 KiB, así que usa el bloque indirecto
head -c 1M /dev/urandom > grande.bin
ls -lh grande.bin
cp grande.bin copia.bin && md5sum grande.bin copia.bin   # las dos sumas coinciden
df -h .                                                  # baja el espacio libre

# 5. Límite de tamaño: unos 4 MiB por fichero
head -c 5M /dev/zero > enorme.bin                        # error "File too large"

# 6. Fechas (utimens)
touch -d "2000-01-01 12:00" copia.bin
ls -l copia.bin

# 7. Borrado (unlink, rmdir)
rm copia.bin enorme.bin
rmdir docs                                               # error "Directory not empty"
rm -r docs
ls -la
df -h .                                                  # el espacio se recupera

# 8. Persistencia: desmontar y volver a montar SIN formatear
cd ..
make umount
./filesystem disk.img mount_point
md5sum mount_point/grande.bin                            # misma suma que en el paso 4
make umount
