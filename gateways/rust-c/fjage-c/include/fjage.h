/*
 * fjåge gateway for C.
 *
 * Names follow the Groovy and Java API: `new X(...)` is `fjage_new_X(...)`,
 * `obj.method(...)` is `fjage_X_method(obj, ...)` and `X.CONSTANT` is
 * `fjage_X_CONSTANT`. The same names are also defined without the `fjage_`
 * prefix, unless FJAGE_NO_SHORT_NAMES is defined before including this header.
 *
 * Ownership: whatever the library returns as a pointer is released by the
 * caller with fjage_free(), unless the function says the result is borrowed.
 * A message built with fjage_new() lives in the caller's block and is not
 * released.
 *
 * Threads: a gateway and an agent ID may be shared between threads. A message
 * or a map may be handed to another thread but not used from two at once.
 */

#ifndef FJAGE_H
#define FJAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Errors ------------------------------------------------------------ */

/*
 * A function whose last argument is `int *err` stores one of these codes
 * there. Pass NULL if the code is not wanted.
 *
 * Such a function returns NULL or false both when it fails and when it has
 * nothing to return, and the code tells the two apart. For example,
 * request() returns NULL with FJAGE_OK if no reply came in time, and NULL
 * with FJAGE_ERR_CLOSED if the gateway was closed.
 */
#define FJAGE_OK 0
#define FJAGE_ERR_TIMEOUT (-1)           /* no answer to a parameter or directory call in time */
#define FJAGE_ERR_CLOSED (-2)            /* the gateway is closed, or closed during the call */
#define FJAGE_ERR_CONNECTION_FAILED (-3) /* the first connection could not be made */
#define FJAGE_ERR_CONNECTION_LOST (-4)   /* the connection was lost during the call */
#define FJAGE_ERR_PARAM_UNAVAILABLE (-5) /* the agent's answer does not contain the parameter */
#define FJAGE_ERR_PROTOCOL (-6)          /* an answer arrived, but not of the type expected */
#define FJAGE_ERR_INVALID_ARGUMENT (-7)
#define FJAGE_ERR_AUTH_FAILURE (-8) /* the master container denied the call or the credentials */

/* ---- Logging ----------------------------------------------------------- */

/* The library also logs the cause of each failure to standard error. */
typedef enum {
  FJAGE_LOG_OFF = 0,
  FJAGE_LOG_ERROR,
  FJAGE_LOG_WARN,
  FJAGE_LOG_INFO,
  FJAGE_LOG_DEBUG
} fjage_LogLevel;

/* For the whole process. The level is FJAGE_LOG_WARN until set. */
void fjage_setLogLevel(fjage_LogLevel level);

/* ---- Constants --------------------------------------------------------- */

typedef enum {
  fjage_Performative_NONE = 0,
  fjage_Performative_REQUEST,
  fjage_Performative_AGREE,
  fjage_Performative_REFUSE,
  fjage_Performative_FAILURE,
  fjage_Performative_INFORM,
  fjage_Performative_CONFIRM,
  fjage_Performative_DISCONFIRM,
  fjage_Performative_QUERY_IF,
  fjage_Performative_NOT_UNDERSTOOD,
  fjage_Performative_CFP,
  fjage_Performative_PROPOSE,
  fjage_Performative_CANCEL
} fjage_Performative;

const char *fjage_Performative_name(fjage_Performative perf);

#define fjage_Services_SHELL "org.arl.fjage.shell.Services.SHELL"

/* Timeouts are in milliseconds, or one of these three values. */
#define fjage_Gateway_NON_BLOCKING ((int32_t)0)
#define fjage_Gateway_BLOCKING ((int32_t)-1)
#define fjage_DEFAULT_TIMEOUT ((int32_t)-2) /* the gateway's request timeout */

#define FJAGE_NO_INDEX ((int32_t)-1)

/* ---- Handles ----------------------------------------------------------- */

typedef struct fjage_Gateway fjage_Gateway;
typedef struct fjage_AgentID fjage_AgentID;
typedef struct fjage_Map fjage_Map;

/* Text in UTF-8, or NULL for none. Text that is not UTF-8 is refused: the call that is given it
 * fails, and a message that holds it is not sent. */
typedef const char *fjage_String;

/*
 * Releases anything that the library returned: a gateway, an agent ID, a
 * message, text, an array, or a list of strings or of agent IDs together
 * with its items. NULL is accepted. A pointer that the library did not
 * return, or that has already been released, is left alone and logged. A
 * second release is only caught until the library reuses that memory.
 *
 * Releasing a gateway closes it. No thread may be using the gateway, or use
 * it afterwards.
 */
void fjage_free(void *ptr);

/* ---- Gateway ----------------------------------------------------------- */

typedef struct {
  size_t size; /* set by fjage_Options_init(); do not change */
  size_t queueSize;
  size_t sendQueueSize;
  bool reconnect;
  int32_t reconnectDelay;   /* ms, more than 0 */
  int32_t connectTimeout;   /* ms, more than 0 */
  int32_t timeout;          /* ms, or -1 for no limit; for request() and parameter access */
  int32_t directoryTimeout; /* ms, or -1 for no limit */
  const char *credentials;  /* NULL for none */
  bool
      failFast; /* a lost connection at once fails waiting request, parameter and directory calls */
} fjage_Options;

void fjage_Options_init_(fjage_Options *options, size_t size);
#define fjage_Options_init(options) fjage_Options_init_((options), sizeof(fjage_Options))

/* Returns NULL with FJAGE_ERR_CONNECTION_FAILED if the first connection attempt fails. `options`
 * may be NULL. */
fjage_Gateway *fjage_new_Gateway(const char *hostname, int32_t port, const fjage_Options *options,
                                 int *err);

/*
 * Closes the gateway and wakes every blocked call on it. Returns once the
 * messages already handed to a live connection are written, or after the
 * connect timeout. The gateway is not
 * released: calls on it are still safe, and fail with FJAGE_ERR_CLOSED.
 */
void fjage_Gateway_close(fjage_Gateway *gw);

/* Milliseconds, or -1 for no limit. Any other negative value is logged and ignored. */
void fjage_Gateway_setTimeout(fjage_Gateway *gw, int32_t millis);
void fjage_Gateway_setDirectoryTimeout(fjage_Gateway *gw, int32_t millis);

/* Borrowed; valid until the gateway is released. */
const fjage_AgentID *fjage_Gateway_getAgentID(const fjage_Gateway *gw);

fjage_AgentID *fjage_Gateway_agent(fjage_Gateway *gw, const char *name);
fjage_AgentID *fjage_Gateway_topic(fjage_Gateway *gw, const char *name);

/* The notification topic of an agent, or its named topic if `name` is not NULL. */
fjage_AgentID *fjage_Gateway_topicForAgent(fjage_Gateway *gw, const fjage_AgentID *agent,
                                           const char *name);

/* Returns false only if the gateway is closed. */
bool fjage_Gateway_subscribe(fjage_Gateway *gw, const fjage_AgentID *topic);
/* Returns false if there was no such subscription, or if the gateway is closed. */
bool fjage_Gateway_unsubscribe(fjage_Gateway *gw, const fjage_AgentID *topic);

/* Returns NULL with FJAGE_OK if no agent provides the service. */
fjage_AgentID *fjage_Gateway_agentForService(fjage_Gateway *gw, const char *service, int *err);

/* Each returns an array of `*count` items, or NULL on failure. Released with
 * fjage_free(). */
fjage_AgentID **fjage_Gateway_agentsForService(fjage_Gateway *gw, const char *service,
                                               size_t *count, int *err);
fjage_AgentID **fjage_Gateway_agents(fjage_Gateway *gw, size_t *count, int *err);

/* Returns an array of `*count` items, or NULL on failure. Released with fjage_free(). */
char **fjage_Gateway_services(fjage_Gateway *gw, size_t *count, int *err);

