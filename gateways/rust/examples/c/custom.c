/*
 * Defines message classes of its own and uses them in a request.
 *
 * This one needs more than a plain container: the container must have the
 * Java or Groovy classes org.example.WeatherForecastReq and
 * org.example.WeatherForecastRsp, and an agent named `weather` that answers
 * the request. Without them the request simply gets no reply.
 */

#include <fjage.h>
#include <stdio.h>
#include <stdlib.h>

/*
 * A message is defined by a list of its fields: type, name and default.
 * FJAGE_MESSAGE turns the list into a struct, and takes the fully qualified
 * class name and the performative that a new message starts with.
 */
#define WeatherForecastReq_FIELDS(F) \
  F(String,  city,    NULL)          \
  F(String,  country, NULL)          \
  F(int32_t, days,    1)

FJAGE_MESSAGE(
    WeatherForecastReq,
    "org.example.WeatherForecastReq",
    Performative_REQUEST,
    WeatherForecastReq_FIELDS);

/* This line gives the Groovy-like new_WeatherForecastReq(...). Without it, use fjage_new(WeatherForecastReq, ...). */
#define new_WeatherForecastReq(...) FJAGE_NEW_(WeatherForecastReq, __VA_ARGS__)

/* An array field `outlook` comes with its length in `outlook_length`. */
#define WeatherForecastRsp_FIELDS(F) \
  F(double,        minTemp, 0)       \
  F(double,        maxTemp, 0)       \
  F(array(String), outlook, NULL)

FJAGE_MESSAGE(
    WeatherForecastRsp,
    "org.example.WeatherForecastRsp",
    Performative_INFORM,
    WeatherForecastRsp_FIELDS);

int main(int argc, char **argv) {
  int port = argc > 1 ? atoi(argv[1]) : 5081;

  Gateway *gw = new_Gateway("localhost", port, NULL, NULL);
  if (gw == NULL)
    return 1;
  AgentID *weather = Gateway_agent(gw, "weather");

  /* Fields that are not named keep their defaults. */
  WeatherForecastRsp *rsp = AgentID_request(
      weather,
      WeatherForecastRsp,
      new_WeatherForecastReq(
          .city = "London",
          .days = 3),
      DEFAULT_TIMEOUT,
      NULL);

  if (rsp != NULL) {
    printf("between %g and %g degrees\n", rsp->minTemp, rsp->maxTemp);
    for (size_t i = 0; i < rsp->outlook_length; i++)
      printf("  %s\n", rsp->outlook[i]);
  } else {
    printf("no reply: is there a weather agent in the container?\n");
  }

  Message_free(rsp);
  AgentID_free(weather);
  Gateway_free(gw);
  return 0;
}
