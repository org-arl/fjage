/*
 * Tests of the C interface against a real fjåge master container, started by
 * the Gradle test `fjagersTest`. The port comes from FJAGE_TEST_PORT.
 */

#define _POSIX_C_SOURCE 200809L

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <process.h>
#include <windows.h>
#else
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#endif

#include "fjage.h"
#include "fjage/messages.h"

typedef void (*Task)(void *arg);

typedef struct {
  Task task;
  void *arg;
#ifdef _WIN32
  HANDLE handle;
#else
  pthread_t handle;
#endif
} Thread;

#ifdef _WIN32

static void sleep_ms(long millis) {
  Sleep((DWORD)millis);
}

static int process_id(void) {
  return _getpid();
}

static const char *temp_dir(void) {
  const char *dir = getenv("TEMP");
  return dir == NULL ? "." : dir;
}

static unsigned __stdcall thread_main(void *arg) {
  Thread *thread = arg;
  thread->task(thread->arg);
  return 0;
}

static bool thread_start(Thread *thread) {
  thread->handle = (HANDLE)_beginthreadex(NULL, 0, thread_main, thread, 0, NULL);
  return thread->handle != NULL;
}

static bool thread_join(Thread *thread) {
  bool joined = WaitForSingleObject(thread->handle, INFINITE) == WAIT_OBJECT_0;
  CloseHandle(thread->handle);
  return joined;
}

#else

static void sleep_ms(long millis) {
  struct timespec duration = {millis / 1000, (millis % 1000) * 1000000L};
  nanosleep(&duration, NULL);
}

static int process_id(void) {
  return (int)getpid();
}

static const char *temp_dir(void) {
  return "/tmp";
}

static void *thread_main(void *arg) {
  Thread *thread = arg;
  thread->task(thread->arg);
  return NULL;
}

static bool thread_start(Thread *thread) {
  return pthread_create(&thread->handle, NULL, thread_main, thread) == 0;
}

static bool thread_join(Thread *thread) {
  return pthread_join(thread->handle, NULL) == 0;
}

#endif

#define TEST_SERVICE "org.arl.fjage.test.Services.TEST"

static int checks = 0;
static int failures = 0;

#define CHECK(cond)                                                                                \
  do {                                                                                             \
    checks++;                                                                                      \
    if (!(cond)) {                                                                                 \
      failures++;                                                                                  \
      fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #cond);                           \
    }                                                                                              \
  } while (0)

#define REQUIRE(cond)                                                                              \
  do {                                                                                             \
    int before = failures;                                                                         \
    CHECK(cond);                                                                                   \
    if (failures != before) {                                                                      \
      fprintf(stderr, "cannot continue\n");                                                        \
      exit(1);                                                                                     \
    }                                                                                              \
  } while (0)

#define SendMsgReq_FIELDS(F) F(int32_t, num, 0) F(int32_t, type, 0)
FJAGE_MESSAGE(SendMsgReq, "org.arl.fjage.test.SendMsgReq", Performative_REQUEST);
#define new_SendMsgReq(...) FJAGE_NEW_(SendMsgReq, __VA_ARGS__)

#define SendMsgRsp_FIELDS(F) F(int32_t, id, 0) F(int32_t, kind, 0, "type")
FJAGE_MESSAGE(SendMsgRsp, "org.arl.fjage.test.SendMsgRsp", Performative_INFORM);

typedef enum { Priority_NORMAL, Priority_HIGH } Priority;
static const char *const Priority_names[] = {"NORMAL", "HIGH"};

typedef enum { Mode_UNSET, Mode_IDLE, Mode_ACTIVE } Mode;
static const char *const Mode_names[] = {NULL, "org.arl.fjage.test.Mode.IDLE",
                                         "org.arl.fjage.test.Mode.ACTIVE"};

#define StatusNtf_FIELDS(F)                                                                        \
  F(int32_t, count, -1)                                                                            \
  F(int64_t, when, 0)                                                                              \
  F(float, rssi, NAN)                                                                              \
  F(double, level, 1.5)                                                                            \
  F(bool, ok, true)                                                                                \
  F(String, label, NULL)                                                                           \
  F(array(uint8_t), data, NULL)                                                                    \
  F(array(int32_t), counts, NULL)                                                                  \
  F(array(int64_t), times, NULL)                                                                   \
  F(array(float), samples, NULL)                                                                   \
  F(array(double), levels, NULL)                                                                   \
  F(array(String), names, NULL)                                                                    \
  F(enum(Priority), priority, Priority_NORMAL)                                                     \
  F(enum(Mode), mode, Mode_IDLE)                                                                   \
  F(AgentID, link, NULL)                                                                           \
  F(MaybeBool, armed, UnsetBool())                                                                 \
  F(MaybeInt, retries, SomeInt(3))                                                                 \
  F(MaybeLong, timeout, UnsetLong())
FJAGE_MESSAGE(StatusNtf, "org.arl.fjage.test.StatusNtf", Performative_INFORM);
#define new_StatusNtf(...) FJAGE_NEW_(StatusNtf, __VA_ARGS__)

#define SignalNtf_FIELDS(F) F(array(float), signal, NULL) F(array(double), wide, NULL)
FJAGE_MESSAGE(SignalNtf, "org.arl.fjage.test.SignalNtf", Performative_INFORM);
#define new_SignalNtf(...) FJAGE_NEW_(SignalNtf, __VA_ARGS__)

#define DetailedStatusNtf_FIELDS(F) StatusNtf_FIELDS(F) F(int32_t, detail, 0)
FJAGE_CHILD_MESSAGE(DetailedStatusNtf, StatusNtf, "org.arl.fjage.test.DetailedStatusNtf",
                    Performative_INFORM);
#define new_DetailedStatusNtf(...) FJAGE_NEW_(DetailedStatusNtf, __VA_ARGS__)

#define ListsMsg_FIELDS(F)                                                                         \
  F(list(int32_t), hops, NULL)                                                                     \
  F(list(int64_t), times, NULL)                                                                    \
  F(list(float), gain, NULL, "gains")                                                              \
  F(list(double), location, NULL)                                                                  \
  F(String, summary, NULL)
FJAGE_MESSAGE(ListsMsg, "org.arl.fjage.test.ListsMsg", Performative_REQUEST);
#define new_ListsMsg(...) FJAGE_NEW_(ListsMsg, __VA_ARGS__)

