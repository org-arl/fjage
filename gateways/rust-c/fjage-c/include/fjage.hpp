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
 * Threads: a Gateway and an AgentID may be shared between threads. A message
 * or a Map may be handed to another thread but not used from two at once.
 */

#ifndef FJAGE_HPP
#define FJAGE_HPP

#include <fjage.h>

#include <complex>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace fjage {

class AgentID;
class Map;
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

inline bool fromString(const char *name, Performative &perf) {
  for (int value = fjage_Performative_NONE; value <= fjage_Performative_CANCEL; value++) {
    if (std::strcmp(name, fjage_Performative_name(static_cast<fjage_Performative>(value))) != 0)
      continue;
    perf = static_cast<Performative>(value);
    return true;
  }
  return false;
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

/* The master container denied the call, or refused the gateway's credentials. */
class AuthFailureError : public FjageError {
public:
  using FjageError::FjageError;
};

namespace detail {

struct Access;
class Outgoing;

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
  case FJAGE_ERR_AUTH_FAILURE:
    throw AuthFailureError(what + ": the master container denied it");
  default:
    throw FjageError(what + ": failed");
  }
}

struct FreeAgent {
  void operator()(fjage_AgentID *aid) const { fjage_free(aid); }
};

using AgentHandle = std::unique_ptr<fjage_AgentID, FreeAgent>;

struct Free {
  void operator()(void *ptr) const { fjage_free(ptr); }
};

struct FreeMap {
  void operator()(fjage_Map *map) const { fjage_free(map); }
};

struct FreeMessage {
  void operator()(fjage_MessageHeader *msg) const { fjage_free(msg); }
};

using MessageHandle = std::unique_ptr<fjage_MessageHeader, FreeMessage>;

