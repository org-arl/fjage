DEBUG ?= 0
ifeq ($(DEBUG), 1)
    CFLAGS += -DDEBUG
endif

default:
	cmake -DCMAKE_C_FLAGS="$(CFLAGS)" -S . -B build
	cmake --build build

test:
	cmake -DCMAKE_C_FLAGS="$(CFLAGS)" -S . -B build -DBUILD_TESTING=ON
	cmake --build build

runtest:
	./test_connection
	./test_fjage $(DEVICE)

# needs a fjage master container on port 5081, and takes 80 s
idletest:
	./test_connection idle

clean:
	rm -fr libfjage.a libfjage.dylib libfjage.so test_fjage test_connection build

.PHONY: all clean
