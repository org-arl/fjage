/*
 * Tests of the C++ interface against a real fjåge master container, started
 * by the Gradle test `fjagersTest`. The port comes from FJAGE_TEST_PORT.
 */

#include <fjage.hpp>
#include <fjage/messages.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <thread>

using namespace fjage;

enum class Priority { NORMAL, HIGH };

static const char *toString(Priority value) {
  return value == Priority::HIGH ? "HIGH" : "NORMAL";
}

static bool fromString(const char *name, Priority &value) {
  for (Priority known : {Priority::NORMAL, Priority::HIGH}) {
    if (std::strcmp(name, toString(known)) != 0)
      continue;
    value = known;
    return true;
  }
  return false;
}

static const char *TEST_SERVICE = "org.arl.fjage.test.Services.TEST";

static int checks = 0;
static int failures = 0;

static bool check(bool passed, const char *what, const char *file, int line) {
  checks++;
  if (!passed) {
    failures++;
    std::cerr << file << ":" << line << ": failed: " << what << "\n";
  }
  return passed;
}

#define CHECK(cond) check(static_cast<bool>(cond), #cond, __FILE__, __LINE__)
#define REQUIRE(cond)                                                                              \
  do {                                                                                             \
    if (!check(static_cast<bool>(cond), #cond, __FILE__, __LINE__)) {                              \
      std::cerr << "cannot continue\n";                                                            \
      std::exit(1);                                                                                \
    }                                                                                              \
  } while (0)

template <class E, class F> static bool throws(F call) {
  try {
    call();
  } catch (const E &) {
    return true;
  } catch (...) {
  }
  return false;
}

#define THROWS(E, expr) CHECK(throws<E>([&] { (void)(expr); }))

struct SendMsgReq : Message {
  int32_t num = 0;
  int32_t type = 0;
  FJAGE_MESSAGE(SendMsgReq, "org.arl.fjage.test.SendMsgReq", Performative::REQUEST, num, type)
};

struct SendMsgRsp : Message {
  int32_t id = 0;
  int32_t kind = 0;
  FJAGE_MESSAGE(SendMsgRsp, "org.arl.fjage.test.SendMsgRsp", Performative::INFORM, id,
                FJAGE_NAMED(kind, "type"))
};

enum class Mode { IDLE, ACTIVE };

static const char *toString(Mode value) {
  return value == Mode::ACTIVE ? "org.arl.fjage.test.Mode.ACTIVE" : "org.arl.fjage.test.Mode.IDLE";
}

static bool fromString(const char *name, Mode &value) {
  for (Mode known : {Mode::IDLE, Mode::ACTIVE}) {
    if (std::strcmp(name, toString(known)) != 0)
      continue;
    value = known;
    return true;
  }
  return false;
}

struct StatusNtf : Message {
  int32_t count = -1;
  int64_t when = 0;
  float rssi = NAN;
  double level = 1.5;
  bool ok = true;
  std::optional<std::string> label;
  std::optional<std::vector<uint8_t>> data;
  std::vector<int32_t> counts;
  std::vector<int64_t> times;
  std::vector<float> samples;
  std::vector<double> levels;
  std::optional<std::vector<std::string>> names;
  Priority priority = Priority::NORMAL;
  std::optional<AgentID> link;
  std::optional<Mode> mode = Mode::IDLE;
  std::optional<bool> armed;
  std::optional<int32_t> retries = 3;
  std::optional<int64_t> timeout;
  FJAGE_MESSAGE(StatusNtf, "org.arl.fjage.test.StatusNtf", Performative::INFORM, count, when, rssi,
                level, ok, label, data, counts, times, samples, levels, names, priority, link, mode,
                armed, retries, timeout)
};

struct SignalNtf : Message {
  std::optional<FloatArray> signal;
  DoubleArray wide;
  FJAGE_MESSAGE(SignalNtf, "org.arl.fjage.test.SignalNtf", Performative::INFORM, signal, wide)
};

struct ListsMsg : Message {
  std::vector<int32_t> hops;
  std::optional<std::vector<int64_t>> times;
  std::vector<float> gain;
  std::optional<std::vector<double>> location;
  std::optional<std::string> summary;
  FJAGE_MESSAGE(ListsMsg, "org.arl.fjage.test.ListsMsg", Performative::REQUEST, FJAGE_LIST(hops),
                FJAGE_LIST(times), FJAGE_LIST(FJAGE_NAMED(gain, "gains")), FJAGE_LIST(location),
                summary)
};

struct RealSignalNtf : Message {
  std::optional<std::vector<float>> signal;
  FJAGE_MESSAGE(RealSignalNtf, "org.arl.fjage.test.SignalNtf", Performative::INFORM, signal)
};

struct DetailedStatusNtf : StatusNtf {
  int32_t detail = 0;
  FJAGE_CHILD_MESSAGE(DetailedStatusNtf, StatusNtf, "org.arl.fjage.test.DetailedStatusNtf",
                      Performative::INFORM, detail)
};

struct EmptyNtf : Message {
  FJAGE_MESSAGE(EmptyNtf, "org.arl.fjage.test.TestCompleteNtf", Performative::INFORM)
};

static std::string tempFile() {
  auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  auto name = "fjage-cpp-test-" + std::to_string(stamp) + ".bin";
  return (std::filesystem::temp_directory_path() / name).string();
}

static int port() {
  const char *text = std::getenv("FJAGE_TEST_PORT");
  return text == nullptr ? 5082 : std::atoi(text);
}

template <class C, class V> static bool contains(const C &items, const V &wanted) {
  return std::find(items.begin(), items.end(), wanted) != items.end();
}

static void testOptions() {
  Options options;
  CHECK(options.queueSize == 256);
  CHECK(options.sendQueueSize == 256);
  CHECK(options.reconnect);
  CHECK(options.reconnectDelay == 1000);
  CHECK(options.connectTimeout == 10000);
  CHECK(options.timeout == 1000);
  CHECK(options.directoryTimeout == 6000);
  CHECK(!options.credentials);
  CHECK(!options.failFast);

  setLogLevel(FJAGE_LOG_OFF);
  THROWS(ConnectionFailedError, Gateway("localhost", 1));
  THROWS(FjageError, Gateway("localhost", 1));
  THROWS(std::runtime_error, Gateway("localhost", 1));
  THROWS(std::invalid_argument, Gateway("localhost", -1));
  setLogLevel(FJAGE_LOG_WARN);

  options.timeout = 100;
  Gateway gw("localhost", port(), options);
  auto start = std::chrono::steady_clock::now();
  CHECK(!gw.receive(DEFAULT_TIMEOUT));
  auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - start);
  CHECK(waited.count() >= 90 && waited.count() < 900);

  Gateway moved(std::move(gw));
  CHECK(moved.getAgentID().getName().size() == 40);
  setLogLevel(FJAGE_LOG_OFF);
  THROWS(GatewayClosedError, gw.getAgentID());
  CHECK(!gw.send(Message(AgentID("echo"), Performative::REQUEST)));
  THROWS(GatewayClosedError, gw.receive());
  THROWS(GatewayClosedError, gw.agents());
  gw.close();
  gw.flush();
  CHECK(!gw.drain(0));

  AgentID shell = moved.agent("shell");
  CHECK(moved.send(Message(moved.topic("t"), Performative::INFORM)));
  CHECK(moved.drain());
  moved.close();
  CHECK(!moved.drain());
  moved.close();
  CHECK(moved.getAgentID().getName().size() == 40);
  THROWS(GatewayClosedError, moved.receive(100));
  THROWS(GatewayClosedError, moved.agents());
  THROWS(GatewayClosedError, moved.agentForService(Services::SHELL));
  THROWS(GatewayClosedError, moved.canLocateAgent(shell));
  THROWS(GatewayClosedError, moved.request(Message(shell, Performative::REQUEST), 100));
  THROWS(GatewayClosedError, shell.request(Message(Performative::REQUEST), 100));
  THROWS(GatewayClosedError, shell.get<int32_t>("x"));
  THROWS(FjageError, shell.set("x", 1));
  CHECK(!moved.send(Message(shell, Performative::REQUEST)));
  CHECK(!shell.send(Message(Performative::REQUEST)));
  CHECK(!moved.subscribe(moved.topic("t")));
  CHECK(!moved.unsubscribe(moved.topic("t")));
  moved.flush();
  setLogLevel(FJAGE_LOG_WARN);
}