inline std::string newMessageID() {
  char text[37];
  fjage_newMessageID_(text);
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

template <class T> constexpr bool IsWhole = std::is_integral_v<T> && !std::is_same_v<T, bool>;
template <class T>
constexpr bool FitsInt =
    sizeof(T) < sizeof(int32_t) || (sizeof(T) == sizeof(int32_t) && std::is_signed_v<T>);

/* fjåge sends an enum as its name, so an enum used as a value needs two functions next to it:
 *
 *   const char *toString(E value);
 *   bool fromString(const char *name, E &value);
 */
template <class T, class = void> struct HasNames : std::false_type {};
template <class T>
struct HasNames<
    T, std::void_t<decltype(toString(std::declval<T>())),
                   decltype(fromString(std::declval<const char *>(), std::declval<T &>()))>>
    : std::true_type {};

/*
 * An array of float or double that holds either real or complex numbers. Use it as
 * fjage::FloatArray or fjage::DoubleArray. real() and complex() throw std::bad_variant_access
 * if the array is of the other kind.
 */
template <class T> class RealOrComplex {
public:
  RealOrComplex() = default;
  RealOrComplex(std::vector<T> values) : values_(std::move(values)) {}
  RealOrComplex(std::vector<std::complex<T>> values) : values_(std::move(values)) {}

  bool isComplex() const { return values_.index() == 1; }
  const std::vector<T> &real() const { return std::get<0>(values_); }
  const std::vector<std::complex<T>> &complex() const { return std::get<1>(values_); }
  size_t size() const { return isComplex() ? complex().size() : real().size(); }

  bool operator==(const RealOrComplex &other) const { return values_ == other.values_; }
  bool operator!=(const RealOrComplex &other) const { return !(*this == other); }

private:
  std::variant<std::vector<T>, std::vector<std::complex<T>>> values_;
};

/* Puts a field in the state that means it has no value. A field whose type has no such state is
 * left alone. */
template <class T> void unset(T &) {}
template <class T> void unset(std::optional<T> &value) {
  value.reset();
}
inline void unset(float &value) {
  value = std::numeric_limits<float>::quiet_NaN();
}
inline void unset(double &value) {
  value = std::numeric_limits<double>::quiet_NaN();
}

/* Sets the fields of a library message by name. */
class Writer {
public:
  explicit Writer(fjage_MessageHeader *msg) : map_(fjage_Message_fields_(msg)) {}
  explicit Writer(fjage_Map *map) : map_(map) {}

  void put(const char *name, bool value) const { fjage_Map_setBool(map_, name, value); }
  template <class T, std::enable_if_t<IsWhole<T>, int> = 0>
  void put(const char *name, T value) const {
    if constexpr (FitsInt<T>) {
      fjage_Map_setInt(map_, name, static_cast<int32_t>(value));
    } else {
      if constexpr (std::is_unsigned_v<T> && sizeof(T) >= sizeof(int64_t)) {
        if (value > static_cast<T>(std::numeric_limits<int64_t>::max()))
          throw std::out_of_range(std::string(name) + ": the number is too large to send");
      }
      fjage_Map_setLong(map_, name, static_cast<int64_t>(value));
    }
  }
  template <class T, std::enable_if_t<std::is_enum_v<T>, int> = 0>
  void put(const char *name, T value) const {
    static_assert(HasNames<T>::value, "an enum value needs toString() and fromString()");
    fjage_Map_setString(map_, name, toString(value));
  }
  void put(const char *name, float value) const { fjage_Map_setDouble(map_, name, value); }
  void put(const char *name, double value) const { fjage_Map_setDouble(map_, name, value); }
  void put(const char *name, const char *value) const { fjage_Map_setString(map_, name, value); }
  void put(const char *name, const std::string &value) const {
    fjage_Map_setString(map_, name, value.c_str());
  }
  void put(const char *name, const std::vector<uint8_t> &values) const {
    fjage_Map_setBytes(map_, name, dataOf(values), values.size());
  }
  void put(const char *name, const std::vector<int32_t> &values) const {
    fjage_Map_setInts(map_, name, dataOf(values), values.size());
  }
  void put(const char *name, const std::vector<int64_t> &values) const {
    fjage_Map_setLongs(map_, name, dataOf(values), values.size());
  }
  void put(const char *name, const std::vector<float> &values) const {
    fjage_Map_setFloats(map_, name, dataOf(values), values.size());
  }
  void put(const char *name, const std::vector<double> &values) const {
    fjage_Map_setDoubles(map_, name, dataOf(values), values.size());
  }
  void put(const char *name, const RealOrComplex<float> &values) const {
    parts(name, values, fjage_Map_setFloats);
  }
  void put(const char *name, const RealOrComplex<double> &values) const {
    parts(name, values, fjage_Map_setDoubles);
  }
  void put(const char *name, const std::vector<std::string> &values) const {
    std::vector<fjage_String> pointers;
    for (const auto &value : values)
      pointers.push_back(value.c_str());
    fjage_Map_setStrings(map_, name, dataOf(pointers), pointers.size());
  }
  template <class T> void put(const char *name, const std::optional<T> &value) const {
    if (value)
      put(name, *value);
    else
      fjage_Map_setString(map_, name, nullptr);
  }

  void put(const char *name, const Map &value) const;
  void put(const char *name, const AgentID &value) const;

  /* For a field given with FJAGE_LIST(): held as a list, which is sent as a plain JSON array. */
  void putList(const char *name, const std::vector<int32_t> &values) const {
    fjage_Map_setIntList_(map_, name, dataOf(values), values.size());
  }
  void putList(const char *name, const std::vector<int64_t> &values) const {
    fjage_Map_setLongList_(map_, name, dataOf(values), values.size());
  }
  void putList(const char *name, const std::vector<float> &values) const {
    fjage_Map_setFloatList_(map_, name, dataOf(values), values.size());
  }
  void putList(const char *name, const std::vector<double> &values) const {
    fjage_Map_setDoubleList_(map_, name, dataOf(values), values.size());
  }
  template <class T> void putList(const char *name, const std::optional<T> &value) const {
    if (value)
      putList(name, *value);
    else
      fjage_Map_setString(map_, name, nullptr);
  }
  template <class T> void putList(const char *, const T &) const {
    static_assert(sizeof(T) == 0,
                  "FJAGE_LIST() is for a std::vector of int32_t, int64_t, float or double");
  }

private:
  /* std::complex<T> is laid out as two T, the real part first. */
  template <class T, class F>
  void parts(const char *name, const RealOrComplex<T> &values, F setter) const {
    if (!values.isComplex()) {
      setter(map_, name, dataOf(values.real()), values.real().size());
      return;
    }
    const auto &complex = values.complex();
    static const T none{};
    const T *data = complex.empty() ? &none : reinterpret_cast<const T *>(complex.data());
    setter(map_, name, data, 2 * complex.size());
    fjage_Map_setComplex(map_, name, true);
  }

  fjage_Map *map_;
};

/* Reads the fields of a library message by name. Each get() returns false and leaves `value` alone
   if the field is absent or of another type. */
class Reader {
public:
  explicit Reader(const fjage_MessageHeader *msg) : map_(fjage_Message_fields_(msg)) {}
  explicit Reader(const fjage_Map *map) : map_(map) {}

  bool get(const char *name, bool &value) const { return fjage_Map_getBool(map_, name, &value); }
  template <class T, std::enable_if_t<IsWhole<T>, int> = 0>
  bool get(const char *name, T &value) const {
    int64_t wide = 0;
    if (!fjage_Map_getLong(map_, name, &wide))
      return false;
    if constexpr (std::is_unsigned_v<T>) {
      if (wide < 0 || static_cast<uint64_t>(wide) > std::numeric_limits<T>::max())
        return false;
    } else {
      if (wide < std::numeric_limits<T>::min() || wide > std::numeric_limits<T>::max())
        return false;
    }
    value = static_cast<T>(wide);
    return true;
  }
  template <class T, std::enable_if_t<std::is_enum_v<T>, int> = 0>
  bool get(const char *name, T &value) const {
    static_assert(HasNames<T>::value, "an enum value needs toString() and fromString()");
    const char *text = fjage_Map_getString(map_, name);
    if (text == nullptr)
      return false;
    if (fromString(text, value))
      return true;
    fjage_warn_((std::string(name) + " has the unknown enum value " + text).c_str());
    return false;
  }
  bool get(const char *name, double &value) const {
    return fjage_Map_getDouble(map_, name, &value);
  }
  bool get(const char *name, float &value) const {
    double wide = 0;
    if (!fjage_Map_getDouble(map_, name, &wide))
      return false;
    value = static_cast<float>(wide);
    return true;
  }
  bool get(const char *name, std::string &value) const {
    const char *text = fjage_Map_getString(map_, name);
    if (text == nullptr)
      return false;
    value = text;
    return true;
  }
  bool get(const char *name, std::vector<uint8_t> &values) const {
    return array(values, name, fjage_Map_getBytes);
  }
  bool get(const char *name, std::vector<int32_t> &values) const {
    return array(values, name, fjage_Map_getInts);
  }
  bool get(const char *name, std::vector<int64_t> &values) const {
    return array(values, name, fjage_Map_getLongs);
  }
  bool get(const char *name, std::vector<float> &values) const {
    return isReal(name) && array(values, name, fjage_Map_getFloats);
  }
  bool get(const char *name, std::vector<double> &values) const {
    return isReal(name) && array(values, name, fjage_Map_getDoubles);
  }
  bool get(const char *name, RealOrComplex<float> &values) const {
    return parts(values, name, fjage_Map_getFloats);
  }
  bool get(const char *name, RealOrComplex<double> &values) const {
    return parts(values, name, fjage_Map_getDoubles);
  }
  bool get(const char *name, std::vector<std::string> &values) const {
    size_t count = 0;
    const fjage_String *found = fjage_Map_getStrings(map_, name, &count);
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

  bool get(const char *name, Map &value) const;
  bool get(const char *name, std::optional<AgentID> &value) const;

  /* A value by name, or empty if it is absent or of another type. */
  template <class T> std::optional<T> find(const char *name) const {
    std::optional<T> found;
    if constexpr (std::is_default_constructible_v<T>) {
      T value{};
      if (get(name, value))
        found = std::move(value);
    } else {
      get(name, found);
    }
    return found;
  }

  /* Reads a field of a received message, where a field that did not arrive is unset. */
  template <class T> void received(const char *name, T &value) const {
    if (!get(name, value))
      unset(value);
  }

private:
  bool isReal(const char *name) const {
    if (!fjage_Map_isComplex(map_, name))
      return true;
    fjage_warn_((std::string(name) + " is a complex array, but a real one was asked for").c_str());
    return false;
  }

  template <class T, class F>
  bool parts(RealOrComplex<T> &values, const char *name, F getter) const {
    size_t count = 0;
    const T *found = getter(map_, name, &count);
    if (found == nullptr)
      return false;
    if (!fjage_Map_isComplex(map_, name)) {
      values = std::vector<T>(found, found + count);
      return true;
    }
    std::vector<std::complex<T>> complex(count / 2);
    for (size_t i = 0; i < complex.size(); i++)
      complex[i] = std::complex<T>(found[2 * i], found[2 * i + 1]);
    values = std::move(complex);
    return true;
  }

  template <class T, class F> bool array(std::vector<T> &values, const char *name, F getter) const {
    size_t count = 0;
    const T *found = getter(map_, name, &count);
    if (found == nullptr)
      return false;
    values.assign(found, found + count);
    return true;
  }

  const fjage_Map *map_;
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
    throw std::invalid_argument("parameter " + param + ": the agent ID is not from a gateway");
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

using FloatArray = detail::RealOrComplex<float>;
using DoubleArray = detail::RealOrComplex<double>;

/*
 * Values held by name: all the parameters of an agent, or a map that a message or another map
 * holds. A value is any type that a message field can have, or a Map.
 */
class Map {
public:
  Map() : handle_(fjage_new_Map()) {}
  Map(const Map &other) : handle_(fjage_Map_copy(other.handle_.get())) {}
  Map(Map &&) noexcept = default;
  Map &operator=(const Map &other) {
    handle_.reset(fjage_Map_copy(other.handle_.get()));
    return *this;
  }
  Map &operator=(Map &&) noexcept = default;

  size_t size() const { return fjage_Map_size(handle_.get()); }

  std::vector<std::string> keys() const {
    std::vector<std::string> result;
    size_t count = fjage_Map_size(handle_.get());
    for (size_t i = 0; i < count; i++)
      result.emplace_back(fjage_Map_key(handle_.get(), i));
    return result;
  }

  bool contains(const std::string &key) const {
    return fjage_Map_getType(handle_.get(), key.c_str(), nullptr);
  }

  /* A value by name, or empty if it is absent or of another type. */
  template <class T> std::optional<T> get(const std::string &key) const {
    static_assert(!detail::IsOptional<T>::value,
                  "ask for the value type; the result is already optional");
    return detail::Reader(handle_.get()).find<T>(key.c_str());
  }

  template <class T> Map &set(const std::string &key, const T &value) {
    detail::Writer(handle_.get()).put(key.c_str(), value);
    return *this;
  }

private:
  friend class detail::Reader;
  friend class detail::Writer;
  friend class AgentID;
  friend class GenericMessage;

  explicit Map(fjage_Map *handle) : handle_(handle) {}

  std::unique_ptr<fjage_Map, detail::FreeMap> handle_;
};

namespace detail {

inline void Writer::put(const char *name, const Map &value) const {
  fjage_Map_setMap(map_, name, value.handle_.get());
}

inline bool Reader::get(const char *name, Map &value) const {
  const fjage_Map *found = fjage_Map_getMap(map_, name);
  if (found == nullptr)
    return false;
  value = Map(fjage_Map_copy(found));
  return true;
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
   * Parameters of the agent. T is bool, a whole-number type, float, double,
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

  /* All parameters of this agent, or all its indexed parameters at an index. */
  Map getAll(int32_t index = NO_INDEX) const {
    if (!handle_)
      throw std::invalid_argument("agent ID " + name_ + ": not from a gateway");
    int err = FJAGE_OK;
    Map all(fjage_AgentID_getAllIndexed(handle_.get(), index, &err));
    detail::check(err, "parameters of " + name_);
    return all;
  }

private:
  friend struct detail::Access;

  explicit AgentID(detail::AgentHandle handle)
      : name_(fjage_AgentID_getName(handle.get())), topic_(fjage_AgentID_isTopic(handle.get())),
        handle_(std::move(handle)) {}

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
 * An empty std::optional, or a float or double that is NaN, is unset, and is
 * not sent. A field missing from a received message is unset; one of a type
 * that cannot be unset keeps its initial value.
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

  /* The fully qualified fjåge class name. For a message received as its parent class, this is the
   * class it arrived as. */
  virtual const char *getClassName() const { return fjageClassName("org.arl.fjage.Message"); }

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

protected:
  const char *fjageClassName(const char *declared) const {
    return received_ ? fjage_Message_getClassName_(received_.get()) : declared;
  }

  static bool fjageIsChild(const Message &msg, const fjage_MessageHeader *arrived) {
    const char *name = fjage_Message_getClassName_(arrived);
    return name != nullptr && std::strcmp(name, msg.getClassName()) != 0;
  }

  static void fjageKeepChild(Message &msg, const fjage_MessageHeader *arrived) {
    if (fjageIsChild(msg, arrived))
      msg.received_ = std::shared_ptr<const fjage_MessageHeader>(
          static_cast<fjage_MessageHeader *>(fjage_Message_copy_(arrived)), detail::FreeMessage());
  }

private:
  friend struct detail::Access;
  friend class detail::Outgoing;

  /* The message as it arrived, kept when it is of a child class, so that sending it on keeps that
   * class and the fields this class does not have. */
  std::shared_ptr<const fjage_MessageHeader> received_;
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
    return detail::Reader(handle_.get()).find<T>(field.c_str());
  }

  template <class T> GenericMessage &set(const std::string &field, const T &value) {
    detail::Writer(handle_.get()).put(field.c_str(), value);
    return *this;
  }

  /* A copy of the fields other than the six common ones. */
  Map fields() const { return Map(fjage_Map_copy(fjage_Message_fields_(handle_.get()))); }

  /* The same message as a T, or empty if its class is neither T nor a child of T. */
  template <class T> std::optional<T> as() const {
    static_assert(std::is_base_of_v<Message, T> && !std::is_base_of_v<GenericMessage, T>,
                  "as() needs a message class defined with FJAGE_MESSAGE");
    if (!fjage_Message_isA_(handle_.get(), T::fjageType()))
      return std::nullopt;
    T typed;
    static_cast<Message &>(typed) = static_cast<const Message &>(*this);
    typed.fjageDecode(detail::Reader(handle_.get()));
    fjageKeepChild(typed, handle_.get());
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

  static AgentID adopt(fjage_AgentID *handle) { return AgentID(AgentHandle(handle)); }

  static Gateway borrow(fjage_Gateway *handle);

  static AgentID bind(fjage_Gateway *gw, const std::string &name, bool topic) {
    fjage_AgentID *handle = nullptr;
    if (gw != nullptr)
      handle =
          topic ? fjage_Gateway_topic(gw, name.c_str()) : fjage_Gateway_agent(gw, name.c_str());
    return handle == nullptr ? AgentID(name, topic) : adopt(handle);
  }

  static std::optional<AgentID> copy(const fjage_AgentID *borrowed) {
    fjage_AgentID *handle = fjage_AgentID_copy(borrowed);
    if (handle == nullptr)
      return std::nullopt;
    return adopt(handle);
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
      if (Message::fjageIsChild(msg, handle.get()))
        msg.received_ = std::shared_ptr<const fjage_MessageHeader>(handle.release(), FreeMessage());
      return std::optional<T>(std::move(msg));
    }
  }

  /* The same, for a library message that stays with its owner. */
  template <class T>
  static bool offer(const fjage_MessageHeader *borrowed,
                    const std::function<bool(const T &)> &filter) {
    if constexpr (std::is_same_v<T, GenericMessage>) {
      GenericMessage msg{MessageHandle(const_cast<fjage_MessageHeader *>(borrowed))};
      try {
        readCommon(msg, borrowed);
        bool wanted = filter(msg);
        (void)msg.handle_.release();
        return wanted;
      } catch (...) {
        (void)msg.handle_.release();
        throw;
      }
    } else {
      T msg;
      readCommon(msg, borrowed);
      msg.fjageDecode(Reader(borrowed));
      Message::fjageKeepChild(msg, borrowed);
      return filter(msg);
    }
  }
};

inline void Writer::put(const char *name, const AgentID &value) const {
  fjage_Map_setString(map_, name, value.toString().c_str());
}

inline bool Reader::get(const char *name, std::optional<AgentID> &value) const {
  fjage_AgentID *found = fjage_Map_getAgentID(map_, name);
  if (found == nullptr)
    return false;
  value = Access::adopt(found);
  return true;
}

/* A message in the form the library sends: the caller's own library message, or a temporary one
 * filled from it. */
class Outgoing {
public:
  Outgoing(const Message &msg, fjage_Gateway *gw, const fjage_AgentID *recipient = nullptr)
      : hdr_(msg.fjageHandle()) {
    if (hdr_ == nullptr) {
      own_.reset(static_cast<fjage_MessageHeader *>(
          msg.received_
              ? fjage_Message_copy_(msg.received_.get())
              : fjage_new_Message_(msg.getClassName(), static_cast<fjage_Performative>(msg.perf))));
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
    std::string what = "gateway to " + hostname + ":" + std::to_string(port);
    int err = FJAGE_OK;
    gw_ = fjage_new_Gateway(hostname.c_str(), port, &native, &err);
    detail::check(err, what);
  }

  /* A gateway that has been moved from behaves as a closed one. */
  Gateway(Gateway &&other) noexcept
      : gw_(std::exchange(other.gw_, nullptr)), owned_(other.owned_) {}
  Gateway &operator=(Gateway &&other) noexcept {
    if (this != &other) {
      release();
      gw_ = std::exchange(other.gw_, nullptr);
      owned_ = other.owned_;
    }
    return *this;
  }
  Gateway(const Gateway &) = delete;
  Gateway &operator=(const Gateway &) = delete;

  /* No other thread may be using the gateway. */
  ~Gateway() { release(); }

  /* Wakes every blocked call on the gateway. Those calls, and later ones, throw GatewayClosedError.
   * Returns once the messages already handed to a live connection are written, or after the
   * connect timeout. */
  void close() { fjage_Gateway_close(gw_); }

  void setTimeout(int32_t millis) {
    if (millis < -1)
      throw std::invalid_argument("setTimeout: " + std::to_string(millis) + " is not a timeout");
    fjage_Gateway_setTimeout(gw_, millis);
  }
  void setDirectoryTimeout(int32_t millis) {
    if (millis < -1)
      throw std::invalid_argument("setDirectoryTimeout: " + std::to_string(millis) +
                                  " is not a timeout");
    fjage_Gateway_setDirectoryTimeout(gw_, millis);
  }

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
  /* Returns false if there was no such subscription, or if the gateway is closed. */
  bool unsubscribe(const AgentID &topic) {
    Bound bound(gw_, topic);
    return bound.get() != nullptr && fjage_Gateway_unsubscribe(gw_, bound.get());
  }

  /* Empty if no agent provides the service. */
  std::optional<AgentID> agentForService(const std::string &service) const {
    int err = FJAGE_OK;
    detail::AgentHandle found(fjage_Gateway_agentForService(open(), service.c_str(), &err));
    detail::check(err, "agentForService");
    if (!found)
      return std::nullopt;
    return detail::Access::adopt(found.release());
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
    std::unique_ptr<char *, detail::Free> found(fjage_Gateway_services(open(), &count, &err));
    detail::check(err, "services");
    if (!found)
      return {};
    return std::vector<std::string>(found.get(), found.get() + count);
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

  /* Waits until the messages handed to the gateway so far are written to the connection. */
  bool drain(int32_t timeout = 5000) { return fjage_Gateway_drain(gw_, timeout); }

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

  /* The next message of class T that the filter accepts. The filter must not use the gateway. An
   * exception from the filter is thrown from here, and the message it was given is discarded. */
  template <class T = GenericMessage>
  std::optional<T>
  receiveIf(const std::function<bool(const typename detail::Same<T>::type &)> &filter,
            int32_t timeout = NON_BLOCKING) {
    int err = FJAGE_OK;
    Filtering<T> filtering{filter, nullptr};
    detail::MessageHandle msg(static_cast<fjage_MessageHeader *>(fjage_Gateway_receiveIf_(
        open(), T::fjageType(), &Gateway::runFilter<T>, &filtering, timeout, &err)));
    if (filtering.failure)
      std::rethrow_exception(filtering.failure);
    detail::check(err, "receiveIf");
    return detail::Access::take<T>(msg.release());
  }

private:
  friend struct detail::Access;

  Gateway(fjage_Gateway *borrowed, std::nullptr_t) : gw_(borrowed), owned_(false) {}

  void release() {
    if (owned_)
      fjage_free(gw_);
  }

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

  template <class T> struct Filtering {
    const std::function<bool(const T &)> &filter;
    std::exception_ptr failure;
  };

  /* An exception must not pass through the library, so it is kept for receiveIf() to throw.
   * Accepting the message ends the wait. */
  template <class T> static bool runFilter(const fjage_MessageHeader *candidate, void *context) {
    auto *filtering = static_cast<Filtering<T> *>(context);
    try {
      return detail::Access::offer<T>(candidate, filtering->filter);
    } catch (...) {
      filtering->failure = std::current_exception();
      return true;
    }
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

  static std::vector<AgentID> adoptAll(fjage_AgentID **list, size_t count) {
    std::unique_ptr<fjage_AgentID *, detail::Free> found(list);
    std::vector<AgentID> result;
    if (!found)
      return result;
    for (size_t i = 0; i < count; i++)
      result.push_back(detail::Access::adopt(fjage_AgentID_copy(found.get()[i])));
    return result;
  }

  fjage_Gateway *gw_ = nullptr;
  bool owned_ = true;
};

inline Gateway detail::Access::borrow(fjage_Gateway *handle) {
  return Gateway(handle, nullptr);
}

/*
 * For headers that build on this one, over C functions of their own that use the handles of
 * fjage.h. Not needed by a program that only uses the gateway.
 */
namespace native {

/* A Gateway for a handle that is owned elsewhere. It neither closes the connection nor releases the
 * handle when it goes out of scope, and must not be used once the handle's owner has released it.
 */
inline Gateway borrowGateway(fjage_Gateway *handle) {
  return detail::Access::borrow(handle);
}

/* A T from a library message of type T::fjageType(), which is released. Empty for a null pointer.
 */
template <class T = GenericMessage> std::optional<T> takeMessage(void *msg) {
  return detail::Access::take<T>(msg);
}

/* The library's struct for a message, for the length of a call to a C function. The struct points
 * into the message, so it is valid only while this object and the unchanged message both live.
 * `gw` is used only for a recipient that is not from a gateway, which is left out without it. */
class MessageStruct {
public:
  explicit MessageStruct(const Message &msg, fjage_Gateway *gw = nullptr) : out_(msg, gw) {}

  /* Null if the struct could not be made. */
  fjage_MessageHeader *get() const { return out_.get(); }

private:
  detail::Outgoing out_;
};

/* Does nothing for FJAGE_OK. For any other code, throws the exception that the gateway throws for
 * it, with `what` at the start of its text. */
inline void check(int err, const std::string &what) {
  detail::check(err, what);
}

} // namespace native

} // namespace fjage

/* ---- Message definition ------------------------------------------------- */

#define FJAGE_PICK_(a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17,    \
                    a18, a19, a20, a21, a22, a23, a24, a25, a26, a27, a28, a29, a30, a31, a32,     \
                    a33, a34, a35, a36, a37, a38, a39, a40, a41, a42, a43, a44, a45, a46, a47,     \
                    a48, a49, a50, a51, a52, a53, a54, a55, a56, a57, a58, a59, a60, a61, a62,     \
                    a63, a64, a65, name, ...)                                                      \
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
#define FJAGE_EACH_34_(F, perf, a, ...) F(a) FJAGE_EACH_33_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_35_(F, perf, a, ...) F(a) FJAGE_EACH_34_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_36_(F, perf, a, ...) F(a) FJAGE_EACH_35_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_37_(F, perf, a, ...) F(a) FJAGE_EACH_36_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_38_(F, perf, a, ...) F(a) FJAGE_EACH_37_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_39_(F, perf, a, ...) F(a) FJAGE_EACH_38_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_40_(F, perf, a, ...) F(a) FJAGE_EACH_39_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_41_(F, perf, a, ...) F(a) FJAGE_EACH_40_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_42_(F, perf, a, ...) F(a) FJAGE_EACH_41_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_43_(F, perf, a, ...) F(a) FJAGE_EACH_42_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_44_(F, perf, a, ...) F(a) FJAGE_EACH_43_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_45_(F, perf, a, ...) F(a) FJAGE_EACH_44_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_46_(F, perf, a, ...) F(a) FJAGE_EACH_45_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_47_(F, perf, a, ...) F(a) FJAGE_EACH_46_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_48_(F, perf, a, ...) F(a) FJAGE_EACH_47_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_49_(F, perf, a, ...) F(a) FJAGE_EACH_48_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_50_(F, perf, a, ...) F(a) FJAGE_EACH_49_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_51_(F, perf, a, ...) F(a) FJAGE_EACH_50_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_52_(F, perf, a, ...) F(a) FJAGE_EACH_51_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_53_(F, perf, a, ...) F(a) FJAGE_EACH_52_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_54_(F, perf, a, ...) F(a) FJAGE_EACH_53_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_55_(F, perf, a, ...) F(a) FJAGE_EACH_54_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_56_(F, perf, a, ...) F(a) FJAGE_EACH_55_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_57_(F, perf, a, ...) F(a) FJAGE_EACH_56_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_58_(F, perf, a, ...) F(a) FJAGE_EACH_57_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_59_(F, perf, a, ...) F(a) FJAGE_EACH_58_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_60_(F, perf, a, ...) F(a) FJAGE_EACH_59_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_61_(F, perf, a, ...) F(a) FJAGE_EACH_60_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_62_(F, perf, a, ...) F(a) FJAGE_EACH_61_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_63_(F, perf, a, ...) F(a) FJAGE_EACH_62_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_64_(F, perf, a, ...) F(a) FJAGE_EACH_63_(F, perf, __VA_ARGS__)
#define FJAGE_EACH_65_(F, perf, a, ...) F(a) FJAGE_EACH_64_(F, perf, __VA_ARGS__)

/* Applies F to each field name. The arguments are the performative and then up to 64 field names.
 */
#define FJAGE_EACH_(F, ...)                                                                        \
  FJAGE_PICK_(__VA_ARGS__, FJAGE_EACH_65_, FJAGE_EACH_64_, FJAGE_EACH_63_, FJAGE_EACH_62_,         \
              FJAGE_EACH_61_, FJAGE_EACH_60_, FJAGE_EACH_59_, FJAGE_EACH_58_, FJAGE_EACH_57_,      \
              FJAGE_EACH_56_, FJAGE_EACH_55_, FJAGE_EACH_54_, FJAGE_EACH_53_, FJAGE_EACH_52_,      \
              FJAGE_EACH_51_, FJAGE_EACH_50_, FJAGE_EACH_49_, FJAGE_EACH_48_, FJAGE_EACH_47_,      \
              FJAGE_EACH_46_, FJAGE_EACH_45_, FJAGE_EACH_44_, FJAGE_EACH_43_, FJAGE_EACH_42_,      \
              FJAGE_EACH_41_, FJAGE_EACH_40_, FJAGE_EACH_39_, FJAGE_EACH_38_, FJAGE_EACH_37_,      \
              FJAGE_EACH_36_, FJAGE_EACH_35_, FJAGE_EACH_34_, FJAGE_EACH_33_, FJAGE_EACH_32_,      \
              FJAGE_EACH_31_, FJAGE_EACH_30_, FJAGE_EACH_29_, FJAGE_EACH_28_, FJAGE_EACH_27_,      \
              FJAGE_EACH_26_, FJAGE_EACH_25_, FJAGE_EACH_24_, FJAGE_EACH_23_, FJAGE_EACH_22_,      \
              FJAGE_EACH_21_, FJAGE_EACH_20_, FJAGE_EACH_19_, FJAGE_EACH_18_, FJAGE_EACH_17_,      \
              FJAGE_EACH_16_, FJAGE_EACH_15_, FJAGE_EACH_14_, FJAGE_EACH_13_, FJAGE_EACH_12_,      \
              FJAGE_EACH_11_, FJAGE_EACH_10_, FJAGE_EACH_9_, FJAGE_EACH_8_, FJAGE_EACH_7_,         \
              FJAGE_EACH_6_, FJAGE_EACH_5_, FJAGE_EACH_4_, FJAGE_EACH_3_, FJAGE_EACH_2_,           \
              FJAGE_EACH_1_, unused)                                                               \
  (F, __VA_ARGS__)

#define FJAGE_FIRST_(first, ...) first
#define FJAGE_SECOND_(first, second, ...) second
#define FJAGE_JOIN_(a, b) a##b
#define FJAGE_JOINED_(a, b) FJAGE_JOIN_(a, b)

/* 1 for a field given with FJAGE_NAMED(), and 0 for a plain field name. */
#define FJAGE_NAMED_PROBE_(...) unused, 1
#define FJAGE_IS_NAMED_CHECK_(...) FJAGE_SECOND_(__VA_ARGS__)
#define FJAGE_IS_NAMED_(field) FJAGE_IS_NAMED_CHECK_(FJAGE_NAMED_PROBE_ field, 0, unused)

#define FJAGE_FOURTH_(first, second, third, fourth, ...) fourth

/* A field arrives as (field, sent), or as (field, sent, list) if it was given with FJAGE_LIST(). */
#define FJAGE_PUT_PLAIN_(field, sent) writer.put(sent, this->field);
#define FJAGE_PUT_LIST_(field, sent, list) writer.putList(sent, this->field);
#define FJAGE_PUT_AS_(...)                                                                         \
  FJAGE_FOURTH_(__VA_ARGS__, FJAGE_PUT_LIST_, FJAGE_PUT_PLAIN_, unused)(__VA_ARGS__)
#define FJAGE_GET_FIELD_(field, sent, ...) reader.received(sent, this->field);
#define FJAGE_GET_AS_(...) FJAGE_GET_FIELD_(__VA_ARGS__, unused)
#define FJAGE_PUT_0(field) FJAGE_PUT_AS_(field, #field)
#define FJAGE_GET_0(field) FJAGE_GET_AS_(field, #field)
#define FJAGE_PUT_1(named) FJAGE_PUT_AS_ named
#define FJAGE_GET_1(named) FJAGE_GET_AS_ named
#define FJAGE_PUT_(field) FJAGE_JOINED_(FJAGE_PUT_, FJAGE_IS_NAMED_(field))(field)
#define FJAGE_GET_(field) FJAGE_JOINED_(FJAGE_GET_, FJAGE_IS_NAMED_(field))(field)

/* In a field list, a field that is sent under another name than its own: FJAGE_NAMED(auto_, "auto")
 */
#define FJAGE_NAMED(field, sent) (field, sent)

/* In a field list, a std::vector of int32_t, int64_t, float or double that is always sent as a
 * plain JSON array: FJAGE_LIST(trace). An array of numbers is otherwise sent in a packed form,
 * which Java reads only into a primitive array such as int[], and not into a List<Integer> or a
 * Double[]. A list that is sent under another name is FJAGE_LIST(FJAGE_NAMED(auto_, "auto")). */
#define FJAGE_LIST_0(field) (field, #field, list)
#define FJAGE_LIST_NAMED_(field, sent) (field, sent, list)
#define FJAGE_LIST_1(named) FJAGE_LIST_NAMED_ named
#define FJAGE_LIST(field) FJAGE_JOINED_(FJAGE_LIST_, FJAGE_IS_NAMED_(field))(field)

#define FJAGE_MESSAGE_(T, PARENT, CLAZZ, ...)                                                      \
public:                                                                                            \
  T() {                                                                                            \
    this->perf = FJAGE_FIRST_(__VA_ARGS__, unused);                                                \
  }                                                                                                \
  const char *getClassName() const override {                                                      \
    return this->fjageClassName(CLAZZ);                                                            \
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
