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
  if (station == NULL || user == NULL)
    return 1;

  const char *station_name = AgentID_getName(Gateway_getAgentID(station));
  AgentID *to_station = Gateway_agent(user, station_name);

  /* A message of a class with no struct is made by the library, and its fields are set by name. */
  Message *req = new_Message(GENERIC, Performative_REQUEST);
  req->recipient = to_station;
  Message_setString(req, "type", "WeatherForecast");
  Message_setString(req, "city", "London");
  Message_setInts(req, "days", (int32_t[]){1, 2, 3}, 3);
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

  Message_free(answer);
  Message_free(rsp);
  Message_free(msg);
  Message_free(req);
  AgentID_free(to_station);
  Gateway_free(user);
  Gateway_free(station);
  return 0;
}
