/* Connects to a fjåge container and lists what is in it. */

#include <fjage.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
  int port = argc > 1 ? atoi(argv[1]) : 5081;

  Gateway *gw = new_Gateway("localhost", port, NULL, NULL);
  if (gw == NULL)
    return 1;
  printf("connected as %s\n", AgentID_getName(Gateway_getAgentID(gw)));

  /* A list comes back as an array with its length, and is released in one call. */
  size_t count = 0;
  AgentID **agents = Gateway_agents(gw, &count, NULL);
  for (size_t i = 0; i < count; i++)
    printf("agent: %s\n", AgentID_getName(agents[i]));
  AgentID_freeAll(agents, count);

  char **services = Gateway_services(gw, &count, NULL);
  for (size_t i = 0; i < count; i++)
    printf("service: %s\n", services[i]);
  fjage_freeStrings(services, count);

  AgentID *shell = Gateway_agentForService(gw, Services_SHELL, NULL);
  if (shell != NULL)
    printf("the shell service is provided by %s\n", AgentID_getName(shell));
  else
    printf("no agent provides the shell service\n");
  AgentID_free(shell);

  Gateway_close(gw);
  Gateway_free(gw);
  return 0;
}
