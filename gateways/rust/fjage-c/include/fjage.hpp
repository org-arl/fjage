/*
 * fjåge gateway for C++17. Header only; link with libfjage.
 *
 * Names follow the Groovy and Java API, in the namespace `fjage`.
 *
 * Failures: a call that fails throws one of the errors below, all of them a
 * fjage::FjageError. A wrong argument throws std::invalid_argument. A
 * timeout in receive() or request() is not a failure, and gives an empty
 * std::optional. send(), subscribe() and unsubscribe() do not throw, and
 * return false on a closed gateway.
 *
 * Threads: a Gateway may be shared between threads. A message or agent ID
 * may be handed to another thread but not used from two at once.
 */

#ifndef FJAGE_HPP
#define FJAGE_HPP

#include <fjage.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace fjage {

class AgentID;
class Message;
class GenericMessage;
class Gateway;

enum class Performative {
  NONE = fjage_Performative_NONE,
  REQUEST = fjage_Performative_REQUEST,
  AGREE = fjage_Performative_AGREE,
  REFUSE = fjage_Performative_REFUSE,
  FAILURE = fjage_Performative_FAILURE,
  INFORM = fjage_Performative_INFORM,
  CONFIRM = fjage_Performative_CONFIRM,
  DISCONFIRM = fjage_Performative_DISCONFIRM,
  QUERY_IF = fjage_Performative_QUERY_IF,
  NOT_UNDERSTOOD = fjage_Performative_NOT_UNDERSTOOD,
  CFP = fjage_Performative_CFP,
  PROPOSE = fjage_Performative_PROPOSE,
  CANCEL = fjage_Performative_CANCEL
};

inline const char *toString(Performative perf) {
  return fjage_Performative_name(static_cast<fjage_Performative>(perf));
}

namespace Services {
inline constexpr const char *SHELL = fjage_Services_SHELL;
}

/* The gateway's request timeout, where a timeout in milliseconds is asked for. */
inline constexpr int32_t DEFAULT_TIMEOUT = fjage_DEFAULT_TIMEOUT;

inline constexpr int32_t NO_INDEX = FJAGE_NO_INDEX;

/* For the whole process: FJAGE_LOG_OFF, _ERROR, _WARN (the default), _INFO or _DEBUG. */
inline void setLogLevel(fjage_LogLevel level) {
  fjage_setLogLevel(level);
}

class FjageError : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

/* A parameter or directory call got no answer in time. */
class FjageTimeoutError : public FjageError {
public:
  using FjageError::FjageError;
};

/* The agent's answer does not contain the parameter. */
class ParameterUnavailableError : public FjageError {
public:
  using FjageError::FjageError;
};

/* The gateway is closed, or was closed while the call was waiting. */
class GatewayClosedError : public FjageError {
public:
  using FjageError::FjageError;
};

/* The first connection to the master container could not be made. */
class ConnectionFailedError : public FjageError {
public:
  using FjageError::FjageError;
};

/* The connection was lost while the call was waiting. */
class ConnectionLostError : public FjageError {
public:
  using FjageError::FjageError;
};

/* An answer arrived, but not of the type expected. */
class ProtocolError : public FjageError {
public:
  using FjageError::FjageError;
};

namespace detail {

struct Access;

/* Throws the error for a code that the library reported. */
inline void check(int err, const std::string &what) {
  switch (err) {
  case FJAGE_OK:
    return;
  case FJAGE_ERR_TIMEOUT:
    throw FjageTimeoutError(what + ": no answer in time");
  case FJAGE_ERR_CLOSED:
    throw GatewayClosedError(what + ": the gateway is closed");
  case FJAGE_ERR_CONNECTION_FAILED:
    throw ConnectionFailedError(what + ": cannot connect");
  case FJAGE_ERR_CONNECTION_LOST:
    throw ConnectionLostError(what + ": the connection was lost");
  case FJAGE_ERR_PARAM_UNAVAILABLE:
    throw ParameterUnavailableError(what + ": the agent does not report it");
  case FJAGE_ERR_PROTOCOL:
    throw ProtocolError(what + ": the answer is not of the type expected");
  case FJAGE_ERR_INVALID_ARGUMENT:
    throw std::invalid_argument(what + ": invalid argument");
  default:
    throw FjageError(what + ": failed");
  }
}

struct FreeAgent {
  void operator()(fjage_AgentID *aid) const { fjage_AgentID_free(aid); }
};

struct FreeMessage {
  void operator()(fjage_MessageHeader *msg) const { fjage_Message_free(msg); }
};

using MessageHandle = std::unique_ptr<fjage_MessageHeader, FreeMessage>;

inline std::string newMessageID() {
  thread_local std::mt19937_64 random{std::random_device{}()};
  uint64_t high = (random() & 0xffffffffffff0fffULL) | 0x0000000000004000ULL;
  uint64_t low = (random() & 0x3fffffffffffffffULL) | 0x8000000000000000ULL;
  char text[37];
  std::snprintf(text, sizeof(text), "%08x-%04x-%04x-%04x-%012llx",
                static_cast<unsigned>(high >> 32), static_cast<unsigned>((high >> 16) & 0xffff),
                static_cast<unsigned>(high & 0xffff), static_cast<unsigned>(low >> 48),
                static_cast<unsigned long long>(low & 0xffffffffffffULL));
  return text;
}

/* The library takes a NULL array to mean no value, so an empty one needs an address. */
template <class T> const T *dataOf(const std::vector<T> &values) {
  static const T none{};
  return values.empty() ? &none : values.data();
}

/* Keeps a template parameter from being worked out from an argument. */
template <class T> struct Same {
  using type = T;
};

template <class T> struct IsOptional : std::false_type {};
template <class T> struct IsOptional<std::optional<T>> : std::true_type {};

/* Sets the fields of a library message by name. */
class Writer {
public:
  explicit Writer(fjage_MessageHeader *msg) : msg_(msg) {}

