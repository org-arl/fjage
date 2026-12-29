/*
 * Defines message classes of its own and uses them in a request.
 *
 * This one needs more than a plain container: the container must have the
 * Java or Groovy classes org.example.WeatherForecastReq and
 * org.example.WeatherForecastRsp, and an agent named `weather` that answers
 * the request. Without them the request simply gets no reply.
 */

#include <fjage.hpp>
#include <cstdlib>
#include <iostream>

using namespace fjage;

/*
 * A message is a struct that inherits Message. The macro takes the struct,
 * the fully qualified class name, the performative that a new message
 * starts with, and the fields to carry. A field that may be absent is a
 * std::optional.
 */
struct WeatherForecastReq : Message {
  std::optional<std::string> city;
  std::optional<std::string> country;
  int32_t days = 1;

  FJAGE_MESSAGE(
      WeatherForecastReq,
      "org.example.WeatherForecastReq",
      Performative::REQUEST,
      city,
      country,
      days)
};

struct WeatherForecastRsp : Message {
  double minTemp = 0;
  double maxTemp = 0;
  std::vector<std::string> outlook;

  FJAGE_MESSAGE(
      WeatherForecastRsp,
      "org.example.WeatherForecastRsp",
      Performative::INFORM,
      minTemp,
      maxTemp,
      outlook)
};

int main(int argc, char **argv) {
  int port = argc > 1 ? std::atoi(argv[1]) : 5081;

  try {

    Gateway gw("localhost", port);
    AgentID weather = gw.agent("weather");

    WeatherForecastReq req;
    req.city = "London";
    req.days = 3;

    auto rsp = weather.request<WeatherForecastRsp>(req);
    if (rsp) {
      std::cout << "between " << rsp->minTemp << " and " << rsp->maxTemp << " degrees\n";
      for (const auto &line : rsp->outlook)
        std::cout << "  " << line << "\n";
    } else {
      std::cout << "no reply: is there a weather agent in the container?\n";
    }

  } catch (const FjageError &ex) {
    std::cerr << ex.what() << "\n";
    return 1;
  }

  return 0;
}