static int port(void) {
  const char *text = getenv("FJAGE_TEST_PORT");
  return text == NULL ? 5082 : atoi(text);
}

static bool contains(char **items, size_t count, const char *wanted) {
  for (size_t i = 0; i < count; i++)
    if (strcmp(items[i], wanted) == 0)
      return true;
  return false;
}

static void test_options(void) {
  fjage_Options options;
  fjage_Options_init(&options);
  CHECK(options.size == sizeof(fjage_Options));
  CHECK(options.queueSize == 256);
  CHECK(options.sendQueueSize == 256);
  CHECK(options.reconnect);
  CHECK(options.reconnectDelay == 1000);
  CHECK(options.connectTimeout == 10000);
  CHECK(options.timeout == 1000);
  CHECK(options.directoryTimeout == 6000);
  CHECK(options.credentials == NULL);
  CHECK(!options.failFast);

  fjage_setLogLevel(FJAGE_LOG_OFF);
  int err = 0;
  CHECK(new_Gateway("localhost", 1, NULL, NULL) == NULL);
  CHECK(new_Gateway("localhost", 1, NULL, &err) == NULL && err == FJAGE_ERR_CONNECTION_FAILED);
  CHECK(new_Gateway(NULL, 1, NULL, &err) == NULL && err == FJAGE_ERR_INVALID_ARGUMENT);
  CHECK(new_Gateway("localhost", -1, NULL, &err) == NULL && err == FJAGE_ERR_INVALID_ARGUMENT);
  fjage_Options unusable;
  fjage_Options_init(&unusable);
  unusable.timeout = -5;
  CHECK(new_Gateway("localhost", 1, &unusable, &err) == NULL && err == FJAGE_ERR_INVALID_ARGUMENT);
  fjage_Options_init(&unusable);
  unusable.reconnectDelay = 0;
  CHECK(new_Gateway("localhost", 1, &unusable, &err) == NULL && err == FJAGE_ERR_INVALID_ARGUMENT);
  fjage_Options without_init = {.credentials = "secret", .timeout = 500};
  CHECK(new_Gateway("localhost", port(), &without_init, &err) == NULL &&
        err == FJAGE_ERR_INVALID_ARGUMENT);
  fjage_Options_init(&unusable);
  unusable.credentials = "caf\xe9";
  CHECK(new_Gateway("localhost", port(), &unusable, &err) == NULL &&
        err == FJAGE_ERR_INVALID_ARGUMENT);
  fjage_setLogLevel(FJAGE_LOG_WARN);

  options.timeout = 100;
  err = -99;
  Gateway *gw = new_Gateway("localhost", port(), &options, &err);
  REQUIRE(gw != NULL && err == FJAGE_OK);
  err = -99;
  CHECK(Gateway_receive(gw, DEFAULT_TIMEOUT, &err) == NULL && err == FJAGE_OK);
  fjage_free(gw);
}

static void test_directory(Gateway *gw) {
  const AgentID *me = Gateway_getAgentID(gw);
  REQUIRE(me != NULL);
  CHECK(strncmp(AgentID_getName(me), "gateway-", 8) == 0);
  CHECK(strlen(AgentID_getName(me)) == 40);
  CHECK(!AgentID_isTopic(me));

  size_t count = 0;
  AgentID **agents = Gateway_agents(gw, &count, NULL);
  REQUIRE(agents != NULL);
  bool found_shell = false, found_me = false;
  for (size_t i = 0; i < count; i++) {
    if (strcmp(AgentID_getName(agents[i]), "shell") == 0)
      found_shell = true;
    if (strcmp(AgentID_getName(agents[i]), AgentID_getName(me)) == 0)
      found_me = true;
  }
  CHECK(found_shell);
  CHECK(found_me);
  fjage_free(agents);

  char **services = Gateway_services(gw, &count, NULL);
  REQUIRE(services != NULL);
  CHECK(contains(services, count, TEST_SERVICE));
  CHECK(contains(services, count, Services_SHELL));
  fjage_free(services);

  AgentID *shell = Gateway_agentForService(gw, Services_SHELL, NULL);
  REQUIRE(shell != NULL);
  CHECK(strcmp(AgentID_getName(shell), "shell") == 0);
  CHECK(Gateway_canLocateAgent(gw, shell, NULL));
  fjage_free(shell);

  int err = -99;
  CHECK(Gateway_agentForService(gw, "no.such.Service", &err) == NULL && err == FJAGE_OK);
  fjage_setLogLevel(FJAGE_LOG_OFF);
  CHECK(Gateway_agentForService(gw, NULL, &err) == NULL && err == FJAGE_ERR_INVALID_ARGUMENT);
  CHECK(Gateway_agents(NULL, &count, &err) == NULL && err == FJAGE_ERR_INVALID_ARGUMENT &&
        count == 0);
  fjage_setLogLevel(FJAGE_LOG_WARN);
  AgentID *nobody = Gateway_agent(gw, "nobody");
  CHECK(!Gateway_canLocateAgent(gw, nobody, &err) && err == FJAGE_OK);
  CHECK(Gateway_canLocateAgent(gw, me, &err) && err == FJAGE_OK);
  fjage_free(nobody);

  agents = Gateway_agentsForService(gw, TEST_SERVICE, &count, NULL);
  CHECK(count == 2);
  fjage_free(agents);
  agents = Gateway_agentsForService(gw, "no.such.Service", &count, &err);
  CHECK(agents != NULL && count == 0 && err == FJAGE_OK);
  fjage_free(agents);

  AgentID *topic = Gateway_topic(gw, "news");
  CHECK(AgentID_isTopic(topic));
  AgentID *agent = Gateway_agent(gw, "weather");
  AgentID *ntf = Gateway_topicForAgent(gw, agent, NULL);
  AgentID *named = Gateway_topicForAgent(gw, agent, "data");
  CHECK(strcmp(AgentID_getName(ntf), "weather__ntf") == 0);
  CHECK(strcmp(AgentID_getName(named), "weather__data__ntf") == 0);
  CHECK(AgentID_isTopic(named));
  fjage_free(named);
  fjage_free(ntf);
  fjage_free(agent);
  fjage_free(topic);
}