/* Whether the agent is in the master container, or in any container or gateway connected to it. */
bool fjage_Gateway_canLocateAgent(fjage_Gateway *gw, const fjage_AgentID *agent, int *err);

void fjage_Gateway_flush(fjage_Gateway *gw);
/* Waits until the messages handed to the gateway so far are written to the connection. Returns
 * false if the time runs out first, or if the gateway closes before they are written.
 * fjage_DEFAULT_TIMEOUT is 5000 ms here. */
bool fjage_Gateway_drain(fjage_Gateway *gw, int32_t timeout);

/* ---- AgentID ----------------------------------------------------------- */

/* A copy that outlives the message or gateway call the agent ID came from. */
fjage_AgentID *fjage_AgentID_copy(const fjage_AgentID *aid);

/* Borrowed; valid while the agent ID is. */
const char *fjage_AgentID_getName(const fjage_AgentID *aid);
bool fjage_AgentID_isTopic(const fjage_AgentID *aid);

/*
 * Parameters. Each getter and setter has two forms. fjage_AgentID_getInt()
 * is for a plain parameter. fjage_AgentID_getIndexedInt() also takes an
 * index, for a parameter that has one, such as the gain of channel 1. The
 * indexed forms are declared here, and the plain forms follow them.
 *
 * A getter returns true and stores the value, or returns the value itself
 * for text and arrays. It returns false, or NULL, with FJAGE_OK if the
 * parameter has no value, with FJAGE_ERR_PARAM_UNAVAILABLE if the agent does
 * not have the parameter, and with FJAGE_ERR_TIMEOUT if the agent does not
 * answer. What `value` points to is left unchanged when a getter returns
 * false.
 *
 * A setter returns true if the agent's answer contains the parameter. The
 * value the agent reports may differ from the one asked for, and a scalar
 * setter stores it in `*actual` if that is not NULL.
 */
bool fjage_AgentID_getIndexedBool(const fjage_AgentID *aid, const char *param, int32_t index,
                                  bool *value, int *err);
bool fjage_AgentID_getIndexedInt(const fjage_AgentID *aid, const char *param, int32_t index,
                                 int32_t *value, int *err);
bool fjage_AgentID_getIndexedLong(const fjage_AgentID *aid, const char *param, int32_t index,
                                  int64_t *value, int *err);
bool fjage_AgentID_getIndexedDouble(const fjage_AgentID *aid, const char *param, int32_t index,
                                    double *value, int *err);

/* Released with fjage_free(). */
char *fjage_AgentID_getIndexedString(const fjage_AgentID *aid, const char *param, int32_t index,
                                     int *err);

/* Each returns an array of `*count` items, released with fjage_free(). */
uint8_t *fjage_AgentID_getIndexedBytes(const fjage_AgentID *aid, const char *param, int32_t index,
                                       size_t *count, int *err);
int32_t *fjage_AgentID_getIndexedInts(const fjage_AgentID *aid, const char *param, int32_t index,
                                      size_t *count, int *err);
int64_t *fjage_AgentID_getIndexedLongs(const fjage_AgentID *aid, const char *param, int32_t index,
                                       size_t *count, int *err);
float *fjage_AgentID_getIndexedFloats(const fjage_AgentID *aid, const char *param, int32_t index,
                                      size_t *count, int *err);
double *fjage_AgentID_getIndexedDoubles(const fjage_AgentID *aid, const char *param, int32_t index,
                                        size_t *count, int *err);

/* Released with fjage_free(). */
char **fjage_AgentID_getIndexedStrings(const fjage_AgentID *aid, const char *param, int32_t index,
                                       size_t *count, int *err);

bool fjage_AgentID_setIndexedBool(const fjage_AgentID *aid, const char *param, int32_t index,
                                  bool value, bool *actual, int *err);
bool fjage_AgentID_setIndexedInt(const fjage_AgentID *aid, const char *param, int32_t index,
                                 int32_t value, int32_t *actual, int *err);
bool fjage_AgentID_setIndexedLong(const fjage_AgentID *aid, const char *param, int32_t index,
                                  int64_t value, int64_t *actual, int *err);
bool fjage_AgentID_setIndexedDouble(const fjage_AgentID *aid, const char *param, int32_t index,
                                    double value, double *actual, int *err);
bool fjage_AgentID_setIndexedString(const fjage_AgentID *aid, const char *param, int32_t index,
                                    const char *value, int *err);
bool fjage_AgentID_setIndexedBytes(const fjage_AgentID *aid, const char *param, int32_t index,
                                   const uint8_t *values, size_t count, int *err);
bool fjage_AgentID_setIndexedInts(const fjage_AgentID *aid, const char *param, int32_t index,
                                  const int32_t *values, size_t count, int *err);
bool fjage_AgentID_setIndexedLongs(const fjage_AgentID *aid, const char *param, int32_t index,
                                   const int64_t *values, size_t count, int *err);
bool fjage_AgentID_setIndexedFloats(const fjage_AgentID *aid, const char *param, int32_t index,
                                    const float *values, size_t count, int *err);
bool fjage_AgentID_setIndexedDoubles(const fjage_AgentID *aid, const char *param, int32_t index,
                                     const double *values, size_t count, int *err);
bool fjage_AgentID_setIndexedStrings(const fjage_AgentID *aid, const char *param, int32_t index,
                                     const fjage_String *values, size_t count, int *err);

/* The plain forms. */
#define fjage_AgentID_getBool(aid, param, value, err)                                              \
  fjage_AgentID_getIndexedBool((aid), (param), FJAGE_NO_INDEX, (value), (err))
#define fjage_AgentID_getInt(aid, param, value, err)                                               \
  fjage_AgentID_getIndexedInt((aid), (param), FJAGE_NO_INDEX, (value), (err))
#define fjage_AgentID_getLong(aid, param, value, err)                                              \
  fjage_AgentID_getIndexedLong((aid), (param), FJAGE_NO_INDEX, (value), (err))
#define fjage_AgentID_getDouble(aid, param, value, err)                                            \
  fjage_AgentID_getIndexedDouble((aid), (param), FJAGE_NO_INDEX, (value), (err))
#define fjage_AgentID_getString(aid, param, err)                                                   \
  fjage_AgentID_getIndexedString((aid), (param), FJAGE_NO_INDEX, (err))
#define fjage_AgentID_getBytes(aid, param, count, err)                                             \
  fjage_AgentID_getIndexedBytes((aid), (param), FJAGE_NO_INDEX, (count), (err))
#define fjage_AgentID_getInts(aid, param, count, err)                                              \
  fjage_AgentID_getIndexedInts((aid), (param), FJAGE_NO_INDEX, (count), (err))
#define fjage_AgentID_getLongs(aid, param, count, err)                                             \
  fjage_AgentID_getIndexedLongs((aid), (param), FJAGE_NO_INDEX, (count), (err))
#define fjage_AgentID_getFloats(aid, param, count, err)                                            \
  fjage_AgentID_getIndexedFloats((aid), (param), FJAGE_NO_INDEX, (count), (err))
#define fjage_AgentID_getDoubles(aid, param, count, err)                                           \
  fjage_AgentID_getIndexedDoubles((aid), (param), FJAGE_NO_INDEX, (count), (err))
#define fjage_AgentID_getStrings(aid, param, count, err)                                           \
  fjage_AgentID_getIndexedStrings((aid), (param), FJAGE_NO_INDEX, (count), (err))
#define fjage_AgentID_setBool(aid, param, value, actual, err)                                      \
  fjage_AgentID_setIndexedBool((aid), (param), FJAGE_NO_INDEX, (value), (actual), (err))
#define fjage_AgentID_setInt(aid, param, value, actual, err)                                       \
  fjage_AgentID_setIndexedInt((aid), (param), FJAGE_NO_INDEX, (value), (actual), (err))
#define fjage_AgentID_setLong(aid, param, value, actual, err)                                      \
  fjage_AgentID_setIndexedLong((aid), (param), FJAGE_NO_INDEX, (value), (actual), (err))
