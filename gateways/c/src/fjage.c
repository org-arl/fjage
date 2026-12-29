/******************************************************************************

Copyright (c) 2018-2020, Mandar Chitre

This file is part of fjage which is released under Simplified BSD License.
See file LICENSE.txt or go to http://www.opensource.org/licenses/BSD-3-Clause
for full license details.

******************************************************************************/

#ifdef _WIN32
#define _CRT_RAND_S     // for rand_s()
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <limits.h>
#include <time.h>

#ifdef _WIN32
#pragma comment(lib, "ws2_32.lib")
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <io.h>
#include <winsock2.h>
#include <Ws2tcpip.h>
#else
#include <unistd.h>
#include <netdb.h>
#include <termios.h>
#include <execinfo.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#endif

#include "fjage.h"
#include "jsmn.h"
#include "b64.h"

// Interruptable poll_data() is implemented using 3 APIs for platform compatibility.
// The 3 options are listed below, in order of computational efficiency:
//
// 1. Define USE_POLL on UNIX-style OS with support for IPC pipes and poll()
// 2. Define USE_SELECT on use select() instead of poll() to wait for data
// 3. Define USE_IOCTL to use ioctl() to check for data availability

#ifdef _WIN32
#define USE_SELECT
#else
#define USE_POLL
#endif
//#define USE_IOCTL

#if !defined(USE_POLL) && !defined(USE_SELECT) && !defined(USE_IOCTL)
  #error Define one of USE_POLL, USE_SELECT or USE_IOCTL
#endif

#ifdef USE_POLL
#include <sys/poll.h>
  #if defined(USE_SELECT) || defined(USE_IOCTL)
  #error Do not define USE_SELECT or USE_IOCTL when using USE_POLL
  #endif
#endif

#ifdef USE_IOCTL
#include <sys/ioctl.h>
  #ifdef USE_SELECT
  #error Do not define USE_SELECT when using USE_IOCTL
  #endif
#endif

//// prototypes

static fjage_msg_t fjage_msg_from_json(const char* json);
static void fjage_msg_write_json(fjage_gw_t gw, fjage_msg_t msg);
static void fjage_msg_set_sender(fjage_msg_t msg, fjage_aid_t aid);
static long get_time_ms(void);
static int64_t get_mono_ms(void);
#if defined(__GNUC__) && !defined(_WIN32)
static void sthandler(int sig) __attribute__ ((unused));
#endif

//// utilities

#define UUID_LEN        36
#define h_addr h_addr_list[0] /* for backward compatibility */

static char* base64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static time_t _t0 = 0;

static void generate_uuid(char* uuid) {
  for (int i = 0; i < UUID_LEN; i++)
    uuid[i] = base64[rand()%64];
  uuid[UUID_LEN] = 0;
}

static void generate_uuid7(char *uuid){
    // The UUID is 16 bytes (128 bits)
    uint8_t uuid_bytes[16];

    // 1. Get the 48-bit timestamp
    long timestamp_ms = get_time_ms();

    // 2. Get random bytes
    uint8_t random_bytes[10];
    for (int i = 0; i < 10; ++i) {
        random_bytes[i] = rand() % 256;
    }

    // 3. Populate the UUID bytes according to the UUIDv7 spec

    // First 6 bytes are the 48-bit timestamp
    uuid_bytes[0] = (uint8_t)(timestamp_ms >> 40);
    uuid_bytes[1] = (uint8_t)(timestamp_ms >> 32);
    uuid_bytes[2] = (uint8_t)(timestamp_ms >> 24);
    uuid_bytes[3] = (uint8_t)(timestamp_ms >> 16);
    uuid_bytes[4] = (uint8_t)(timestamp_ms >> 8);
    uuid_bytes[5] = (uint8_t)timestamp_ms;

    // Next 2 bytes (6 and 7) for version and rand_a
    // Set version to 7 (0111)
    uuid_bytes[6] = 0x70 | (random_bytes[0] & 0x0F);
    uuid_bytes[7] = random_bytes[1];

    // Next 8 bytes for variant and rand_b
    // Set variant to '10'
    uuid_bytes[8] = 0x80 | (random_bytes[2] & 0x3F);
    memcpy(&uuid_bytes[9], &random_bytes[3], 7);

    // 4. Format the bytes into a standard UUID string
    snprintf(uuid, 37, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             uuid_bytes[0], uuid_bytes[1], uuid_bytes[2], uuid_bytes[3],
             uuid_bytes[4], uuid_bytes[5], uuid_bytes[6], uuid_bytes[7],
             uuid_bytes[8], uuid_bytes[9], uuid_bytes[10], uuid_bytes[11],
             uuid_bytes[12], uuid_bytes[13], uuid_bytes[14], uuid_bytes[15]);
  }

// Get a random number from the operating system. rand() depends on its seed, and has only 15 bits on Windows.
static unsigned int os_random(void) {
  unsigned int r;
#ifdef _WIN32
  if (rand_s(&r) == 0) return r;
#else
  int fd = open("/dev/urandom", O_RDONLY);
  if (fd >= 0) {
    int n = read(fd, &r, sizeof(r));
    close(fd);
    if (n == sizeof(r)) return r;
  }
#endif
  return (unsigned int)get_mono_ms();
}

// Create a name for a gateway that no other gateway is likely to have, and seed rand() for message IDs.
static fjage_aid_t create_gateway_aid(void) {
  char s[32];
  sprintf(s, "gateway-%08x", os_random());
  srand(os_random());
  return fjage_aid_create(s);
}

static void close_fd(int fd) {
#ifdef _WIN32
  closesocket(fd);
#else
  close(fd);
#endif
}

// Check if the last socket call failed only because it would have to wait.
static bool would_block(void) {
#ifdef _WIN32
  return WSAGetLastError() == WSAEWOULDBLOCK;
#else
  return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR || errno == EINPROGRESS;
#endif
}

static void set_nonblocking(int fd) {
#ifdef _WIN32
  u_long NONBLOCK_MODE = 1;
  ioctlsocket(fd, FIONBIO, &NONBLOCK_MODE);
#else
  fcntl(fd, F_SETFL, O_NONBLOCK);
#endif
}

/// Check if a socket is ready to write, which is also when a non-blocking connect is done.
/// @return 1 if ready, 0 if not ready yet, -1 if failed or not a socket
static int write_status(int fd) {
#ifdef USE_POLL
  struct pollfd fds = { fd, POLLOUT, 0 };
  if (poll(&fds, 1, 0) <= 0) return 0;
#else
  // Windows reports a failed connect as an exception, others as writable
  fd_set wfds, efds;
  FD_ZERO(&wfds);
  FD_ZERO(&efds);
  FD_SET(fd, &wfds);
  FD_SET(fd, &efds);
  struct timeval tval = { 0, 0 };
  if (select(fd+1, NULL, &wfds, &efds, &tval) <= 0) return 0;
  if (FD_ISSET(fd, &efds)) return -1;
#endif
  int err = 0;
  socklen_t len = sizeof(err);
  if (getsockopt(fd, SOL_SOCKET, SO_ERROR, (void*)&err, &len) < 0) return -1;
  return err == 0 ? 1 : -1;
}

#ifdef _WIN32
static int gettimeofday(struct timeval * tp, struct timezone * tzp)
{
    // Note: some broken versions only have 8 trailing zero's, the correct epoch has 9 trailing zero's
    // This magic number is the number of 100 nanosecond intervals since January 1, 1601 (UTC)
    // until 00:00:00 January 1, 1970
    static const uint64_t EPOCH = ((uint64_t) 116444736000000000ULL);

    SYSTEMTIME  system_time;
    FILETIME    file_time;
    uint64_t    time;

    GetSystemTime( &system_time );
    SystemTimeToFileTime( &system_time, &file_time );
    time =  ((uint64_t)file_time.dwLowDateTime )      ;
    time += ((uint64_t)file_time.dwHighDateTime) << 32;

    tp->tv_sec  = (long) ((time - EPOCH) / 10000000L);
    tp->tv_usec = (long) (system_time.wMilliseconds * 1000);
    return 0;
}

static void usleep(__int64 usec)
{
    HANDLE timer;
    LARGE_INTEGER ft;

    ft.QuadPart = -(10*usec); // Convert to 100 nanosecond interval, negative value indicates relative time

    timer = CreateWaitableTimer(NULL, TRUE, NULL);
    SetWaitableTimer(timer, &ft, 0, NULL, NULL, 0);
    WaitForSingleObject(timer, INFINITE);
    CloseHandle(timer);
}
#endif

static long get_time_ms(void) {
  struct timeval tv;
  gettimeofday(&tv, NULL);
  if (_t0 == 0) _t0 = tv.tv_sec;
  return (long)(tv.tv_sec-_t0)*1000 + (long)(tv.tv_usec)/1000;
}

// Time from a clock that is not affected by changes to the date and time.
static int64_t get_mono_ms(void) {
#ifdef _WIN32
  return (int64_t)GetTickCount64();
#else
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec*1000 + ts.tv_nsec/1000000;
#endif
}

// Time at which a timeout ends, limited so that the longest timeout does not overflow.
static int64_t get_deadline(int64_t timeout) {
  return get_mono_ms() + (timeout < INT64_MAX/2 ? timeout : INT64_MAX/2);
}

#ifndef _WIN32
static void sthandler(int sig) {
  void *array[10];
  size_t size;

  // get void*'s for all entries on the stack
  size = backtrace(array, 10);

  // print out all the frames to stderr
  fprintf(stderr, "Error: signal %d:\n", sig);
  backtrace_symbols_fd(array, size, STDERR_FILENO);
  exit(1);
}
#endif

//// gateway API