static void testDirectory(Gateway &gw) {
  AgentID me = gw.getAgentID();
  CHECK(me.getName().rfind("gateway-", 0) == 0);
  CHECK(me.getName().size() == 40);
  CHECK(!me.isTopic());

  auto agents = gw.agents();
  CHECK(contains(agents, AgentID("shell")));
  CHECK(contains(agents, me));

  auto services = gw.services();
  CHECK(contains(services, std::string(TEST_SERVICE)));
  CHECK(contains(services, std::string(Services::SHELL)));

  auto shell = gw.agentForService(Services::SHELL);
  REQUIRE(shell);
  CHECK(shell->getName() == "shell");
  CHECK(gw.canLocateAgent(*shell));
  CHECK(gw.canLocateAgent(AgentID("shell")));
  CHECK(gw.canLocateAgent(me));

  CHECK(!gw.agentForService("no.such.Service"));
  CHECK(!gw.canLocateAgent(gw.agent("nobody")));
  CHECK(gw.agentsForService(TEST_SERVICE).size() == 2);
  CHECK(gw.agentsForService("no.such.Service").empty());

  CHECK(gw.topic("news").isTopic());
  CHECK(gw.topic("news").toString() == "#news");
  CHECK(gw.topic("news") != gw.agent("news"));
  AgentID weather = gw.agent("weather");
  CHECK(gw.topicForAgent(weather).getName() == "weather__ntf");
  CHECK(gw.topicForAgent(AgentID("weather"), "data").getName() == "weather__data__ntf");
  CHECK(gw.topicForAgent(weather, "data").isTopic());
}