static void test_shell(Gateway *gw) {
  AgentID *shell = Gateway_agentForService(gw, Services_SHELL, NULL);
  REQUIRE(shell != NULL);

  Message *rsp = Gateway_request(gw, Message, new_ShellExecReq(.recipient = shell, .command = "ps"),
                                 5000, NULL);
  REQUIRE(rsp != NULL);
  CHECK(rsp->perf == Performative_AGREE);
  CHECK(strcmp(Message_getClassName(rsp), "org.arl.fjage.Message") == 0);
  CHECK(strcmp(Performative_name(rsp->perf), "AGREE") == 0);
  CHECK(strcmp(AgentID_getName(rsp->sender), "shell") == 0);
  CHECK(Message_as(GetFileRsp, rsp) == NULL);
  fjage_free(rsp);

  /* text that is not UTF-8 is refused */
  fjage_setLogLevel(FJAGE_LOG_OFF);
  const char *latin1 = "caf\xe9";
  int refused = -99;
  CHECK(!Gateway_send(gw, new_ShellExecReq(.recipient = shell, .command = latin1)));
  CHECK(Gateway_request(gw, Message, new_ShellExecReq(.recipient = shell, .command = latin1), 500,
                        &refused) == NULL &&
        refused == FJAGE_ERR_INVALID_ARGUMENT);
  CHECK(Gateway_topicForAgent(gw, shell, latin1) == NULL);
  Message *generic = new_Message("org.arl.fjage.GenericMessage", Performative_INFORM);
  generic->recipient = shell;
  Message_setString(generic, "note", latin1);
  CHECK(!Gateway_send(gw, generic));
  fjage_free(generic);
  fjage_setLogLevel(FJAGE_LOG_WARN);

  char filename[256];
  snprintf(filename, sizeof(filename), "%s/fjage-c-test-%d.bin", temp_dir(), process_id());
  uint8_t contents[256];
  for (int i = 0; i < 256; i++)
    contents[i] = (uint8_t)i;

  PutFileReq *put =
      new_PutFileReq(.filename = filename, .contents = Bytes(contents, sizeof(contents)));
  CHECK(put->messageID == NULL);
  rsp = AgentID_request(shell, Message, put, 5000, NULL);
  CHECK(put->messageID != NULL && strlen(put->messageID) == 36);
  REQUIRE(rsp != NULL);
  CHECK(rsp->perf == Performative_AGREE);
  CHECK(strcmp(rsp->inReplyTo, put->messageID) == 0);
  fjage_free(rsp);

  GetFileRsp *file = AgentID_request(shell, GetFileRsp, new_GetFileReq(.filename = filename),
                                     DEFAULT_TIMEOUT, NULL);
  REQUIRE(file != NULL);
  CHECK(file->contents.length == sizeof(contents));
  CHECK(memcmp(file->contents.data, contents, sizeof(contents)) == 0);
  CHECK(strcmp(file->filename, filename) == 0);
  CHECK(!file->directory);
  CHECK(file->perf == Performative_INFORM);
  CHECK(strcmp(Message_getClassName(file), "org.arl.fjage.shell.GetFileRsp") == 0);
  size_t n = 0;
  CHECK(Message_getBytes(file, "contents", &n) == file->contents.data && n == sizeof(contents));
  CHECK(Message_getString(file, "filename") == file->filename);
  fjage_free(file);

  file =
      AgentID_request(shell, GetFileRsp,
                      new_GetFileReq(.filename = filename, .offset = 5, .length = 4), 5000, NULL);
  REQUIRE(file != NULL);
  CHECK(file->offset == 5 && file->contents.length == 4 && file->contents.data[0] == 5);
  fjage_free(file);

  /* a typed reply can also be taken as any message and turned into its struct */
  rsp = AgentID_request(shell, Message, new_GetFileReq(.filename = temp_dir()), 5000, NULL);
  REQUIRE(rsp != NULL);
  GetFileRsp *listing = Message_as(GetFileRsp, rsp);
  REQUIRE(listing != NULL);
  CHECK(listing->directory);
  CHECK(listing->contents.length > 0);
  bool directory = false;
  CHECK(Message_getBool(rsp, "directory", &directory) && directory);
  fjage_free(rsp);

  rsp = AgentID_request(shell, Message, new_DeleteFileReq(.filename = filename), 5000, NULL);
  REQUIRE(rsp != NULL);
  CHECK(rsp->perf == Performative_AGREE);
  fjage_free(rsp);

  /* the file is gone, so the reply is not a GetFileRsp */
  fjage_setLogLevel(FJAGE_LOG_ERROR);
  int err = 0;
  CHECK(AgentID_request(shell, GetFileRsp, new_GetFileReq(.filename = filename), 5000, &err) ==
        NULL);
  CHECK(err == FJAGE_ERR_PROTOCOL);
  CHECK(AgentID_request(shell, Message, new_GetFileReq(.filename = filename), -5, &err) == NULL);
  CHECK(err == FJAGE_ERR_INVALID_ARGUMENT);
  fjage_setLogLevel(FJAGE_LOG_WARN);

  fjage_free(shell);
}

/* An agent reports each parameter under a name that ends in a dot and the short name. */
static const char *key_ending(const Map *map, const char *name) {
  for (size_t k = 0; k < Map_size(map); k++) {
    const char *key = Map_key(map, k);
    const char *dot = strrchr(key, '.');
    if (strcmp(dot == NULL ? key : dot + 1, name) == 0)
      return key;
  }
  return NULL;
}