#define SUBLIST_LEN       1024
#define QUEUE_LEN         1024
#define BUFLEN            65536

#define PARAM_REQ         "org.arl.fjage.param.ParameterReq"
#define DIRECTORY_QUERY_TIMEOUT 6000
#define PARAM_TIMEOUT     1000
#define WRITE_TIMEOUT     10000  // ms without progress, before the connection is considered lost
#define READ_INTERVAL     10000  // ms between reads, when there are many unread messages
#define ALIVE_INTERVAL    15000  // ms without writing, before we tell the master container that we are alive
#define MAX_READS         16     // reads in a call that does not wait, in case data keeps coming
#define RECONNECT_INTERVAL 5000  // ms between attempts to reconnect
#define CONNECT_TIMEOUT   10000  // ms for an attempt to reconnect
#define CONNECT_WAIT      1000   // ms into an attempt to reconnect, that calls which need the connection wait

#define ALIVE             "{\"alive\": true}"
#define SIGN_OFF          "{\"alive\": false}"

// poll_data() API return values
#define DATA_AVAILABLE      0
#define TIMED_OUT          -1
#define INTERRUPTED        -2

#define POLL_DELAY         10000  // us

typedef enum {
  CONNECTED = 0,
  CONNECTING,         // attempting to reconnect
  WAITING,            // waiting for the next attempt to reconnect
  LOST                // disconnected for good
} conn_state_t;

typedef struct {
  int sockfd;         // -1 if not connected
  conn_state_t state;
  bool reconnect;
  bool shut_down;     // by the master container, so never reconnect
  struct sockaddr_in addr;  // address to reconnect to, TCP only
  int64_t last_attempt;     // time of last attempt to reconnect
  int64_t last_read;  // last time we checked for incoming data
  int64_t last_write;
#ifdef USE_POLL
  int intfd[2];       // self-pipe used to break the poll on sockfd
#else
  int intr;
#endif
  fjage_aid_t aid;
  char sublist[SUBLIST_LEN];
  int buflen;
  char* buf;
  int head;
  int aid_count;
  fjage_aid_t* aids;
  fjage_msg_t mqueue[QUEUE_LEN];
  int mqueue_head;
  int mqueue_tail;
} _fjage_gw_t;

static int flush_interrupts(_fjage_gw_t* fgw) {
  int rv = 0;
#ifdef USE_POLL
  uint8_t dummy;
  while (read(fgw->intfd[0], &dummy, 1) > 0) rv++;
#else
  rv = fgw->intr;
  fgw->intr = 0;
#endif
  return rv;
}

static int interrupt(_fjage_gw_t* fgw) {
#ifdef USE_POLL
  uint8_t dummy = 1;
  if (write(fgw->intfd[1], &dummy, 1) < 0) return -1;
#else
  fgw->intr = 1;
#endif
  return 0;
}

static void connection_lost(_fjage_gw_t* fgw) {
  close_fd(fgw->sockfd);
  fgw->sockfd = -1;
  fgw->state = fgw->reconnect ? WAITING : LOST;
}

/// Write n bytes, waiting for the peer to accept them if needed. A failed write
/// may leave half a line at the peer, so the connection is then considered lost.
/// @return 0 on success, -1 if the connection is lost
static int writen(_fjage_gw_t* fgw, const char* p, int n) {
  if (fgw->state != CONNECTED) return -1;
  int64_t t0 = get_mono_ms();
  while (n > 0) {
#ifdef _WIN32
    int rv = send(fgw->sockfd, p, n, 0);
#else
    int rv = write(fgw->sockfd, p, n);
#endif
    if (rv > 0) {
      p += rv;
      n -= rv;
      t0 = fgw->last_write = get_mono_ms();
    } else if (rv < 0 && would_block() && get_mono_ms()-t0 < WRITE_TIMEOUT) usleep(POLL_DELAY);
    else {
      connection_lost(fgw);
      return -1;
    }
  }
  return 0;
}

static int writes(_fjage_gw_t* fgw, const char* s) {
  return writen(fgw, s, strlen(s));
}

/// Reply to the master container without waiting. If it has not read what we sent earlier, there is
/// no room for the reply. It is then skipped, as reading the earlier data also shows that we are alive.
static void reply(_fjage_gw_t* fgw, const char* s) {
  if (fgw->state == CONNECTED && write_status(fgw->sockfd) != 0) writes(fgw, s);
}

// Wait for data, or for progress on an attempt to reconnect.
static int poll_data(_fjage_gw_t* fgw, int64_t timeout) {
#ifdef USE_POLL
  struct pollfd fds[2];
  memset(fds, 0, sizeof(fds));
  fds[0].fd = fgw->sockfd;
  fds[0].events = fgw->state == CONNECTING ? POLLOUT : POLLIN;
  fds[1].fd = fgw->intfd[0];
  fds[1].events = POLLIN;
  int rv = poll(fds, 2, timeout > INT_MAX ? INT_MAX : (int)timeout);
  if (rv <= 0) return TIMED_OUT;
  if ((fds[1].revents & POLLIN) == 0) return DATA_AVAILABLE;
  flush_interrupts(fgw);
  return INTERRUPTED;
#else
  int64_t t = get_mono_ms();
  int64_t t1 = t + timeout;
  while (t <= t1) {
    if (fgw->intr) {
      fgw->intr = 0;
      return INTERRUPTED;
    }
    if (fgw->state != CONNECTED) {
      usleep(POLL_DELAY);
      if (fgw->state == CONNECTING) return DATA_AVAILABLE;
      t = get_mono_ms();
      continue;
    }
  #ifdef USE_IOCTL
    int rv = 0;
    ioctl(fgw->sockfd, FIONREAD, &rv);
    // no data looks the same as a closed connection, so let the caller read to find out
    if (rv <= 0) usleep(POLL_DELAY);
    rv = 1;
  #else
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(fgw->sockfd, &fds);
    struct timeval tval;
    tval.tv_sec = 0;
    tval.tv_usec = POLL_DELAY;
    int rv = select(fgw->sockfd+1, &fds, NULL, NULL, &tval);
  #endif
    if (rv) return DATA_AVAILABLE;
    t = get_mono_ms();
  }
  return TIMED_OUT;
#endif
}

static void mqueue_put(fjage_gw_t gw, fjage_msg_t msg) {
  if (gw == NULL) return;
  _fjage_gw_t* fgw = gw;
  fgw->mqueue[fgw->mqueue_head] = msg;
  fgw->mqueue_head = (fgw->mqueue_head+1) % QUEUE_LEN;
  if (fgw->mqueue_head == fgw->mqueue_tail) {
    fgw->mqueue_tail = (fgw->mqueue_tail+1) % QUEUE_LEN;
    fjage_msg_destroy(fgw->mqueue[fgw->mqueue_head]);
    fgw->mqueue[fgw->mqueue_head] = NULL;
  }
}

static int mqueue_len(_fjage_gw_t* fgw) {
  // skip messages that were taken out of order
  while (fgw->mqueue_tail != fgw->mqueue_head && fgw->mqueue[fgw->mqueue_tail] == NULL)
    fgw->mqueue_tail = (fgw->mqueue_tail+1) % QUEUE_LEN;
  return (fgw->mqueue_head-fgw->mqueue_tail+QUEUE_LEN) % QUEUE_LEN;
}

static fjage_msg_t mqueue_get(fjage_gw_t gw, const char* clazz, const char* id) {
  if (gw == NULL) return NULL;
  _fjage_gw_t* fgw = gw;
  fjage_msg_t msg = NULL;
  for (int i = fgw->mqueue_tail; i != fgw->mqueue_head && msg == NULL; i = (i + 1) % QUEUE_LEN) {
    if (fgw->mqueue[i] != NULL) {
      if (clazz != NULL) {
        const char* clazz1 = fjage_msg_get_clazz(fgw->mqueue[i]);
        if (clazz1 == NULL || strcmp(clazz, clazz1)) continue;
      }
      if (id != NULL) {
        const char* id1 = fjage_msg_get_in_reply_to(fgw->mqueue[i]);
        if (id1 == NULL || strcmp(id, id1)) continue;
      }
      msg = fgw->mqueue[i];
      fgw->mqueue[i] = NULL;
      if (i == fgw->mqueue_tail) fgw->mqueue_tail = (fgw->mqueue_tail+1) % QUEUE_LEN;
    }
  }
  return msg;
}

static bool mqueue_compare_any(const char* clazzt,  const char** clazzes, int clazzlen){
  for (int i=0;i<clazzlen;i++){
    if (strcmp(clazzes[i], clazzt) == 0) return true;
  }
  return false;
}

static fjage_msg_t mqueue_get_any(fjage_gw_t gw, const char** clazzes, int clazzlen) {
  if (gw == NULL) return NULL;
  _fjage_gw_t* fgw = gw;
  fjage_msg_t msg = NULL;
  if (clazzes == NULL || clazzlen < 1) return msg;
  for (int i = fgw->mqueue_tail; i != fgw->mqueue_head && msg == NULL; i = (i + 1) % QUEUE_LEN) {
    if (fgw->mqueue[i] != NULL) {
      const char* clazz1 = fjage_msg_get_clazz(fgw->mqueue[i]);
      if (clazz1 == NULL || ! mqueue_compare_any(clazz1, clazzes, clazzlen)) continue;
      msg = fgw->mqueue[i];
      fgw->mqueue[i] = NULL;
      if (i == fgw->mqueue_tail) fgw->mqueue_tail = (fgw->mqueue_tail+1) % QUEUE_LEN;
    }
  }
  return msg;
}