#define fjage_AgentID_setDouble(aid, param, value, actual, err)                                    \
  fjage_AgentID_setIndexedDouble((aid), (param), FJAGE_NO_INDEX, (value), (actual), (err))
#define fjage_AgentID_setString(aid, param, value, err)                                            \
  fjage_AgentID_setIndexedString((aid), (param), FJAGE_NO_INDEX, (value), (err))
#define fjage_AgentID_setBytes(aid, param, values, count, err)                                     \
  fjage_AgentID_setIndexedBytes((aid), (param), FJAGE_NO_INDEX, (values), (count), (err))
#define fjage_AgentID_setInts(aid, param, values, count, err)                                      \
  fjage_AgentID_setIndexedInts((aid), (param), FJAGE_NO_INDEX, (values), (count), (err))
#define fjage_AgentID_setLongs(aid, param, values, count, err)                                     \
  fjage_AgentID_setIndexedLongs((aid), (param), FJAGE_NO_INDEX, (values), (count), (err))
#define fjage_AgentID_setFloats(aid, param, values, count, err)                                    \
  fjage_AgentID_setIndexedFloats((aid), (param), FJAGE_NO_INDEX, (values), (count), (err))
#define fjage_AgentID_setDoubles(aid, param, values, count, err)                                   \
  fjage_AgentID_setIndexedDoubles((aid), (param), FJAGE_NO_INDEX, (values), (count), (err))
#define fjage_AgentID_setStrings(aid, param, values, count, err)                                   \
  fjage_AgentID_setIndexedStrings((aid), (param), FJAGE_NO_INDEX, (values), (count), (err))

/* ---- Message types ----------------------------------------------------- */

typedef enum {
  FJAGE_INT32,
  FJAGE_INT64,
  FJAGE_FLOAT,
  FJAGE_DOUBLE,
  FJAGE_BOOL,
  FJAGE_STRING,
  FJAGE_BYTE_ARRAY,
  FJAGE_INT_ARRAY,
  FJAGE_LONG_ARRAY,
  FJAGE_FLOAT_ARRAY,
  FJAGE_DOUBLE_ARRAY,
  FJAGE_STRING_LIST,
  FJAGE_MAP,
  FJAGE_LIST, /* a list of mixed values, which has no getter */
  /* The rest describe fields of a message struct. fjage_Map_getType() never gives them: by name,
   * an enum value or an agent ID is a FJAGE_STRING, and an optional value has its plain type. */
  FJAGE_ENUM,
  FJAGE_AGENT_ID,
  FJAGE_MAYBE_BOOL,
  FJAGE_MAYBE_INT,
  FJAGE_MAYBE_LONG,
  /* An array of numbers that is always sent as a plain JSON array. By name, it has the type of
   * the matching array. */
  FJAGE_INT_LIST,
  FJAGE_LONG_LIST,
  FJAGE_FLOAT_LIST,
  FJAGE_DOUBLE_LIST
} fjage_FieldType;

/* ---- Maps -------------------------------------------------------------- */

/*
 * A map holds values by name. The fields of a message are a map, and so are
 * all the parameters of an agent. fjage_new_Map(), fjage_Map_copy() and
 * fjage_AgentID_getAll() return a map to release with fjage_free(). A map
 * from fjage_Message_fields() or fjage_Map_getMap() is borrowed.
 */
fjage_Map *fjage_new_Map(void);
fjage_Map *fjage_Map_copy(const fjage_Map *map);

/* All parameters of an agent, or all its indexed parameters at an index. NULL on failure. */
fjage_Map *fjage_AgentID_getAllIndexed(const fjage_AgentID *aid, int32_t index, int *err);
#define fjage_AgentID_getAll(aid, err) fjage_AgentID_getAllIndexed((aid), FJAGE_NO_INDEX, (err))

/* Keys are borrowed, and valid until the map is changed or released. */
size_t fjage_Map_size(const fjage_Map *map);
const char *fjage_Map_key(const fjage_Map *map, size_t index);

/* Stores the type of a value. Returns false if the map has no value of that name. */
bool fjage_Map_getType(const fjage_Map *map, const char *key, fjage_FieldType *type);

/*
 * A getter returns false, or NULL, if the value is absent or of another
 * type. Text, arrays and maps that a getter returns are borrowed, and valid
 * until the map is changed or released. A setter copies what it is given.
 * A map from fjage_Map_getMap() is a copy: changing it does not change the
 * map it came from, until it is put back with fjage_Map_setMap().
 */
bool fjage_Map_getBool(const fjage_Map *map, const char *key, bool *value);
bool fjage_Map_getInt(const fjage_Map *map, const char *key, int32_t *value);
bool fjage_Map_getLong(const fjage_Map *map, const char *key, int64_t *value);
bool fjage_Map_getDouble(const fjage_Map *map, const char *key, double *value);
const char *fjage_Map_getString(const fjage_Map *map, const char *key);
const uint8_t *fjage_Map_getBytes(const fjage_Map *map, const char *key, size_t *count);
const int32_t *fjage_Map_getInts(const fjage_Map *map, const char *key, size_t *count);
const int64_t *fjage_Map_getLongs(const fjage_Map *map, const char *key, size_t *count);
const float *fjage_Map_getFloats(const fjage_Map *map, const char *key, size_t *count);
const double *fjage_Map_getDoubles(const fjage_Map *map, const char *key, size_t *count);
const fjage_String *fjage_Map_getStrings(const fjage_Map *map, const char *key, size_t *count);
const fjage_Map *fjage_Map_getMap(const fjage_Map *map, const char *key);

void fjage_Map_setBool(fjage_Map *map, const char *key, bool value);
void fjage_Map_setInt(fjage_Map *map, const char *key, int32_t value);
void fjage_Map_setLong(fjage_Map *map, const char *key, int64_t value);
void fjage_Map_setDouble(fjage_Map *map, const char *key, double value);
void fjage_Map_setString(fjage_Map *map, const char *key, const char *value);
void fjage_Map_setBytes(fjage_Map *map, const char *key, const uint8_t *values, size_t count);
void fjage_Map_setInts(fjage_Map *map, const char *key, const int32_t *values, size_t count);
void fjage_Map_setLongs(fjage_Map *map, const char *key, const int64_t *values, size_t count);
void fjage_Map_setFloats(fjage_Map *map, const char *key, const float *values, size_t count);
void fjage_Map_setDoubles(fjage_Map *map, const char *key, const double *values, size_t count);
void fjage_Map_setStrings(fjage_Map *map, const char *key, const fjage_String *values,
                          size_t count);
void fjage_Map_setMap(fjage_Map *map, const char *key, const fjage_Map *value);

/*
 * An agent ID held under a name, to release with fjage_free(). One from the
 * fields of a received message can be used to reach that agent.
 */
fjage_AgentID *fjage_Map_getAgentID(const fjage_Map *map, const char *key);
void fjage_Map_setAgentID(fjage_Map *map, const char *key, const fjage_AgentID *value);

/*
 * An array of float or double may hold complex numbers. fjage_Map_getFloats()
 * and fjage_Map_getDoubles() then give the real and imaginary part of each
 * number in turn. fjage_Map_setComplex() marks an array of float or double
 * that was set that way as complex, or as real again. Only an array that is a
 * field of a message is sent as complex: one inside a map is sent as its parts.
 */
bool fjage_Map_isComplex(const fjage_Map *map, const char *key);
void fjage_Map_setComplex(fjage_Map *map, const char *key, bool complex);

typedef struct {
  const char *name;
  fjage_FieldType type;
  size_t offset;
  const char *const *names; /* enums only: the name of each value, from 0 up */
  size_t nameCount;
  size_t size; /* enums only */
} fjage_Field;

#define FJAGE_TYPE_VERSION 1

