/*
 * Publishes messages on a topic from one gateway and receives them on
 * another that has subscribed to it.
 */

#include <fjage.hpp>
#include <cstdlib>
#include <iostream>

using namespace fjage;

int main(int argc, char **argv) {
  int port = argc > 1 ? std::atoi(argv[1]) : 5081;
  try {
    Gateway listener("localhost", port);
    AgentID news = listener.topic("news");
    listener.subscribe(news);

    Gateway publisher("localhost", port);
    for (int n = 1; n <= 3; n++) {
      GenericMessage msg;
      msg.set("headline", "story " + std::to_string(n));
      publisher.topic("news").send(msg);
    }

    while (auto msg = listener.receive(1000)) {
      std::cout << "received: " << msg->get<std::string>("headline").value_or("?") << "\n";
    }

    listener.unsubscribe(news);

    /* Agents publish their notifications on a topic of their own. */
    std::cout << "the shell agent publishes on " << listener.topicForAgent(listener.agent("shell")).toString() << "\n";
  } catch (const FjageError &ex) {
    std::cerr << ex.what() << "\n";
    return 1;
  }
  return 0;
}