static jsmntok_t* json_parse(const char* json) {
  jsmn_parser parser;
  jsmn_init(&parser);
  int n = jsmn_parse(&parser, json, strlen(json), NULL, 0);
  if (n <= 0) return NULL;
  jsmntok_t* tokens = malloc(n*sizeof(jsmntok_t));
  if (tokens == NULL) return NULL;
  jsmn_init(&parser);
  jsmn_parse(&parser, json, strlen(json), tokens, n);
  return tokens;
}

static int json_get(char* json, const jsmntok_t* tokens, const char* key) {
  if (tokens == NULL || key == NULL) return -1;
  int n = tokens[0].size;
  int i = 1;
  while (n > 0) {
    char* t = json + tokens[i].start;
    t[tokens[i].end-tokens[i].start] = 0;
    if (!strcmp(t, key)) return i+1;
    int skip = tokens[i].size;
    while (skip > 0)
      skip += tokens[++i].size - 1;
    i++;
    n--;
  }
  return -1;
}

static const char* json_gets(char* json, const jsmntok_t* tokens, const char* key) {
  int i = json_get(json, tokens, key);
  if (i < 0) return NULL;
  char* t = json + tokens[i].start;
  t[tokens[i].end-tokens[i].start] = 0;
  return t;
}

static bool json_process(fjage_gw_t gw, char* json, const char* id) {
  if (gw == NULL) return false;
  _fjage_gw_t* fgw = gw;
  if (!strcmp(json, ALIVE)) {
    reply(fgw, ALIVE "\n");
    return false;
  }
  jsmntok_t* tokens = json_parse(json);
  if (tokens == NULL) return false;
  bool rv = false;
  const char* action = json_gets(json, tokens, "action");
  if (action == NULL) {
    const char* id1 = json_gets(json, tokens, "id");
    if (id != NULL && id1 != NULL && !strcmp(id, id1)) {
      action = json_gets(json, tokens, "inResponseTo");
      if (!strcmp(action, "agentForService")) {
        const char* s = json_gets(json, tokens, "agentID");
        if (s != NULL && fgw->aid_count == 0) {
          fgw->aid_count = 1;
          fgw->aids = (fjage_aid_t*)fjage_aid_create(s);
          rv = true;
        }
      } else if (!strcmp(action, "agentsForService")) {
        int i = json_get(json, tokens, "agentIDs");
        if (i >= 0) {
          int n = tokens[i].size;
          fgw->aids = malloc(n*sizeof(fjage_aid_t));
          if (fgw->aids != NULL) {
            fgw->aid_count = n;
            for (int j = 0; j < n; j++) {
              char* t = json+tokens[i+j+1].start;
              t[tokens[i+j+1].end-tokens[i+j+1].start] = 0;
              fgw->aids[j] = fjage_aid_create(t);
            }
            rv = true;
          }
        }
      }
    }
  } else {
    if (!strcmp(action, "send")) {
      const char* json_msg = json_gets(json, tokens, "message");
      fjage_msg_t msg = fjage_msg_from_json(json_msg);
      if (msg != NULL) {
        fjage_aid_t rcpt = fjage_msg_get_recipient(msg);
        if (rcpt != NULL && (!strcmp(rcpt, fgw->aid) || fjage_is_subscribed(fgw, rcpt))) {
          mqueue_put(gw, msg);
          if (id == NULL) rv = true;
        }
      }
    } else if (!strcmp(action, "shutdown")) {
      fgw->reconnect = false;
      fgw->shut_down = true;
      if (fgw->state == CONNECTED) connection_lost(fgw);
    } else {
      char s[256];
      sprintf(s, "{\"id\": \"%s\", \"inResponseTo\": \"%s\", \"answer\": false}\n", json_gets(json, tokens, "id"), action);
      reply(fgw, s);
    }
  }
  free(tokens);
  return rv;
}

/// Read and process some of the data that has already arrived, without waiting.
/// @param done set to true if the response to request id was received, or any message if id is NULL
/// @return true if there was data, and there may be more
static bool read_some(_fjage_gw_t* fgw, const char* id, bool* done) {
  fgw->last_read = get_mono_ms();
  if (fgw->state != CONNECTED) return false;
#ifdef _WIN32
  int n = recv(fgw->sockfd, fgw->buf + fgw->head, fgw->buflen - fgw->head, 0);
#else
  int n = read(fgw->sockfd, fgw->buf + fgw->head, fgw->buflen - fgw->head);
#endif
  if (n <= 0) {
    if (n == 0 || !would_block()) connection_lost(fgw);
    return false;
  }
  int bol = 0;
  for (int i = fgw->head; i < fgw->head + n; i++) {
    if (fgw->buf[i] == '\n') {
      fgw->buf[i] = 0;
      if (json_process(fgw, fgw->buf + bol, id)) *done = true;
      bol = i+1;
    }
  }
  fgw->head += n;
  if (bol > 0) {
    memmove(fgw->buf, fgw->buf + bol, fgw->head - bol);
    fgw->head -= bol;
  }
  if (fgw->head >= fgw->buflen) {
    char* p = realloc(fgw->buf, fgw->buflen+BUFLEN);
    if (p == NULL) fgw->head = 0; // overwrite old data if no memory
    else {
      fgw->buf = p;
      fgw->buflen += BUFLEN;
    }
  }
  return true;
}

static void update_watch(_fjage_gw_t* fgw);

/// Start or continue an attempt to reconnect, without waiting.
static void reconnect(_fjage_gw_t* fgw) {
  int64_t t = get_mono_ms();
  if (fgw->state == WAITING && t-fgw->last_attempt >= RECONNECT_INTERVAL) {
    fgw->last_attempt = t;
    fgw->sockfd = socket(AF_INET, SOCK_STREAM, 0);
    if (fgw->sockfd < 0) return;
    set_nonblocking(fgw->sockfd);
    fgw->state = CONNECTING;
    if (connect(fgw->sockfd, (struct sockaddr*)&fgw->addr, sizeof(fgw->addr)) < 0 && !would_block()) connection_lost(fgw);
  }
  if (fgw->state == CONNECTING) {
    int rv = write_status(fgw->sockfd);
    if (rv > 0) {
      fgw->state = CONNECTED;
      fgw->head = 0;
      update_watch(fgw);
    } else if (rv < 0 || t-fgw->last_attempt >= CONNECT_TIMEOUT) {
      connection_lost(fgw);
      fgw->last_attempt = t;
    }
  }
}

/// Check if the peer has closed the connection, without reading the data that has arrived.
static bool peer_closed(_fjage_gw_t* fgw) {
  if (fgw->addr.sin_family != AF_INET) return false;    // serial port
  char c;
  int n = recv(fgw->sockfd, &c, 1, MSG_PEEK);
  return n == 0 || (n < 0 && !would_block());
}

/// Keep the connection going without waiting: queue messages that have arrived,
/// tell the master container that we are alive, and notice and restore a lost
/// connection.
static void service(_fjage_gw_t* fgw) {
  // If the application has many unread messages, leave new ones in the socket
  // for a while, so that a burst does not overflow the queue.
  bool done;
  for (int i = 0; i < MAX_READS; i++) {
    if (mqueue_len(fgw) >= QUEUE_LEN/4 && get_mono_ms()-fgw->last_read < READ_INTERVAL) {
      if (fgw->state == CONNECTED && peer_closed(fgw)) connection_lost(fgw);
      break;
    }
    if (!read_some(fgw, NULL, &done)) break;
  }
  reconnect(fgw);
  // the master's alive messages may be waiting behind many unread messages, so do not rely on replies only
  if (fgw->addr.sin_family == AF_INET && get_mono_ms()-fgw->last_write >= ALIVE_INTERVAL) reply(fgw, ALIVE "\n");
}

/// Service the connection, and give an attempt to reconnect a little time to finish.
/// @return true if connected
static bool ensure_connected(_fjage_gw_t* fgw) {
  service(fgw);
  while (fgw->state == CONNECTING) {
    int64_t remaining = fgw->last_attempt + CONNECT_WAIT - get_mono_ms();
    if (remaining <= 0 || poll_data(fgw, remaining) == INTERRUPTED) break;
    reconnect(fgw);
  }
  return fgw->state == CONNECTED;
}

/// Wait for the response to request id, or for any message if id is NULL. A
/// response can not arrive over a new connection, but messages can.
/// @return -1 if interrupted, 0 otherwise
static int json_reader(_fjage_gw_t* fgw, const char* id, int64_t timeout) {
  int64_t t1 = get_mono_ms() + timeout;
  bool done = false;
  while (true) {
    if (flush_interrupts(fgw) > 0) return -1;
    read_some(fgw, id, &done);
    if (done) break;
    if (id != NULL && fgw->state != CONNECTED) break;
    reconnect(fgw);
    int64_t t = get_mono_ms();
    int64_t remaining = t1 - t;
    if (remaining <= 0 || fgw->state == LOST) break;
    if (fgw->state != CONNECTED) {
      int64_t next = fgw->last_attempt + (fgw->state == WAITING ? RECONNECT_INTERVAL : CONNECT_TIMEOUT) - t;
      if (next < 1) next = 1;
      if (next < remaining) remaining = next;
    }
    if (poll_data(fgw, remaining) == INTERRUPTED) return -1;
  }
  return 0;
}

static void update_watch(_fjage_gw_t* fgw) {
  int i = 0;
  int n = 0;
  while (fgw->sublist[i]) {
    i += strlen(fgw->sublist+i)+1;
    n++;
  }
  char* s = (char*)malloc(i+1+2*n+strlen(fgw->aid)+3+47);
  if (s == NULL) {
    writes(fgw, "{\"action\": \"wantsMessagesFor\", \"agentIDs\": []}\n");
    return;
  }
  sprintf(s, "{\"action\": \"wantsMessagesFor\", \"agentIDs\": [\"%s\"", fgw->aid);
  i = 0;
  while (fgw->sublist[i]) {
    strcat(s, ",\"");
    strcat(s, fgw->sublist+i);
    strcat(s, "\"");
    i += strlen(fgw->sublist+i)+1;
  }
  strcat(s, "]}\n");
  writes(fgw, s);
  free(s);
}

