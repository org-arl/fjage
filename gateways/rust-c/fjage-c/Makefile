# Builds libfjage from the Rust sources, and the C and C++ tests.
#
#   make        library, in build/
#   make test   tests against a fjåge container on port FJAGE_TEST_PORT

CARGO ?= cargo
CC ?= cc
CXX ?= c++
BUILD = build
TARGET = ../target/release
# GCC warns about each field given to fjage_new(), since the field is also set to its default.
CFLAGS = -std=c99 -pedantic -Wall -Wextra -Wno-override-init -Werror -g -Iinclude
CXXFLAGS = -std=c++17 -pedantic -Wall -Wextra -Werror -g -Iinclude
SANITIZE ?= -fsanitize=address,undefined -fno-omit-frame-pointer

UNAME := $(shell uname -s)
ifeq ($(UNAME),Darwin)
  SHARED = libfjage.dylib
  SHARED_BUILT = libfjage_c.dylib
  SYSLIBS = -lm
else
  SHARED = libfjage.so
  SHARED_BUILT = libfjage_c.so
  SYSLIBS = -lgcc_s -lutil -lrt -lpthread -lm -ldl -lc
endif

.PHONY: all lib test test-c test-cpp clean

all: lib

lib: $(BUILD)/libfjage.a $(BUILD)/$(SHARED)

$(BUILD)/libfjage.a $(BUILD)/$(SHARED): FORCE
	$(CARGO) build --release -p fjage-c
	mkdir -p $(BUILD)
	cp $(TARGET)/libfjage_c.a $(BUILD)/libfjage.a
	cp $(TARGET)/$(SHARED_BUILT) $(BUILD)/$(SHARED)
ifeq ($(UNAME),Darwin)
	install_name_tool -id @rpath/$(SHARED) $(BUILD)/$(SHARED)
endif

FORCE:

$(BUILD)/test_c: tests/test.c $(BUILD)/libfjage.a include/fjage.h include/fjage/messages.h
	$(CC) $(CFLAGS) $(SANITIZE) $< $(BUILD)/libfjage.a $(SYSLIBS) -lpthread -o $@

$(BUILD)/test_cpp: tests/test.cpp $(BUILD)/libfjage.a include/fjage.hpp include/fjage/messages.hpp
	$(CXX) $(CXXFLAGS) $(SANITIZE) $< $(BUILD)/libfjage.a $(SYSLIBS) -lpthread -o $@

test: test-c test-cpp

test-c: $(BUILD)/test_c
	$(BUILD)/test_c

test-cpp: $(BUILD)/test_cpp
	$(BUILD)/test_cpp

clean:
	rm -rf $(BUILD)
