# Builds the C++ examples against libfjage.
#
# Build the library first, with `make` in ../../fjage-c. A program of your
# own needs the same two things as these: the include folder and the library.

FJAGE = ../../fjage-c
CXX ?= c++
CXXFLAGS = -std=c++17 -Wall -Wextra -I$(FJAGE)/include
LIBS = $(FJAGE)/build/libfjage.a -lm

# Linux needs a few more system libraries than macOS.
ifneq ($(shell uname -s),Darwin)
  LIBS += -lpthread -ldl
endif

EXAMPLES = hello shell generic custom topics parameters errors

all: $(addprefix build/,$(EXAMPLES))

build/%: %.cpp $(FJAGE)/build/libfjage.a
	mkdir -p build
	$(CXX) $(CXXFLAGS) $< $(LIBS) -o $@

clean:
	rm -rf build

.PHONY: all clean