bool fjage_is_connected(fjage_gw_t gw) {
  if (gw == NULL) return false;
  _fjage_gw_t* fgw = gw;
  service(fgw);
  return fgw->state == CONNECTED;
}

int fjage_set_reconnect(fjage_gw_t gw, bool enable) {
  if (gw == NULL) return -1;
  _fjage_gw_t* fgw = gw;
  if (fgw->addr.sin_family != AF_INET || fgw->shut_down) return enable ? -1 : 0;    // serial port, or shut down
  fgw->reconnect = enable;
  if (enable && fgw->state == LOST) fgw->state = WAITING;
  if (!enable && fgw->state == CONNECTING) connection_lost(fgw);
  if (!enable && fgw->state == WAITING) fgw->state = LOST;
  return 0;
}

bool fjage_is_subscribed(fjage_gw_t gw, const fjage_aid_t topic) {
  if (gw == NULL) return false;
  _fjage_gw_t* fgw = gw;
  int i = 0;
  while (fgw->sublist[i]) {
    if (!strcmp(fgw->sublist+i, topic)) return true;
    i += strlen(fgw->sublist+i)+1;
  }
  return false;
}

// Release a gateway that could not be opened.
static fjage_gw_t tcp_open_failed(_fjage_gw_t* fgw) {
  if (fgw != NULL) {
    if (fgw->sockfd >= 0) close_fd(fgw->sockfd);
    free(fgw->buf);
    free(fgw);
  }
#ifdef _WIN32
  WSACleanup();
#endif
  return NULL;
}

fjage_gw_t fjage_tcp_open(const char* hostname, int port) {
#if defined(DEBUG) && ! defined(_WIN32)
  signal(SIGSEGV, sthandler);
#endif
#ifdef _WIN32
  WSADATA wsaData;
  if (WSAStartup(MAKEWORD(2,2), &wsaData) != 0) return NULL;
#endif
  _fjage_gw_t* fgw = calloc(1, sizeof(_fjage_gw_t));
  if (fgw == NULL) return tcp_open_failed(NULL);
  fgw->sockfd = -1;
  fgw->buf = malloc(BUFLEN);
  if (fgw->buf == NULL) return tcp_open_failed(fgw);
  fgw->buflen = BUFLEN;
  struct hostent* server = gethostbyname(hostname);
  if (server == NULL) return tcp_open_failed(fgw);
  fgw->addr.sin_family = AF_INET;
  memcpy(&fgw->addr.sin_addr.s_addr, server->h_addr, server->h_length);
  fgw->addr.sin_port = htons(port);
  fgw->sockfd = socket(AF_INET, SOCK_STREAM, 0);
  if (fgw->sockfd < 0) return tcp_open_failed(fgw);
  if (connect(fgw->sockfd, (struct sockaddr*)&fgw->addr, sizeof(fgw->addr)) < 0) return tcp_open_failed(fgw);
  set_nonblocking(fgw->sockfd);
  fgw->reconnect = true;
  fgw->last_attempt = get_mono_ms() - RECONNECT_INTERVAL;   // reconnect at once when first lost
#ifndef _WIN32
  signal(SIGPIPE, SIG_IGN);
#endif

#ifdef USE_POLL
  if (pipe(fgw->intfd) < 0) return tcp_open_failed(fgw);
  fcntl(fgw->intfd[0], F_SETFL, O_NONBLOCK);
#else
  fgw->intr = 0;
#endif
  fgw->aid = create_gateway_aid();
  fgw->head = 0;
  update_watch(fgw);
  return fgw;
}

#ifndef _WIN32

fjage_gw_t fjage_rs232_open(const char* devname, int baud, const char* settings) {
  if (settings != NULL && strcmp(settings, "N81")) return NULL;
#if defined(DEBUG) && ! defined(_WIN32)
  signal(SIGSEGV, sthandler);
#endif
  switch (baud) {
    case 50:      baud = B50;     break;
    case 75:      baud = B75;     break;
    case 110:     baud = B110;    break;
    case 134:     baud = B134;    break;
    case 150:     baud = B150;    break;
    case 200:     baud = B200;    break;
    case 300:     baud = B300;    break;
    case 600:     baud = B600;    break;
    case 1200:    baud = B1200;   break;
    case 1800:    baud = B1800;   break;
    case 2400:    baud = B2400;   break;
    case 4800:    baud = B4800;   break;
    case 9600:    baud = B9600;   break;
    case 19200:   baud = B19200;  break;
    case 38400:   baud = B38400;  break;
    case 57600:   baud = B57600;  break;
    case 115200:  baud = B115200; break;
    case 230400:  baud = B230400; break;
    default:      return NULL;
  }
  _fjage_gw_t* fgw = calloc(1, sizeof(_fjage_gw_t));
  if (fgw == NULL) return NULL;
  fgw->buf = malloc(BUFLEN);
  if (fgw->buf == NULL) {
    free(fgw);
    return NULL;
  }
  fgw->buflen = BUFLEN;
  fgw->sockfd = open(devname, O_RDWR|O_NOCTTY|O_NONBLOCK);
  if (fgw->sockfd < 0) {
    free(fgw->buf);
    free(fgw);
    return NULL;
  }
  struct termios options;
  tcgetattr(fgw->sockfd, &options);
  cfmakeraw(&options);
  options.c_cflag = CS8|CREAD|CLOCAL;   // UART Config : N81
  options.c_cc[VMIN] = 1;
  options.c_cc[VTIME] = 1;
  cfsetspeed(&options, baud);
  tcsetattr(fgw->sockfd, TCSANOW, &options);
  tcflush(fgw->sockfd, TCIOFLUSH);
#ifdef USE_POLL
  if (pipe(fgw->intfd) < 0) {
    close(fgw->sockfd);
    free(fgw->buf);
    free(fgw);
    return NULL;
  }
  fcntl(fgw->intfd[0], F_SETFL, O_NONBLOCK);
#else
  fgw->intr = 0;
#endif
  fgw->aid = create_gateway_aid();
  fgw->head = 0;
  return fgw;
}

int fjage_rs232_wakeup(const char* devname, int baud, const char* settings) {
  _fjage_gw_t* fgw = fjage_rs232_open(devname, baud, settings);
  if (fgw == NULL) return -1;
  char write_buffer = 'A';
  if (write(fgw->sockfd, &write_buffer, sizeof(char)) < 0) return -1;
  return 0;
}

#endif

int fjage_close(fjage_gw_t gw) {
  if (gw != NULL) {
    _fjage_gw_t* fgw = gw;
    if (fgw->state == CONNECTED) {
      // try only once, so that a stalled connection does not delay closing
#ifdef _WIN32
      int rv = send(fgw->sockfd, SIGN_OFF "\n", strlen(SIGN_OFF "\n"), 0);
#else
      int rv = write(fgw->sockfd, SIGN_OFF "\n", strlen(SIGN_OFF "\n"));
#endif
      (void)rv;
    }
    if (fgw->sockfd >= 0) close_fd(fgw->sockfd);
#ifdef USE_POLL
    close(fgw->intfd[0]);
    close(fgw->intfd[1]);
#endif
    fjage_aid_destroy(fgw->aid);
    free(fgw->buf);
    for (int i = fgw->mqueue_tail; i != fgw->mqueue_head; i = (i + 1) % QUEUE_LEN)
      fjage_msg_destroy(fgw->mqueue[i]);
    free(fgw);
#ifdef _WIN32
    WSACleanup();
#endif
  }
  return 0;
}

fjage_aid_t fjage_get_agent_id(fjage_gw_t gw) {
  if (gw == NULL) return NULL;
  _fjage_gw_t* fgw = gw;
  return fgw->aid;
}

int fjage_subscribe(fjage_gw_t gw, const fjage_aid_t topic) {
  if (gw == NULL) return -1;
  _fjage_gw_t* fgw = gw;
  service(fgw);
  if (!fjage_is_subscribed(gw, topic)) {
    int i = 0;
    while (fgw->sublist[i])
      i += strlen(fgw->sublist+i)+1;
    if (i+strlen(topic)+2 > SUBLIST_LEN) return -1;    // an empty string ends the list
    strcpy(fgw->sublist+i, topic);
    update_watch(fgw);    // also sent when we reconnect
  }
  return fgw->state == LOST ? -1 : 0;
}

int fjage_subscribe_agent(fjage_gw_t gw, const fjage_aid_t aid) {
  if (gw == NULL) return -1;
  if (aid == NULL) return -1;
  fjage_aid_t topic = malloc(strlen(aid)+7);
  if (topic == NULL) return -1;
  sprintf(topic, "#%s__ntf", aid);
  int rv = fjage_subscribe(gw, topic);
  free(topic);
  return rv;
}

int fjage_unsubscribe(fjage_gw_t gw, const fjage_aid_t topic) {
  if (gw == NULL) return -1;
  _fjage_gw_t* fgw = gw;
  service(fgw);
  int i = 0;
  while (fgw->sublist[i]) {
    if (!strcmp(fgw->sublist+i, topic)) {
      int n = strlen(fgw->sublist+i);
      memmove(fgw->sublist+i, fgw->sublist+i+n+1, SUBLIST_LEN-(i+n+1));
      memset(fgw->sublist+SUBLIST_LEN-(n+1), 0, n+1);
      update_watch(fgw);
      return fgw->state == LOST ? -1 : 0;
    }
    i += strlen(fgw->sublist+i)+1;
  }
  return -1;
}