  void put(const char *name, bool value) const { fjage_Message_setBool_(msg_, name, value); }
  void put(const char *name, int32_t value) const { fjage_Message_setInt_(msg_, name, value); }
  void put(const char *name, int64_t value) const { fjage_Message_setLong_(msg_, name, value); }
  void put(const char *name, float value) const { fjage_Message_setDouble_(msg_, name, value); }
  void put(const char *name, double value) const { fjage_Message_setDouble_(msg_, name, value); }
  void put(const char *name, const char *value) const {
    fjage_Message_setString_(msg_, name, value);
  }
  void put(const char *name, const std::string &value) const {
    fjage_Message_setString_(msg_, name, value.c_str());
  }
  void put(const char *name, const std::vector<uint8_t> &values) const {
    fjage_Message_setBytes_(msg_, name, dataOf(values), values.size());
  }
  void put(const char *name, const std::vector<int32_t> &values) const {
    fjage_Message_setInts_(msg_, name, dataOf(values), values.size());
  }
  void put(const char *name, const std::vector<int64_t> &values) const {
    fjage_Message_setLongs_(msg_, name, dataOf(values), values.size());
  }
  void put(const char *name, const std::vector<float> &values) const {
    fjage_Message_setFloats_(msg_, name, dataOf(values), values.size());
  }
  void put(const char *name, const std::vector<double> &values) const {
    fjage_Message_setDoubles_(msg_, name, dataOf(values), values.size());
  }
  void put(const char *name, const std::vector<std::string> &values) const {
    std::vector<fjage_String> pointers;
    for (const auto &value : values)
      pointers.push_back(value.c_str());
    fjage_Message_setStrings_(msg_, name, dataOf(pointers), pointers.size());
  }
  template <class T> void put(const char *name, const std::optional<T> &value) const {
    if (value)
      put(name, *value);
  }

private:
  fjage_MessageHeader *msg_;
};

/* Reads the fields of a library message by name. Each get() returns false and leaves `value` alone
   if the field is absent or of another type. */
class Reader {
public:
  explicit Reader(const fjage_MessageHeader *msg) : msg_(msg) {}

  bool get(const char *name, bool &value) const {
    return fjage_Message_getBool_(msg_, name, &value);
  }
  bool get(const char *name, int32_t &value) const {
    return fjage_Message_getInt_(msg_, name, &value);
  }
  bool get(const char *name, int64_t &value) const {
    return fjage_Message_getLong_(msg_, name, &value);
  }
  bool get(const char *name, double &value) const {
    return fjage_Message_getDouble_(msg_, name, &value);
  }
  bool get(const char *name, float &value) const {
    double wide = 0;
    if (!fjage_Message_getDouble_(msg_, name, &wide))
      return false;
    value = static_cast<float>(wide);
    return true;
  }
  bool get(const char *name, std::string &value) const {
    const char *text = fjage_Message_getString_(msg_, name);
    if (text == nullptr)
      return false;
    value = text;
    return true;
  }
  bool get(const char *name, std::vector<uint8_t> &values) const {
    return array(values, name, fjage_Message_getBytes_);
  }
  bool get(const char *name, std::vector<int32_t> &values) const {
    return array(values, name, fjage_Message_getInts_);
  }
  bool get(const char *name, std::vector<int64_t> &values) const {
    return array(values, name, fjage_Message_getLongs_);
  }
  bool get(const char *name, std::vector<float> &values) const {
    return array(values, name, fjage_Message_getFloats_);
  }
  bool get(const char *name, std::vector<double> &values) const {
    return array(values, name, fjage_Message_getDoubles_);
  }
  bool get(const char *name, std::vector<std::string> &values) const {
    size_t count = 0;
    const fjage_String *found = fjage_Message_getStrings_(msg_, name, &count);
    if (found == nullptr)
      return false;
    values.clear();
    for (size_t i = 0; i < count; i++)
      values.emplace_back(found[i] == nullptr ? "" : found[i]);
    return true;
  }
  template <class T> bool get(const char *name, std::optional<T> &value) const {
    T found{};
    if (!get(name, found))
      return false;
    value = std::move(found);
    return true;
  }

private:
  template <class T, class F> bool array(std::vector<T> &values, const char *name, F getter) const {
    size_t count = 0;
    const T *found = getter(msg_, name, &count);
    if (found == nullptr)
      return false;
    values.assign(found, found + count);
    return true;
  }

