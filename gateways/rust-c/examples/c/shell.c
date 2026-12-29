/*
 * Asks the shell agent to run a command, and to write, read and delete a
 * file. These use the messages that fjåge itself defines, which are in
 * fjage/messages.h.
 */

#include <fjage.h>
#include <fjage/messages.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
  int port = argc > 1 ? atoi(argv[1]) : 5081;

  Gateway *gw = new_Gateway("localhost", port, NULL, NULL);
  if (gw == NULL) return 1;

  AgentID *shell = Gateway_agentForService(gw, Services_SHELL, NULL);
  if (shell == NULL) {
    printf("no agent provides the shell service\n");
    fjage_free(gw);
    return 1;
  }

  /* A request names the type of reply it wants. Message accepts any class. */
  Message *rsp = AgentID_request(shell, Message, new_ShellExecReq(.command = "ps"), 1000, NULL);
  if (rsp != NULL) printf("command: %s\n", Performative_name(rsp->perf));
  else printf("command: no reply in time\n");
  fjage_free(rsp);

  const char *filename = "/tmp/fjage-example.txt";
  const char *text = "hello from C\n";

  rsp = AgentID_request(
      shell,
      Message,
      new_PutFileReq(
          .filename = filename,
          .contents = (const uint8_t *)text,
          .contents__length = strlen(text)),
      DEFAULT_TIMEOUT,
      NULL);
  if (rsp != NULL) printf("write %s: %s\n", filename, Performative_name(rsp->perf));
  fjage_free(rsp);

  /* Here the reply wanted is a GetFileRsp, so its fields are struct members. */
  GetFileRsp *file = AgentID_request(
      shell,
      GetFileRsp,
      new_GetFileReq(.filename = filename),
      DEFAULT_TIMEOUT,
      NULL);
  if (file != NULL) {
    printf("read %zu bytes: %.*s",
           file->contents__length,
           (int)file->contents__length,
           file->contents);
  }
  fjage_free(file);

  rsp = AgentID_request(
      shell,
      Message,
      new_DeleteFileReq(.filename = filename),
      DEFAULT_TIMEOUT,
      NULL);
  if (rsp != NULL) printf("delete: %s\n", Performative_name(rsp->perf));
  fjage_free(rsp);

  fjage_free(shell);
  fjage_free(gw);
  return 0;
}