fjage_aid_t fjage_agent_for_service(fjage_gw_t gw, const char* service)  {
  if (gw == NULL) return NULL;
  _fjage_gw_t* fgw = gw;
  if (!ensure_connected(fgw)) return NULL;
  char uuid[UUID_LEN+1];
  generate_uuid7(uuid);
  writes(fgw, "{\"action\": \"agentForService\", \"id\": \"");
  writes(fgw, uuid);
  writes(fgw, "\", \"service\": \"");
  writes(fgw, service);
  writes(fgw, "\"}\n");
  fgw->aid_count = 0;
  fgw->aids = NULL;
  flush_interrupts(fgw);
  if (json_reader(gw, uuid, DIRECTORY_QUERY_TIMEOUT) < 0) return NULL;
  if (fgw->aid_count == 0) return NULL;
  return (fjage_aid_t)(fgw->aids);
}

int fjage_agents_for_service(fjage_gw_t gw, const char* service, fjage_aid_t* agents, int max) {
  if (gw == NULL) return -1;
  _fjage_gw_t* fgw = gw;
  if (!ensure_connected(fgw)) return -1;
  char uuid[UUID_LEN+1];
  generate_uuid7(uuid);
  writes(fgw, "{\"action\": \"agentsForService\", \"id\": \"");
  writes(fgw, uuid);
  writes(fgw, "\", \"service\": \"");
  writes(fgw, service);
  writes(fgw, "\"}\n");
  fgw->aid_count = 0;
  fgw->aids = NULL;
  flush_interrupts(fgw);
  if (json_reader(gw, uuid, DIRECTORY_QUERY_TIMEOUT) < 0) return 0;
  if (fgw->aid_count == 0) return fgw->state == CONNECTED ? 0 : -1;
  for (int i = 0; i < fgw->aid_count; i++) {
    if (i < max) agents[i] = fgw->aids[i];
    else fjage_aid_destroy(fgw->aids[i]);
  }
  free(fgw->aids);
  return fgw->aid_count;
}

int fjage_send(fjage_gw_t gw, const fjage_msg_t msg) {
  if (gw == NULL) {
    fjage_msg_destroy(msg);
    return -1;
  }
  _fjage_gw_t* fgw = gw;
  if (!ensure_connected(fgw)) {
    fjage_msg_destroy(msg);
    return -1;
  }
  writes(fgw, "{\"action\": \"send\", \"relay\": true, \"message\": ");
  fjage_msg_write_json(gw, msg);
  int rv = writes(fgw, "}\n");
  fjage_msg_destroy(msg);
  return rv;
}

fjage_msg_t fjage_receive(fjage_gw_t gw, const char* clazz, const char* id, long timeout) {
  if (gw == NULL) return NULL;
  _fjage_gw_t* fgw = gw;
  int64_t t1 = get_deadline(timeout);
  flush_interrupts(fgw);
  fjage_msg_t msg = mqueue_get(gw, clazz, id);    // first, as new messages may push it out of a full queue
  service(fgw);
  if (msg == NULL) msg = mqueue_get(gw, clazz, id);
  // look through all that has arrived, even if there is no time to wait
  bool done;
  for (int i = 0; i < MAX_READS && msg == NULL && read_some(fgw, NULL, &done); i++)
    msg = mqueue_get(gw, clazz, id);
  while (msg == NULL) {
    if (json_reader(fgw, NULL, t1 - get_mono_ms()) < 0) break;
    msg = mqueue_get(gw, clazz, id);
    if (fgw->state == LOST || get_mono_ms() >= t1) break;
  }
  return msg;
}

fjage_msg_t fjage_receive_any(fjage_gw_t gw, const char** clazzes, int clazzlen, long timeout) {
  if (gw == NULL) return NULL;
  _fjage_gw_t* fgw = gw;
  int64_t t1 = get_deadline(timeout);
  flush_interrupts(fgw);
  fjage_msg_t msg = mqueue_get_any(gw, clazzes, clazzlen);    // first, as new messages may push it out of a full queue
  service(fgw);
  if (msg == NULL) msg = mqueue_get_any(gw, clazzes, clazzlen);
  // look through all that has arrived, even if there is no time to wait
  bool done;
  for (int i = 0; i < MAX_READS && msg == NULL && read_some(fgw, NULL, &done); i++)
    msg = mqueue_get_any(gw, clazzes, clazzlen);
  while (msg == NULL) {
    if (json_reader(fgw, NULL, t1 - get_mono_ms()) < 0) break;
    msg = mqueue_get_any(gw, clazzes, clazzlen);
    if (fgw->state == LOST || get_mono_ms() >= t1) break;
  }
  return msg;
}

fjage_msg_t fjage_request(fjage_gw_t gw, const fjage_msg_t request, long timeout) {
  char id[UUID_LEN+1];
  const char* id1 = fjage_msg_get_id(request);
  if (id1 == NULL) {
    fjage_msg_destroy(request);
    return NULL;
  }
  strcpy(id, id1);
  if (fjage_send(gw, request) < 0) return NULL;
  return fjage_receive(gw, NULL, id, timeout);
}

int fjage_interrupt(fjage_gw_t gw) {
  if (gw == NULL) return -1;
  _fjage_gw_t* fgw = gw;
  if (interrupt(fgw) < 0) return -1;
  return 0;
}

//// agent ID API

fjage_aid_t fjage_aid_create(const char* name) {
  char* aid = malloc(strlen(name)+1);
  if (aid == NULL) return NULL;
  strcpy(aid, name);
  return aid;
}

fjage_aid_t fjage_aid_topic(const char* topic) {
  char* aid = malloc(strlen(topic)+2);
  if (aid == NULL) return NULL;
  aid[0] = '#';
  strcpy(aid+1, topic);
  return aid;
}

void fjage_aid_destroy(fjage_aid_t aid) {
  free(aid);
}

static fjage_aid_t clone_aid(fjage_aid_t aid) {
  if (aid == NULL) return NULL;
  return fjage_aid_create(aid);
}

//// message API

#define CLAZZ_LEN       128
#define DATA_BLK_LEN    4096

typedef struct {
  char id[UUID_LEN+1];
  char clazz[CLAZZ_LEN+1];
  fjage_perf_t perf;
  fjage_aid_t sender;
  fjage_aid_t recipient;
  char in_reply_to[UUID_LEN+1];
  char* data;
  int data_len;
  jsmntok_t* tokens;
  int ntokens;
} _fjage_msg_t;

static char* msg_append(fjage_msg_t msg, int n) {
  if (msg == NULL) return NULL;
  _fjage_msg_t* m = msg;
  if (m->data_len < 0) return NULL;
  int p = 0;
  if (m->data != NULL) p = strlen(m->data);
  if (p+n > m->data_len) {
    int nn = ((p+n-1)/DATA_BLK_LEN+1)*DATA_BLK_LEN;
    char* s = realloc(m->data, nn);
    if (s == NULL) return NULL;
    m->data = s;
    m->data_len = nn;
  }
  return m->data+p;
}

static void msg_read_json(fjage_msg_t msg, const char* s) {
  if (msg == NULL) return;
  _fjage_msg_t* m = msg;
  if (m->tokens != NULL || m->data != NULL) return;
  jsmn_parser parser;
  jsmn_init(&parser);
  int n = jsmn_parse(&parser, s, strlen(s), NULL, 0);
  if (n < 0) return;
  m->tokens = malloc(n*sizeof(jsmntok_t));
  if (m->tokens == NULL) return;
  m->data = malloc(strlen(s)+1);
  if (m->data == NULL) {
    free(m->tokens);
    m->tokens = NULL;
    return;
  }
  strcpy(m->data, s);
  jsmn_init(&parser);
  m->ntokens = jsmn_parse(&parser, m->data, strlen(m->data), m->tokens, n);
  m->data_len = -1;
  for (int i = 1; i < m->ntokens; i += 1+m->tokens[i].size) {
    char* t = m->data + m->tokens[i].start;
    t[m->tokens[i].end-m->tokens[i].start] = 0;
    if (!strcmp(t, "clazz") && m->clazz[0] == 0) {
      t = m->data + m->tokens[i+1].start;
      t[m->tokens[i+1].end-m->tokens[i+1].start] = 0;
      strncpy(m->clazz, t, CLAZZ_LEN);
      m->clazz[CLAZZ_LEN] = 0;
      m->tokens[i].type = 0;
    } else if (!strcmp(t, "msgID")) {
      t = m->data + m->tokens[i+1].start;
      t[m->tokens[i+1].end-m->tokens[i+1].start] = 0;
      strncpy(m->id, t, UUID_LEN);
      m->id[UUID_LEN] = 0;
      m->tokens[i].type = 0;
    } else if (!strcmp(t, "inReplyTo")) {
      t = m->data + m->tokens[i+1].start;
      t[m->tokens[i+1].end-m->tokens[i+1].start] = 0;
      strncpy(m->in_reply_to, t, UUID_LEN);
      m->in_reply_to[UUID_LEN] = 0;
      m->tokens[i].type = 0;
    } else if (!strcmp(t, "sender")) {
      t = m->data + m->tokens[i+1].start;
      t[m->tokens[i+1].end-m->tokens[i+1].start] = 0;
      fjage_msg_set_sender(msg, (fjage_aid_t)t);
      m->tokens[i].type = 0;
    } else if (!strcmp(t, "recipient")) {
      t = m->data + m->tokens[i+1].start;
      t[m->tokens[i+1].end-m->tokens[i+1].start] = 0;
      fjage_msg_set_recipient(msg, (fjage_aid_t)t);
      m->tokens[i].type = 0;
    } else if (!strcmp(t, "perf")) {
      t = m->data + m->tokens[i+1].start;
      t[m->tokens[i+1].end-m->tokens[i+1].start] = 0;
      if (!strcmp(t, "REQUEST")) ((_fjage_msg_t*)msg)->perf = FJAGE_REQUEST;
      else if (!strcmp(t, "AGREE")) ((_fjage_msg_t*)msg)->perf = FJAGE_AGREE;
      else if (!strcmp(t, "REFUSE")) ((_fjage_msg_t*)msg)->perf = FJAGE_REFUSE;
      else if (!strcmp(t, "FAILURE")) ((_fjage_msg_t*)msg)->perf = FJAGE_FAILURE;
      else if (!strcmp(t, "INFORM")) ((_fjage_msg_t*)msg)->perf = FJAGE_INFORM;
      else if (!strcmp(t, "CONFIRM")) ((_fjage_msg_t*)msg)->perf = FJAGE_CONFIRM;
      else if (!strcmp(t, "DISCONFIRM")) ((_fjage_msg_t*)msg)->perf = FJAGE_DISCONFIRM;
      else if (!strcmp(t, "QUERY_IF")) ((_fjage_msg_t*)msg)->perf = FJAGE_QUERY_IF;
      else if (!strcmp(t, "NOT_UNDERSTOOD")) ((_fjage_msg_t*)msg)->perf = FJAGE_NOT_UNDERSTOOD;
      else if (!strcmp(t, "CFP")) ((_fjage_msg_t*)msg)->perf = FJAGE_CFP;
      else if (!strcmp(t, "PROPOSE")) ((_fjage_msg_t*)msg)->perf = FJAGE_PROPOSE;
      else if (!strcmp(t, "CANCEL")) ((_fjage_msg_t*)msg)->perf = FJAGE_CANCEL;
      m->tokens[i].type = 0;
    }
  }
}