  const fjage_MessageHeader *msg_;
};

/* The type in which a parameter value is held: text given as a C string is held as a std::string.
 */
template <class T>
using Held = std::conditional_t<std::is_convertible_v<const T &, const char *>, std::string,
                                std::decay_t<T>>;

/* Reads a parameter, or changes it if `value` is given. Empty if the agent reports no value. */
template <class T, class V>
std::optional<T> parameter(const fjage_AgentID *aid, const std::string &param, int32_t index,
                           const V *value) {
  if (aid == nullptr)
    throw std::invalid_argument("agent ID " + param + ": not from a gateway");
  MessageHandle holder;
  if (value != nullptr) {
    holder.reset(
        static_cast<fjage_MessageHeader *>(fjage_new_Message_(nullptr, fjage_Performative_NONE)));
    Writer(holder.get()).put("value", *value);
  }
  int err = FJAGE_OK;
  MessageHandle reported(static_cast<fjage_MessageHeader *>(
      fjage_AgentID_parameter_(aid, param.c_str(), index, holder.get(), &err)));
  check(err, "parameter " + param);
  Reader reader(reported.get());
  bool none = false;
  if (reader.get("null", none) && none)
    return std::nullopt;
  T result{};
  if (!reader.get("value", result))
    throw ProtocolError("parameter " + param + ": the value is of another type");
  return result;
}

} // namespace detail

/*
 * The name of an agent or of a topic. One that comes from a gateway, or from
 * a message the gateway received, can also send, make requests and reach the
 * agent's parameters. One built from a name alone only names a recipient.
 */
class AgentID {
public:
  explicit AgentID(std::string name, bool topic = false) : name_(std::move(name)), topic_(topic) {}

  const std::string &getName() const { return name_; }
  bool isTopic() const { return topic_; }
  std::string toString() const { return topic_ ? "#" + name_ : name_; }

  bool operator==(const AgentID &other) const {
    return name_ == other.name_ && topic_ == other.topic_;
  }
  bool operator!=(const AgentID &other) const { return !(*this == other); }

  /* Sends the message to this agent or topic. Returns false if the gateway is closed. */
  bool send(const Message &msg) const;

  /*
   * Sends the message to this agent and waits for a reply of class T. Empty
   * if no reply arrives in time. A reply of another class throws ProtocolError.
   */
  template <class T = GenericMessage>
  std::optional<T> request(const Message &msg, int32_t timeout = DEFAULT_TIMEOUT) const;

  /* The same as request(), as in Groovy. */
  std::optional<GenericMessage> operator<<(const Message &msg) const;

  /*
   * Parameters of the agent. T is bool, int32_t, int64_t, float, double,
   * std::string or a std::vector of uint8_t, int32_t, int64_t, float, double
   * or std::string.
   *
   * get() is empty only if the parameter has no value. It throws
   * ParameterUnavailableError if the agent does not have the parameter,
   * FjageTimeoutError if the agent does not answer, and ProtocolError if the
   * value is of another type.
   *
   * set() returns the value the agent reports after the change, which may
   * differ from the one asked for.
   */
  template <class T>
  std::optional<T> get(const std::string &param, int32_t index = NO_INDEX) const {
    return detail::parameter<T, T>(handle_.get(), param, index, nullptr);
  }
  template <class T>
  std::optional<detail::Held<T>> set(const std::string &param, const T &value,
                                     int32_t index = NO_INDEX) const {
    return detail::parameter<detail::Held<T>, T>(handle_.get(), param, index, &value);
  }

private:
  friend struct detail::Access;

  explicit AgentID(fjage_AgentID *handle)
      : name_(fjage_AgentID_getName(handle)), topic_(fjage_AgentID_isTopic(handle)),
        handle_(handle, detail::FreeAgent()) {}

  std::string name_;
  bool topic_;
  std::shared_ptr<fjage_AgentID> handle_;
};

/*
 * The base of every message class, and a message with no fields of its own.
 * A message class is defined as:
 *
 *   struct MyNtf : fjage::Message {
 *     int32_t count = 0;
 *     std::optional<std::string> label;
 *     std::vector<float> samples;
 *     FJAGE_MESSAGE(MyNtf, "com.example.MyNtf", fjage::Performative::INFORM, count, label, samples)
 *   };
 *
 * The macro takes the class, its fully qualified fjåge class name, its
 * default performative and the fields to carry. A field is a bool, int32_t,
 * int64_t, float, double, std::string, a std::vector of uint8_t, int32_t,
 * int64_t, float, double or std::string, or a std::optional of any of these.
 *
 * An empty std::optional, or a float or double that is NaN, is not sent. A
 * field missing from a received message keeps its initial value.
 *
 * A child class names its parent and lists only its own fields:
 *
 *   struct MyDetailedNtf : MyNtf {
 *     int32_t detail = 0;
 *     FJAGE_CHILD_MESSAGE(MyDetailedNtf, MyNtf, "com.example.MyDetailedNtf",
 * fjage::Performative::INFORM, detail)
 *   };
 *
 * A caller who asks for MyNtf then also receives a MyDetailedNtf, as a MyNtf.
 */
class Message {
public:
  std::string messageID = detail::newMessageID();
  Performative perf = Performative::NONE;
  std::optional<AgentID> recipient;
  std::optional<AgentID> sender;
  std::optional<std::string> inReplyTo;
  int64_t sentAt = 0;

  Message() = default;
  explicit Message(Performative perf) : perf(perf) {}
  Message(const AgentID &recipient, Performative perf) : perf(perf), recipient(recipient) {}

  /* A reply to the message `request`. */
  Message(const Message &request, Performative perf)
      : perf(perf), recipient(request.sender), inReplyTo(request.messageID) {}

