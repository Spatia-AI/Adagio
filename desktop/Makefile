# Adagio: the program with a window
#
#    make            builds adagio in this folder
#    make clean      removes adagio and its resources
#
# Two libraries are needed, and both are built first with a plain make:
# lib/libadagio.a in the folder above and Spatia-desktop. Spatia-desktop is
# looked for in the folder next to Adagio, and another place can be given:
#
#    make DESKTOP=path

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------

DESKTOP ?= ../../Spatia-desktop

ifneq ($(findstring _NT,$(shell uname -s)),)
   EXE       = .exe
   GUI       = -mwindows
   LIBS      = -lole32 -lshlwapi -luser32 -luuid
   RESOURCES = adagio-rc.o
else ifeq ($(shell uname -s),Darwin)
   LIBS      = -framework Cocoa -framework WebKit
else
   LIBS      = $(shell pkg-config --libs gtk4 webkitgtk-6.0)
endif

# ---------------------------------------------------------------------------
# Compiler and flags
# ---------------------------------------------------------------------------

CC      := $(shell command -v gcc || command -v clang || command -v cc)
CFLAGS  := -O2 -std=c11 -Wall -Wextra
OPTIONS  = -I../include -I$(DESKTOP)/include

# ---------------------------------------------------------------------------
# Files
# ---------------------------------------------------------------------------

PROGRAM   = adagio$(EXE)
HEADERS   = ../include/adagio.h $(DESKTOP)/include/spatia-desktop.h
LIBRARIES = ../lib/libadagio.a $(DESKTOP)/lib/libspatia-desktop.a

# ---------------------------------------------------------------------------
# Rules
# ---------------------------------------------------------------------------

all: $(PROGRAM)

$(PROGRAM): adagio.c $(RESOURCES) $(HEADERS) $(LIBRARIES) Makefile
	$(CC) $(CFLAGS) $(GUI) $(OPTIONS) $< $(RESOURCES) -o $@ $(LIBRARIES) $(LIBS)

# On Windows the icon is built into the program.
adagio-rc.o: adagio.rc adagio.ico
	windres $< -o $@

clean:
	rm -f $(PROGRAM) adagio-rc.o

.PHONY: all clean