static void fjage_msg_write_json(fjage_gw_t gw, fjage_msg_t msg) {
  if (msg == NULL || gw == NULL) return;
  _fjage_gw_t* fgw = gw;
  _fjage_msg_t* m = msg;
  writes(fgw, "{\"clazz\": \"");
  writes(fgw, m->clazz);
  writes(fgw, "\", \"data\": { \"msgID\": \"");
  writes(fgw, m->id);
  writes(fgw, "\", ");
  switch (m->perf) {
    case FJAGE_REQUEST:         writes(fgw, "\"perf\": \"REQUEST\", ");         break;
    case FJAGE_AGREE:           writes(fgw, "\"perf\": \"AGREE\", ");           break;
    case FJAGE_REFUSE:          writes(fgw, "\"perf\": \"REFUSE\", ");          break;
    case FJAGE_FAILURE:         writes(fgw, "\"perf\": \"FAILURE\", ");         break;
    case FJAGE_INFORM:          writes(fgw, "\"perf\": \"INFORM\", ");          break;
    case FJAGE_CONFIRM:         writes(fgw, "\"perf\": \"CONFIRM\", ");         break;
    case FJAGE_DISCONFIRM:      writes(fgw, "\"perf\": \"DISCONFIRM\", ");      break;
    case FJAGE_QUERY_IF:        writes(fgw, "\"perf\": \"QUERY_IF\", ");        break;
    case FJAGE_NOT_UNDERSTOOD:  writes(fgw, "\"perf\": \"NOT_UNDERSTOOD\", ");  break;
    case FJAGE_CFP:             writes(fgw, "\"perf\": \"CFP\", ");             break;
    case FJAGE_PROPOSE:         writes(fgw, "\"perf\": \"PROPOSE\", ");         break;
    case FJAGE_CANCEL:          writes(fgw, "\"perf\": \"CANCEL\", ");          break;
    case FJAGE_NONE:                                                           break;
  }
  if (m->recipient != NULL) {
    writes(fgw, "\"recipient\": \"");
    writes(fgw, m->recipient);
    writes(fgw, "\", ");
  }
  if (m->in_reply_to[0]) {
    writes(fgw, "\"inReplyTo\": \"");
    writes(fgw, m->in_reply_to);
    writes(fgw, "\", ");
  }
  writes(fgw, "\"sender\": \"");
  writes(fgw, fgw->aid);
  writes(fgw, "\"");
  if (m->data != NULL) {
    writes(fgw, ", ");
    writen(fgw, m->data, strlen(m->data)-2);
  }
  writes(fgw, "}}");
}

fjage_msg_t fjage_msg_create(const char* clazz, fjage_perf_t perf) {
  _fjage_msg_t* m = malloc(sizeof(_fjage_msg_t));
  if (m == NULL) return NULL;
  generate_uuid7(m->id);
  memset(m->clazz, 0, CLAZZ_LEN+1);
  if (clazz != NULL) strncpy(m->clazz, clazz, CLAZZ_LEN);
  m->perf = perf;
  m->recipient = NULL;
  m->sender = NULL;
  m->in_reply_to[0] = 0;
  m->data = NULL;
  m->data_len = 0;
  m->tokens = NULL;
  m->ntokens = 0;
  return m;
}

static fjage_msg_t fjage_msg_from_json(const char* json) {
  fjage_msg_t msg = fjage_msg_create(NULL, FJAGE_NONE);
  if (msg == NULL) return NULL;
  msg_read_json(msg, json);
  return msg;
}

const char* fjage_msg_get_id(fjage_msg_t msg) {
  if (msg == NULL) return NULL;
  _fjage_msg_t* m = msg;
  return m->id;
}

const char* fjage_msg_get_clazz(fjage_msg_t msg) {
  if (msg == NULL) return NULL;
  _fjage_msg_t* m = msg;
  return m->clazz;
}

fjage_perf_t fjage_msg_get_performative(fjage_msg_t msg) {
  if (msg == NULL) return FJAGE_NONE;
  _fjage_msg_t* m = msg;
  return m->perf;
}

fjage_aid_t fjage_msg_get_recipient(fjage_msg_t msg) {
  if (msg == NULL) return NULL;
  _fjage_msg_t* m = msg;
  return m->recipient;
}

fjage_aid_t fjage_msg_get_sender(fjage_msg_t msg) {
  if (msg == NULL) return NULL;
  _fjage_msg_t* m = msg;
  return m->sender;
}

const char* fjage_msg_get_in_reply_to(fjage_msg_t msg) {
  if (msg == NULL) return NULL;
  _fjage_msg_t* m = msg;
  if (m->in_reply_to[0] == 0) return NULL;
  return m->in_reply_to;
}

void fjage_msg_set_recipient(fjage_msg_t msg, fjage_aid_t aid) {
  if (msg == NULL) return;
  _fjage_msg_t* m = msg;
  free(m->recipient);
  m->recipient = clone_aid(aid);
}

static void fjage_msg_set_sender(fjage_msg_t msg, fjage_aid_t aid) {
  if (msg == NULL) return;
  _fjage_msg_t* m = msg;
  free(m->sender);
  m->sender = clone_aid(aid);
}

void fjage_msg_set_in_reply_to(fjage_msg_t msg, const char* id) {
  if (msg == NULL) return;
  _fjage_msg_t* m = msg;
  if (id == NULL) m->in_reply_to[0] = 0;
  else strncpy(m->in_reply_to, id, UUID_LEN);
  m->in_reply_to[UUID_LEN] = 0;
}

const char* fjage_msg_get_string(fjage_msg_t msg, const char* key) {
  if (msg == NULL) return NULL;
  _fjage_msg_t* m = msg;
  int skip = -1;
  for (int i = 1; i < m->ntokens-1; i += 2) {
    char* t = m->data + m->tokens[i].start;
    if (skip <= 0 && m->tokens[i].type == JSMN_STRING && (m->tokens[i+1].type == JSMN_STRING || m->tokens[i+1].type == JSMN_PRIMITIVE) && !strcmp(key, t)) {
      t = m->data + m->tokens[i+1].start;
      t[m->tokens[i+1].end-m->tokens[i+1].start] = 0;
      if (m->tokens[i+1].type == JSMN_PRIMITIVE && !strcmp(t, "null")) t = NULL;
      return t;
    }
    if (skip > 0) skip--;
    if (m->tokens[i+1].type == JSMN_OBJECT) {
      if (skip < 0) skip = 0;
      else skip += m->tokens[i+1].size;
    }
  }
  return NULL;
}

static const char* fjage_msg_get_data(fjage_msg_t msg, const char* key) {
  if (msg == NULL) return NULL;
  _fjage_msg_t* m = msg;
  int skip = -1;
  int acq = 0;
  for (int i = 1; i < m->ntokens-1; i += 2) {
    char* t = m->data + m->tokens[i].start;
    if (!acq && skip == 0 && m->tokens[i].type == JSMN_STRING && m->tokens[i+1].type == JSMN_OBJECT && !strcmp(t, key)) acq = 1;
    else if (acq && m->tokens[i+1].type == JSMN_STRING && !strcmp(t, "data")) {
      t = m->data + m->tokens[i+1].start;
      t[m->tokens[i+1].end-m->tokens[i+1].start] = 0;
      if (m->tokens[i+1].type == JSMN_PRIMITIVE && !strcmp(t, "null")) t = NULL;
      return t;
    }
    if (skip > 0) {
      skip--;
      if (skip == 0 && acq) return NULL;
    }
    if (m->tokens[i+1].type == JSMN_ARRAY) i += m->tokens[i+1].size;
    else if (m->tokens[i+1].type == JSMN_OBJECT) {
      if (skip < 0) skip = 0;
      else skip += m->tokens[i+1].size;
    }
  }
  return NULL;
}

