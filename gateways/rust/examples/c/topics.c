/*
 * Publishes messages on a topic from one gateway and receives them on
 * another that has subscribed to it.
 */

#include <fjage.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
  int port = argc > 1 ? atoi(argv[1]) : 5081;

  Gateway *listener = new_Gateway("localhost", port, NULL, NULL);
  if (listener == NULL)
    return 1;
  AgentID *news = Gateway_topic(listener, "news");
  Gateway_subscribe(listener, news);

  Gateway *publisher = new_Gateway("localhost", port, NULL, NULL);
  if (publisher == NULL)
    return 1;
  AgentID *to_news = Gateway_topic(publisher, "news");

  for (int n = 1; n <= 3; n++) {
    char headline[32];
    snprintf(headline, sizeof(headline), "story %d", n);

    Message *msg = new_Message("org.arl.fjage.GenericMessage", Performative_INFORM);
    Message_setString(msg, "headline", headline);
    AgentID_send(to_news, msg);
    Message_free(msg);
  }

  Message *msg;
  while ((msg = Gateway_receive(listener, 1000, NULL)) != NULL) {
    printf("received: %s\n", Message_getString(msg, "headline"));
    Message_free(msg);
  }

  Gateway_unsubscribe(listener, news);

  /* Agents publish their notifications on a topic of their own. */
  AgentID *shell = Gateway_agent(listener, "shell");
  AgentID *shell_topic = Gateway_topicForAgent(listener, shell, NULL);
  printf("the shell agent publishes on #%s\n", AgentID_getName(shell_topic));

  AgentID_free(shell_topic);
  AgentID_free(shell);
  AgentID_free(to_news);
  AgentID_free(news);
  Gateway_free(publisher);
  Gateway_free(listener);
  return 0;
}
