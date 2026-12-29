/*
 * Shows what each kind of failure looks like. A failed call throws one of
 * the errors that derive from fjage::FjageError.
 */

#include <fjage.hpp>
#include <cstdlib>
#include <iostream>

using namespace fjage;

int main(int argc, char **argv) {
  int port = argc > 1 ? std::atoi(argv[1]) : 5081;
  std::cout << std::boolalpha;

  /* The library also logs each failure to standard error. This turns that off. */
  setLogLevel(FJAGE_LOG_OFF);

  /* The first connection is tried once. */
  try {
    Gateway nowhere("localhost", 1);
    std::cout << "port 1: connected\n";
  } catch (const ConnectionFailedError &ex) {
    std::cout << "port 1: connection failed (" << ex.what() << ")\n";
  }

  try {

    Options options;
    options.timeout = 500;

    Gateway gw("localhost", port, options);
    AgentID nobody = gw.agent("nobody");

    /* Running out of time in request() or receive() is not an error. */
    auto rsp = nobody.request(Message(Performative::REQUEST), 500);
    std::cout << "request to an agent that does not exist: "
              << (rsp ? "reply" : "no reply") << "\n";

    auto msg = gw.receive();
    std::cout << "receive with nothing waiting: "
              << (msg ? "message" : "no message") << "\n";

    /* A lookup that finds nothing is not an error either. */
    auto found = gw.agentForService("no.such.Service");
    std::cout << "agent for an unknown service: "
              << (found ? "found" : "none") << "\n";

    /* Parameter access needs an answer, so there a missing answer is an error. */
    try {
      nobody.get<int32_t>("x");
    } catch (const FjageTimeoutError &) {
      std::cout << "parameter of an agent that does not exist: timeout\n";
    }

    /* send() only says whether the message was accepted. */
    bool accepted = gw.send(Message());
    std::cout << "send with no recipient: " << accepted << "\n";

    /* A closed gateway is still safe to call. */
    gw.close();

    try {
      gw.receive(100);
    } catch (const GatewayClosedError &) {
      std::cout << "receive after close: gateway closed\n";
    }

    accepted = nobody.send(Message());
    std::cout << "send after close: " << accepted << "\n";

  } catch (const FjageError &ex) {
    std::cerr << ex.what() << "\n";
    return 1;
  }

  return 0;
}