  Message(const Message &) = default;
  Message(Message &&) = default;
  Message &operator=(const Message &) = default;
  Message &operator=(Message &&) = default;
  virtual ~Message() = default;

  /* The fully qualified fjåge class name. */
  virtual const char *getClassName() const { return "org.arl.fjage.Message"; }

  /* Used by the gateway and written by FJAGE_MESSAGE; not for callers. */
  static const fjage_MessageType *fjageType() {
    static const fjage_MessageType type = {FJAGE_TYPE_VERSION,
                                           "org.arl.fjage.Message",
                                           nullptr,
                                           fjage_Performative_NONE,
                                           sizeof(fjage_MessageCommon),
                                           nullptr,
                                           0,
                                           nullptr};
    return &type;
  }
  virtual void fjageEncode(const detail::Writer &) const {}
  virtual void fjageDecode(const detail::Reader &) {}
  virtual fjage_MessageHeader *fjageHandle() const { return nullptr; }
};

/*
 * A message of any class, with fields that are read and set by name. This is
 * what receive() gives when no class is asked for.
 */
class GenericMessage : public Message {
public:
  explicit GenericMessage(Performative perf = Performative::INFORM)
      : GenericMessage("org.arl.fjage.GenericMessage", perf) {}
  GenericMessage(const AgentID &recipient, Performative perf) : GenericMessage(perf) {
    this->recipient = recipient;
  }

  /* A message of a class that has no C++ class. */
  GenericMessage(const std::string &className, Performative perf)
      : Message(perf), handle_(static_cast<fjage_MessageHeader *>(fjage_new_Message_(
                           className.c_str(), static_cast<fjage_Performative>(perf)))) {}

  const char *getClassName() const override {
    const char *name = fjage_Message_getClassName_(handle_.get());
    return name == nullptr ? "" : name;
  }

  /* A field by name, or empty if it is absent or of another type. T is any type that a message
   * field can have. */
  template <class T> std::optional<T> get(const std::string &field) const {
    static_assert(!detail::IsOptional<T>::value,
                  "ask for the value type; the result is already optional");
    T value{};
    if (!detail::Reader(handle_.get()).get(field.c_str(), value))
      return std::nullopt;
    return value;
  }

  template <class T> GenericMessage &set(const std::string &field, const T &value) {
    detail::Writer(handle_.get()).put(field.c_str(), value);
    return *this;
  }

  /* The same message as a T, or empty if its class is neither T nor a child of T. */
  template <class T> std::optional<T> as() const {
    static_assert(std::is_base_of_v<Message, T> && !std::is_base_of_v<GenericMessage, T>,
                  "as() needs a message class defined with FJAGE_MESSAGE");
    if (fjage_Message_as_(handle_.get(), T::fjageType()) == nullptr)
      return std::nullopt;
    T typed;
    static_cast<Message &>(typed) = static_cast<const Message &>(*this);
    typed.fjageDecode(detail::Reader(handle_.get()));
    return typed;
  }

  fjage_MessageHeader *fjageHandle() const override { return handle_.get(); }

private:
  friend struct detail::Access;

  explicit GenericMessage(detail::MessageHandle handle) : handle_(std::move(handle)) {}

  detail::MessageHandle handle_;
};

namespace detail {

inline bool registerType(const fjage_MessageType *type) {
  fjage_registerMessage(type);
  return true;
}

struct Access {
  static const fjage_AgentID *handle(const AgentID &aid) { return aid.handle_.get(); }

  static AgentID adopt(fjage_AgentID *handle) { return AgentID(handle); }

  static AgentID bind(fjage_Gateway *gw, const std::string &name, bool topic) {
    fjage_AgentID *handle = nullptr;
    if (gw != nullptr)
      handle =
          topic ? fjage_Gateway_topic(gw, name.c_str()) : fjage_Gateway_agent(gw, name.c_str());
    return handle == nullptr ? AgentID(name, topic) : AgentID(handle);
  }

  static std::optional<AgentID> copy(const fjage_AgentID *borrowed) {
    fjage_AgentID *handle = fjage_AgentID_copy(borrowed);
    if (handle == nullptr)
      return std::nullopt;
    return AgentID(handle);
  }

  static void readCommon(Message &msg, const fjage_MessageHeader *from) {
    const auto *common = reinterpret_cast<const fjage_MessageCommon *>(from);
    msg.messageID = common->messageID == nullptr ? "" : common->messageID;
    msg.perf = static_cast<Performative>(common->perf);
    msg.recipient = copy(common->recipient);
    msg.sender = copy(common->sender);
    msg.inReplyTo.reset();
    if (common->inReplyTo != nullptr)
      msg.inReplyTo = common->inReplyTo;
    msg.sentAt = common->sentAt;
  }

  /* Builds a T from a library message, which it takes over. A GenericMessage keeps it; any other T
   * releases it. */
  template <class T> static std::optional<T> take(void *block) {
    static_assert(std::is_base_of_v<Message, T>, "T must be a message class");
    if (block == nullptr)
      return std::nullopt;
    MessageHandle handle(static_cast<fjage_MessageHeader *>(block));
    if constexpr (std::is_same_v<T, GenericMessage>) {
      GenericMessage msg(std::move(handle));
      readCommon(msg, msg.handle_.get());
      return std::optional<T>(std::move(msg));
    } else {
      T msg;
      readCommon(msg, handle.get());
      msg.fjageDecode(Reader(handle.get()));
      return std::optional<T>(std::move(msg));
    }
  }