static void testShell(Gateway &gw) {
  auto shell = gw.agentForService(Services::SHELL);
  REQUIRE(shell);

  ShellExecReq exec;
  CHECK(exec.perf == Performative::REQUEST);
  CHECK(exec.messageID.size() == 36);
  CHECK(exec.messageID != ShellExecReq().messageID);
  exec.recipient = shell;
  exec.command = "ps";
  auto rsp = gw.request<Message>(exec, 5000);
  REQUIRE(rsp);
  CHECK(rsp->perf == Performative::AGREE);
  CHECK(std::string(toString(rsp->perf)) == "AGREE");
  CHECK(rsp->inReplyTo == exec.messageID);
  REQUIRE(rsp->sender);
  CHECK(rsp->sender->getName() == "shell");
  CHECK(rsp->recipient == gw.getAgentID());

  std::string filename = tempFile();
  std::vector<uint8_t> contents(256);
  for (size_t i = 0; i < contents.size(); i++)
    contents[i] = static_cast<uint8_t>(i);

  PutFileReq put;
  put.filename = filename;
  put.contents = contents;
  auto any = *shell << put;
  REQUIRE(any);
  CHECK(any->perf == Performative::AGREE);
  CHECK(std::string(any->getClassName()) == "org.arl.fjage.Message");
  CHECK(!any->as<GetFileRsp>());

  GetFileReq get;
  get.filename = filename;
  auto file = shell->request<GetFileRsp>(get);
  REQUIRE(file);
  CHECK(file->contents == contents);
  CHECK(file->filename == filename);
  CHECK(!file->directory);
  CHECK(file->perf == Performative::INFORM);
  CHECK(std::string(file->getClassName()) == "org.arl.fjage.shell.GetFileRsp");

  get.offset = 10;
  get.length = 4;
  any = shell->request(get);
  REQUIRE(any);
  CHECK(std::string(any->getClassName()) == "org.arl.fjage.shell.GetFileRsp");
  CHECK(any->get<int64_t>("offset") == 10);
  CHECK(any->get<std::vector<uint8_t>>("contents") == std::vector<uint8_t>({10, 11, 12, 13}));
  file = any->as<GetFileRsp>();
  REQUIRE(file);
  CHECK(file->offset == 10 && file->contents && file->contents->size() == 4);
  CHECK(file->sender && file->sender->getName() == "shell");

  setLogLevel(FJAGE_LOG_ERROR);
  THROWS(ProtocolError, shell->request<GetFileRsp>(exec, 2000));
  THROWS(std::invalid_argument, shell->request(exec, -5));
  THROWS(std::invalid_argument, gw.receive(-5));
  setLogLevel(FJAGE_LOG_WARN);

  DeleteFileReq del;
  del.filename = filename;
  rsp = shell->request<Message>(del, 5000);
  CHECK(rsp && rsp->perf == Performative::AGREE);
  setLogLevel(FJAGE_LOG_ERROR);
  rsp = shell->request<Message>(get, 5000);
  setLogLevel(FJAGE_LOG_WARN);
  CHECK(rsp && rsp->perf != Performative::INFORM);
}