typedef struct fjage_MessageType {
  uint32_t version;
  const char *clazz;
  const struct fjage_MessageType *(*parent)(void);
  fjage_Performative perf;
  size_t size;
  const fjage_Field *fields;
  size_t fieldCount;
  const void *defaults; /* a struct of this type holding the default of each field, or NULL */
} fjage_MessageType;

/* The private first member of every message struct. */
typedef struct {
  const fjage_MessageType *type;
  void *owner;
  char id[40];
} fjage_MessageHeader;

/* The start of every message struct. */
typedef struct {
  fjage_MessageHeader _hdr;
  const char *messageID;
  fjage_Performative perf;
  const fjage_AgentID *recipient;
  const fjage_AgentID *sender;
  const char *inReplyTo;
  int64_t sentAt;
} fjage_MessageCommon;

/*
 * Makes a child message class known to the library, so that a caller who
 * asks for its parent class also receives it. A class with no parent does
 * not need to be registered.
 */
void fjage_registerMessage(const fjage_MessageType *type);

void *fjage_new_Message_(const char *clazz, fjage_Performative perf);

/* A filter runs while the gateway holds back incoming messages and other calls. It must be quick,
 * must not call the gateway, and must not wait for another thread that uses the gateway. */
typedef bool (*fjage_MessageFilter)(const fjage_MessageHeader *msg, void *context);

bool fjage_Gateway_send_(fjage_Gateway *gw, fjage_MessageHeader *msg);
bool fjage_AgentID_send_(const fjage_AgentID *aid, fjage_MessageHeader *msg);
void *fjage_Gateway_request_(fjage_Gateway *gw, const fjage_MessageType *type,
                             fjage_MessageHeader *msg, int32_t timeout, int *err);
void *fjage_AgentID_request_(const fjage_AgentID *aid, const fjage_MessageType *type,
                             fjage_MessageHeader *msg, int32_t timeout, int *err);
void *fjage_Gateway_receive_(fjage_Gateway *gw, const fjage_MessageType *type, int32_t timeout,
                             int *err);
void *fjage_Gateway_receiveReply_(fjage_Gateway *gw, const fjage_MessageType *type,
                                  const char *messageID, int32_t timeout, int *err);
void *fjage_Gateway_receiveIf_(fjage_Gateway *gw, const fjage_MessageType *type,
                               fjage_MessageFilter filter, void *context, int32_t timeout,
                               int *err);
void *fjage_AgentID_parameter_(const fjage_AgentID *aid, const char *param, int32_t index,
                               const fjage_MessageHeader *holder, int *err);
void *fjage_Message_as_(const fjage_MessageHeader *msg, const fjage_MessageType *type);
bool fjage_Message_isA_(const fjage_MessageHeader *msg, const fjage_MessageType *type);
void fjage_newMessageID_(char *id);
void fjage_Map_setIntList_(fjage_Map *map, const char *key, const int32_t *values, size_t count);
void fjage_Map_setLongList_(fjage_Map *map, const char *key, const int64_t *values, size_t count);
void fjage_Map_setFloatList_(fjage_Map *map, const char *key, const float *values, size_t count);
void fjage_Map_setDoubleList_(fjage_Map *map, const char *key, const double *values, size_t count);
const char *fjage_Message_getClassName_(const fjage_MessageHeader *msg);
void *fjage_Message_copy_(const fjage_MessageHeader *msg);
void fjage_warn_(const char *text);
fjage_Map *fjage_Message_fields_(const fjage_MessageHeader *msg);

#ifdef __cplusplus
}
#endif

/* ---- Messages ---------------------------------------------------------- */

#ifndef __cplusplus

/*
 * FJAGE_MESSAGE(T, clazz, perf) defines the struct T for the message class
 * `clazz`, from the field list named T_FIELDS:
 *
 *   #define MyNtf_FIELDS(F)          \
 *     F(int32_t,     count,   0)     \
 *     F(String,      label,   NULL)  \
 *     F(array(float), samples, NULL) \
 *     F(bool,        auto_,   false, "auto")
 *   FJAGE_MESSAGE(MyNtf, "com.example.MyNtf", fjage_Performative_INFORM);
 *
 * Each line gives a field's type, name and default. The types are int32_t,
 * int64_t, float, double, bool, String, AgentID, enum(E), MaybeBool, MaybeInt,
 * MaybeLong and array(T), where T is uint8_t, int32_t, int64_t, float, double
 * or String. String and AgentID
 * are written only in a field list, and make fields of type const char * and
 * const fjage_AgentID *. array(T) makes a field of type ByteArray, IntArray,
 * LongArray, FloatArray, DoubleArray or StringArray, whose default is always
 * an unset array, written NULL.
 *
 * An array of numbers is sent in a packed form, which Java reads only into
 * a primitive array such as int[]. A field that is a List<Integer> or a
 * Double[] in Java must be given as list(T) and not array(T), where T is
 * int32_t, int64_t, float or double. list(T) makes the same field as
 * array(T), but is always sent as a plain JSON array. It cannot be complex.
 *
 * An enum travels as the name of its value. enum(E) needs the names in an
 * array called E_names, in the order of the values, which count from 0:
 *
 *   typedef enum { Priority_NORMAL, Priority_HIGH } Priority;
 *   static const char *const Priority_names[] = { "NORMAL", "HIGH" };
 *
 * The names are those that Java sends for that enum, which include the class
 * name for some enums. A value whose name is NULL means that the field is
 * unset.
 *
 * MaybeBool, MaybeInt and MaybeLong hold a Java Boolean, Integer or Long,
 * which may be unset. The default of such a field is written SomeInt(3) or
 * UnsetInt(), and likewise for the other two, with a constant.
 *
 * An agent ID in a received message can be used to reach that agent. Like the
 * text and arrays of the message, it is valid until the message is released.
 *
 * A field is sent under its own name. A fourth item on the line gives another
 * name to send it under, for a name that C does not allow.
 *
 * A field is unset if it is a String, AgentID or array that is NULL, a float
 * or double that is NaN, an enum value whose name is NULL, or a Maybe value
 * that is not set. An unset field is not sent. A field missing from a
 * received message is unset; one of a type that cannot be unset has its
 * default.
 *
 * Every message also has the fields messageID, perf, recipient, sender,
 * inReplyTo and sentAt.
 *
 * FJAGE_CHILD_MESSAGE(T, Parent, clazz, perf) does the same for a child
 * class. Its field list starts with Parent_FIELDS(F).
 */

/*
 * An array field. `data` is NULL for an array that is unset, which is not
 * sent. Bytes(), Ints(), Longs(), Floats(), Doubles() and Strings() make one
 * from a pointer and a count.
 *
 * An array of float or double may hold complex numbers. `data` then has the
 * real and imaginary part of each number in turn, and `length` counts the
 * complex numbers, so `data` has twice as many entries. The pointer can be
 * cast to a pointer to float complex or double complex. ComplexFloats() and
 * ComplexDoubles() make one from a pointer to complex numbers and a count.
 */
typedef struct {
  const uint8_t *data;
  size_t length;
} fjage_ByteArray;

typedef struct {
  const int32_t *data;
  size_t length;
} fjage_IntArray;

typedef struct {
  const int64_t *data;
  size_t length;
} fjage_LongArray;

typedef struct {
  const fjage_String *data;
  size_t length;
} fjage_StringArray;

typedef struct {
  const float *data;
  size_t length;
  bool isComplex;
} fjage_FloatArray;

typedef struct {
  const double *data;
  size_t length;
  bool isComplex;
} fjage_DoubleArray;

static inline fjage_ByteArray fjage_Bytes(const uint8_t *data, size_t length) {
  fjage_ByteArray array = {data, length};
  return array;
}

static inline fjage_IntArray fjage_Ints(const int32_t *data, size_t length) {
  fjage_IntArray array = {data, length};
  return array;
}

static inline fjage_LongArray fjage_Longs(const int64_t *data, size_t length) {
  fjage_LongArray array = {data, length};
  return array;
}