  /* The same, for a library message that stays with its owner. */
  template <class T>
  static bool offer(const fjage_MessageHeader *borrowed,
                    const std::function<bool(const T &)> &filter) {
    if constexpr (std::is_same_v<T, GenericMessage>) {
      GenericMessage msg{MessageHandle(const_cast<fjage_MessageHeader *>(borrowed))};
      bool wanted = false;
      try {
        readCommon(msg, borrowed);
        wanted = filter(msg);
      } catch (...) {
      }
      (void)msg.handle_.release();
      return wanted;
    } else {
      try {
        T msg;
        readCommon(msg, borrowed);
        msg.fjageDecode(Reader(borrowed));
        return filter(msg);
      } catch (...) {
        return false;
      }
    }
  }
};

/* A message in the form the library sends: the caller's own library message, or a temporary one
 * filled from it. */
class Outgoing {
public:
  Outgoing(const Message &msg, fjage_Gateway *gw, const fjage_AgentID *recipient = nullptr)
      : hdr_(msg.fjageHandle()) {
    if (hdr_ == nullptr) {
      own_.reset(static_cast<fjage_MessageHeader *>(
          fjage_new_Message_(msg.getClassName(), static_cast<fjage_Performative>(msg.perf))));
      hdr_ = own_.get();
      if (hdr_ == nullptr)
        return;
      msg.fjageEncode(Writer(hdr_));
    }
    auto *common = reinterpret_cast<fjage_MessageCommon *>(hdr_);
    common->messageID = msg.messageID.empty() ? nullptr : msg.messageID.c_str();
    common->perf = static_cast<fjage_Performative>(msg.perf);
    common->inReplyTo = msg.inReplyTo ? msg.inReplyTo->c_str() : nullptr;
    common->recipient = recipient;
    if (recipient == nullptr && msg.recipient) {
      common->recipient = Access::handle(*msg.recipient);
      if (common->recipient == nullptr && gw != nullptr) {
        const char *name = msg.recipient->getName().c_str();
        temp_.reset(msg.recipient->isTopic() ? fjage_Gateway_topic(gw, name)
                                             : fjage_Gateway_agent(gw, name));
        common->recipient = temp_.get();
      }
    }
  }

  ~Outgoing() {
    if (hdr_ == nullptr)
      return;
    /* the common fields pointed into the caller's message */
    auto *common = reinterpret_cast<fjage_MessageCommon *>(hdr_);
    common->messageID = nullptr;
    common->inReplyTo = nullptr;
    common->recipient = nullptr;
  }

  Outgoing(const Outgoing &) = delete;
  Outgoing &operator=(const Outgoing &) = delete;

  fjage_MessageHeader *get() const { return hdr_; }

private:
  fjage_MessageHeader *hdr_;
  MessageHandle own_;
  std::unique_ptr<fjage_AgentID, FreeAgent> temp_;
};

} // namespace detail

inline bool AgentID::send(const Message &msg) const {
  if (!handle_)
    return false;
  detail::Outgoing out(msg, nullptr, handle_.get());
  return out.get() != nullptr && fjage_AgentID_send_(handle_.get(), out.get());
}

template <class T> std::optional<T> AgentID::request(const Message &msg, int32_t timeout) const {
  if (!handle_)
    throw std::invalid_argument("agent ID " + name_ + ": not from a gateway");
  detail::Outgoing out(msg, nullptr, handle_.get());
  int err = FJAGE_OK;
  void *rsp = fjage_AgentID_request_(handle_.get(), T::fjageType(), out.get(), timeout, &err);
  detail::check(err, "request");
  return detail::Access::take<T>(rsp);
}

inline std::optional<GenericMessage> AgentID::operator<<(const Message &msg) const {
  return request<>(msg);
}

struct Options {
  size_t queueSize;
  size_t sendQueueSize;
  bool reconnect;
  int32_t reconnectDelay;   /* ms */
  int32_t connectTimeout;   /* ms */
  int32_t timeout;          /* ms, for request() and parameter access */
  int32_t directoryTimeout; /* ms */
  std::optional<std::string> credentials;
  bool
      failFast; /* a lost connection at once fails waiting request, parameter and directory calls */

  Options() {
    fjage_Options defaults;
    fjage_Options_init(&defaults);
    queueSize = defaults.queueSize;
    sendQueueSize = defaults.sendQueueSize;
    reconnect = defaults.reconnect;
    reconnectDelay = defaults.reconnectDelay;
    connectTimeout = defaults.connectTimeout;
    timeout = defaults.timeout;
    directoryTimeout = defaults.directoryTimeout;
    failFast = defaults.failFast;
  }
};

/*
 * A connection to a fjåge master container. Closed and released when it goes
 * out of scope. Timeouts are in milliseconds, or NON_BLOCKING, BLOCKING or
 * fjage::DEFAULT_TIMEOUT.
 */
class Gateway {
public:
  static constexpr int32_t NON_BLOCKING = fjage_Gateway_NON_BLOCKING;
  static constexpr int32_t BLOCKING = fjage_Gateway_BLOCKING;

