CC = gcc
EXEC = filesystem
MKFS = mkfs
SRC_DIR = src
DIR = mount_point
FILE = disk.img
INC_DIR = include

CFLAGS = -Wall -Wextra -I$(INC_DIR) -D_FILE_OFFSET_BITS=64
LDLIBS = -lfuse -pthread

.PHONY: all mount umount clean

all: $(EXEC) $(MKFS)

$(EXEC): $(SRC_DIR)/filesystem.o $(SRC_DIR)/fs_core.o
	$(CC) $^ -o $@ $(LDLIBS)

$(MKFS): $(SRC_DIR)/mkfs.o
	$(CC) $^ -o $@

$(SRC_DIR)/%.o: $(SRC_DIR)/%.c $(INC_DIR)/filesystem.h
	$(CC) $(CFLAGS) -c $< -o $@

$(SRC_DIR)/filesystem.o $(SRC_DIR)/fs_core.o: $(INC_DIR)/fs_core.h

mount: all
	mkdir -p $(DIR)
	./$(MKFS) $(FILE)
	./$(EXEC) $(FILE) $(DIR)

umount:
	fusermount -u $(DIR)

clean:
	rm -f $(EXEC) $(MKFS) $(SRC_DIR)/*.o $(FILE)
	rm -rf $(DIR)