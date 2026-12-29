////////////////////////////////////////////////////////////////////
//
// Tests for opening, losing and restoring a connection. These need no
// fjage container, except for the idle test, which takes 80 s and runs
// only when named.
//
// $ cd gateways/c
// $ make test
// $ ./test_connection            (or name one group, e.g. ./test_connection keepalive)
//
////////////////////////////////////////////////////////////////////

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <unistd.h>
#include <pthread.h>
#include <sys/select.h>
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

//// platform helpers

static double current_time(void) {
#ifdef _WIN32
  return GetTickCount64()/1000.0;
#else
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec + ts.tv_nsec/1e9;
#endif
}

static void sleep_ms(int ms) {
#ifdef _WIN32
  Sleep(ms);
#else
  usleep(ms*1000);
#endif
}

typedef void (*thread_fn_t)(void*);

typedef struct {
  thread_fn_t fn;
  void* arg;
#ifdef _WIN32
  HANDLE handle;
#else
  pthread_t handle;
#endif
} my_thread_t;

#ifdef _WIN32
static DWORD WINAPI thread_main(LPVOID p) {
#else
static void* thread_main(void* p) {
#endif
  my_thread_t* t = p;
  t->fn(t->arg);
  return 0;
}

static void start_thread(my_thread_t* t, thread_fn_t fn, void* arg) {
  t->fn = fn;
  t->arg = arg;
#ifdef _WIN32
  t->handle = CreateThread(NULL, 0, thread_main, t, 0, NULL);
#else
  pthread_create(&t->handle, NULL, thread_main, t);
#endif
}

static void join_thread(my_thread_t* t) {
#ifdef _WIN32
  WaitForSingleObject(t->handle, INFINITE);
  CloseHandle(t->handle);
#else
  pthread_join(t->handle, NULL);
#endif
}

//// fake master container

#define ALIVE     "{\"alive\": true}"
#define SIGN_OFF  "{\"alive\": false}"
#define LINE_LEN  1024

typedef struct {
  int port;
  int listener;
  int fd;             // connection to the gateway
  fjage_gw_t gw;
} master_t;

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

static bool readable(int fd, int timeout) {
  fd_set fds;
  FD_ZERO(&fds);
  FD_SET(fd, &fds);
  struct timeval tv = { timeout/1000, (timeout%1000)*1000 };
  return select(fd+1, &fds, NULL, NULL, &tv) > 0;
}

// Accept a connection from the gateway.
static bool master_accept(master_t* m, int timeout) {
  m->fd = readable(m->listener, timeout) ? (int)accept(m->listener, NULL, NULL) : -1;
  return m->fd >= 0;
}

static void master_send(master_t* m, const char* line) {
  char s[LINE_LEN+1];
  int n = snprintf(s, sizeof(s), "%s\n", line);
  send(m->fd, s, n, 0);
}

static void master_send_msg(master_t* m, const char* clazz, const char* recipient) {
  char s[LINE_LEN];
  snprintf(s, sizeof(s), "{\"action\": \"send\", \"message\": {\"clazz\": \"%s\", \"data\": {\"msgID\": \"1\", \"recipient\": \"%s\"}}}", clazz, recipient);
  master_send(m, s);
}

// Read a line from the gateway. Returns an empty line on timeout or if the connection is closed.
static const char* master_read(master_t* m, int timeout) {
  static char s[LINE_LEN];
  int n = 0;
  while (n < LINE_LEN-1 && readable(m->fd, timeout) && recv(m->fd, s+n, 1, 0) == 1 && s[n] != '\n') n++;
  s[n] = 0;
  return s;
}

// Start a master and connect a gateway to it.
static master_t connect_gateway(void) {
  master_t m = { 0 };
  m.listener = start_listening(&m.port);
  m.gw = fjage_tcp_open("127.0.0.1", m.port);
  if (m.gw == NULL || !master_accept(&m, 1000)) {
    printf("*** ERROR: could not connect to the fake master\n");
    exit(1);
  }
  if (strstr(master_read(&m, 1000), "wantsMessagesFor") == NULL) test_assert("watch list on open", false);
  return m;
}

static void disconnect_gateway(master_t* m) {
  fjage_close(m->gw);
  if (m->fd >= 0) close_fd(m->fd);
  if (m->listener >= 0) close_fd(m->listener);
}

//// tests

static bool received(fjage_msg_t msg, const char* clazz) {
  bool rv = msg != NULL && !strcmp(fjage_msg_get_clazz(msg), clazz);
  fjage_msg_destroy(msg);
  return rv;
}

static int send_msg(fjage_gw_t gw) {
  return fjage_send(gw, fjage_msg_create("Test", FJAGE_INFORM));
}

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

static void test_names(void) {
  master_t m[20];
  int same = 0;
  for (int i = 0; i < 20; i++) {
    m[i] = connect_gateway();
    for (int j = 0; j < i; j++)
      if (!strcmp(fjage_get_agent_id(m[i].gw), fjage_get_agent_id(m[j].gw))) same++;
  }
  test_assert("open (different names)", same == 0);
  for (int i = 0; i < 20; i++) disconnect_gateway(&m[i]);
}

static void test_keepalive(void) {
  master_t m = connect_gateway();
  master_send(&m, ALIVE);
  double t0 = current_time();
  fjage_msg_t msg = fjage_receive(m.gw, NULL, NULL, 200);
  test_assert("alive (receive)", msg == NULL && current_time()-t0 > 0.15 && !strcmp(master_read(&m, 1000), ALIVE));
  master_send(&m, ALIVE);
  sleep_ms(100);
  fjage_receive(m.gw, NULL, NULL, 0);
  test_assert("alive (receive, timeout 0)", !strcmp(master_read(&m, 1000), ALIVE));
  master_send(&m, ALIVE);
  sleep_ms(100);
  test_assert("alive (is_connected)", fjage_is_connected(m.gw) && !strcmp(master_read(&m, 1000), ALIVE));
  master_send(&m, ALIVE);
  sleep_ms(100);
  test_assert("alive (send)", send_msg(m.gw) == 0 && !strcmp(master_read(&m, 1000), ALIVE));
  test_assert("alive (message sent)", strstr(master_read(&m, 1000), "\"clazz\": \"Test\"") != NULL);
  disconnect_gateway(&m);
}

static void send_two(void* p) {
  master_t* m = p;
  sleep_ms(200);
  master_send_msg(m, "B", fjage_get_agent_id(m->gw));
  sleep_ms(300);
  master_send_msg(m, "C", fjage_get_agent_id(m->gw));
}

static void test_receive_forever(void) {
  master_t m = connect_gateway();
  my_thread_t t;
  const char* clazzes[] = { "C" };
  start_thread(&t, send_two, &m);
  test_assert("receive (longest timeout)", received(fjage_receive(m.gw, "C", NULL, LONG_MAX), "C"));
  join_thread(&t);
  start_thread(&t, send_two, &m);
  test_assert("receive_any (longest timeout)", received(fjage_receive_any(m.gw, clazzes, 1, LONG_MAX), "C"));
  join_thread(&t);
  disconnect_gateway(&m);
}

static void test_receive_now(void) {
  master_t m = connect_gateway();
  const char* aid = fjage_get_agent_id(m.gw);
  double t0 = current_time();
  test_assert("receive (timeout 0, no message)", fjage_receive(m.gw, NULL, NULL, 0) == NULL && current_time()-t0 < 0.1);
  t0 = current_time();
  test_assert("receive (negative timeout)", fjage_receive(m.gw, NULL, NULL, -1) == NULL && current_time()-t0 < 0.1);
  master_send_msg(&m, "A", aid);
  sleep_ms(100);
  test_assert("receive (timeout 0)", received(fjage_receive(m.gw, NULL, NULL, 0), "A"));
  // unread messages that do not match must not stop the gateway from noticing new data
  for (int i = 0; i < 600; i++) master_send_msg(&m, "B", aid);
  master_send_msg(&m, "C", aid);
  test_assert("receive (after unread messages)", received(fjage_receive(m.gw, "C", NULL, 1000), "C"));
  test_assert("receive (unread message)", received(fjage_receive(m.gw, NULL, NULL, 0), "B"));
  disconnect_gateway(&m);
}

// The list of subscriptions has room for 1024 characters, including the end of each topic and of the list.
static void test_subscriptions(void) {
  master_t m = connect_gateway();
  char topic[1024];
  memset(topic, 't', sizeof(topic));
  topic[1023] = 0;
  test_assert("subscribe (topic too long)", fjage_subscribe(m.gw, topic) == -1 && !fjage_is_subscribed(m.gw, topic));
  topic[1022] = 0;
  test_assert("subscribe (longest topic)", fjage_subscribe(m.gw, topic) == 0 && fjage_is_subscribed(m.gw, topic));
  test_assert("subscribe (list full)", fjage_subscribe(m.gw, "t") == -1 && !fjage_is_subscribed(m.gw, "t"));
  test_assert("unsubscribe (longest topic)", fjage_unsubscribe(m.gw, topic) == 0 && fjage_subscribe(m.gw, "t") == 0);
  disconnect_gateway(&m);
}

// Answer a directory query, with an alive message right behind the answer.
static void answer_query(void* p) {
  master_t* m = p;
  char rq[LINE_LEN], rsp[LINE_LEN], id[64] = "";
  strcpy(rq, master_read(m, 1000));
  const char* s = strstr(rq, "\"id\": \"");
  if (s != NULL) sscanf(s, "\"id\": \"%63[^\"]", id);
  snprintf(rsp, sizeof(rsp), "{\"id\": \"%s\", \"inResponseTo\": \"agentForService\", \"agentID\": \"abc\"}\n" ALIVE, id);
  master_send(m, rsp);
}

static void test_directory(void) {
  master_t m = connect_gateway();
  my_thread_t t;
  start_thread(&t, answer_query, &m);
  double t0 = current_time();
  fjage_aid_t aid = fjage_agent_for_service(m.gw, "svc");
  test_assert("agent_for_service (followed by alive)", aid != NULL && !strcmp(aid, "abc") && current_time()-t0 < 1);
  fjage_aid_destroy(aid);
  join_thread(&t);
  disconnect_gateway(&m);
}

static void close_later(void* p) {
  master_t* m = p;
  sleep_ms(300);
  close_fd(m->fd);
  m->fd = -1;
}

// Check that calls report a lost connection, and do so without waiting.
static void test_calls_after_loss(master_t* m, const char* how) {
  char name[64];
  fjage_aid_t topic = fjage_aid_topic("topic");
  double t0 = current_time();
  bool ok = fjage_receive(m->gw, NULL, NULL, 2000) == NULL;
  ok = ok && !fjage_is_connected(m->gw);
  ok = ok && send_msg(m->gw) == -1;
  ok = ok && fjage_request(m->gw, fjage_msg_create("Test", FJAGE_REQUEST), 2000) == NULL;
  ok = ok && fjage_agent_for_service(m->gw, "svc") == NULL;
  ok = ok && fjage_agents_for_service(m->gw, "svc", NULL, 0) == -1;
  ok = ok && fjage_subscribe(m->gw, topic) == -1;
  ok = ok && fjage_unsubscribe(m->gw, topic) == -1;
  snprintf(name, sizeof(name), "calls after loss (%s)", how);
  test_assert(name, ok && current_time()-t0 < 1);
  fjage_aid_destroy(topic);
}

// Connect a gateway that does not reconnect.
static master_t connect_gateway_once(void) {
  master_t m = connect_gateway();
  fjage_set_reconnect(m.gw, false);
  return m;
}

static void test_lost_connection(void) {
  master_t m = connect_gateway_once();
  test_assert("is_connected", fjage_is_connected(m.gw) && !fjage_is_connected(NULL));
  // messages that arrived before the connection was closed can still be received
  master_send_msg(&m, "A", fjage_get_agent_id(m.gw));
  master_send_msg(&m, "B", fjage_get_agent_id(m.gw));
  close_fd(m.fd);
  m.fd = -1;
  test_assert("receive (closed, 1st message)", received(fjage_receive(m.gw, NULL, NULL, 1000), "A"));
  test_assert("receive (closed, 2nd message)", received(fjage_receive(m.gw, NULL, NULL, 1000), "B"));
  test_calls_after_loss(&m, "closed");
  disconnect_gateway(&m);
  // the first call after the connection is closed notices it
  m = connect_gateway_once();
  close_fd(m.fd);
  m.fd = -1;
  sleep_ms(100);
  test_assert("send (closed)", send_msg(m.gw) == -1);
  disconnect_gateway(&m);
  // closed while there are many unread messages
  m = connect_gateway_once();
  for (int i = 0; i < 300; i++) master_send_msg(&m, "B", fjage_get_agent_id(m.gw));
  sleep_ms(200);
  bool connected = fjage_is_connected(m.gw);
  close_fd(m.fd);
  m.fd = -1;
  sleep_ms(100);
  test_assert("is_connected (closed, many unread messages)", connected && !fjage_is_connected(m.gw));
  test_assert("receive (closed, many unread messages)", received(fjage_receive(m.gw, NULL, NULL, 0), "B"));
  disconnect_gateway(&m);
  // reset instead of closed
  m = connect_gateway_once();
  struct linger l = { 1, 0 };
  setsockopt(m.fd, SOL_SOCKET, SO_LINGER, (void*)&l, sizeof(l));
  close_fd(m.fd);
  m.fd = -1;
  test_calls_after_loss(&m, "reset");
  disconnect_gateway(&m);
  // closed with enough alive messages to reply to, that some are left when a reply fails
  m = connect_gateway_once();
  for (int i = 0; i < 2000; i++) master_send(&m, ALIVE);
  close_fd(m.fd);
  m.fd = -1;
  sleep_ms(100);
  test_assert("alive (closed before the replies)", !fjage_is_connected(m.gw));
  disconnect_gateway(&m);
  // closed while waiting
  m = connect_gateway_once();
  my_thread_t t;
  start_thread(&t, close_later, &m);
  double t0 = current_time();
  fjage_msg_t msg = fjage_receive(m.gw, NULL, NULL, 3000);
  test_assert("receive (closed while waiting)", msg == NULL && current_time()-t0 < 1);
  join_thread(&t);
  disconnect_gateway(&m);
}

#define LARGE_LEN 16000000

static fjage_msg_t large_message(void) {
  char* s = malloc(LARGE_LEN+1);
  memset(s, 'x', LARGE_LEN);
  s[LARGE_LEN] = 0;
  fjage_msg_t msg = fjage_msg_create("Test", FJAGE_INFORM);
  fjage_msg_add_string(msg, "data", s);
  free(s);
  return msg;
}

// Read a large message slowly, so that the gateway has to wait to write all of it.
static void read_large(void* p) {
  master_t* m = p;
  static char buf[65536];
  int total = 0, n;
  char last[4] = "";
  sleep_ms(300);
  while (readable(m->fd, 2000) && (n = recv(m->fd, buf, sizeof(buf), 0)) > 0) {
    total += n;
    // the end of the line may arrive in pieces
    int k = n < 3 ? n : 3;
    memmove(last, last+k, 3-k);
    memcpy(last+3-k, buf+n-k, k);
    if (buf[n-1] == '\n') break;
  }
  test_assert("send (large message)", total > LARGE_LEN && !strcmp(last, "}}\n"));
}

static void test_large_message(void) {
  master_t m = connect_gateway();
  fjage_msg_t msg = large_message();
  my_thread_t t;
  start_thread(&t, read_large, &m);
  test_assert("send (waits for a slow master)", fjage_send(m.gw, msg) == 0);
  join_thread(&t);
  disconnect_gateway(&m);
}

// A master that stops reading. This is skipped on Windows, which buffers the whole message.
static void test_stalled_master(void) {
#ifndef _WIN32
  master_t m = connect_gateway();
  int len = 16384;
  setsockopt(m.fd, SOL_SOCKET, SO_RCVBUF, &len, sizeof(len));
  fjage_msg_t msg = large_message();
  double t0 = current_time();
  int rv = fjage_send(m.gw, msg);
  double dt = current_time()-t0;
  test_assert("send (stalled master)", rv == -1 && dt > 9 && dt < 30);
  disconnect_gateway(&m);
#endif
}

static bool subscribed_ok;

// Restart the master, and send a message to a topic once the gateway is back.
static void restart_master(void* p) {
  master_t* m = p;
  sleep_ms(300);
  close_fd(m->fd);
  close_fd(m->listener);
  sleep_ms(500);
  m->listener = start_listening(&m->port);
  if (!master_accept(m, 14000)) return;
  const char* s = master_read(m, 1000);
  subscribed_ok = strstr(s, "wantsMessagesFor") != NULL && strstr(s, fjage_get_agent_id(m->gw)) != NULL && strstr(s, "\"#topic\"") != NULL;
  master_send_msg(m, "B", "#topic");
}

static void test_shutdown(void) {
  master_t m = connect_gateway();
  master_send_msg(&m, "A", fjage_get_agent_id(m.gw));
  master_send(&m, "{\"action\": \"shutdown\"}");
  double t0 = current_time();
  test_assert("shutdown (receive)", fjage_receive(m.gw, "B", NULL, 3000) == NULL && current_time()-t0 < 1);
  test_assert("shutdown (is_connected)", !fjage_is_connected(m.gw));
  close_fd(m.fd);
  m.fd = -1;
  sleep_ms(100);
  test_assert("shutdown (set_reconnect)", fjage_set_reconnect(m.gw, true) == -1);
  test_assert("shutdown (send)", send_msg(m.gw) == -1);
  test_assert("shutdown (does not reconnect)", !readable(m.listener, 500));
  test_assert("shutdown (unread message kept)", received(fjage_receive(m.gw, NULL, NULL, 0), "A"));
  disconnect_gateway(&m);
}

static void test_restart(void) {
  master_t m = connect_gateway();
  fjage_aid_t topic = fjage_aid_topic("topic");
  test_assert("subscribe (twice)", fjage_subscribe(m.gw, topic) == 0 && fjage_subscribe(m.gw, topic) == 0);
  master_read(&m, 1000);
  master_send_msg(&m, "A", fjage_get_agent_id(m.gw));
  my_thread_t t;
  start_thread(&t, restart_master, &m);
  clock_t c0 = clock();
  fjage_msg_t msg = fjage_receive(m.gw, "B", NULL, 15000);
  double cpu = (double)(clock()-c0)/CLOCKS_PER_SEC;
  join_thread(&t);
  test_assert("restart (receive keeps waiting)", received(msg, "B"));
  test_assert("restart (subscriptions restored)", subscribed_ok);
  test_assert("restart (unread message kept)", received(fjage_receive(m.gw, NULL, NULL, 0), "A"));
  test_assert("restart (is_connected)", fjage_is_connected(m.gw));
#ifdef _WIN32
  (void)cpu;            // clock() is not CPU time on Windows
#else
  test_assert("restart (no busy loop)", cpu < 0.5);
#endif
  test_assert("unsubscribe (once)", fjage_unsubscribe(m.gw, topic) == 0 && !fjage_is_subscribed(m.gw, topic));
  fjage_aid_destroy(topic);
  disconnect_gateway(&m);
}

static void test_idle_drop(void) {
  master_t m = connect_gateway();
  close_fd(m.fd);
  sleep_ms(100);
  test_assert("send (after idle drop)", send_msg(m.gw) == 0);
  bool ok = master_accept(&m, 1000) && strstr(master_read(&m, 1000), "wantsMessagesFor") != NULL;
  test_assert("send (over new connection)", ok && strstr(master_read(&m, 1000), "\"clazz\": \"Test\"") != NULL);
  disconnect_gateway(&m);
}

static void interrupt_later(void* p) {
  master_t* m = p;
  sleep_ms(300);
  fjage_interrupt(m->gw);
}

// Messages that have arrived must be found at once, even if they are behind many others.
static void test_backlog(void) {
  master_t m = connect_gateway();
  const char* aid = fjage_get_agent_id(m.gw);
  for (int i = 0; i < 300; i++) master_send_msg(&m, "B", aid);
  sleep_ms(200);
  fjage_is_connected(m.gw);
  // most of a long line, which leaves the gateway little room to read what follows in one go
  static char s[60000];
  memset(s, 'x', sizeof(s));
  memcpy(s, "{\"x\": \"", 7);
  send(m.fd, s, sizeof(s), 0);
  sleep_ms(200);
  test_assert("receive (part of a line)", fjage_receive(m.gw, "C", NULL, 0) == NULL);
  master_send(&m, "\"}");
  for (int i = 0; i < 150; i++) master_send_msg(&m, "B", aid);
  master_send_msg(&m, "C", aid);
  master_send_msg(&m, "D", aid);
  sleep_ms(200);
  const char* clazzes[] = { "C" };
  test_assert("receive_any (timeout 0, behind others)", received(fjage_receive_any(m.gw, clazzes, 1, 0), "C"));
  test_assert("receive (timeout 0, behind others)", received(fjage_receive(m.gw, "D", NULL, 0), "D"));
  disconnect_gateway(&m);
}

// A gateway with a message of class C, followed by many others that have been read.
static master_t connect_nearly_full(void) {
  master_t m = connect_gateway();
  const char* aid = fjage_get_agent_id(m.gw);
  master_send_msg(&m, "C", aid);
  for (int i = 0; i < 250; i++) master_send_msg(&m, "B", aid);
  sleep_ms(200);
  fjage_is_connected(m.gw);
  for (int i = 0; i < 500; i++) master_send_msg(&m, "B", aid);
  sleep_ms(200);
  fjage_is_connected(m.gw);
  return m;
}

// New messages push old ones out of a full queue, but not the one being asked for. The gateway
// also tells the master that it is alive after 15 s, without being asked.
static void test_full_queue(void) {
  master_t m1 = connect_nearly_full();
  master_t m2 = connect_nearly_full();
  sleep_ms(15100);      // with many unread messages, new ones are read only every 10 s
  for (int i = 0; i < 400; i++) {
    master_send_msg(&m1, "B", fjage_get_agent_id(m1.gw));
    master_send_msg(&m2, "B", fjage_get_agent_id(m2.gw));
  }
  sleep_ms(200);
  const char* clazzes[] = { "C" };
  test_assert("receive (full queue)", received(fjage_receive(m1.gw, "C", NULL, 0), "C"));
  test_assert("receive_any (full queue)", received(fjage_receive_any(m2.gw, clazzes, 1, 0), "C"));
  test_assert("alive (many unread messages)", !strcmp(master_read(&m1, 1000), ALIVE));
  disconnect_gateway(&m1);
  disconnect_gateway(&m2);
}

static volatile bool flooding;

// Send messages without a pause, and never answer a query.
static void flood(void* p) {
  master_t* m = p;
  char s[LINE_LEN];
  int n = snprintf(s, sizeof(s), "{\"action\": \"send\", \"message\": {\"clazz\": \"B\", \"data\": {\"msgID\": \"1\", \"recipient\": \"%s\"}}}\n", fjage_get_agent_id(m->gw));
  char* buf = malloc(1000*n);
  for (int i = 0; i < 1000; i++) memcpy(buf+i*n, s, n);
  int len = 1000*n, k = 0;
  while (flooding) {
    int rv = send(m->fd, buf+k, len-k, 0);
    if (rv <= 0) break;
    k = (k+rv) % len;
  }
  free(buf);
}

// Messages that keep coming must not hold up timeouts and interrupts.
static void test_flood(void) {
  master_t m = connect_gateway();
  my_thread_t t, t1;
  flooding = true;
  start_thread(&t, flood, &m);
  sleep_ms(200);
  double t0 = current_time();
  test_assert("flood (is_connected)", fjage_is_connected(m.gw) && current_time()-t0 < 1);
  t0 = current_time();
  test_assert("flood (receive, timeout 0)", fjage_receive(m.gw, "C", NULL, 0) == NULL && current_time()-t0 < 1);
  t0 = current_time();
  test_assert("flood (receive)", fjage_receive(m.gw, "C", NULL, 500) == NULL && current_time()-t0 < 1.5);
  start_thread(&t1, interrupt_later, &m);
  t0 = current_time();
  test_assert("flood (interrupt receive)", fjage_receive(m.gw, "C", NULL, 5000) == NULL && current_time()-t0 < 2);
  join_thread(&t1);
  start_thread(&t1, interrupt_later, &m);
  t0 = current_time();
  test_assert("flood (interrupt agent_for_service)", fjage_agent_for_service(m.gw, "svc") == NULL && current_time()-t0 < 2);
  join_thread(&t1);
  t0 = current_time();
  test_assert("flood (agent_for_service)", fjage_agent_for_service(m.gw, "svc") == NULL && current_time()-t0 < 8);
  flooding = false;
  fjage_close(m.gw);
  join_thread(&t);
  close_fd(m.fd);
  close_fd(m.listener);
}

// Alive messages to a master that does not read the replies. Calls must not wait for it to do so.
static void test_unread_replies(void) {
  master_t m = connect_gateway();
  static char buf[65536];
  int n = strlen(ALIVE)+1;
  int len = sizeof(buf)/n*n;
  for (int i = 0; i < len; i += n) memcpy(buf+i, ALIVE "\n", n);
  double slowest = 0;
  bool ok = true;
  for (int i = 0; i < 150 && ok && slowest < 1; i++) {
    for (int k = 0; k < len && ok; ) {
      // leave nothing unread, so that this does not have to wait for the gateway
      int rv = send(m.fd, buf+k, len-k < 8192 ? len-k : 8192, 0);
      if (rv > 0) k += rv;
      double t0 = current_time();
      ok = rv > 0 && fjage_is_connected(m.gw);
      if (current_time()-t0 > slowest) slowest = current_time()-t0;
    }
  }
  test_assert("alive (replies not read)", ok && slowest < 1);
  // the master reads again, and gets only whole replies
  int total = 0, rv;
  bool whole = true;
  while (readable(m.fd, 500) && (rv = recv(m.fd, buf, sizeof(buf), 0)) > 0)
    for (int i = 0; i < rv; i++, total++)
      if (buf[i] != (ALIVE "\n")[total % n]) whole = false;
  test_assert("alive (only whole replies)", whole && total > 0 && total % n == 0);
  master_send(&m, ALIVE);
  sleep_ms(100);
  test_assert("alive (master reads again)", fjage_is_connected(m.gw) && !strcmp(master_read(&m, 1000), ALIVE));
  disconnect_gateway(&m);
}

static void test_reconnecting(void) {
  master_t m = connect_gateway();
  close_fd(m.fd);
  close_fd(m.listener);
  sleep_ms(100);
  double t0 = current_time();
  bool ok = !fjage_is_connected(m.gw);
  ok = ok && send_msg(m.gw) == -1;
  ok = ok && fjage_agent_for_service(m.gw, "svc") == NULL;
  ok = ok && fjage_agents_for_service(m.gw, "svc", NULL, 0) == -1;
  test_assert("reconnecting (calls fail)", ok && current_time()-t0 < 2);
  fjage_aid_t topic = fjage_aid_topic("topic");
  test_assert("reconnecting (subscribe)", fjage_subscribe(m.gw, topic) == 0);
  fjage_aid_destroy(topic);
  t0 = current_time();
  test_assert("reconnecting (receive waits)", fjage_receive(m.gw, NULL, NULL, 300) == NULL && current_time()-t0 > 0.25);
  my_thread_t t;
  start_thread(&t, interrupt_later, &m);
  t0 = current_time();
  test_assert("reconnecting (interrupt)", fjage_receive(m.gw, NULL, NULL, 3000) == NULL && current_time()-t0 < 1);
  join_thread(&t);
  test_assert("set_reconnect (off)", fjage_set_reconnect(m.gw, false) == 0);
  test_calls_after_loss(&m, "reconnect off");
  m.listener = start_listening(&m.port);
  test_assert("set_reconnect (on)", fjage_set_reconnect(m.gw, true) == 0);
  t0 = current_time();
  while (!fjage_is_connected(m.gw) && current_time()-t0 < 14) sleep_ms(50);
  test_assert("reconnecting (is_connected)", fjage_is_connected(m.gw));
  m.fd = -1;
  disconnect_gateway(&m);
}

// Accept and close connections for 2 s, and return the number of connections in port.
static void refuse_gateway(void* p) {
  master_t* m = p;
  int n = 0;
  double t0 = current_time();
  close_fd(m->fd);
  while (current_time()-t0 < 2) {
    if (!master_accept(m, 100)) continue;
    close_fd(m->fd);
    n++;
  }
  m->fd = -1;
  m->port = n;
}

static void test_refused(void) {
  master_t m = connect_gateway();
  my_thread_t t;
  start_thread(&t, refuse_gateway, &m);
  fjage_receive(m.gw, NULL, NULL, 2500);
  join_thread(&t);
  test_assert("reconnect (not in a tight loop)", m.port == 1);
  disconnect_gateway(&m);
}

static void test_close(void) {
  master_t m = connect_gateway();
  fjage_close(m.gw);
  test_assert("close (signs off)", !strcmp(master_read(&m, 1000), SIGN_OFF));
  test_assert("close (closes the connection)", readable(m.fd, 1000) && !strcmp(master_read(&m, 1000), ""));
  close_fd(m.fd);
  close_fd(m.listener);
}

// Only listen for longer than the 60 to 75 s after which a master container drops a silent connection.
static int test_idle(void) {
  fjage_gw_t gw = fjage_tcp_open("localhost", 5081);
  test_assert("idle (open)", gw != NULL);
  if (gw != NULL) {
    fjage_set_reconnect(gw, false);
    double t0 = current_time();
    while (current_time()-t0 < 80 && fjage_is_connected(gw)) fjage_msg_destroy(fjage_receive(gw, NULL, NULL, 5000));
    test_assert("idle (still connected after 80 s)", fjage_is_connected(gw));
    fjage_close(gw);
  }
  return failed;
}

static const struct {
  const char* name;
  void (*fn)(void);
} tests[] = {
  { "open",       test_failed_open },
  { "names",      test_names },
  { "keepalive",  test_keepalive },
  { "receive",    test_receive_now },
  { "forever",    test_receive_forever },
  { "subscribe",  test_subscriptions },
  { "directory",  test_directory },
  { "backlog",    test_backlog },
  { "full",       test_full_queue },
  { "flood",      test_flood },
  { "unread",     test_unread_replies },
  { "loss",       test_lost_connection },
  { "large",      test_large_message },
  { "stalled",    test_stalled_master },
  { "shutdown",   test_shutdown },
  { "restart",    test_restart },
  { "idledrop",   test_idle_drop },
  { "reconnect",  test_reconnecting },
  { "refused",    test_refused },
  { "close",      test_close },
};

int main(int argc, char* argv[]) {
  printf("\n");
#ifdef _WIN32
  WSADATA wsaData;
  WSAStartup(MAKEWORD(2,2), &wsaData);
#endif
  if (argc > 1 && !strcmp(argv[1], "idle")) return test_idle();
  for (size_t i = 0; i < sizeof(tests)/sizeof(tests[0]); i++)
    if (argc < 2 || !strcmp(argv[1], tests[i].name)) tests[i].fn();
  printf("\n*** %d test(s) PASSED, %d test(s) FAILED ***\n\n", passed, failed);
  return failed;
}