  /* Throws ConnectionFailedError if the connection cannot be made. */
  Gateway(const std::string &hostname, int32_t port, const Options &options = Options()) {
    fjage_Options native;
    fjage_Options_init(&native);
    native.queueSize = options.queueSize;
    native.sendQueueSize = options.sendQueueSize;
    native.reconnect = options.reconnect;
    native.reconnectDelay = options.reconnectDelay;
    native.connectTimeout = options.connectTimeout;
    native.timeout = options.timeout;
    native.directoryTimeout = options.directoryTimeout;
    native.credentials = options.credentials ? options.credentials->c_str() : nullptr;
    native.failFast = options.failFast;
    int err = FJAGE_OK;
    gw_ = fjage_new_Gateway(hostname.c_str(), port, &native, &err);
    detail::check(err, "gateway to " + hostname + ":" + std::to_string(port));
  }

  /* A gateway that has been moved from behaves as a closed one. */
  Gateway(Gateway &&other) noexcept : gw_(std::exchange(other.gw_, nullptr)) {}
  Gateway &operator=(Gateway &&other) noexcept {
    if (this != &other) {
      fjage_Gateway_free(gw_);
      gw_ = std::exchange(other.gw_, nullptr);
    }
    return *this;
  }
  Gateway(const Gateway &) = delete;
  Gateway &operator=(const Gateway &) = delete;

  /* No other thread may be using the gateway. */
  ~Gateway() { fjage_Gateway_free(gw_); }

  /* Wakes every blocked call on the gateway. Those calls, and later ones, throw GatewayClosedError.
   */
  void close() { fjage_Gateway_close(gw_); }

  void setTimeout(int32_t millis) { fjage_Gateway_setTimeout(gw_, millis); }
  void setDirectoryTimeout(int32_t millis) { fjage_Gateway_setDirectoryTimeout(gw_, millis); }

  AgentID getAgentID() const {
    auto aid = detail::Access::copy(fjage_Gateway_getAgentID(open()));
    if (!aid)
      throw GatewayClosedError("getAgentID: the gateway is closed");
    return *aid;
  }

  AgentID agent(const std::string &name) const { return detail::Access::bind(gw_, name, false); }
  AgentID topic(const std::string &name) const { return detail::Access::bind(gw_, name, true); }

  /* The notification topic of an agent, or its named topic. */
  AgentID topicForAgent(const AgentID &agent) const { return agentTopic(agent, nullptr); }
  AgentID topicForAgent(const AgentID &agent, const std::string &name) const {
    return agentTopic(agent, name.c_str());
  }

  /* Each returns false only if the gateway is closed. */
  bool subscribe(const AgentID &topic) {
    Bound bound(gw_, topic);
    return bound.get() != nullptr && fjage_Gateway_subscribe(gw_, bound.get());
  }
  bool unsubscribe(const AgentID &topic) {
    Bound bound(gw_, topic);
    return bound.get() != nullptr && fjage_Gateway_unsubscribe(gw_, bound.get());
  }

  /* Empty if no agent provides the service. */
  std::optional<AgentID> agentForService(const std::string &service) const {
    int err = FJAGE_OK;
    fjage_AgentID *found = fjage_Gateway_agentForService(open(), service.c_str(), &err);
    detail::check(err, "agentForService");
    if (found == nullptr)
      return std::nullopt;
    return detail::Access::adopt(found);
  }
  std::vector<AgentID> agentsForService(const std::string &service) const {
    int err = FJAGE_OK;
    size_t count = 0;
    fjage_AgentID **found = fjage_Gateway_agentsForService(open(), service.c_str(), &count, &err);
    detail::check(err, "agentsForService");
    return adoptAll(found, count);
  }
  std::vector<AgentID> agents() const {
    int err = FJAGE_OK;
    size_t count = 0;
    fjage_AgentID **found = fjage_Gateway_agents(open(), &count, &err);
    detail::check(err, "agents");
    return adoptAll(found, count);
  }
  std::vector<std::string> services() const {
    int err = FJAGE_OK;
    size_t count = 0;
    char **found = fjage_Gateway_services(open(), &count, &err);
    detail::check(err, "services");
    if (found == nullptr)
      return {};
    std::vector<std::string> result(found, found + count);
    fjage_freeStrings(found, count);
    return result;
  }

  /* Whether the agent is in the master container, or in any container or gateway connected to it.
   */
  bool canLocateAgent(const AgentID &agent) const {
    Bound bound(open(), agent);
    int err = FJAGE_OK;
    bool found = fjage_Gateway_canLocateAgent(gw_, bound.get(), &err);
    detail::check(err, "canLocateAgent");
    return found;
  }

  /* Discards the messages waiting to be received. */
  void flush() { fjage_Gateway_flush(gw_); }

  /* Sends the message to its recipient. Returns false if the gateway is closed or the message has
   * no recipient. */
  bool send(const Message &msg) {
    if (gw_ == nullptr)
      return false;
    detail::Outgoing out(msg, gw_);
    return out.get() != nullptr && fjage_Gateway_send_(gw_, out.get());
  }

  /*
   * Sends the message and waits for a reply of class T. Empty if no reply
   * arrives in time. A reply of another class throws ProtocolError.
   */
  template <class T = GenericMessage>
  std::optional<T> request(const Message &msg, int32_t timeout = DEFAULT_TIMEOUT) {
    detail::Outgoing out(msg, open());
    int err = FJAGE_OK;
    void *rsp = fjage_Gateway_request_(gw_, T::fjageType(), out.get(), timeout, &err);
    detail::check(err, "request");
    return detail::Access::take<T>(rsp);
  }

