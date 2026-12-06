CC      = gcc
CFLAGS  = -m32 -c -ffreestanding -nostdlib -fno-builtin -Wformat -Wformat-security
NASM    = nasm
LD      = ld

LIBC_SRCS = libc/stdio.c libc/stdlib.c libc/string.c libc/socket.c
LIBC_OBJS = $(LIBC_SRCS:.c=.o)

COMMON = start.o $(LIBC_OBJS)

PROGRAMS = hello shell lspci nc ifconfig nettest netstat
ELFS     = $(PROGRAMS:=.elf)

.PHONY: all clean

all: $(ELFS)

%.elf: %.o $(COMMON) user.ld
	$(LD) -m elf_i386 -nostdlib -static -T user.ld -o $@ $< $(COMMON)
	mkdir -p ../initrd
	cp $@ ../initrd/

%.o: %.c
	$(CC) $(CFLAGS) -Ilibc $< -o $@

start.o: start.asm
	$(NASM) -f elf32 start.asm -o start.o

libc/%.o: libc/%.c
	$(CC) $(CFLAGS) -Ilibc libc/$*.c -o libc/$*.o

clean:
	$(RM) $(ELFS) start.o $(PROGRAMS:=.o) $(LIBC_OBJS)
