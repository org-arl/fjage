/*
 * Reads and changes parameters of an agent. The shell agent has one
 * parameter, `language`, which cannot be changed.
 */

#include <fjage.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
  int port = argc > 1 ? atoi(argv[1]) : 5081;

  Gateway *gw = new_Gateway("localhost", port, NULL, NULL);
  if (gw == NULL) return 1;
  AgentID *shell = Gateway_agent(gw, "shell");

  /* Some calls below fail on purpose, and the library would log a warning for each. */
  fjage_setLogLevel(FJAGE_LOG_ERROR);

  /* There is one getter for each type. */
  char *language = AgentID_getString(shell, "language", FJAGE_NO_INDEX, NULL);
  if (language != NULL) printf("language: %s\n", language);
  fjage_free(language);

  /* A setter returns true if the agent's answer contains the parameter. */
  int err = FJAGE_OK;
  if (AgentID_setString(shell, "language", FJAGE_NO_INDEX, "Python", &err))
    printf("language was set\n");
  else if (err == FJAGE_ERR_PARAM_UNAVAILABLE)
    printf("not changed: the agent does not report language\n");

  /* The error code tells apart a parameter the agent does not have from one with no value. */
  int32_t volume = 0;
  if (AgentID_getInt(shell, "volume", FJAGE_NO_INDEX, &volume, &err))
    printf("volume: %d\n", volume);
  else if (err == FJAGE_ERR_PARAM_UNAVAILABLE)
    printf("the shell agent has no parameter named volume\n");
  else if (err == FJAGE_OK) printf("volume has no value\n");

  /* An indexed parameter, such as agent[1].gain, uses the same calls with the index given. */
  double gain = 0;
  if (AgentID_getDouble(shell, "gain", 1, &gain, &err)) printf("gain 1: %g\n", gain);
  else printf("gain 1: error %d\n", err);

  /* A scalar setter can also give the value the agent reports after the change. */
  double actual = 0;
  if (AgentID_setDouble(shell, "gain", 1, 2.5, &actual, &err)) printf("gain 1 is now %g\n", actual);

  /* All the parameters at once come as a map. Its keys are the names the agent reports. Most
     are qualified, such as org.arl.fjage.shell.ShellParam.language. */
  Map *all = AgentID_getAll(shell, FJAGE_NO_INDEX, &err);
  if (all != NULL) {
    for (size_t i = 0; i < Map_size(all); i++)
      printf("the agent has %s\n", Map_key(all, i));

    /* A getter on this map also accepts the short name. */
    const char *found = Map_getString(all, "language");
    if (found != NULL) printf("language, from the map: %s\n", found);
  }

  fjage_free(all);
  fjage_free(shell);
  fjage_free(gw);
  return 0;
}