static void test_parameters(Gateway *gw) {
  AgentID *server = Gateway_agent(gw, "S");
  int32_t i = 0;
  int64_t l = 0;
  double d = 0;
  CHECK(AgentID_getInt(server, "y", &i, NULL) && i == 2);
  CHECK(AgentID_getLong(server, "y", &l, NULL) && l == 2);
  CHECK(AgentID_getDouble(server, "y", &d, NULL) && d == 2.0);
  CHECK(AgentID_getIndexedInt(server, "z", 1, &i, NULL) && i == 4);
  CHECK(AgentID_getDouble(server, "b", &d, NULL) && d == 42.0);

  char *s = AgentID_getString(server, "s", NULL);
  REQUIRE(s != NULL);
  CHECK(strcmp(s, "xxx") == 0);
  fjage_free(s);
  s = AgentID_getIndexedString(server, "s", 1, NULL);
  REQUIRE(s != NULL);
  CHECK(strcmp(s, "yyy") == 0);
  fjage_free(s);

  int err = -99;
  Map *all = AgentID_getAll(server, &err);
  REQUIRE(all != NULL && err == FJAGE_OK);
  CHECK(Map_size(all) >= 3);
  Map *indexed = AgentID_getAllIndexed(server, 1, &err);
  CHECK(indexed != NULL && err == FJAGE_OK);
  fjage_free(indexed);
  const char *y = key_ending(all, "y");
  const char *b = key_ending(all, "b");
  const char *text = key_ending(all, "s");
  REQUIRE(y != NULL && b != NULL && text != NULL);
  CHECK(Map_key(all, Map_size(all)) == NULL);
  fjage_FieldType type = FJAGE_LIST;
  CHECK(Map_getType(all, y, &type) && type == FJAGE_DOUBLE);
  CHECK(Map_getType(all, text, &type) && type == FJAGE_STRING);
  CHECK(!Map_getType(all, "nothing", &type));
  CHECK(Map_getInt(all, y, &i) && i == 2);
  CHECK(Map_getDouble(all, b, &d) && d == 42.0);
  CHECK(strcmp(Map_getString(all, text), "xxx") == 0);
  CHECK(!Map_getInt(all, text, &i) && Map_getString(all, y) == NULL);
  CHECK(strchr(y, '.') != NULL);
  CHECK(Map_getInt(all, "y", &i) && i == 2);
  CHECK(strcmp(Map_getString(all, "s"), "xxx") == 0);
  CHECK(Map_getType(all, "b", &type) && type == FJAGE_DOUBLE);
  Map *same = Map_copy(all);
  CHECK(Map_getInt(same, "y", &i) && i == 2);
  Map_setInt(same, "y", 9);
  CHECK(Map_getInt(same, "y", &i) && i == 9 && Map_getInt(same, y, &i) && i == 2);
  fjage_free(same);
  fjage_free(all);
  fjage_setLogLevel(FJAGE_LOG_OFF);
  CHECK(AgentID_getAll(NULL, &err) == NULL && err == FJAGE_ERR_INVALID_ARGUMENT);
  fjage_setLogLevel(FJAGE_LOG_WARN);

  Map *inner = new_Map();
  Map_setInt(inner, "depth", 30);
  Map_setString(inner, "site", "reef");
  Map *outer = new_Map();
  Map_setMap(outer, "where", inner);
  Map_setDoubles(outer, "fix", (double[]){1.5, 2.5}, 2);
  Map_setInt(inner, "depth", 31);
  const Map *held = Map_getMap(outer, "where");
  REQUIRE(held != NULL);
  CHECK(Map_getInt(held, "depth", &i) && i == 30);
  CHECK(strcmp(Map_getString(held, "site"), "reef") == 0);
  CHECK(Map_getType(outer, "where", &type) && type == FJAGE_MAP);
  size_t fixes = 0;
  const double *fix = Map_getDoubles(outer, "fix", &fixes);
  CHECK(fix != NULL && fixes == 2 && fix[1] == 2.5);
  Map *copy = Map_copy(outer);
  Map_setString(outer, "where", NULL);
  CHECK(Map_getMap(outer, "where") == NULL && Map_size(outer) == 1);
  CHECK(Map_getMap(copy, "where") != NULL && Map_size(copy) == 2);
  Map_setInt(copy, "org.example.Params.gain", 3);
  CHECK(!Map_getInt(copy, "gain", &i));
  CHECK(Map_size(NULL) == 0 && Map_getMap(NULL, "x") == NULL && !Map_getInt(NULL, "x", &i));

  /* a key that the map itself handed out can be used to change the map */
  for (size_t k = 0; k < Map_size(copy); k++)
    Map_setInt(copy, Map_key(copy, k), 0);
  CHECK(Map_getInt(copy, "fix", &i) && i == 0);
  Map_setString(copy, "site", "reef");
  Map_setString(copy, "site", Map_getString(copy, "site"));
  CHECK(strcmp(Map_getString(copy, "site"), "reef") == 0);

  Message *carrier = new_Message("org.arl.fjage.GenericMessage", Performative_INFORM);
  Message_setMap(carrier, "where", inner);
  Message_setInt(carrier, "count", 7);
  CHECK(Map_size(Message_fields(carrier)) == 2);
  CHECK(Map_getInt(Message_getMap(carrier, "where"), "depth", &i) && i == 31);
  CHECK(Map_getInt(Message_fields(carrier), "count", &i) && i == 7);
  fjage_free(carrier);
  fjage_free(copy);
  fjage_free(outer);
  fjage_free(inner);

  int32_t actual = 0;
  CHECK(AgentID_setIndexedInt(server, "z", 1, 42, &actual, NULL) && actual == 42);
  CHECK(AgentID_getIndexedInt(server, "z", 1, &i, NULL) && i == 42);
  CHECK(AgentID_setIndexedInt(server, "z", 1, 4, NULL, NULL));
  double actual_d = 0;
  CHECK(AgentID_setDouble(server, "b", -32.876, &actual_d, NULL) && actual_d == -32.876);
  CHECK(AgentID_setDouble(server, "b", 42.0, NULL, NULL));

  AgentID *publisher = Gateway_agent(gw, "pub");
  bool tick = true;
  CHECK(AgentID_setBool(publisher, "tick", false, NULL, NULL));
  CHECK(AgentID_getBool(publisher, "tick", &tick, NULL) && !tick);
  fjage_free(publisher);

  fjage_setLogLevel(FJAGE_LOG_ERROR);
  err = 0;
  i = 77;
  CHECK(!AgentID_getInt(server, "k", &i, &err) && err == FJAGE_ERR_PARAM_UNAVAILABLE && i == 77);
  CHECK(!AgentID_getInt(server, "s", &i, &err) && err == FJAGE_ERR_PROTOCOL);
  CHECK(AgentID_getString(server, "y", &err) == NULL && err == FJAGE_ERR_PROTOCOL);
  CHECK(!AgentID_setInt(server, "k", 1, NULL, &err) && err == FJAGE_ERR_PARAM_UNAVAILABLE);
  size_t count = 7;
  CHECK(AgentID_getInts(server, "s", &count, &err) == NULL && count == 0 &&
        err == FJAGE_ERR_PROTOCOL);
  CHECK(!AgentID_getInt(server, NULL, &i, &err) && err == FJAGE_ERR_INVALID_ARGUMENT);
  CHECK(!AgentID_getInt(NULL, "y", &i, &err) && err == FJAGE_ERR_INVALID_ARGUMENT);
  AgentID *nobody = Gateway_agent(gw, "nobody");
  Gateway_setTimeout(gw, 200);
  CHECK(!AgentID_getInt(nobody, "y", &i, &err) && err == FJAGE_ERR_TIMEOUT);
  Gateway_setTimeout(gw, -5);
  CHECK(!AgentID_getInt(nobody, "y", &i, &err) && err == FJAGE_ERR_TIMEOUT);
  Gateway_setTimeout(gw, -1);
  Gateway_setTimeout(gw, 1000);
  fjage_free(nobody);
  err = -99;
  CHECK(AgentID_getInt(server, "y", &i, &err) && err == FJAGE_OK);
  fjage_setLogLevel(FJAGE_LOG_WARN);

  /* an enum parameter is read as its name, in the form that Java sends for that enum */
  AgentID *modes = Gateway_agent(gw, "mode");
  char *priority = AgentID_getString(modes, "priority", &err);
  CHECK(priority != NULL && strcmp(priority, "NORMAL") == 0);
  fjage_free(priority);
  char *mode = AgentID_getString(modes, "mode", &err);
  CHECK(mode != NULL && strcmp(mode, Mode_names[Mode_IDLE]) == 0);
  fjage_free(mode);
  /* read without a type, it arrives with the name of its Java class */
  Map *reported = AgentID_getAll(modes, &err);
  REQUIRE(reported != NULL);
  CHECK(Map_getType(reported, "priority", &type) && type == FJAGE_MAP);
  CHECK(strcmp(Map_getString(Map_getMap(reported, "priority"), "clazz"),
               "org.arl.fjage.test.Priority") == 0);
  CHECK(strcmp(Map_getString(reported, "priority"), "NORMAL") == 0);
  fjage_free(reported);
  fjage_free(modes);

  fjage_free(server);
}