static void testParameters(Gateway &gw) {
  AgentID server = gw.agent("S");
  CHECK(server.get<int32_t>("x") == 1);
  CHECK(server.get<int64_t>("x") == 1);
  CHECK(server.get<double>("x") == 1.0);
  CHECK(server.get<std::string>("s") == std::string("xxx"));
  CHECK(server.get<int32_t>("y", 1) == 3);

  Map all = server.getAll();
  CHECK(all.size() >= 3 && !all.contains("nothing"));
  std::string x, text;
  for (const auto &key : all.keys()) {
    std::string name = key.substr(key.rfind('.') + 1);
    if (name == "x")
      x = key;
    if (name == "s")
      text = key;
  }
  CHECK(all.contains(x) && all.get<int32_t>(x) == 1);
  CHECK(all.get<std::string>(text) == std::string("xxx"));
  CHECK(!all.get<int32_t>(text));
  CHECK(x.find('.') != std::string::npos);
  CHECK(all.contains("x") && all.get<int32_t>("x") == 1);
  CHECK(all.get<std::string>("s") == std::string("xxx"));

  Map inner;
  inner.set("depth", 30).set("site", "reef");
  Map outer;
  outer.set("where", inner).set("fix", std::vector<double>{1.5, 2.5});
  inner.set("depth", 31);
  auto held = outer.get<Map>("where");
  REQUIRE(held);
  CHECK(held->get<int32_t>("depth") == 30 && held->get<std::string>("site") == std::string("reef"));
  Map copy = outer;
  CHECK(copy.size() == 2 &&
        copy.get<std::vector<double>>("fix") == std::vector<double>({1.5, 2.5}));
  outer.set("wide", 5000000000L).set("small", static_cast<unsigned short>(7));
  CHECK(outer.get<long long>("wide") == 5000000000LL);
  /* long is 64 bits on Linux and macOS, and 32 bits on Windows, where the value does not fit */
  if (sizeof(long) == 8)
    CHECK(outer.get<long>("wide") == static_cast<long>(5000000000LL));
  else
    CHECK(!outer.get<long>("wide"));
  CHECK(outer.get<unsigned short>("small") == 7 && outer.get<long>("small") == 7);
  CHECK(!outer.get<int16_t>("wide") && !outer.get<uint32_t>("wide") && !outer.get<int32_t>("wide"));
  outer.set("below", -1).set("perf", Performative::AGREE).set("priority", Priority::HIGH);
  CHECK(!outer.get<uint32_t>("below") && outer.get<int8_t>("below") == -1);
  CHECK(outer.get<Performative>("perf") == Performative::AGREE);
  CHECK(outer.get<std::string>("perf") == std::string("AGREE"));
  CHECK(outer.get<Priority>("priority") == Priority::HIGH);
  CHECK(outer.get<std::string>("priority") == std::string("HIGH"));
  CHECK(!outer.get<Priority>("perf") && !outer.get<Priority>("below"));
  outer.set("link", AgentID("shell")).set("feed", AgentID("news", true));
  CHECK(outer.get<AgentID>("link") == AgentID("shell"));
  CHECK(outer.get<AgentID>("feed") == AgentID("news", true));
  CHECK(!outer.get<AgentID>("missing"));
  outer.set("small", std::optional<int32_t>());
  CHECK(!outer.contains("small"));
  GenericMessage carrier;
  carrier.set("where", inner).set("count", 7);
  CHECK(carrier.get<Map>("where")->get<int32_t>("depth") == 31);
  CHECK(carrier.fields().size() == 2 && carrier.fields().get<int32_t>("count") == 7);

  CHECK(server.set("a", 42) == 42);
  CHECK(server.get<int32_t>("a") == 42);
  CHECK(server.set("a", 0) == 0);
  CHECK(server.set("s", "yyy", 1) == std::string("yyy"));
  CHECK(server.get<std::string>("s", 1) == std::string("yyy"));
  CHECK(server.set("s", std::string("yyy"), 1) == std::string("yyy"));
  CHECK(server.set("b", -32.876) == -32.876);
  CHECK(server.get<double>("b") == -32.876);
  CHECK(server.set("b", 42.0f) == 42.0f);

  setLogLevel(FJAGE_LOG_ERROR);
  THROWS(ParameterUnavailableError, server.get<int32_t>("k"));
  THROWS(ParameterUnavailableError, server.set("k", 1));
  THROWS(ProtocolError, server.get<int32_t>("s"));
  THROWS(ProtocolError, server.get<std::vector<int32_t>>("s"));
  THROWS(std::invalid_argument, AgentID("S").get<int32_t>("x"));
  THROWS(std::invalid_argument, AgentID("S").set("a", 1));
  THROWS(std::invalid_argument, AgentID("S").request(Message(Performative::REQUEST)));
  CHECK(!AgentID("S").send(Message(Performative::REQUEST)));
  THROWS(std::invalid_argument, gw.setTimeout(-5));
  THROWS(std::invalid_argument, gw.setDirectoryTimeout(-5));
  gw.setTimeout(200);
  THROWS(FjageTimeoutError, gw.agent("nobody").get<int32_t>("x"));
  gw.setTimeout(1000);
  setLogLevel(FJAGE_LOG_WARN);

  AgentID modes = gw.agent("mode");
  CHECK(modes.get<std::string>("priority") == "NORMAL");
  CHECK(modes.get<Priority>("priority") == Priority::NORMAL);
  CHECK(modes.get<Mode>("mode") == Mode::IDLE);
}