static inline fjage_StringArray fjage_Strings(const fjage_String *data, size_t length) {
  fjage_StringArray array = {data, length};
  return array;
}

static inline fjage_FloatArray fjage_Floats(const float *data, size_t length) {
  fjage_FloatArray array = {data, length, false};
  return array;
}

static inline fjage_DoubleArray fjage_Doubles(const double *data, size_t length) {
  fjage_DoubleArray array = {data, length, false};
  return array;
}

static inline fjage_FloatArray fjage_ComplexFloats(const void *data, size_t length) {
  fjage_FloatArray array = {(const float *)data, length, true};
  return array;
}

static inline fjage_DoubleArray fjage_ComplexDoubles(const void *data, size_t length) {
  fjage_DoubleArray array = {(const double *)data, length, true};
  return array;
}

/*
 * A value that may be unset, for a Java Boolean, Integer or Long field. An
 * unset value is not sent, and its `value` is false or 0.
 */
typedef struct {
  bool isSet;
  bool value;
} fjage_MaybeBool;

typedef struct {
  bool isSet;
  int32_t value;
} fjage_MaybeInt;

typedef struct {
  bool isSet;
  int64_t value;
} fjage_MaybeLong;

static inline fjage_MaybeBool fjage_SomeBool(bool value) {
  fjage_MaybeBool maybe = {true, value};
  return maybe;
}

static inline fjage_MaybeInt fjage_SomeInt(int32_t value) {
  fjage_MaybeInt maybe = {true, value};
  return maybe;
}

static inline fjage_MaybeLong fjage_SomeLong(int64_t value) {
  fjage_MaybeLong maybe = {true, value};
  return maybe;
}

static inline fjage_MaybeBool fjage_UnsetBool(void) {
  fjage_MaybeBool maybe = {false, false};
  return maybe;
}

static inline fjage_MaybeInt fjage_UnsetInt(void) {
  fjage_MaybeInt maybe = {false, 0};
  return maybe;
}

static inline fjage_MaybeLong fjage_UnsetLong(void) {
  fjage_MaybeLong maybe = {false, 0};
  return maybe;
}

/* The value of a MaybeBool, MaybeInt or MaybeLong, or `fallback` if it is unset. */
#define fjage_Some(maybe, fallback) ((maybe).isSet ? (maybe).value : (fallback))

/* clang-format off */
#define FJAGE_DECL_int32_t(n) int32_t n;
#define FJAGE_DECL_int64_t(n) int64_t n;
#define FJAGE_DECL_float(n) float n;
#define FJAGE_DECL_double(n) double n;
#define FJAGE_DECL_bool(n) bool n;
#define FJAGE_DECL_String(n) fjage_String n;
#define FJAGE_DECL_AgentID(n) const fjage_AgentID *n;
#define FJAGE_DECL_MaybeBool(n) fjage_MaybeBool n;
#define FJAGE_DECL_MaybeInt(n) fjage_MaybeInt n;
#define FJAGE_DECL_MaybeLong(n) fjage_MaybeLong n;
#define FJAGE_DECL_enum(t) t FJAGE_DECL_ENUM_NAME_
#define FJAGE_DECL_ENUM_NAME_(n) n;
#define FJAGE_DECL_ARRAY_uint8_t(n) fjage_ByteArray n;
#define FJAGE_DECL_ARRAY_int32_t(n) fjage_IntArray n;
#define FJAGE_DECL_ARRAY_int64_t(n) fjage_LongArray n;
#define FJAGE_DECL_ARRAY_float(n) fjage_FloatArray n;
#define FJAGE_DECL_ARRAY_double(n) fjage_DoubleArray n;
#define FJAGE_DECL_array(t) FJAGE_DECL_ARRAY_##t
#define FJAGE_DECL_ARRAY_String(n) fjage_StringArray n;
#define FJAGE_DECL_LIST_int32_t(n) fjage_IntArray n;
#define FJAGE_DECL_LIST_int64_t(n) fjage_LongArray n;
#define FJAGE_DECL_LIST_float(n) fjage_FloatArray n;
#define FJAGE_DECL_LIST_double(n) fjage_DoubleArray n;
#define FJAGE_DECL_list(t) FJAGE_DECL_LIST_##t

#define FJAGE_ROW_SCALAR_(n, sent, t) { sent, t, offsetof(fjage_T_, n), NULL, 0, 0 },
#define FJAGE_ROW_int32_t(n, sent) FJAGE_ROW_SCALAR_(n, sent, FJAGE_INT32)
#define FJAGE_ROW_int64_t(n, sent) FJAGE_ROW_SCALAR_(n, sent, FJAGE_INT64)
#define FJAGE_ROW_float(n, sent) FJAGE_ROW_SCALAR_(n, sent, FJAGE_FLOAT)
#define FJAGE_ROW_double(n, sent) FJAGE_ROW_SCALAR_(n, sent, FJAGE_DOUBLE)
#define FJAGE_ROW_bool(n, sent) FJAGE_ROW_SCALAR_(n, sent, FJAGE_BOOL)
#define FJAGE_ROW_String(n, sent) FJAGE_ROW_SCALAR_(n, sent, FJAGE_STRING)
#define FJAGE_ROW_AgentID(n, sent) FJAGE_ROW_SCALAR_(n, sent, FJAGE_AGENT_ID)
#define FJAGE_ROW_MaybeBool(n, sent) FJAGE_ROW_SCALAR_(n, sent, FJAGE_MAYBE_BOOL)
#define FJAGE_ROW_MaybeInt(n, sent) FJAGE_ROW_SCALAR_(n, sent, FJAGE_MAYBE_INT)
#define FJAGE_ROW_MaybeLong(n, sent) FJAGE_ROW_SCALAR_(n, sent, FJAGE_MAYBE_LONG)
#define FJAGE_ROW_enum(t)                                                      \
  { .names = t##_names, .nameCount = sizeof(t##_names) / sizeof(t##_names[0]), \
    .size = sizeof(t), FJAGE_ROW_ENUM_REST_
#define FJAGE_ROW_ENUM_REST_(n, sent) \
  .name = sent, .type = FJAGE_ENUM, .offset = offsetof(fjage_T_, n) },
#define FJAGE_ROW_ARRAY_uint8_t(n, sent) FJAGE_ROW_SCALAR_(n, sent, FJAGE_BYTE_ARRAY)
#define FJAGE_ROW_ARRAY_int32_t(n, sent) FJAGE_ROW_SCALAR_(n, sent, FJAGE_INT_ARRAY)
#define FJAGE_ROW_ARRAY_int64_t(n, sent) FJAGE_ROW_SCALAR_(n, sent, FJAGE_LONG_ARRAY)
#define FJAGE_ROW_ARRAY_float(n, sent) FJAGE_ROW_SCALAR_(n, sent, FJAGE_FLOAT_ARRAY)
#define FJAGE_ROW_ARRAY_double(n, sent) FJAGE_ROW_SCALAR_(n, sent, FJAGE_DOUBLE_ARRAY)
#define FJAGE_ROW_array(t) FJAGE_ROW_ARRAY_##t
#define FJAGE_ROW_ARRAY_String(n, sent) FJAGE_ROW_SCALAR_(n, sent, FJAGE_STRING_LIST)
#define FJAGE_ROW_LIST_int32_t(n, sent) FJAGE_ROW_SCALAR_(n, sent, FJAGE_INT_LIST)
#define FJAGE_ROW_LIST_int64_t(n, sent) FJAGE_ROW_SCALAR_(n, sent, FJAGE_LONG_LIST)
#define FJAGE_ROW_LIST_float(n, sent) FJAGE_ROW_SCALAR_(n, sent, FJAGE_FLOAT_LIST)
#define FJAGE_ROW_LIST_double(n, sent) FJAGE_ROW_SCALAR_(n, sent, FJAGE_DOUBLE_LIST)
#define FJAGE_ROW_list(t) FJAGE_ROW_LIST_##t