static bool second_reply(const fjage_MessageHeader *msg, void *context) {
  const SendMsgRsp *rsp = (const SendMsgRsp *)msg;
  int32_t id = 0;
  return rsp->id == *(int *)context && Message_getInt(rsp, "id", &id) && id == rsp->id;
}

static void test_custom_messages(Gateway *gw) {
  AgentID *echo = Gateway_agent(gw, "echo");
  SendMsgReq *req = new_SendMsgReq(.num = 3, .type = 7);
  Message *agree = AgentID_request(echo, Message, req, 5000, NULL);
  REQUIRE(agree != NULL);
  CHECK(agree->perf == Performative_AGREE);
  fjage_free(agree);
  for (int i = 1; i <= 3; i++) {
    SendMsgRsp *rsp = Gateway_receiveByType(gw, SendMsgRsp, 5000, NULL);
    REQUIRE(rsp != NULL);
    CHECK(rsp->id == i && rsp->kind == 7);
    CHECK(strcmp(rsp->inReplyTo, req->messageID) == 0);
    CHECK(strcmp(AgentID_getName(rsp->sender), "echo") == 0);
    CHECK(rsp->sentAt > 0);
    fjage_free(rsp);
  }
  CHECK(Gateway_receive(gw, 200, NULL) == NULL);
  CHECK(Gateway_receive(gw, Gateway_NON_BLOCKING, NULL) == NULL);

  req = new_SendMsgReq(.num = 2);
  CHECK(AgentID_send(echo, req));
  int wanted = 2;
  SendMsgRsp *second = Gateway_receiveIf(gw, SendMsgRsp, second_reply, &wanted, 5000, NULL);
  REQUIRE(second != NULL);
  CHECK(second->id == 2);
  fjage_free(second);
  SendMsgRsp *first = Gateway_receiveReply(gw, SendMsgRsp, req->messageID, 5000, NULL);
  REQUIRE(first != NULL);
  CHECK(first->id == 1);
  fjage_free(first);
  Message *left = Gateway_receiveReply(gw, Message, req->messageID, 5000, NULL);
  REQUIRE(left != NULL);
  CHECK(left->perf == Performative_AGREE);
  fjage_free(left);

  fjage_setLogLevel(FJAGE_LOG_OFF);
  CHECK(!Gateway_send(gw, new_SendMsgReq(.num = 1)));
  int err = 0;
  CHECK(Gateway_receive(gw, -5, &err) == NULL && err == FJAGE_ERR_INVALID_ARGUMENT);
  CHECK(Gateway_receive(gw, Gateway_NON_BLOCKING, &err) == NULL && err == FJAGE_OK);
  fjage_setLogLevel(FJAGE_LOG_WARN);
  fjage_free(echo);
}