static void testCustomMessages(Gateway &gw) {
  AgentID echo = gw.agent("echo");
  gw.flush();

  SendMsgReq req;
  req.num = 3;
  req.type = 1;
  CHECK(echo.send(req));
  for (int i = 1; i <= 3; i++) {
    auto rsp = gw.receive<SendMsgRsp>(5000);
    REQUIRE(rsp);
    CHECK(rsp->id == i && rsp->kind == 1);
    CHECK(rsp->inReplyTo == req.messageID);
    CHECK(rsp->sender && rsp->sender->getName() == "echo");
  }
  gw.flush();

  SendMsgReq second;
  second.num = 2;
  second.recipient = AgentID("echo");
  CHECK(gw.send(second));
  auto wanted = gw.receiveIf<SendMsgRsp>([](const SendMsgRsp &rsp) { return rsp.id == 2; }, 5000);
  REQUIRE(wanted);
  CHECK(wanted->id == 2);
  auto first = gw.receiveReply<SendMsgRsp>(second, 5000);
  REQUIRE(first);
  CHECK(first->id == 1);
  auto left = gw.receiveReply<Message>(second.messageID, 5000);
  REQUIRE(left);
  CHECK(left->perf == Performative::AGREE);
  CHECK(!gw.receiveReply(second));

  CHECK(echo.send(second));
  auto generic =
      gw.receiveIf([](const GenericMessage &msg) { return msg.get<int32_t>("id") == 2; }, 5000);
  REQUIRE(generic);
  CHECK(std::string(generic->getClassName()) == "org.arl.fjage.test.SendMsgRsp");
  CHECK(generic->sender && generic->sender->getName() == "echo");
  bool thrown = false;
  try {
    gw.receiveIf<SendMsgRsp>([](const SendMsgRsp &) -> bool { throw std::runtime_error("filter"); },
                             5000);
  } catch (const std::runtime_error &ex) {
    thrown = std::string(ex.what()) == "filter";
  }
  CHECK(thrown);
  gw.flush();

  /* the sender of a received message can be asked directly */
  req.num = 1;
  REQUIRE(echo.send(req));
  auto rsp = gw.receive<SendMsgRsp>(5000);
  REQUIRE(rsp && rsp->sender);
  CHECK(rsp->sender->send(req));
  CHECK(gw.receive<SendMsgRsp>(5000));
  gw.flush();

  setLogLevel(FJAGE_LOG_OFF);
  CHECK(!gw.send(SendMsgReq()));
  CHECK(!AgentID("echo").send(req));
  setLogLevel(FJAGE_LOG_WARN);
}

