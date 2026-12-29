# Builds the C examples against libfjage.
#
# Build the library first, with `make` in ../../fjage-c. A program of your
# own needs the same two things as these: the include folder and the library.

FJAGE = ../../fjage-c
CC ?= cc
# GCC warns about each field given to fjage_new(), since the field is also set to its default.
CFLAGS = -std=c99 -Wall -Wextra -Wno-override-init -I$(FJAGE)/include
LIBS = $(FJAGE)/build/libfjage.a -lm

# Linux needs a few more system libraries than macOS.
ifneq ($(shell uname -s),Darwin)
  LIBS += -lpthread -ldl
endif

EXAMPLES = hello shell generic custom topics parameters errors

all: $(addprefix build/,$(EXAMPLES))

build/%: %.c $(FJAGE)/build/libfjage.a
	mkdir -p build
	$(CC) $(CFLAGS) $< $(LIBS) -o $@

clean:
	rm -rf build

.PHONY: all clean