static void test_between_gateways(Gateway *gw) {
  Gateway *other = new_Gateway("localhost", port(), NULL, NULL);
  REQUIRE(other != NULL);
  /* the master answers a connection in order, so this answer means it knows the other gateway */
  size_t known = 0;
  char **services = Gateway_services(other, &known, NULL);
  fjage_free(services);
  AgentID *to_other = Gateway_agent(gw, AgentID_getName(Gateway_getAgentID(other)));

  /* a struct with every field type, sent with most fields set */
  const char *names[] = {"a", "bc"};
  CHECK(AgentID_send(to_other, new_StatusNtf(.count = 3, .when = 1234567890123, .rssi = -4.5f,
                                             .level = 2.5, .ok = false, .label = "hello",
                                             .data = Bytes((uint8_t[]){1, 2, 255}, 3),
                                             .counts = Ints((int32_t[]){-1, 2}, 2),
                                             .times = Longs((int64_t[]){1234567890123}, 1),
                                             .samples = Floats((float[]){1.5f, -2.5f}, 2),
                                             .levels = Doubles((double[]){0.1}, 1),
                                             .names = Strings(names, 2), .priority = Priority_HIGH,
                                             .mode = Mode_ACTIVE, .link = Gateway_getAgentID(gw),
                                             .armed = SomeBool(false), .retries = SomeInt(7),
                                             .timeout = SomeLong(1234567890123))));
  StatusNtf *ntf = Gateway_receiveByType(other, StatusNtf, 5000, NULL);
  REQUIRE(ntf != NULL);
  CHECK(ntf->count == 3 && ntf->when == 1234567890123 && ntf->rssi == -4.5f && ntf->level == 2.5 &&
        !ntf->ok);
  CHECK(strcmp(ntf->label, "hello") == 0);
  CHECK(ntf->data.length == 3 && ntf->data.data[2] == 255);
  CHECK(ntf->counts.length == 2 && ntf->counts.data[0] == -1);
  CHECK(ntf->times.length == 1 && ntf->times.data[0] == 1234567890123);
  CHECK(ntf->samples.length == 2 && ntf->samples.data[1] == -2.5f);
  CHECK(ntf->levels.length == 1 && ntf->levels.data[0] == 0.1);
  CHECK(ntf->names.length == 2 && strcmp(ntf->names.data[1], "bc") == 0);
  CHECK(ntf->priority == Priority_HIGH);
  CHECK(strcmp(Message_getString(ntf, "priority"), "HIGH") == 0);
  CHECK(ntf->mode == Mode_ACTIVE);
  CHECK(strcmp(Message_getString(ntf, "mode"), "org.arl.fjage.test.Mode.ACTIVE") == 0);
  CHECK(ntf->armed.isSet && !ntf->armed.value);
  CHECK(ntf->retries.isSet && ntf->retries.value == 7 && Some(ntf->retries, 1) == 7);
  CHECK(ntf->timeout.isSet && ntf->timeout.value == 1234567890123);
  REQUIRE(ntf->link != NULL);
  CHECK(strcmp(AgentID_getName(ntf->link), AgentID_getName(Gateway_getAgentID(gw))) == 0);
  CHECK(AgentID_send(ntf->link, new_StatusNtf(.count = 4)));
  StatusNtf *back = Gateway_receiveByType(gw, StatusNtf, 5000, NULL);
  CHECK(back != NULL && back->count == 4);
  fjage_free(back);
  AgentID *link = Message_getAgentID(ntf, "link");
  CHECK(link != NULL && strcmp(AgentID_getName(link), AgentID_getName(ntf->link)) == 0);
  fjage_free(link);
  CHECK(strcmp(AgentID_getName(ntf->sender), AgentID_getName(Gateway_getAgentID(gw))) == 0);
  size_t n = 0;
  const double *as_doubles = Message_getDoubles(ntf, "samples", &n);
  CHECK(as_doubles != NULL && n == 2 && as_doubles[0] == 1.5);
  CHECK(Message_getDoubles(ntf, "samples", &n) == as_doubles);
  fjage_free(ntf);

  /* a new message starts with its defaults; a field that can be unset arrives unset if not sent */
  StatusNtf *fresh = new_StatusNtf(.count = 9);
  CHECK(fresh->mode == Mode_IDLE && fresh->retries.isSet && fresh->retries.value == 3);
  CHECK(!fresh->armed.isSet && !fresh->timeout.isSet && Some(fresh->timeout, 5) == 5);
  CHECK(
      AgentID_send(to_other, new_StatusNtf(.count = 9, .mode = Mode_UNSET, .retries = UnsetInt())));
  ntf = Gateway_receiveByType(other, StatusNtf, 5000, NULL);
  REQUIRE(ntf != NULL);
  CHECK(ntf->count == 9 && isnan(ntf->rssi) && ntf->level == 1.5 && ntf->ok);
  CHECK(ntf->label == NULL && ntf->data.data == NULL && ntf->data.length == 0 &&
        ntf->names.data == NULL);
  CHECK(ntf->priority == Priority_NORMAL && ntf->link == NULL);
  CHECK(ntf->mode == Mode_UNSET && Message_getString(ntf, "mode") == NULL);
  CHECK(!ntf->armed.isSet && !ntf->armed.value);
  CHECK(!ntf->retries.isSet && ntf->retries.value == 0 && Some(ntf->retries, 1) == 1);
  CHECK(!ntf->timeout.isSet);
  CHECK(Message_getAgentID(ntf, "link") == NULL);
  double level = 0;
  CHECK(!Message_getDouble(ntf, "rssi", &level) || isnan(level));
  fjage_free(ntf);

  /* a complex array counts complex numbers, and holds the two parts of each in turn */
  CHECK(AgentID_send(to_other, new_SignalNtf(.signal = ComplexFloats((float[]){1, 2, 3, 4}, 2),
                                             .wide = Doubles((double[]){5, 6}, 2))));
  SignalNtf *signal = Gateway_receiveByType(other, SignalNtf, 5000, NULL);
  REQUIRE(signal != NULL);
  CHECK(signal->signal.isComplex && signal->signal.length == 2 && signal->signal.data[3] == 4);
  CHECK(!signal->wide.isComplex && signal->wide.length == 2 && signal->wide.data[1] == 6);
  CHECK(Message_isComplex(signal, "signal") && !Message_isComplex(signal, "wide"));
  const float *parts = Message_getFloats(signal, "signal", &n);
  CHECK(parts == signal->signal.data && n == 4);
  fjage_free(signal);
  CHECK(AgentID_send(to_other, new_SignalNtf(.wide = ComplexDoubles((double[]){5, 6}, 1))));
  signal = Gateway_receiveByType(other, SignalNtf, 5000, NULL);
  REQUIRE(signal != NULL);
  CHECK(signal->signal.data == NULL && signal->signal.length == 0 && !signal->signal.isComplex);
  CHECK(signal->wide.isComplex && signal->wide.length == 1 && signal->wide.data[1] == 6);
  fjage_free(signal);

  /* a child class is taken by a caller asking for its parent only once it is registered */
  CHECK(AgentID_send(to_other, new_DetailedStatusNtf(.count = 5, .detail = 8)));
  DetailedStatusNtf *child = Gateway_receiveByType(other, DetailedStatusNtf, 5000, NULL);
  REQUIRE(child != NULL);
  CHECK(child->count == 5 && child->detail == 8);
  fjage_free(child);
  CHECK(AgentID_send(to_other, new_DetailedStatusNtf(.count = 6, .detail = 9)));
  CHECK(Gateway_receiveByType(other, StatusNtf, 500, NULL) == NULL);
  Gateway_registerMessage(DetailedStatusNtf_type());
  ntf = Gateway_receiveByType(other, StatusNtf, 5000, NULL);
  REQUIRE(ntf != NULL);
  CHECK(ntf->count == 6);
  CHECK(strcmp(Message_getClassName(ntf), "org.arl.fjage.test.DetailedStatusNtf") == 0);
  child = Message_as(DetailedStatusNtf, ntf);
  REQUIRE(child != NULL);
  CHECK(child->detail == 9 && child->count == 6);
  int32_t detail = 0;
  CHECK(Message_getInt(ntf, "detail", &detail) && detail == 9);
  /* Message_as() gives the message as it is now */
  ntf->count = 77;
  child = Message_as(DetailedStatusNtf, ntf);
  REQUIRE(child != NULL);
  CHECK(child->count == 77 && child->detail == 9);
  fjage_free(ntf);

  /* a message of a class with no struct */
  Message *msg = new_Message("org.arl.fjage.GenericMessage", Performative_INFORM);
  REQUIRE(msg != NULL);
  msg->recipient = to_other;
  Message_setBool(msg, "flag", true);
  Message_setInt(msg, "count", 7);
  Message_setLong(msg, "when", 1234567890123);
  Message_setDouble(msg, "ratio", 0.25);
  Message_setString(msg, "text", "hello");
  Message_setBytes(msg, "bytes", (uint8_t[]){9, 8}, 2);
  Message_setInts(msg, "ints", (int32_t[]){1, 2, 3}, 3);
  Message_setLongs(msg, "longs", (int64_t[]){5}, 1);
  Message_setFloats(msg, "floats", (float[]){0.5f}, 1);
  Message_setDoubles(msg, "doubles", (double[]){0.25, 0.5}, 2);
  Message_setStrings(msg, "strings", names, 2);
  Message_setFloats(msg, "signal", (float[]){1, 2, 3, 4}, 4);
  Message_setComplex(msg, "signal", true);
  Message_setComplex(msg, "ints", true);
  CHECK(!Message_isComplex(msg, "ints"));
  Message_setFloats(msg, "odd", (float[]){1, 2, 3}, 3);
  Message_setComplex(msg, "odd", true);
  size_t oddParts = 0;
  CHECK(Message_isComplex(msg, "odd") && Message_getFloats(msg, "odd", &oddParts) && oddParts == 2);
  int32_t count = 0;
  CHECK(Message_getInt(msg, "count", &count) && count == 7);
  CHECK(Gateway_send(gw, msg));
  fjage_free(msg);

  msg = Gateway_receive(other, 5000, NULL);
  REQUIRE(msg != NULL);
  CHECK(strcmp(Message_getClassName(msg), "org.arl.fjage.GenericMessage") == 0);
  bool flag = false;
  int64_t when = 0;
  double ratio = 0;
  CHECK(Message_getBool(msg, "flag", &flag) && flag);
  CHECK(Message_getInt(msg, "count", &count) && count == 7);
  CHECK(Message_getLong(msg, "when", &when) && when == 1234567890123);
  CHECK(Message_getDouble(msg, "ratio", &ratio) && ratio == 0.25);
  CHECK(strcmp(Message_getString(msg, "text"), "hello") == 0);
  CHECK(Message_isComplex(msg, "signal") && !Message_isComplex(msg, "floats"));
  CHECK(Message_getFloats(msg, "signal", &n) != NULL && n == 4);
  CHECK(!Message_getBool(msg, "signal__isComplex", &flag));
  const uint8_t *bytes = Message_getBytes(msg, "bytes", &n);
  CHECK(bytes != NULL && n == 2 && bytes[0] == 9);
  const int32_t *ints = Message_getInts(msg, "ints", &n);
  CHECK(ints != NULL && n == 3 && ints[2] == 3);
  const int64_t *longs = Message_getLongs(msg, "longs", &n);
  CHECK(longs != NULL && n == 1 && longs[0] == 5);
  const float *floats = Message_getFloats(msg, "floats", &n);
  CHECK(floats != NULL && n == 1 && floats[0] == 0.5f);
  const double *doubles = Message_getDoubles(msg, "doubles", &n);
  CHECK(doubles != NULL && n == 2 && doubles[1] == 0.5);
  const char *const *strings = Message_getStrings(msg, "strings", &n);
  CHECK(strings != NULL && n == 2 && strcmp(strings[1], "bc") == 0);
  CHECK(!Message_getInt(msg, "text", &count));
  CHECK(!Message_getInt(msg, "missing", &count));
  CHECK(Message_getString(msg, "count") == NULL);
  n = 5;
  CHECK(Message_getInts(msg, "text", &n) == NULL && n == 0);

  /* a received message can be changed and sent on */
  Message_setString(msg, "text", "changed");
  CHECK(strcmp(Message_getString(msg, "text"), "changed") == 0);
  msg->recipient = Gateway_getAgentID(gw);
  msg->messageID = NULL;
  CHECK(Gateway_send(other, msg));
  fjage_free(msg);
  msg = Gateway_receive(gw, 5000, NULL);
  REQUIRE(msg != NULL);
  CHECK(strcmp(Message_getString(msg, "text"), "changed") == 0);
  CHECK(Message_getInts(msg, "ints", &n) != NULL && n == 3);
  fjage_free(msg);

  CHECK(Gateway_receive(other, Gateway_NON_BLOCKING, NULL) == NULL);
  fjage_free(to_other);
  fjage_free(other);
}