static void testBetweenGateways(Gateway &gw) {
  Gateway other("localhost", port());
  /* the master answers a connection in order, so this answer means it knows the other gateway */
  other.services();
  AgentID toOther = gw.agent(other.getAgentID().getName());

  StatusNtf sent;
  sent.count = 3;
  sent.when = 1234567890123;
  sent.rssi = -4.5f;
  sent.level = 2.5;
  sent.ok = false;
  sent.label = "hello";
  sent.data = std::vector<uint8_t>{1, 2, 255};
  sent.counts = {-1, 2};
  sent.times = {1234567890123};
  sent.samples = {1.5f, -2.5f};
  sent.levels = {0.1};
  sent.names = std::vector<std::string>{"a", "bc"};
  sent.priority = Priority::HIGH;
  sent.link = gw.getAgentID();
  sent.mode = Mode::ACTIVE;
  sent.armed = false;
  sent.retries = 7;
  sent.timeout = 1234567890123;
  CHECK(toOther.send(sent));
  auto ntf = other.receive<StatusNtf>(5000);
  REQUIRE(ntf);
  CHECK(ntf->count == 3 && ntf->when == 1234567890123 && ntf->rssi == -4.5f && ntf->level == 2.5 &&
        !ntf->ok);
  CHECK(ntf->label == std::string("hello"));
  CHECK(ntf->data == sent.data);
  CHECK(ntf->counts == sent.counts);
  CHECK(ntf->times == sent.times);
  CHECK(ntf->samples == sent.samples);
  CHECK(ntf->levels == sent.levels);
  CHECK(ntf->names == sent.names);
  CHECK(ntf->priority == Priority::HIGH);
  CHECK(ntf->mode == Mode::ACTIVE && ntf->armed == false && ntf->retries == 7);
  CHECK(ntf->timeout == 1234567890123);
  REQUIRE(ntf->link);
  CHECK(ntf->link == gw.getAgentID());
  StatusNtf answer;
  answer.count = 4;
  CHECK(ntf->link->send(answer));
  auto echoed = gw.receive<StatusNtf>(5000);
  CHECK(echoed && echoed->count == 4);
  CHECK(ntf->sender == gw.getAgentID());
  CHECK(ntf->messageID == sent.messageID);
  CHECK(std::string(ntf->getClassName()) == "org.arl.fjage.test.StatusNtf");

  /* an array of float or double is real or complex */
  SignalNtf signal;
  signal.signal = FloatArray(std::vector<std::complex<float>>{{1, 2}, {3, 4}});
  signal.wide = std::vector<double>{5, 6};
  CHECK(toOther.send(signal));
  auto heard = other.receive<SignalNtf>(5000);
  REQUIRE(heard);
  REQUIRE(heard->signal && heard->signal->isComplex());
  CHECK(heard->signal->size() == 2 && heard->signal->complex()[1] == std::complex<float>(3, 4));
  const std::vector<double> wide{5, 6};
  CHECK(!heard->wide.isComplex() && heard->wide.real() == wide);
  CHECK(heard->wide == signal.wide && heard->signal == signal.signal);
  THROWS(std::bad_variant_access, heard->wide.complex());
  CHECK(toOther.send(signal));
  auto asReal = other.receive<RealSignalNtf>(5000);
  CHECK(asReal && !asReal->signal);
  signal.signal = FloatArray(std::vector<float>{7, 8});
  CHECK(toOther.send(signal));
  asReal = other.receive<RealSignalNtf>(5000);
  const std::vector<float> narrow{7, 8};
  CHECK(asReal && asReal->signal == narrow);

  /* a field that is not sent keeps its initial value, unless it can be unset */
  StatusNtf bare;
  bare.count = 9;
  CHECK(bare.mode == Mode::IDLE && bare.retries == 3);
  bare.mode.reset();
  bare.retries.reset();
  CHECK(toOther.send(bare));
  ntf = other.receive<StatusNtf>(5000);
  REQUIRE(ntf);
  CHECK(ntf->count == 9 && std::isnan(ntf->rssi) && ntf->level == 1.5 && ntf->ok);
  CHECK(!ntf->label && !ntf->data && !ntf->names);
  CHECK(ntf->priority == Priority::NORMAL && !ntf->link);
  CHECK(!ntf->mode && !ntf->armed && !ntf->retries && !ntf->timeout);

  /* a child class is also given to a caller who asks for its parent */
  DetailedStatusNtf detailed;
  detailed.count = 5;
  detailed.detail = 8;
  CHECK(toOther.send(detailed));
  auto child = other.receive<DetailedStatusNtf>(5000);
  REQUIRE(child);
  CHECK(child->count == 5 && child->detail == 8);
  CHECK(toOther.send(detailed));
  ntf = other.receive<StatusNtf>(5000);
  REQUIRE(ntf);
  CHECK(ntf->count == 5);

  /* received as its parent, it keeps its own class and fields when sent on */
  CHECK(std::string(ntf->getClassName()) == "org.arl.fjage.test.DetailedStatusNtf");
  ntf->count = 6;
  CHECK(toOther.send(*ntf));
  child = other.receive<DetailedStatusNtf>(5000);
  CHECK(child && child->count == 6 && child->detail == 8);
  detailed.label = "x";
  CHECK(toOther.send(detailed));
  ntf = other.receive<StatusNtf>(5000);
  REQUIRE(ntf);
  CHECK(ntf->label == std::string("x"));
  ntf->label.reset();
  CHECK(toOther.send(*ntf));
  child = other.receive<DetailedStatusNtf>(5000);
  CHECK(child && !child->label && child->detail == 8);
  detailed.label.reset();
  CHECK(std::string(StatusNtf().getClassName()) == "org.arl.fjage.test.StatusNtf");

  CHECK(toOther.send(bare));
  CHECK(!other.receive<DetailedStatusNtf>(500));
  CHECK(toOther.send(detailed));
  auto any = other.receive<DetailedStatusNtf>(5000);
  CHECK(any && any->detail == 8);
  auto parent = other.receive(5000);
  REQUIRE(parent);
  CHECK(!parent->as<DetailedStatusNtf>());
  CHECK(parent->as<StatusNtf>() && parent->as<StatusNtf>()->count == 9);
  CHECK(parent->as<Message>());

  /* a message of a class with no C++ class */
  GenericMessage msg(toOther, Performative::INFORM);
  msg.set("flag", true)
      .set("count", 7)
      .set("when", int64_t(1234567890123))
      .set("ratio", 0.25)
      .set("text", "hello");
  msg.set("bytes", std::vector<uint8_t>{9, 8});
  msg.set("ints", std::vector<int32_t>{1, 2, 3});
  msg.set("longs", std::vector<int64_t>{5});
  msg.set("floats", std::vector<float>{0.5f});
  msg.set("doubles", std::vector<double>{0.25, 0.5});
  msg.set("strings", std::vector<std::string>{"a", "bc"});
  msg.set("none", std::vector<int32_t>{});
  CHECK(msg.get<int32_t>("count") == 7);
  CHECK(gw.send(msg));
  CHECK(msg.get<int32_t>("count") == 7);

  auto got = other.receive(5000);
  REQUIRE(got);
  CHECK(std::string(got->getClassName()) == "org.arl.fjage.GenericMessage");
  CHECK(got->perf == Performative::INFORM);
  CHECK(got->messageID == msg.messageID);
  CHECK(got->get<bool>("flag") == true);
  CHECK(got->get<int32_t>("count") == 7);
  CHECK(got->get<int64_t>("when") == 1234567890123);
  CHECK(got->get<double>("ratio") == 0.25);
  CHECK(got->get<float>("ratio") == 0.25f);
  CHECK(got->get<std::string>("text") == std::string("hello"));
  CHECK(got->get<std::vector<uint8_t>>("bytes") == std::vector<uint8_t>({9, 8}));
  CHECK(got->get<std::vector<int32_t>>("ints") == std::vector<int32_t>({1, 2, 3}));
  CHECK(got->get<std::vector<int64_t>>("longs") == std::vector<int64_t>({5}));
  CHECK(got->get<std::vector<float>>("floats") == std::vector<float>({0.5f}));
  CHECK(got->get<std::vector<double>>("doubles") == std::vector<double>({0.25, 0.5}));
  CHECK(got->get<std::vector<std::string>>("strings") == std::vector<std::string>({"a", "bc"}));
  auto none = got->get<std::vector<int32_t>>("none");
  CHECK(none && none->empty());
  CHECK(!got->get<int32_t>("text"));
  CHECK(!got->get<int32_t>("missing"));
  CHECK(!got->get<std::string>("count"));
  CHECK(!got->get<std::vector<int32_t>>("text"));

  /* a received message can be changed and sent back to its sender */
  got->set("text", "changed");
  got->recipient = got->sender;
  got->messageID = "";
  CHECK(other.send(*got));
  GenericMessage kept = std::move(*got);
  CHECK(kept.get<std::string>("text") == std::string("changed"));
  auto back = gw.receive(5000);
  REQUIRE(back);
  CHECK(back->get<std::string>("text") == std::string("changed"));
  CHECK(back->get<std::vector<int32_t>>("ints") == std::vector<int32_t>({1, 2, 3}));
  CHECK(back->messageID.size() == 36);
  CHECK(back->sender == other.getAgentID());

  /* a reply */
  Message reply(*back, Performative::AGREE);
  CHECK(reply.recipient == other.getAgentID() && reply.inReplyTo == back->messageID);
  CHECK(gw.send(reply));
  auto agreed = other.receiveReply<Message>(*back, 5000);
  CHECK(agreed && agreed->perf == Performative::AGREE);

  CHECK(toOther.send(EmptyNtf()));
  CHECK(other.receive<EmptyNtf>(5000));
  CHECK(!other.receive());
}

