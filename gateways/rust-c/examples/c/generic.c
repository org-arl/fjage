/*
 * Sends a message with freely named fields from one gateway to another, and
 * answers it. A generic message needs no class definition on either side.
 */

#include <fjage.h>
#include <stdio.h>
#include <stdlib.h>

#define GENERIC "org.arl.fjage.GenericMessage"

int main(int argc, char **argv) {
  int port = argc > 1 ? atoi(argv[1]) : 5081;

  Gateway *station = new_Gateway("localhost", port, NULL, NULL);
  Gateway *user = new_Gateway("localhost", port, NULL, NULL);
  if (station == NULL || user == NULL) return 1;

  const char *station_name = AgentID_getName(Gateway_getAgentID(station));
  AgentID *to_station = Gateway_agent(user, station_name);

  /* A message of a class with no struct is made by the library, and its fields are set by name. */
  Message *req = new_Message(GENERIC, Performative_REQUEST);
  req->recipient = to_station;
  Message_setString(req, "type", "WeatherForecast");
  Message_setString(req, "city", "London");
  Message_setInts(req, "days", (int32_t[]){1, 2, 3}, 3);

  /* A field can itself hold named values, as a map. The message keeps a copy. */
  Map *place = new_Map();
  Map_setDouble(place, "lat", 51.5);
  Map_setDouble(place, "lon", -0.13);
  Message_setMap(req, "place", place);
  fjage_free(place);

  Gateway_send(user, req);

  Message *msg = Gateway_receive(station, 1000, NULL);
  if (msg == NULL) {
    printf("the request did not arrive\n");
    return 1;
  }

  size_t count = 0;
  const int32_t *days = Message_getInts(msg, "days", &count);
  printf("station: forecast asked for %s, %zu days starting with day %d\n",
         Message_getString(msg, "city"),
         count,
         count > 0 ? days[0] : 0);

  /* The fields of a message are a map too, so they can be listed. */
  const Map *fields = Message_fields(msg);
  for (size_t i = 0; i < Map_size(fields); i++)
    printf("station: the request has a field named %s\n", Map_key(fields, i));

  double lat = 0;
  const Map *where = Message_getMap(msg, "place");
  if (where != NULL && Map_getDouble(where, "lat", &lat)) printf("station: latitude %g\n", lat);

  Message *rsp = new_Message(GENERIC, Performative_INFORM);
  rsp->recipient = msg->sender;
  rsp->inReplyTo = msg->messageID;
  Message_setInt(rsp, "minTemp", 10);
  Message_setDouble(rsp, "maxTemp", 25.5);
  Gateway_send(station, rsp);

  Message *answer = Gateway_receiveReply(user, Message, req->messageID, 1000, NULL);
  if (answer != NULL) {
    int32_t low = 0;
    double high = 0;
    Message_getInt(answer, "minTemp", &low);
    Message_getDouble(answer, "maxTemp", &high);
    printf("user: between %d and %g degrees\n", low, high);
  }

  fjage_free(answer);
  fjage_free(rsp);
  fjage_free(msg);
  fjage_free(req);
  fjage_free(to_station);
  fjage_free(user);
  fjage_free(station);
  return 0;
}