static void test_lists(Gateway *gw) {
  AgentID *lists = Gateway_agent(gw, "lists");
  int32_t hops[] = {1, 2, 3};
  int64_t times[] = {5000000000};
  float gain[] = {0.5f, 1.5f};
  double location[] = {1.25, -2.5};
  int err = -99;
  ListsMsg *rsp =
      AgentID_request(lists, ListsMsg,
                      new_ListsMsg(.hops = {hops, 3}, .times = {times, 1}, .gain = {gain, 2, false},
                                   .location = {location, 2, false}),
                      5000, &err);
  REQUIRE(rsp != NULL && err == FJAGE_OK);
  CHECK(strcmp(rsp->summary, "[1, 2, 3] [5000000000] [0.5, 1.5] [1.25, -2.5]") == 0);
  CHECK(rsp->hops.length == 3 && rsp->hops.data[2] == 3);
  CHECK(rsp->times.length == 1 && rsp->times.data[0] == 5000000000);
  CHECK(rsp->gain.length == 2 && rsp->gain.data[1] == 1.5f && !rsp->gain.isComplex);
  CHECK(rsp->location.length == 2 && rsp->location.data[1] == -2.5);
  size_t count = 0;
  const int32_t *by_name = Message_getInts(rsp, "hops", &count);
  CHECK(by_name != NULL && count == 3 && by_name[0] == 1);
  fjage_free(rsp);

  float unknown_gain[] = {(float)NAN, 1.5f};
  double unknown_location[] = {1.25, NAN, -2.5};
  rsp = AgentID_request(
      lists, ListsMsg,
      new_ListsMsg(.gain = {unknown_gain, 2, false}, .location = {unknown_location, 3, false}),
      5000, &err);
  REQUIRE(rsp != NULL);
  CHECK(strcmp(rsp->summary, "null null [null, 1.5] [1.25, null, -2.5]") == 0);
  CHECK(rsp->gain.length == 2 && isnan(rsp->gain.data[0]) && rsp->gain.data[1] == 1.5f);
  CHECK(rsp->location.length == 3 && isnan(rsp->location.data[1]));
  CHECK(rsp->location.data[0] == 1.25 && rsp->location.data[2] == -2.5);
  fjage_free(rsp);

  rsp = AgentID_request(lists, ListsMsg, new_ListsMsg(.hops = {hops, 0}), 5000, &err);
  REQUIRE(rsp != NULL);
  CHECK(strcmp(rsp->summary, "[] null null null") == 0);
  CHECK(rsp->hops.data != NULL && rsp->hops.length == 0 && rsp->times.data == NULL);
  fjage_free(rsp);
  fjage_free(lists);
}

