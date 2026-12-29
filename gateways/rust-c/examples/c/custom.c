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
 * An enum is sent as the name of its value, so it needs the names. A value
 * whose name is NULL means that the field is unset, and is not sent.
 */
typedef enum { Units_UNSET, Units_CELSIUS, Units_FAHRENHEIT } Units;
static const char *const Units_names[] = {NULL, "CELSIUS", "FAHRENHEIT"};

/*
 * A message is defined by a list of its fields: type, name and default.
 * FJAGE_MESSAGE turns the list into a struct, and takes the fully qualified
 * class name and the performative that a new message starts with.
 */
#define WeatherForecastReq_FIELDS(F) \
  F(String,      city,    NULL)      \
  F(String,      country, NULL)      \
  F(int32_t,     days,    1)         \
  F(enum(Units), units,   Units_UNSET)

FJAGE_MESSAGE(WeatherForecastReq, "org.example.WeatherForecastReq", Performative_REQUEST);

/*
 * This line gives the Groovy-like new_WeatherForecastReq(...). Without it,
 * use fjage_new(WeatherForecastReq, ...).
 */
#define new_WeatherForecastReq(...) FJAGE_NEW_(WeatherForecastReq, __VA_ARGS__)

/*
 * An array field `outlook` has its items in `outlook.data` and their number
 * in `outlook.length`.
 * MaybeInt and MaybeBool hold a Java Integer and Boolean, which may be unset.
 */
#define WeatherForecastRsp_FIELDS(F)       \
  F(double,        minTemp,  0)            \
  F(double,        maxTemp,  0)            \
  F(array(String), outlook,  NULL)         \
  F(MaybeInt,      humidity, UnsetInt())   \
  F(MaybeBool,     rain,     UnsetBool())

FJAGE_MESSAGE(WeatherForecastRsp, "org.example.WeatherForecastRsp", Performative_INFORM);

int main(int argc, char **argv) {
  int port = argc > 1 ? atoi(argv[1]) : 5081;

  Gateway *gw = new_Gateway("localhost", port, NULL, NULL);
  if (gw == NULL) return 1;
  AgentID *weather = Gateway_agent(gw, "weather");

  /* Fields that are not named keep their defaults. */
  WeatherForecastRsp *rsp = AgentID_request(
      weather,
      WeatherForecastRsp,
      new_WeatherForecastReq(.city = "London", .days = 3, .units = Units_CELSIUS),
      DEFAULT_TIMEOUT,
      NULL);

  if (rsp != NULL) {
    printf("between %g and %g degrees\n", rsp->minTemp, rsp->maxTemp);
    for (size_t i = 0; i < rsp->outlook.length; i++)
      printf("  %s\n", rsp->outlook.data[i]);

    /* A field that the agent did not send is unset. */
    if (rsp->humidity.isSet) printf("humidity %d%%\n", rsp->humidity.value);
    printf("rain: %s\n", Some(rsp->rain, false) ? "yes" : "no or not known");
  } else {
    printf("no reply: is there a weather agent in the container?\n");
  }

  fjage_free(rsp);
  fjage_free(weather);
  fjage_free(gw);
  return 0;
}