  /* The next message of class T or of a child of T; of any class if T is left out. Empty if none
   * arrives in time. */
  template <class T = GenericMessage> std::optional<T> receive(int32_t timeout = NON_BLOCKING) {
    int err = FJAGE_OK;
    void *msg = fjage_Gateway_receive_(open(), T::fjageType(), timeout, &err);
    detail::check(err, "receive");
    return detail::Access::take<T>(msg);
  }

  /* The next message of class T that is a reply to the given message. */
  template <class T = GenericMessage>
  std::optional<T> receiveReply(const std::string &messageID, int32_t timeout = NON_BLOCKING) {
    int err = FJAGE_OK;
    void *msg =
        fjage_Gateway_receiveReply_(open(), T::fjageType(), messageID.c_str(), timeout, &err);
    detail::check(err, "receiveReply");
    return detail::Access::take<T>(msg);
  }
  template <class T = GenericMessage>
  std::optional<T> receiveReply(const Message &msg, int32_t timeout = NON_BLOCKING) {
    return receiveReply<T>(msg.messageID, timeout);
  }

  /* The next message of class T that the filter accepts. The filter must not use the gateway. */
  template <class T = GenericMessage>
  std::optional<T>
  receiveIf(const std::function<bool(const typename detail::Same<T>::type &)> &filter,
            int32_t timeout = NON_BLOCKING) {
    int err = FJAGE_OK;
    void *msg = fjage_Gateway_receiveIf_(open(), T::fjageType(), &Gateway::runFilter<T>,
                                         const_cast<void *>(static_cast<const void *>(&filter)),
                                         timeout, &err);
    detail::check(err, "receiveIf");
    return detail::Access::take<T>(msg);
  }

private:
  /* The library's form of an agent ID: its own if it has one, or a temporary one made for the call.
   */
  class Bound {
  public:
    Bound(fjage_Gateway *gw, const AgentID &agent) : handle_(detail::Access::handle(agent)) {
      if (handle_ != nullptr || gw == nullptr)
        return;
      const char *name = agent.getName().c_str();
      temp_.reset(agent.isTopic() ? fjage_Gateway_topic(gw, name) : fjage_Gateway_agent(gw, name));
      handle_ = temp_.get();
    }
    const fjage_AgentID *get() const { return handle_; }

  private:
    const fjage_AgentID *handle_;
    std::unique_ptr<fjage_AgentID, detail::FreeAgent> temp_;
  };

  template <class T> static bool runFilter(const fjage_MessageHeader *candidate, void *context) {
    return detail::Access::offer<T>(candidate,
                                    *static_cast<const std::function<bool(const T &)> *>(context));
  }

  fjage_Gateway *open() const {
    if (gw_ == nullptr)
      throw GatewayClosedError("the gateway is closed");
    return gw_;
  }

  AgentID agentTopic(const AgentID &agent, const char *name) const {
    Bound bound(gw_, agent);
    fjage_AgentID *found =
        bound.get() == nullptr ? nullptr : fjage_Gateway_topicForAgent(gw_, bound.get(), name);
    if (found != nullptr)
      return detail::Access::adopt(found);
    return AgentID(
        agent.getName() + (name == nullptr ? "__ntf" : std::string("__") + name + "__ntf"), true);
  }

  static std::vector<AgentID> adoptAll(fjage_AgentID **found, size_t count) {
    std::vector<AgentID> result;
    if (found == nullptr)
      return result;
    for (size_t i = 0; i < count; i++)
      result.push_back(detail::Access::adopt(found[i]));
    fjage_free(found);
    return result;
  }

  fjage_Gateway *gw_ = nullptr;
};

} // namespace fjage

/* ---- Message definition ------------------------------------------------- */

#define FJAGE_PICK_(a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17,    \
                    a18, a19, a20, a21, a22, a23, a24, a25, a26, a27, a28, a29, a30, a31, a32,     \
                    a33, name, ...)                                                                \
  name