static const int fjage_msg_get_array(fjage_msg_t msg, const char* key, const char* format, void* value, int sz, int maxlen) {
  if (msg == NULL) return -1;
  _fjage_msg_t* m = msg;
  int skip = -1;
  for (int i = 1; i < m->ntokens-1; i += 2) {
    char* t = m->data + m->tokens[i].start;
    if (skip == 0 && m->tokens[i].type == JSMN_STRING && m->tokens[i+1].type == JSMN_ARRAY && !strcmp(t, key)) {
      for (int j = 0; j < m->tokens[i+1].size && j < maxlen; j++) {
        char* tt = m->data + m->tokens[i+2+j].start;
        if (sz > 1) sscanf(tt, format, value);
        else {
          int x;
          sscanf(tt, "%d", &x);
          *((uint8_t*)value) = (uint8_t)(x & 0xff);
        }
#ifdef _WIN32
        ((uint8_t*)value) += sz;
#else
        value += sz;
#endif
      }
      return m->tokens[i+1].size;
    }
    if (skip > 0) skip--;
    if (m->tokens[i+1].type == JSMN_ARRAY) i += m->tokens[i+1].size;
    else if (m->tokens[i+1].type == JSMN_OBJECT) {
      if (skip < 0) skip = 0;
      else skip += m->tokens[i+1].size;
    }
  }
  return -1;
}

static int token_span(const jsmntok_t* tokens, int index) {
  int count = 1;
  if (tokens[index].type == JSMN_ARRAY) {
    int child = index + 1;
    for (int i = 0; i < tokens[index].size; i++) {
      int span = token_span(tokens, child);
      count += span;
      child += span;
    }
  } else if (tokens[index].type == JSMN_OBJECT) {
    int child = index + 1;
    for (int i = 0; i < tokens[index].size; i++) {
      int key_span = token_span(tokens, child);
      child += key_span;
      count += key_span;
      int value_span = token_span(tokens, child);
      child += value_span;
      count += value_span;
    }
  }
  return count;
}

static int json_object_get_value_token(_fjage_msg_t* m, int object_token, const char* key) {
  if (m == NULL || key == NULL) return -1;
  if (m->tokens[object_token].type != JSMN_OBJECT) return -1;
  int child = object_token + 1;
  int limit = object_token + token_span(m->tokens, object_token);
  while (child + 1 < limit) {
    if (m->tokens[child].type != JSMN_STRING) return -1;
    char* t = m->data + m->tokens[child].start;
    t[m->tokens[child].end-m->tokens[child].start] = 0;
    if (!strcmp(t, key)) return child + 1;
    child += 1 + token_span(m->tokens, child + 1);
  }
  return -1;
}

int fjage_msg_get_int(fjage_msg_t msg, const char* key, int defval) {
  const char* t = fjage_msg_get_string(msg, key);
  if (t == NULL) return defval;
  int x = defval;
  sscanf(t, "%d", &x);
  return x;
}

long fjage_msg_get_long(fjage_msg_t msg, const char* key, long defval) {
  const char* t = fjage_msg_get_string(msg, key);
  if (t == NULL) return defval;
  long x = defval;
  sscanf(t, "%ld", &x);
  return x;
}

float fjage_msg_get_float(fjage_msg_t msg, const char* key, float defval) {
  const char* t = fjage_msg_get_string(msg, key);
  if (t == NULL) return defval;
  float x = defval;
  sscanf(t, "%f", &x);
  return x;
}

bool fjage_msg_get_bool(fjage_msg_t msg, const char* key, bool defval) {
  const char* t = fjage_msg_get_string(msg, key);
  if (t == NULL) return defval;
  if (!strcmp(t, "true")) return true;
  else if (!strcmp(t, "false")) return false;
  else return defval;
}

int fjage_msg_get_byte_array(fjage_msg_t msg, const char* key, uint8_t* value, int maxlen) {
  int n = fjage_msg_get_array(msg, key, "%d", value, 1, maxlen);
  if (n >= 0) return n;
  const char* s = fjage_msg_get_string(msg, key);
  if (s == NULL) s = fjage_msg_get_data(msg, key);
  if (s == NULL || strlen(s) == 0) return -1;
  size_t buflen;
  void* buf = b64_decode_ex(s, strlen(s), &buflen);
  if (buf == NULL) return -1;
  if (buflen <= maxlen) memcpy(value, buf, buflen);
  free(buf);
  return buflen;
}

int fjage_msg_get_int_array(fjage_msg_t msg, const char* key, int32_t* value, int maxlen) {
  int n = fjage_msg_get_array(msg, key, "%d", value, sizeof(int), maxlen);
  if (n >= 0) return n;
  const char* s = fjage_msg_get_string(msg, key);
  if (s == NULL) s = fjage_msg_get_data(msg, key);
  if (s == NULL || strlen(s) == 0) return -1;
  size_t buflen;
  void* buf = b64_decode_ex(s, strlen(s), &buflen);
  if (buf == NULL) return -1;
  if (buflen <= maxlen*sizeof(int32_t)) memcpy(value, buf, buflen);
  free(buf);
  return buflen/sizeof(int32_t);
}

int fjage_msg_get_int_array_2d(fjage_msg_t msg, const char* key, int32_t* value, int maxlen, int* lengths, int maxrows) {
  if (msg == NULL) return -1;
  _fjage_msg_t* m = msg;
  int skip = -1;
  for (int i = 1; i < m->ntokens-1; i += 2) {
    char* t = m->data + m->tokens[i].start;
    if (skip == 0 && m->tokens[i].type == JSMN_STRING && m->tokens[i+1].type == JSMN_ARRAY && !strcmp(t, key)) {
      int total = 0;
      int row = 0;
      int token = i + 2;
      for (int j = 0; j < m->tokens[i+1].size; j++) {
        if (token >= m->ntokens) return -1;
        if (m->tokens[token].type == JSMN_ARRAY) {
          int rowlen = m->tokens[token].size;
          if (lengths != NULL && row < maxrows) lengths[row] = rowlen;
          row++;
          int element = token + 1;
          for (int k = 0; k < rowlen; k++) {
            if (element >= m->ntokens) return -1;
            if (value != NULL && total < maxlen) {
              int32_t x = 0;
              sscanf(m->data + m->tokens[element].start, "%d", &x);
              value[total] = x;
            }
            total++;
            element += token_span(m->tokens, element);
          }
        } else if (m->tokens[token].type == JSMN_OBJECT) {
          int data_token = json_object_get_value_token(m, token, "data");
          if (data_token < 0 || m->tokens[data_token].type != JSMN_STRING) return -1;
          char* s = m->data + m->tokens[data_token].start;
          s[m->tokens[data_token].end-m->tokens[data_token].start] = 0;
          size_t buflen;
          void* buf = b64_decode_ex(s, strlen(s), &buflen);
          if (buf == NULL || buflen % sizeof(int32_t) != 0) {
            free(buf);
            return -1;
          }
          int rowlen = buflen/sizeof(int32_t);
          if (lengths != NULL && row < maxrows) lengths[row] = rowlen;
          row++;
          if (value != NULL && total < maxlen) {
            int copylen = rowlen;
            if (total + copylen > maxlen) copylen = maxlen - total;
            memcpy(value + total, buf, copylen*sizeof(int32_t));
          }
          total += rowlen;
          free(buf);
        } else {
          return -1;
        }
        token += token_span(m->tokens, token);
      }
      return total;
    }
    if (skip > 0) skip--;
    if (m->tokens[i+1].type == JSMN_ARRAY) i += m->tokens[i+1].size;
    else if (m->tokens[i+1].type == JSMN_OBJECT) {
      if (skip < 0) skip = 0;
      else skip += m->tokens[i+1].size;
    }
  }
  return -1;
}


int fjage_msg_get_float_array(fjage_msg_t msg, const char* key, float* value, int maxlen) {
  int n = fjage_msg_get_array(msg, key, "%f", value, sizeof(float), maxlen);
  if (n >= 0) return n;
  const char* s = fjage_msg_get_string(msg, key);
  if (s == NULL) s = fjage_msg_get_data(msg, key);
  if (s == NULL || strlen(s) == 0) return -1;
  size_t buflen;
  void* buf = b64_decode_ex(s, strlen(s), &buflen);
  if (buf == NULL) return -1;
  if (buflen <= maxlen*sizeof(float)) memcpy(value, buf, buflen);
  free(buf);
  return buflen/sizeof(float);
}

void fjage_msg_add_string(fjage_msg_t msg, const char* key, const char* value) {
  char* s = msg_append(msg, strlen(key)+strlen(value)+9);
  if (s != NULL) sprintf(s, "\"%s\": \"%s\", ", key, value);
}

void fjage_msg_add_int(fjage_msg_t msg, const char* key, int value) {
  char* s = msg_append(msg, strlen(key)+16);
  if (s != NULL) sprintf(s, "\"%s\": %d, ", key, value);
}

void fjage_msg_add_int_array_2d(fjage_msg_t msg, const char* key, int32_t* values, int vallen, int* lengths, int lenlen) {
  char* s = msg_append(msg, strlen(key)+vallen*12+lenlen*4+16);
  if (s != NULL) {
    char* p = s;
    p += sprintf(p, "\"%s\": [", key);
    int vndx = 0;
    for (int i = 0; i < lenlen; i++) {
      p += sprintf(p, "[");
      for (int j = 0; j < lengths[i]; j++) {
        p += sprintf(p, "%d", values[vndx++]);
        if (j < lengths[i]-1) p += sprintf(p, ",");
      }
      p += sprintf(p, "]");
      if (i < lenlen-1) p += sprintf(p, ",");
    }
    p += sprintf(p, "], ");
  }
}

