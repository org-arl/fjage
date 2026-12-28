/*
 * Shows what each kind of failure looks like. A function that can fail
 * takes `int *err` last; pass NULL if the reason is not wanted.
 */

#include <fjage.h>
#include <stdio.h>
#include <stdlib.h>

static const char *name(int err) {
  switch (err) {
    case FJAGE_OK:
      return "no error";
    case FJAGE_ERR_TIMEOUT:
      return "timeout";
    case FJAGE_ERR_CLOSED:
      return "gateway closed";
    case FJAGE_ERR_CONNECTION_FAILED:
      return "connection failed";
    case FJAGE_ERR_CONNECTION_LOST:
      return "connection lost";
    case FJAGE_ERR_PARAM_UNAVAILABLE:
      return "parameter unavailable";
    case FJAGE_ERR_PROTOCOL:
      return "unexpected answer";
    case FJAGE_ERR_INVALID_ARGUMENT:
      return "invalid argument";
    default:
      return "unknown";
  }
}

int main(int argc, char **argv) {
  int port = argc > 1 ? atoi(argv[1]) : 5081;
  int err = FJAGE_OK;

  /* The library also logs each failure to standard error. This turns that off. */
  setLogLevel(FJAGE_LOG_OFF);

  /* The first connection is tried once. */
  Gateway *nowhere = new_Gateway("localhost", 1, NULL, &err);
  printf("port 1: %s\n", nowhere == NULL ? name(err) : "connected");
  Gateway_free(nowhere);

  Options options;
  Options_init(&options);
  options.timeout = 500;

  Gateway *gw = new_Gateway("localhost", port, &options, &err);
  if (gw == NULL) {
    printf("port %d: %s\n", port, name(err));
    return 1;
  }
  AgentID *nobody = Gateway_agent(gw, "nobody");

  /* Running out of time in request() or receive() is not an error: NULL with FJAGE_OK. */
  Message *rsp = AgentID_request(
      nobody,
      Message,
      fjage_new(Message, .perf = Performative_REQUEST),
      500,
      &err);
  printf("request to an agent that does not exist: %s, %s\n",
         rsp == NULL ? "no reply" : "reply",
         name(err));
  Message_free(rsp);

  Message *msg = Gateway_receive(gw, Gateway_NON_BLOCKING, &err);
  printf("receive with nothing waiting: %s, %s\n",
         msg == NULL ? "no message" : "message",
         name(err));
  Message_free(msg);

  /* A lookup that finds nothing is not an error either. */
  AgentID *found = Gateway_agentForService(gw, "no.such.Service", &err);
  printf("agent for an unknown service: %s, %s\n",
         found == NULL ? "none" : "found",
         name(err));
  AgentID_free(found);

  /* Parameter access needs an answer, so there a missing answer is an error. */
  int32_t x = 0;
  if (!AgentID_getInt(nobody, "x", FJAGE_NO_INDEX, &x, &err))
    printf("parameter of an agent that does not exist: %s\n", name(err));

  /* send() only says whether the message was accepted. */
  bool accepted = Gateway_send(gw, fjage_new(Message));
  printf("send with no recipient: %s\n", accepted ? "true" : "false");

  /* A closed gateway is still safe to call until it is released. */
  Gateway_close(gw);

  msg = Gateway_receive(gw, 100, &err);
  printf("receive after close: %s\n", name(err));

  accepted = AgentID_send(nobody, fjage_new(Message));
  printf("send after close: %s\n", accepted ? "true" : "false");

  AgentID_free(nobody);
  Gateway_free(gw);
  return 0;
}