static void test_topics(Gateway *gw) {
  AgentID *publisher = Gateway_agent(gw, "pub");
  AgentID *topic = Gateway_topic(gw, "test-topic");
  CHECK(!Gateway_unsubscribe(gw, topic));
  CHECK(AgentID_setBool(publisher, "tick", true, NULL, NULL));
  CHECK(Gateway_receive(gw, 1200, NULL) == NULL);

  CHECK(Gateway_subscribe(gw, topic));
  Message *ntf = Gateway_receive(gw, 3000, NULL);
  REQUIRE(ntf != NULL);
  CHECK(AgentID_isTopic(ntf->recipient));
  CHECK(strcmp(AgentID_getName(ntf->recipient), "test-topic") == 0);
  double temperature = -1;
  CHECK(Message_getDouble(ntf, "temperature", &temperature) && temperature >= 0 &&
        temperature <= 100);
  fjage_free(ntf);

  CHECK(Gateway_unsubscribe(gw, topic));
  CHECK(!Gateway_unsubscribe(gw, topic));
  sleep_ms(700);
  Gateway_flush(gw);
  CHECK(Gateway_receive(gw, 1200, NULL) == NULL);
  CHECK(AgentID_setBool(publisher, "tick", false, NULL, NULL));
  fjage_free(topic);
  fjage_free(publisher);
}

static int blocked_err = 0;
static Message *blocked_msg = NULL;

static void blocked_receive(void *arg) {
  blocked_msg = Gateway_receive((Gateway *)arg, Gateway_BLOCKING, &blocked_err);
}

static void test_close(void) {
  Gateway *gw = new_Gateway("localhost", port(), NULL, NULL);
  REQUIRE(gw != NULL);
  AgentID *shell = Gateway_agent(gw, "shell");
  AgentID *topic = Gateway_topic(gw, "t");
  Thread waiter = {.task = blocked_receive, .arg = gw};
  REQUIRE(thread_start(&waiter));
  sleep_ms(200);
  fjage_setLogLevel(FJAGE_LOG_ERROR);
  int refused = 0;
  CHECK(!AgentID_setString(shell, "x", NULL, &refused) && refused == FJAGE_ERR_INVALID_ARGUMENT);
  CHECK(Gateway_drain(gw, Gateway_NON_BLOCKING));
  CHECK(Gateway_send(gw, fjage_new(Message, .recipient = topic)));
  CHECK(Gateway_drain(gw, DEFAULT_TIMEOUT));
  CHECK(!Gateway_drain(gw, -7));
  Gateway_close(gw);
  CHECK(!Gateway_drain(gw, 1000));
  CHECK(!Gateway_drain(NULL, 0));
  REQUIRE(thread_join(&waiter));
  CHECK(blocked_msg == NULL && blocked_err == FJAGE_ERR_CLOSED);

  /* a closed gateway is still safe to call until it is released */
  int err = 0;
  size_t count = 3;
  CHECK(Gateway_receive(gw, 100, &err) == NULL && err == FJAGE_ERR_CLOSED);
  CHECK(Gateway_agents(gw, &count, &err) == NULL && err == FJAGE_ERR_CLOSED && count == 0);
  CHECK(Gateway_request(gw, Message, fjage_new(Message, .recipient = shell), 100, &err) == NULL);
  CHECK(err == FJAGE_ERR_CLOSED);
  int32_t i = 0;
  CHECK(!AgentID_getInt(shell, "x", &i, &err) && err == FJAGE_ERR_CLOSED);
  CHECK(!Gateway_send(gw, fjage_new(Message, .recipient = shell)));
  CHECK(!AgentID_send(shell, fjage_new(Message)));
  CHECK(!Gateway_subscribe(gw, topic));
  CHECK(!Gateway_unsubscribe(gw, topic));
  Gateway_flush(gw);
  Gateway_close(gw);
  fjage_free(gw);

  /* an agent ID outlives its gateway */
  CHECK(strcmp(AgentID_getName(shell), "shell") == 0);
  CHECK(!AgentID_send(shell, fjage_new(Message)));
  CHECK(!AgentID_getInt(shell, "x", &i, &err) && err == FJAGE_ERR_CLOSED);
  fjage_free(topic);
  fjage_free(shell);
  fjage_free(NULL);

  /* what the library did not hand out, or has released already, is left alone */
  Message *local = fjage_new(Message);
  fjage_free(local);
  CHECK(local->perf == Performative_NONE);
  int mine = 7;
  fjage_free(&mine);
  CHECK(mine == 7);
  fjage_free(shell);
  fjage_setLogLevel(FJAGE_LOG_WARN);
  Gateway_close(NULL);
}

int main(void) {
  test_options();
  Gateway *gw = new_Gateway("localhost", port(), NULL, NULL);
  REQUIRE(gw != NULL);
  test_directory(gw);
  test_shell(gw);
  test_parameters(gw);
  test_custom_messages(gw);
  test_between_gateways(gw);
  test_lists(gw);
  test_topics(gw);
  fjage_free(gw);
  test_close();
  fjage_free(NULL);
  fjage_free(NULL);
  fjage_free(NULL);
  printf("C tests: %d checks, %d failed\n", checks, failures);
  return failures == 0 ? 0 : 1;
}