#define FJAGE_HEAD_(first, ...) first
#define FJAGE_NEXT_(first, next, ...) next

/* Each takes a field's type, name and default, and optionally the name it is sent under. */
#define FJAGE_FIELD_DECL_(type, name, ...) FJAGE_DECL_##type(name)
#define FJAGE_FIELD_ROW_(type, name, ...) \
  FJAGE_ROW_##type(name, FJAGE_NEXT_(__VA_ARGS__, #name, unused))
#define FJAGE_FIELD_INIT_(type, name, ...) FJAGE_INIT_##type(name, __VA_ARGS__)

#define FJAGE_INIT_PLAIN_(n, ...) .n = FJAGE_HEAD_(__VA_ARGS__, unused),
#define FJAGE_INIT_int32_t FJAGE_INIT_PLAIN_
#define FJAGE_INIT_int64_t FJAGE_INIT_PLAIN_
#define FJAGE_INIT_float FJAGE_INIT_PLAIN_
#define FJAGE_INIT_double FJAGE_INIT_PLAIN_
#define FJAGE_INIT_bool FJAGE_INIT_PLAIN_
#define FJAGE_INIT_String FJAGE_INIT_PLAIN_
#define FJAGE_INIT_AgentID FJAGE_INIT_PLAIN_
#define FJAGE_INIT_enum(t) FJAGE_INIT_PLAIN_
#define FJAGE_INIT_array(t) FJAGE_INIT_ARRAY_##t
#define FJAGE_INIT_list(t) FJAGE_INIT_ARRAY_##t
#define FJAGE_INIT_ARRAY_uint8_t(n, ...) .n = { NULL, 0 },
#define FJAGE_INIT_ARRAY_int32_t(n, ...) .n = { NULL, 0 },
#define FJAGE_INIT_ARRAY_int64_t(n, ...) .n = { NULL, 0 },
#define FJAGE_INIT_ARRAY_String(n, ...) .n = { NULL, 0 },
#define FJAGE_INIT_ARRAY_float(n, ...) .n = { NULL, 0, false },
#define FJAGE_INIT_ARRAY_double(n, ...) .n = { NULL, 0, false },

/* The default of a Maybe field is one of the words below, which stands for a fixed value here. */
#define FJAGE_INIT_MAYBE_(n, ...) .n = FJAGE_MAYBE_HEAD_(__VA_ARGS__, unused),
#define FJAGE_MAYBE_HEAD_(first, ...) FJAGE_FIXED_##first
#define FJAGE_INIT_MaybeBool FJAGE_INIT_MAYBE_
#define FJAGE_INIT_MaybeInt FJAGE_INIT_MAYBE_
#define FJAGE_INIT_MaybeLong FJAGE_INIT_MAYBE_
#define FJAGE_FIXED_SomeBool(v) { true, (v) }
#define FJAGE_FIXED_SomeInt(v) { true, (v) }
#define FJAGE_FIXED_SomeLong(v) { true, (v) }
#define FJAGE_FIXED_UnsetBool() { false, false }
#define FJAGE_FIXED_UnsetInt() { false, 0 }
#define FJAGE_FIXED_UnsetLong() { false, 0 }
#define FJAGE_FIXED_fjage_SomeBool FJAGE_FIXED_SomeBool
#define FJAGE_FIXED_fjage_SomeInt FJAGE_FIXED_SomeInt
#define FJAGE_FIXED_fjage_SomeLong FJAGE_FIXED_SomeLong
#define FJAGE_FIXED_fjage_UnsetBool FJAGE_FIXED_UnsetBool
#define FJAGE_FIXED_fjage_UnsetInt FJAGE_FIXED_UnsetInt
#define FJAGE_FIXED_fjage_UnsetLong FJAGE_FIXED_UnsetLong

#define FJAGE_MESSAGE_(T, CLAZZ, PERF, PARENT, FIELDS)                         \
  typedef struct T {                                                           \
    fjage_MessageHeader _hdr;                                                  \
    const char *messageID;                                                     \
    fjage_Performative perf;                                                   \
    const fjage_AgentID *recipient;                                            \
    const fjage_AgentID *sender;                                               \
    const char *inReplyTo;                                                     \
    int64_t sentAt;                                                            \
    FIELDS(FJAGE_FIELD_DECL_)                                                  \
  } T;                                                                         \
  enum { T##_PERF = PERF };                                                    \
  static inline const fjage_MessageType *T##_type(void) {                      \
    typedef T fjage_T_;                                                        \
    static const fjage_Field fields[] = {                                      \
      FIELDS(FJAGE_FIELD_ROW_)                                                 \
      { NULL, FJAGE_INT32, 0, NULL, 0, 0 }                                               \
    };                                                                         \
    static const fjage_T_ defaults = { .perf = PERF, FIELDS(FJAGE_FIELD_INIT_) }; \
    static const fjage_MessageType type = {                                    \
      FJAGE_TYPE_VERSION, CLAZZ, PARENT, PERF, sizeof(fjage_T_), fields,       \
      sizeof(fields) / sizeof(fields[0]) - 1, &defaults                        \
    };                                                                         \
    return &type;                                                              \
  }                                                                            \
  struct T

#define FJAGE_MESSAGE(T, CLAZZ, PERF) FJAGE_MESSAGE_(T, CLAZZ, PERF, NULL, T##_FIELDS)
#define FJAGE_CHILD_MESSAGE(T, P, CLAZZ, PERF) FJAGE_MESSAGE_(T, CLAZZ, PERF, P##_type, T##_FIELDS)

