/*
 * Sends a message with freely named fields from one gateway to another, and
 * answers it. A GenericMessage needs no class definition on either side.
 */

#include <fjage.hpp>
#include <cstdlib>
#include <iostream>

using namespace fjage;

int main(int argc, char **argv) {
  int port = argc > 1 ? std::atoi(argv[1]) : 5081;
  try {
    Gateway station("localhost", port);
    Gateway user("localhost", port);

    GenericMessage req(station.getAgentID(), Performative::REQUEST);
    req.set("type", "WeatherForecast").set("city", "London").set("days", std::vector<int32_t>{1, 2, 3});
    user.send(req);

    auto msg = station.receive(1000);
    if (!msg) {
      std::cout << "the request did not arrive\n";
      return 1;
    }
    auto city = msg->get<std::string>("city");
    auto days = msg->get<std::vector<int32_t>>("days");
    std::cout << "station: forecast asked for " << city.value_or("?") << ", " << (days ? days->size() : 0) << " days\n";

    /* A message built from another message is a reply to it. */
    GenericMessage rsp(Performative::INFORM);
    rsp.recipient = msg->sender;
    rsp.inReplyTo = msg->messageID;
    rsp.set("minTemp", 10).set("maxTemp", 25.5);
    station.send(rsp);

    if (auto answer = user.receiveReply(req, 1000)) {
      std::cout << "user: between " << answer->get<int32_t>("minTemp").value_or(0) << " and "
                << answer->get<double>("maxTemp").value_or(0) << " degrees\n";
    }
  } catch (const FjageError &ex) {
    std::cerr << ex.what() << "\n";
    return 1;
  }
  return 0;
}