#define FJAGE_EACH_1_(F, perf)
#define FJAGE_EACH_2_(F, perf, a) F(a)
#define FJAGE_EACH_3_(F, perf, a, ...) F(a) FJAGE_EACH_2_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_4_(F, perf, a, ...) F(a) FJAGE_EACH_3_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_5_(F, perf, a, ...) F(a) FJAGE_EACH_4_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_6_(F, perf, a, ...) F(a) FJAGE_EACH_5_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_7_(F, perf, a, ...) F(a) FJAGE_EACH_6_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_8_(F, perf, a, ...) F(a) FJAGE_EACH_7_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_9_(F, perf, a, ...) F(a) FJAGE_EACH_8_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_10_(F, perf, a, ...) F(a) FJAGE_EACH_9_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_11_(F, perf, a, ...) F(a) FJAGE_EACH_10_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_12_(F, perf, a, ...) F(a) FJAGE_EACH_11_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_13_(F, perf, a, ...) F(a) FJAGE_EACH_12_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_14_(F, perf, a, ...) F(a) FJAGE_EACH_13_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_15_(F, perf, a, ...) F(a) FJAGE_EACH_14_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_16_(F, perf, a, ...) F(a) FJAGE_EACH_15_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_17_(F, perf, a, ...) F(a) FJAGE_EACH_16_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_18_(F, perf, a, ...) F(a) FJAGE_EACH_17_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_19_(F, perf, a, ...) F(a) FJAGE_EACH_18_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_20_(F, perf, a, ...) F(a) FJAGE_EACH_19_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_21_(F, perf, a, ...) F(a) FJAGE_EACH_20_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_22_(F, perf, a, ...) F(a) FJAGE_EACH_21_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_23_(F, perf, a, ...) F(a) FJAGE_EACH_22_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_24_(F, perf, a, ...) F(a) FJAGE_EACH_23_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_25_(F, perf, a, ...) F(a) FJAGE_EACH_24_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_26_(F, perf, a, ...) F(a) FJAGE_EACH_25_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_27_(F, perf, a, ...) F(a) FJAGE_EACH_26_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_28_(F, perf, a, ...) F(a) FJAGE_EACH_27_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_29_(F, perf, a, ...) F(a) FJAGE_EACH_28_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_30_(F, perf, a, ...) F(a) FJAGE_EACH_29_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_31_(F, perf, a, ...) F(a) FJAGE_EACH_30_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_32_(F, perf, a, ...) F(a) FJAGE_EACH_31_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_33_(F, perf, a, ...) F(a) FJAGE_EACH_32_(F, perf, __VA_ARGS__)

/* Applies F to each field name. The arguments are the performative and then up to 32 field names.
 */
#define FJAGE_EACH_(F, ...)                                                                        \
  FJAGE_PICK_(__VA_ARGS__, FJAGE_EACH_33_, FJAGE_EACH_32_, FJAGE_EACH_31_, FJAGE_EACH_30_,         \
              FJAGE_EACH_29_, FJAGE_EACH_28_, FJAGE_EACH_27_, FJAGE_EACH_26_, FJAGE_EACH_25_,      \
              FJAGE_EACH_24_, FJAGE_EACH_23_, FJAGE_EACH_22_, FJAGE_EACH_21_, FJAGE_EACH_20_,      \
              FJAGE_EACH_19_, FJAGE_EACH_18_, FJAGE_EACH_17_, FJAGE_EACH_16_, FJAGE_EACH_15_,      \
              FJAGE_EACH_14_, FJAGE_EACH_13_, FJAGE_EACH_12_, FJAGE_EACH_11_, FJAGE_EACH_10_,      \
              FJAGE_EACH_9_, FJAGE_EACH_8_, FJAGE_EACH_7_, FJAGE_EACH_6_, FJAGE_EACH_5_,           \
              FJAGE_EACH_4_, FJAGE_EACH_3_, FJAGE_EACH_2_, FJAGE_EACH_1_, unused)                  \
  (F, __VA_ARGS__)

#define FJAGE_FIRST_(first, ...) first
#define FJAGE_PUT_(field) writer.put(#field, this->field);
#define FJAGE_GET_(field) reader.get(#field, this->field);

#define FJAGE_MESSAGE_(T, PARENT, CLAZZ, ...)                                                      \
public:                                                                                            \
  T() {                                                                                            \
    this->perf = FJAGE_FIRST_(__VA_ARGS__, unused);                                                \
  }                                                                                                \
  const char *getClassName() const override {                                                      \
    return CLAZZ;                                                                                  \
  }                                                                                                \
  static const fjage_MessageType *fjageType() {                                                    \
    static const fjage_MessageType type = {                                                        \
        FJAGE_TYPE_VERSION,                                                                        \
        CLAZZ,                                                                                     \
        &PARENT::fjageType,                                                                        \
        static_cast<fjage_Performative>(FJAGE_FIRST_(__VA_ARGS__, unused)),                        \
        sizeof(fjage_MessageCommon),                                                               \
        nullptr,                                                                                   \
        0,                                                                                         \
        nullptr};                                                                                  \
    return &type;                                                                                  \
  }                                                                                                \
  void fjageEncode(const ::fjage::detail::Writer &writer) const override {                         \
    PARENT::fjageEncode(writer);                                                                   \
    (void)writer;                                                                                  \
    FJAGE_EACH_(FJAGE_PUT_, __VA_ARGS__)                                                           \
  }                                                                                                \
  void fjageDecode(const ::fjage::detail::Reader &reader) override {                               \
    PARENT::fjageDecode(reader);                                                                   \
    (void)reader;                                                                                  \
    FJAGE_EACH_(FJAGE_GET_, __VA_ARGS__)                                                           \
  }                                                                                                \
                                                                                                   \
private:                                                                                           \
  static inline const bool fjageRegistered_ = ::fjage::detail::registerType(fjageType());          \
                                                                                                   \
public:

/* FJAGE_MESSAGE(T, className, performative, fields...) */
#define FJAGE_MESSAGE(T, CLAZZ, ...) FJAGE_MESSAGE_(T, ::fjage::Message, CLAZZ, __VA_ARGS__)

/* FJAGE_CHILD_MESSAGE(T, Parent, className, performative, fields...) */
#define FJAGE_CHILD_MESSAGE(T, PARENT, CLAZZ, ...) FJAGE_MESSAGE_(T, PARENT, CLAZZ, __VA_ARGS__)

#endif /* FJAGE_HPP */