static void testLists(Gateway &gw) {
  AgentID lists = gw.agent("lists");
  ListsMsg req;
  req.hops = {1, 2, 3};
  req.times = std::vector<int64_t>{5000000000};
  req.gain = {0.5f, 1.5f};
  req.location = std::vector<double>{1.25, -2.5};
  auto rsp = lists.request<ListsMsg>(req, 5000);
  REQUIRE(rsp);
  CHECK(rsp->summary == "[1, 2, 3] [5000000000] [0.5, 1.5] [1.25, -2.5]");
  CHECK(rsp->hops == req.hops);
  CHECK(rsp->times == req.times);
  CHECK(rsp->gain == req.gain);
  CHECK(rsp->location == req.location);

  ListsMsg unknown;
  unknown.gain = {std::nanf(""), 1.5f};
  unknown.location = std::vector<double>{1.25, std::nan(""), -2.5};
  rsp = lists.request<ListsMsg>(unknown, 5000);
  REQUIRE(rsp);
  CHECK(rsp->summary == "[] null [null, 1.5] [1.25, null, -2.5]");
  CHECK(rsp->gain.size() == 2 && std::isnan(rsp->gain[0]) && rsp->gain[1] == 1.5f);
  REQUIRE(rsp->location && rsp->location->size() == 3);
  CHECK(std::isnan((*rsp->location)[1]));
  CHECK((*rsp->location)[0] == 1.25 && (*rsp->location)[2] == -2.5);

  rsp = lists.request<ListsMsg>(ListsMsg(), 5000);
  REQUIRE(rsp);
  CHECK(rsp->summary == "[] null [] null");
  CHECK(rsp->hops.empty() && !rsp->times);
}

