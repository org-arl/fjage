# fjåge C gateway

This is a fjåge gateway implementation in C.

> [!NOTE]
> A newer fjåge gateway for C and C++ is in [`gateways/rust-c`](../rust-c). It is written in Rust, with C and C++ interfaces on top, and follows the current [gateway specification](../Gateways.md). The two libraries are independent. Both are named `libfjage` and both have a header named `fjage.h`, so a program uses one or the other, not both.

## Building

Prerequisites: [CMake](https://cmake.org/) ≥ 3.1

For building on Linux / macOS :

A Makefile is provided which will invoke CMake to build a static (`libfjage.a`) and dynamic(`libfjage.so/libfjage.dylib`) library for your platform.

```bash
make
```

For building on Windows:

- Ensure [Visual Studio Code](https://code.visualstudio.com/) or a similar IDE is installed and the CMake toolchain is set up.
- open this directory in the IDE. It should automatically identify the CMake target and provide a option to build it, generating the static (`fjage.lib`) and dynamic (`fjage.dll`) libraries. To use the dynamic library, link your program to its import library, `fjage_dll.lib`.

### Cleaning

```bash
make clean
```

### Debugging

A debug build is also available.

```bash
make DEBUG=1 default
```

Current the debug build adds the following features :

- adds a handler for SIGSEV (segmentation fault) to print a stack trace when the applications crashes (Linux / macOS).

## Usage

`fjage.h` header file includes the definition and documentation of the fjåge C APIs that can be used.

## Testing

A test suite is available in the `test` directory. To run the test suite, follow the two steps below:

1. Run a fjåge server in another terminal window at the project root folder as shown below:

    ```bash
    # cd to the project root
    > cd ../..
    > ./fjage.sh
    ```

2. Run the test program:

    On Linux / Max OS X:

    ```bash
    > make test runtest
    ```

    or on Windows, from this directory:

    ```bash
    > cmake -S . -B build -DBUILD_TESTING=ON
    > cmake --build build --config Release --target test_connection test_fjage
    > test_connection.exe
    > test_fjage.exe
    ```

`test_connection` tests how the gateway opens, loses and restores a connection. It needs no fjåge server, and `make runtest` runs it first. Use `./test_connection <name>` to run one group of tests.

With the server running, `make idletest` (or `test_connection.exe idle` on Windows) checks that a gateway that only listens stays connected. It takes 80 seconds.

## Documentation

The documentation is available at [fjåge C APIs](https://org-arl.github.io/fjage/cgw.html).
