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
    req.set("type", "WeatherForecast");
    req.set("city", "London");
    req.set("days", std::vector<int32_t>{1, 2, 3});

    /* A field can itself hold named values, as a map. */
    Map place;
    place.set("lat", 51.5).set("lon", -0.13);
    req.set("place", place);

    user.send(req);

    auto msg = station.receive(1000);
    if (!msg) {
      std::cout << "the request did not arrive\n";
      return 1;
    }

    auto city = msg->get<std::string>("city");
    auto days = msg->get<std::vector<int32_t>>("days");
    std::cout << "station: forecast asked for " << city.value_or("?")
              << ", " << (days ? days->size() : 0) << " days\n";

    /* The fields of a message are a map too, so they can be listed. */
    for (const auto &key : msg->fields().keys())
      std::cout << "station: the request has a field named " << key << "\n";

    auto where = msg->get<Map>("place");
    if (where) std::cout << "station: latitude " << where->get<double>("lat").value_or(0) << "\n";

    /* A message that names the request in inReplyTo is a reply to it. */
    GenericMessage rsp(Performative::INFORM);
    rsp.recipient = msg->sender;
    rsp.inReplyTo = msg->messageID;
    rsp.set("minTemp", 10);
    rsp.set("maxTemp", 25.5);
    station.send(rsp);

    auto answer = user.receiveReply(req, 1000);
    if (answer) {
      int32_t low = answer->get<int32_t>("minTemp").value_or(0);
      double high = answer->get<double>("maxTemp").value_or(0);
      std::cout << "user: between " << low << " and " << high << " degrees\n";
    }

  } catch (const FjageError &ex) {
    std::cerr << ex.what() << "\n";
    return 1;
  }

  return 0;
}