static void testRefusals(Gateway &gw) {
  setLogLevel(FJAGE_LOG_OFF);
  auto shell = gw.agentForService(Services::SHELL);
  REQUIRE(shell);
  ShellExecReq exec;
  exec.recipient = shell;
  exec.command = "caf\xe9";
  CHECK(!gw.send(exec));
  THROWS(std::invalid_argument, gw.request(exec, 500));
  THROWS(std::invalid_argument, shell->set("x", std::string("caf\xe9")));
  setLogLevel(FJAGE_LOG_WARN);

  Map map;
  map.set("small", std::numeric_limits<uint64_t>::max() / 2);
  CHECK(map.get<int64_t>("small") == std::numeric_limits<int64_t>::max());
  THROWS(std::out_of_range, map.set("large", std::numeric_limits<uint64_t>::max()));
  CHECK(!map.contains("large"));

  THROWS(AuthFailureError, native::check(FJAGE_ERR_AUTH_FAILURE, "request"));
  THROWS(FjageError, native::check(FJAGE_ERR_AUTH_FAILURE, "request"));
}

static void testTopics(Gateway &gw) {
  AgentID publisher = gw.agent("pub");
  AgentID topic = gw.topic("test-topic");
  CHECK(!gw.unsubscribe(topic));
  CHECK(publisher.set("tick", true) == true);
  CHECK(publisher.get<bool>("tick") == true);
  CHECK(!gw.receive(1200));

  CHECK(gw.subscribe(topic));
  auto ntf = gw.receive(3000);
  REQUIRE(ntf);
  CHECK(ntf->recipient == topic);
  CHECK(ntf->recipient->isTopic());
  auto temperature = ntf->get<double>("temperature");
  CHECK(temperature && *temperature >= 0 && *temperature <= 100);

  CHECK(gw.unsubscribe(AgentID("test-topic", true)));
  CHECK(!gw.unsubscribe(topic));
  std::this_thread::sleep_for(std::chrono::milliseconds(700));
  gw.flush();
  CHECK(!gw.receive(1200));
  CHECK(publisher.set("tick", false) == false);
}

static void testCloseWakesBlockedCalls() {
  Gateway gw("localhost", port());
  bool closed = false;
  std::thread waiter(
      [&] { closed = throws<GatewayClosedError>([&] { gw.receive(Gateway::BLOCKING); }); });
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  setLogLevel(FJAGE_LOG_ERROR);
  gw.close();
  waiter.join();
  setLogLevel(FJAGE_LOG_WARN);
  CHECK(closed);
}

static void testNative(Gateway &gw) {
  int err = FJAGE_OK;
  fjage_Gateway *handle = fjage_new_Gateway("localhost", port(), nullptr, &err);
  REQUIRE(handle != nullptr);
  std::string name = fjage_AgentID_getName(fjage_Gateway_getAgentID(handle));

  {
    Gateway borrowed = native::borrowGateway(handle);
    CHECK(borrowed.getAgentID().getName() == name);
    CHECK(borrowed.agentForService(Services::SHELL).has_value());
    Gateway moved = std::move(borrowed);
    CHECK(moved.getAgentID().getName() == name);
  }
  size_t count = 0;
  fjage_AgentID **agents = fjage_Gateway_agents(handle, &count, &err);
  CHECK(err == FJAGE_OK);
  CHECK(count > 0);
  fjage_free(agents);

  SendMsgRsp sent;
  sent.id = 42;
  CHECK(gw.agent(name).send(sent));
  void *raw = fjage_Gateway_receive_(handle, SendMsgRsp::fjageType(), 2000, &err);
  CHECK(err == FJAGE_OK);
  auto got = native::takeMessage<SendMsgRsp>(raw);
  REQUIRE(got);
  CHECK(got->id == 42);
  CHECK(!native::takeMessage<SendMsgRsp>(nullptr));

  SendMsgRsp lent;
  lent.id = 43;
  lent.recipient = gw.getAgentID();
  {
    native::MessageStruct fields(lent, handle);
    REQUIRE(fields.get() != nullptr);
    CHECK(fjage_Gateway_send_(handle, fields.get()));
  }
  auto back = gw.receive<SendMsgRsp>(2000);
  REQUIRE(back);
  CHECK(back->id == 43);

  native::check(FJAGE_OK, "nothing");
  THROWS(FjageTimeoutError, native::check(FJAGE_ERR_TIMEOUT, "waiting"));
  THROWS(GatewayClosedError, native::check(FJAGE_ERR_CLOSED, "waiting"));

  fjage_free(handle);
}

int main() {
  try {
    testOptions();
    Gateway gw("localhost", port());
    testDirectory(gw);
    testShell(gw);
    testParameters(gw);
    testCustomMessages(gw);
    testBetweenGateways(gw);
    testLists(gw);
    testRefusals(gw);
    testTopics(gw);
    testNative(gw);
    gw.close();
    testCloseWakesBlockedCalls();
  } catch (const std::exception &ex) {
    std::cerr << "stopped by: " << ex.what() << "\n";
    return 1;
  }
  std::cout << "C++ tests: " << checks << " checks, " << failures << " failed\n";
  return failures == 0 ? 0 : 1;
}