void fjage_msg_add_long(fjage_msg_t msg, const char* key, long value) {
  char* s = msg_append(msg, strlen(key)+16);
  if (s != NULL) sprintf(s, "\"%s\": %ld, ", key, value);
}

void fjage_msg_add_float(fjage_msg_t msg, const char* key, float value) {
  char* s = msg_append(msg, strlen(key)+30);
  if (s != NULL) sprintf(s, "\"%s\": %f, ", key, value);
}

void fjage_msg_add_bool(fjage_msg_t msg, const char* key, bool value) {
  char* s = msg_append(msg, strlen(key)+11);
  if (s != NULL) sprintf(s, "\"%s\": %s, ", key, value?"true":"false");
}

static void fjage_msg_add_b64(fjage_msg_t msg, const char* key, const char* value, const char* clazz) {
  char* s = msg_append(msg, strlen(key)+strlen(clazz)+strlen(value)+32);
  if (s != NULL) sprintf(s, "\"%s\": {\"clazz\": \"%s\", \"data\": \"%s\"}, ", key, clazz, value);
}

void fjage_msg_add_byte_array(fjage_msg_t msg, const char* key, uint8_t* value, int len) {
  char* s = b64_encode((unsigned char*)value, len);
  if (s == NULL) return;
  fjage_msg_add_b64(msg, key, s, "[B");
  free(s);
}

void fjage_msg_add_int_array(fjage_msg_t msg, const char* key, int32_t* value, int len) {
  char* s = b64_encode((unsigned char*)value, len*sizeof(int32_t));
  if (s == NULL) return;
  fjage_msg_add_b64(msg, key, s, "[I");
  free(s);
}

void fjage_msg_add_float_array(fjage_msg_t msg, const char* key, float* value, int len) {
  char* s = b64_encode((unsigned char*)value, len*sizeof(float));
  if (s == NULL) return;
  fjage_msg_add_b64(msg, key, s, "[F");
  free(s);
}

void fjage_msg_destroy(fjage_msg_t msg) {
  if (msg == NULL) return;
  _fjage_msg_t* m = msg;
  free(m->sender);
  free(m->recipient);
  free(m->data);
  free(m->tokens);
  free(msg);
}

int fjage_param_get_int(fjage_gw_t gw, fjage_aid_t aid, const char* param, int ndx, int defval) {
  int v = defval;
  fjage_msg_t msg = fjage_msg_create(PARAM_REQ, FJAGE_REQUEST);
  fjage_msg_set_recipient(msg, aid);
  fjage_msg_add_int(msg, "index", ndx);
  fjage_msg_add_string(msg, "param", param);
  msg = fjage_request(gw, msg, PARAM_TIMEOUT);
  if (msg != NULL) {
    if (fjage_msg_get_performative(msg) == FJAGE_INFORM) v = fjage_msg_get_int(msg, "value", defval);
    fjage_msg_destroy(msg);
  }
  return v;
}

long fjage_param_get_long(fjage_gw_t gw, fjage_aid_t aid, const char* param, int ndx, long defval) {
  long v = defval;
  fjage_msg_t msg = fjage_msg_create(PARAM_REQ, FJAGE_REQUEST);
  fjage_msg_set_recipient(msg, aid);
  fjage_msg_add_int(msg, "index", ndx);
  fjage_msg_add_string(msg, "param", param);
  msg = fjage_request(gw, msg, PARAM_TIMEOUT);
  if (msg != NULL) {
    if (fjage_msg_get_performative(msg) == FJAGE_INFORM) v = fjage_msg_get_long(msg, "value", defval);
    fjage_msg_destroy(msg);
  }
  return v;
}

float fjage_param_get_float(fjage_gw_t gw, fjage_aid_t aid, const char* param, int ndx, float defval) {
  float v = defval;
  fjage_msg_t msg = fjage_msg_create(PARAM_REQ, FJAGE_REQUEST);
  fjage_msg_set_recipient(msg, aid);
  fjage_msg_add_int(msg, "index", ndx);
  fjage_msg_add_string(msg, "param", param);
  msg = fjage_request(gw, msg, PARAM_TIMEOUT);
  if (msg != NULL) {
    if (fjage_msg_get_performative(msg) == FJAGE_INFORM) v = fjage_msg_get_float(msg, "value", defval);
    fjage_msg_destroy(msg);
  }
  return v;
}

bool fjage_param_get_bool(fjage_gw_t gw, fjage_aid_t aid, const char* param, int ndx, bool defval) {
  bool v = defval;
  fjage_msg_t msg = fjage_msg_create(PARAM_REQ, FJAGE_REQUEST);
  fjage_msg_set_recipient(msg, aid);
  fjage_msg_add_int(msg, "index", ndx);
  fjage_msg_add_string(msg, "param", param);
  msg = fjage_request(gw, msg, PARAM_TIMEOUT);
  if (msg != NULL) {
    if (fjage_msg_get_performative(msg) == FJAGE_INFORM) v = fjage_msg_get_bool(msg, "value", defval);
    fjage_msg_destroy(msg);
  }
  return v;
}

int fjage_param_get_string(fjage_gw_t gw, fjage_aid_t aid, const char* param, int ndx, char* strval, int len) {
  int rv = -1;
  fjage_msg_t msg = fjage_msg_create(PARAM_REQ, FJAGE_REQUEST);
  fjage_msg_set_recipient(msg, aid);
  fjage_msg_add_int(msg, "index", ndx);
  fjage_msg_add_string(msg, "param", param);
  msg = fjage_request(gw, msg, PARAM_TIMEOUT);
  if (msg != NULL) {
    if (fjage_msg_get_performative(msg) == FJAGE_INFORM) {
      const char* v = fjage_msg_get_string(msg, "value");
      if (v != NULL){
        if (strval != NULL && len > 0) {
          strncpy(strval, v, len);
          rv = strlen(v) > len ? len : strlen(v);
        }
        else rv = strlen(v);
      }
    }
    fjage_msg_destroy(msg);
  }
  return rv;
}

int fjage_param_set_int(fjage_gw_t gw, fjage_aid_t aid, const char* param, int value, int ndx) {
  int rv = -1;
  fjage_msg_t msg = fjage_msg_create(PARAM_REQ, FJAGE_REQUEST);
  fjage_msg_set_recipient(msg, aid);
  fjage_msg_add_int(msg, "index", ndx);
  fjage_msg_add_string(msg, "param", param);
  fjage_msg_add_int(msg, "value", value);
  msg = fjage_request(gw, msg, PARAM_TIMEOUT);
  if (msg != NULL) {
    if (fjage_msg_get_performative(msg) == FJAGE_INFORM) rv = 0;
    fjage_msg_destroy(msg);
  }
  return rv;
}

int fjage_param_set_long(fjage_gw_t gw, fjage_aid_t aid, const char* param, long value, int ndx) {
  int rv = -1;
  fjage_msg_t msg = fjage_msg_create(PARAM_REQ, FJAGE_REQUEST);
  fjage_msg_set_recipient(msg, aid);
  fjage_msg_add_int(msg, "index", ndx);
  fjage_msg_add_string(msg, "param", param);
  fjage_msg_add_long(msg, "value", value);
  msg = fjage_request(gw, msg, PARAM_TIMEOUT);
  if (msg != NULL) {
    if (fjage_msg_get_performative(msg) == FJAGE_INFORM) rv = 0;
    fjage_msg_destroy(msg);
  }
  return rv;
}

int fjage_param_set_float(fjage_gw_t gw, fjage_aid_t aid, const char* param, float value, int ndx) {
  int rv = -1;
  fjage_msg_t msg = fjage_msg_create(PARAM_REQ, FJAGE_REQUEST);
  fjage_msg_set_recipient(msg, aid);
  fjage_msg_add_int(msg, "index", ndx);
  fjage_msg_add_string(msg, "param", param);
  fjage_msg_add_float(msg, "value", value);
  msg = fjage_request(gw, msg, PARAM_TIMEOUT);
  if (msg != NULL) {
    if (fjage_msg_get_performative(msg) == FJAGE_INFORM) rv = 0;
    fjage_msg_destroy(msg);
  }
  return rv;
}

int fjage_param_set_bool(fjage_gw_t gw, fjage_aid_t aid, const char* param, bool value, int ndx) {
  int rv = -1;
  fjage_msg_t msg = fjage_msg_create(PARAM_REQ, FJAGE_REQUEST);
  fjage_msg_set_recipient(msg, aid);
  fjage_msg_add_int(msg, "index", ndx);
  fjage_msg_add_string(msg, "param", param);
  fjage_msg_add_bool(msg, "value", value);
  msg = fjage_request(gw, msg, PARAM_TIMEOUT);
  if (msg != NULL) {
    if (fjage_msg_get_performative(msg) == FJAGE_INFORM) rv = 0;
    fjage_msg_destroy(msg);
  }
  return rv;
}

int fjage_param_set_string(fjage_gw_t gw, fjage_aid_t aid, const char* param, const char* value, int ndx) {
  int rv = -1;
  fjage_msg_t msg = fjage_msg_create(PARAM_REQ, FJAGE_REQUEST);
  fjage_msg_set_recipient(msg, aid);
  fjage_msg_add_int(msg, "index", ndx);
  fjage_msg_add_string(msg, "param", param);
  fjage_msg_add_string(msg, "value", value);
  msg = fjage_request(gw, msg, PARAM_TIMEOUT);
  if (msg != NULL) {
    if (fjage_msg_get_performative(msg) == FJAGE_INFORM) rv = 0;
    fjage_msg_destroy(msg);
  }
  return rv;
}
