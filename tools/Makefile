# Adagio: the programs in bin, one for every .c file of this folder
#
#    make            builds the programs, for example bin/adg-mem from adg-mem.c
#
# The library has to be built first, with make in the folder above. Every
# program lists its arguments when it is run without them.

CC      := $(shell command -v gcc || command -v clang || command -v cc)
CFLAGS  := -O2 -std=c11 -Wall -Wextra

ifneq ($(findstring _NT,$(shell uname -s)),)
   EXE  = .exe
   LIBS = -lshell32
endif

OPTIONS  = -I../include

PROGRAMS = $(patsubst %.c,../bin/%$(EXE),$(wildcard *.c))

all: $(PROGRAMS)

../bin/%$(EXE): %.c ../lib/libadagio.a
	@mkdir -p ../bin
	$(CC) $(CFLAGS) $(OPTIONS) $< -o $@ -L../lib -ladagio $(LIBS)

.PHONY: all
