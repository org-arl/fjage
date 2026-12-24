////////////////////////////////////////////////////////////////////
//
// Tests for opening, losing and restoring a connection. These need no
// fjage container.
//
// $ cd gateways/c
// $ make test
// $ ./test_connection
//
////////////////////////////////////////////////////////////////////

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#endif

#include "fjage.h"

static int passed = 0;
static int failed = 0;

static void test_assert(const char* name, int pass) {
  printf("%s: %s\n", name, pass ? "PASSED" : "FAILED");
  fflush(stdout);
  if (pass) passed++;
  else failed++;
}

//// fake master container

static void close_fd(int fd) {
#ifdef _WIN32
  closesocket(fd);
#else
  close(fd);
#endif
}

// Listen on a port, or on any free port if it is 0. The port is updated to the one in use.
static int start_listening(int* port) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  int on = 1;
#ifndef _WIN32
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
#endif
  (void)on;
  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = htons(*port);
  socklen_t len = sizeof(addr);
  if (bind(fd, (struct sockaddr*)&addr, len) < 0 || listen(fd, 5) < 0 ||
      getsockname(fd, (struct sockaddr*)&addr, &len) < 0) {
    printf("*** ERROR: could not listen on port %d\n", *port);
    exit(1);
  }
  *port = ntohs(addr.sin_port);
  return fd;
}

//// tests

static void test_failed_open(void) {
  int port = 0;
  close_fd(start_listening(&port));   // nothing listens on this port any more
  int opened = 0;
  for (int i = 0; i < 5; i++)
    if (fjage_tcp_open("127.0.0.1", port) != NULL) opened++;
  test_assert("open (refused)", opened == 0);
  test_assert("open (unknown host)", fjage_tcp_open("host.invalid", port) == NULL);
#ifndef _WIN32
  int fd1 = dup(0);
  close(fd1);
  for (int i = 0; i < 5; i++) fjage_tcp_open("127.0.0.1", port);
  int fd2 = dup(0);
  close(fd2);
  test_assert("open (no descriptor leak)", fd1 == fd2);
#endif
}

int main(void) {
  printf("\n");
#ifdef _WIN32
  WSADATA wsaData;
  WSAStartup(MAKEWORD(2,2), &wsaData);
#endif
  test_failed_open();
  printf("\n*** %d test(s) PASSED, %d test(s) FAILED ***\n\n", passed, failed);
  return failed;
}