#define FJAGE_NEW_INIT_(T, ...)                                                \
  { ._hdr = { T##_type(), NULL, "" }, .perf = (fjage_Performative)T##_PERF,    \
    T##_FIELDS(FJAGE_FIELD_INIT_) __VA_ARGS__ }

/*
 * fjage_new(T, .field = value, ...) builds a message of type T with its
 * defaults and the given fields. The result is a T * that is valid until the
 * end of the enclosing block. For a Groovy-like new_T(...), add:
 *
 *   #define new_T(...) FJAGE_NEW_(T, __VA_ARGS__)
 *
 * A field that is given is initialized twice, first to its default, and
 * compilers warn about that. Clang lets the warning be turned off for the
 * message alone, except inside the arguments of another macro. GCC does not,
 * so a program built with -Wextra also needs -Wno-override-init.
 */
#if defined(__clang__)
#define FJAGE_QUIET_BEGIN_ \
  _Pragma("clang diagnostic push") _Pragma("clang diagnostic ignored \"-Winitializer-overrides\"")
#define FJAGE_QUIET_END_ _Pragma("clang diagnostic pop")
#else
#define FJAGE_QUIET_BEGIN_
#define FJAGE_QUIET_END_
#endif
#define FJAGE_NEW_(T, ...) \
  (FJAGE_QUIET_BEGIN_ &(T)FJAGE_NEW_INIT_(T, __VA_ARGS__) FJAGE_QUIET_END_)
#define fjage_new(...) FJAGE_NEW_(__VA_ARGS__, )
/* clang-format on */

/*
 * A message of any class. Its fields are read by name, or it is turned into
 * a struct of its own class with fjage_Message_as().
 */
#define fjage_Message_FIELDS(F)
FJAGE_MESSAGE(fjage_Message, "org.arl.fjage.Message", fjage_Performative_NONE);

/* A message of a class with no struct, such as org.arl.fjage.GenericMessage. Released with
 * fjage_free(). */
#define fjage_new_Message(clazz, perf) ((fjage_Message *)fjage_new_Message_((clazz), (perf)))

/* Borrowed; the fully qualified class name of any message. */
#define fjage_Message_getClassName(msg) fjage_Message_getClassName_(&(msg)->_hdr)

/*
 * The fields of a message as a map, for a message of a class with no struct
 * and for fields that a struct does not list. The map is borrowed, and valid
 * until the message is released. Only a message that came from the library
 * has one: for a message built with fjage_new() the result is NULL.
 */
#define fjage_Message_fields(msg) fjage_Message_fields_(&(msg)->_hdr)

/* Short forms of the map getters and setters, for one field of a message. */
#define fjage_Message_getBool(msg, ...) fjage_Map_getBool(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_getInt(msg, ...) fjage_Map_getInt(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_getLong(msg, ...) fjage_Map_getLong(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_getDouble(msg, ...)                                                          \
  fjage_Map_getDouble(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_getString(msg, ...)                                                          \
  fjage_Map_getString(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_getBytes(msg, ...) fjage_Map_getBytes(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_getInts(msg, ...) fjage_Map_getInts(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_getLongs(msg, ...) fjage_Map_getLongs(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_getFloats(msg, ...)                                                          \
  fjage_Map_getFloats(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_getDoubles(msg, ...)                                                         \
  fjage_Map_getDoubles(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_getStrings(msg, ...)                                                         \
  fjage_Map_getStrings(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_getMap(msg, ...) fjage_Map_getMap(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_isComplex(msg, ...)                                                          \
  fjage_Map_isComplex(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_setComplex(msg, ...)                                                         \
  fjage_Map_setComplex(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_getAgentID(msg, ...)                                                         \
  fjage_Map_getAgentID(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_setBool(msg, ...) fjage_Map_setBool(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_setInt(msg, ...) fjage_Map_setInt(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_setLong(msg, ...) fjage_Map_setLong(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_setDouble(msg, ...)                                                          \
  fjage_Map_setDouble(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_setString(msg, ...)                                                          \
  fjage_Map_setString(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_setBytes(msg, ...) fjage_Map_setBytes(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_setInts(msg, ...) fjage_Map_setInts(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_setLongs(msg, ...) fjage_Map_setLongs(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_setFloats(msg, ...)                                                          \
  fjage_Map_setFloats(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_setDoubles(msg, ...)                                                         \
  fjage_Map_setDoubles(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_setStrings(msg, ...)                                                         \
  fjage_Map_setStrings(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_setMap(msg, ...) fjage_Map_setMap(fjage_Message_fields(msg), __VA_ARGS__)
#define fjage_Message_setAgentID(msg, ...)                                                         \
  fjage_Map_setAgentID(fjage_Message_fields(msg), __VA_ARGS__)

/*
 * The same message as a T *, or NULL if its class is neither T nor a child
 * of T. The result is a copy of the message as it is at the call, and is
 * released together with the message it came from.
 */
#define fjage_Message_as(T, msg) ((T *)fjage_Message_as_(&(msg)->_hdr, T##_type()))

/*
 * send() gives the message an ID if it has none. It returns false if the
 * gateway is closed or the message has no recipient.
 */
#define fjage_Gateway_send(gw, msg)                                                                \
  (FJAGE_QUIET_BEGIN_ fjage_Gateway_send_((gw), &(msg)->_hdr) FJAGE_QUIET_END_)
#define fjage_AgentID_send(aid, msg)                                                               \
  (FJAGE_QUIET_BEGIN_ fjage_AgentID_send_((aid), &(msg)->_hdr) FJAGE_QUIET_END_)

/*
 * Each returns a T * to release with fjage_free(). T is the message
 * type wanted; fjage_Message accepts any class. Each returns NULL with
 * FJAGE_OK if no message arrives in time. A reply to request() that is not
 * a T gives NULL with FJAGE_ERR_PROTOCOL.
 */
#define fjage_Gateway_request(gw, T, msg, timeout, err)                                            \
  (FJAGE_QUIET_BEGIN_(T *)                                                                         \
       fjage_Gateway_request_((gw), T##_type(), &(msg)->_hdr, (timeout), (err)) FJAGE_QUIET_END_)
#define fjage_AgentID_request(aid, T, msg, timeout, err)                                           \
  (FJAGE_QUIET_BEGIN_(T *)                                                                         \
       fjage_AgentID_request_((aid), T##_type(), &(msg)->_hdr, (timeout), (err)) FJAGE_QUIET_END_)
#define fjage_Gateway_receive(gw, timeout, err)                                                    \
  ((fjage_Message *)fjage_Gateway_receive_((gw), fjage_Message_type(), (timeout), (err)))
#define fjage_Gateway_receiveByType(gw, T, timeout, err)                                           \
  ((T *)fjage_Gateway_receive_((gw), T##_type(), (timeout), (err)))
#define fjage_Gateway_receiveReply(gw, T, messageID, timeout, err)                                 \
  ((T *)fjage_Gateway_receiveReply_((gw), T##_type(), (messageID), (timeout), (err)))
#define fjage_Gateway_receiveIf(gw, T, filter, context, timeout, err)                              \
  ((T *)fjage_Gateway_receiveIf_((gw), T##_type(), (filter), (context), (timeout), (err)))

#endif /* !__cplusplus */

/* ---- Short names ------------------------------------------------------- */

#if !defined(FJAGE_NO_SHORT_NAMES) && !defined(__cplusplus)

typedef fjage_Gateway Gateway;
typedef fjage_AgentID AgentID;
typedef fjage_Map Map;
typedef fjage_Performative Performative;
typedef fjage_Message Message;

#define Message_type fjage_Message_type
#define Message_PERF fjage_Message_PERF
#define Message_FIELDS fjage_Message_FIELDS

#define ByteArray fjage_ByteArray
#define IntArray fjage_IntArray
#define LongArray fjage_LongArray
#define StringArray fjage_StringArray
#define FloatArray fjage_FloatArray
#define DoubleArray fjage_DoubleArray
#define Bytes fjage_Bytes
#define Ints fjage_Ints
#define Longs fjage_Longs
#define Strings fjage_Strings
#define Floats fjage_Floats
#define Doubles fjage_Doubles
#define ComplexFloats fjage_ComplexFloats
#define ComplexDoubles fjage_ComplexDoubles
#define MaybeBool fjage_MaybeBool
#define MaybeInt fjage_MaybeInt
#define MaybeLong fjage_MaybeLong
#define SomeBool fjage_SomeBool
#define SomeInt fjage_SomeInt
#define SomeLong fjage_SomeLong
#define UnsetBool fjage_UnsetBool
#define UnsetInt fjage_UnsetInt
#define UnsetLong fjage_UnsetLong
#define Some fjage_Some
#define Performative_NONE fjage_Performative_NONE
#define Performative_REQUEST fjage_Performative_REQUEST
#define Performative_AGREE fjage_Performative_AGREE
#define Performative_REFUSE fjage_Performative_REFUSE
#define Performative_FAILURE fjage_Performative_FAILURE
#define Performative_INFORM fjage_Performative_INFORM
#define Performative_CONFIRM fjage_Performative_CONFIRM
#define Performative_DISCONFIRM fjage_Performative_DISCONFIRM
#define Performative_QUERY_IF fjage_Performative_QUERY_IF
#define Performative_NOT_UNDERSTOOD fjage_Performative_NOT_UNDERSTOOD
#define Performative_CFP fjage_Performative_CFP
#define Performative_PROPOSE fjage_Performative_PROPOSE
#define Performative_CANCEL fjage_Performative_CANCEL
#define Performative_name fjage_Performative_name

#define Services_SHELL fjage_Services_SHELL
#define Gateway_NON_BLOCKING fjage_Gateway_NON_BLOCKING
#define Gateway_BLOCKING fjage_Gateway_BLOCKING
#define DEFAULT_TIMEOUT fjage_DEFAULT_TIMEOUT

#define new_Gateway fjage_new_Gateway
#define Gateway_close fjage_Gateway_close
#define Gateway_setTimeout fjage_Gateway_setTimeout
#define Gateway_setDirectoryTimeout fjage_Gateway_setDirectoryTimeout
#define Gateway_getAgentID fjage_Gateway_getAgentID
#define Gateway_agent fjage_Gateway_agent
#define Gateway_topic fjage_Gateway_topic
#define Gateway_topicForAgent fjage_Gateway_topicForAgent
#define Gateway_subscribe fjage_Gateway_subscribe
#define Gateway_unsubscribe fjage_Gateway_unsubscribe
#define Gateway_agentForService fjage_Gateway_agentForService
#define Gateway_agentsForService fjage_Gateway_agentsForService
#define Gateway_agents fjage_Gateway_agents
#define Gateway_services fjage_Gateway_services
#define Gateway_canLocateAgent fjage_Gateway_canLocateAgent
#define Gateway_flush fjage_Gateway_flush
#define Gateway_drain fjage_Gateway_drain
#define Gateway_send fjage_Gateway_send
#define Gateway_request fjage_Gateway_request
#define Gateway_receive fjage_Gateway_receive
#define Gateway_receiveByType fjage_Gateway_receiveByType
#define Gateway_receiveReply fjage_Gateway_receiveReply
#define Gateway_receiveIf fjage_Gateway_receiveIf
#define Gateway_registerMessage fjage_registerMessage

#define AgentID_copy fjage_AgentID_copy
#define AgentID_getName fjage_AgentID_getName
#define AgentID_isTopic fjage_AgentID_isTopic
#define AgentID_send fjage_AgentID_send
#define AgentID_request fjage_AgentID_request
#define AgentID_getBool fjage_AgentID_getBool
#define AgentID_getInt fjage_AgentID_getInt
#define AgentID_getLong fjage_AgentID_getLong
#define AgentID_getDouble fjage_AgentID_getDouble
#define AgentID_getString fjage_AgentID_getString
#define AgentID_getBytes fjage_AgentID_getBytes
#define AgentID_getInts fjage_AgentID_getInts
#define AgentID_getLongs fjage_AgentID_getLongs
#define AgentID_getFloats fjage_AgentID_getFloats
#define AgentID_getDoubles fjage_AgentID_getDoubles
#define AgentID_getStrings fjage_AgentID_getStrings
#define AgentID_setBool fjage_AgentID_setBool
#define AgentID_setInt fjage_AgentID_setInt
#define AgentID_setLong fjage_AgentID_setLong
#define AgentID_setDouble fjage_AgentID_setDouble
#define AgentID_setString fjage_AgentID_setString
#define AgentID_setBytes fjage_AgentID_setBytes
#define AgentID_setInts fjage_AgentID_setInts
#define AgentID_setLongs fjage_AgentID_setLongs
#define AgentID_setFloats fjage_AgentID_setFloats
#define AgentID_setDoubles fjage_AgentID_setDoubles
#define AgentID_setStrings fjage_AgentID_setStrings
#define new_Map fjage_new_Map
#define Map_copy fjage_Map_copy
#define AgentID_getAll fjage_AgentID_getAll
#define AgentID_getAllIndexed fjage_AgentID_getAllIndexed
#define AgentID_getIndexedBool fjage_AgentID_getIndexedBool
#define AgentID_getIndexedInt fjage_AgentID_getIndexedInt
#define AgentID_getIndexedLong fjage_AgentID_getIndexedLong
#define AgentID_getIndexedDouble fjage_AgentID_getIndexedDouble
#define AgentID_getIndexedString fjage_AgentID_getIndexedString
#define AgentID_getIndexedBytes fjage_AgentID_getIndexedBytes
#define AgentID_getIndexedInts fjage_AgentID_getIndexedInts
#define AgentID_getIndexedLongs fjage_AgentID_getIndexedLongs
#define AgentID_getIndexedFloats fjage_AgentID_getIndexedFloats
#define AgentID_getIndexedDoubles fjage_AgentID_getIndexedDoubles
#define AgentID_getIndexedStrings fjage_AgentID_getIndexedStrings
#define AgentID_setIndexedBool fjage_AgentID_setIndexedBool
#define AgentID_setIndexedInt fjage_AgentID_setIndexedInt
#define AgentID_setIndexedLong fjage_AgentID_setIndexedLong
#define AgentID_setIndexedDouble fjage_AgentID_setIndexedDouble
#define AgentID_setIndexedString fjage_AgentID_setIndexedString
#define AgentID_setIndexedBytes fjage_AgentID_setIndexedBytes
#define AgentID_setIndexedInts fjage_AgentID_setIndexedInts
#define AgentID_setIndexedLongs fjage_AgentID_setIndexedLongs
#define AgentID_setIndexedFloats fjage_AgentID_setIndexedFloats
#define AgentID_setIndexedDoubles fjage_AgentID_setIndexedDoubles
#define AgentID_setIndexedStrings fjage_AgentID_setIndexedStrings
#define Map_size fjage_Map_size
#define Map_key fjage_Map_key
#define Map_getType fjage_Map_getType
#define Map_getBool fjage_Map_getBool
#define Map_getInt fjage_Map_getInt
#define Map_getLong fjage_Map_getLong
#define Map_getDouble fjage_Map_getDouble
#define Map_getString fjage_Map_getString
#define Map_getBytes fjage_Map_getBytes
#define Map_getInts fjage_Map_getInts
#define Map_getLongs fjage_Map_getLongs
#define Map_getFloats fjage_Map_getFloats
#define Map_getDoubles fjage_Map_getDoubles
#define Map_getStrings fjage_Map_getStrings
#define Map_getMap fjage_Map_getMap
#define Map_isComplex fjage_Map_isComplex
#define Map_setComplex fjage_Map_setComplex
#define Message_isComplex fjage_Message_isComplex
#define Message_setComplex fjage_Message_setComplex
#define Map_getAgentID fjage_Map_getAgentID
#define Map_setBool fjage_Map_setBool
#define Map_setInt fjage_Map_setInt
#define Map_setLong fjage_Map_setLong
#define Map_setDouble fjage_Map_setDouble
#define Map_setString fjage_Map_setString
#define Map_setBytes fjage_Map_setBytes
#define Map_setInts fjage_Map_setInts
#define Map_setLongs fjage_Map_setLongs
#define Map_setFloats fjage_Map_setFloats
#define Map_setDoubles fjage_Map_setDoubles
#define Map_setStrings fjage_Map_setStrings
#define Map_setMap fjage_Map_setMap
#define Map_setAgentID fjage_Map_setAgentID

#define new_Message fjage_new_Message
#define Message_getClassName fjage_Message_getClassName
#define Message_as fjage_Message_as
#define Message_fields fjage_Message_fields
#define Message_getMap fjage_Message_getMap
#define Message_setMap fjage_Message_setMap
#define Message_getAgentID fjage_Message_getAgentID
#define Message_setAgentID fjage_Message_setAgentID
#define Message_getBool fjage_Message_getBool
#define Message_getInt fjage_Message_getInt
#define Message_getLong fjage_Message_getLong
#define Message_getDouble fjage_Message_getDouble
#define Message_getString fjage_Message_getString
#define Message_getBytes fjage_Message_getBytes
#define Message_getInts fjage_Message_getInts
#define Message_getLongs fjage_Message_getLongs
#define Message_getFloats fjage_Message_getFloats
#define Message_getDoubles fjage_Message_getDoubles
#define Message_getStrings fjage_Message_getStrings
#define Message_setBool fjage_Message_setBool
#define Message_setInt fjage_Message_setInt
#define Message_setLong fjage_Message_setLong
#define Message_setDouble fjage_Message_setDouble
#define Message_setString fjage_Message_setString
#define Message_setBytes fjage_Message_setBytes
#define Message_setInts fjage_Message_setInts
#define Message_setLongs fjage_Message_setLongs
#define Message_setFloats fjage_Message_setFloats
#define Message_setDoubles fjage_Message_setDoubles
#define Message_setStrings fjage_Message_setStrings

#endif /* !FJAGE_NO_SHORT_NAMES */

#endif /* FJAGE_H */
