/*
 * Asks the shell agent to run a command, and to write, read and delete a
 * file. These use the messages that fjåge itself defines, which are in
 * fjage/messages.hpp.
 */

#include <fjage.hpp>
#include <fjage/messages.hpp>
#include <cstdlib>
#include <iostream>

using namespace fjage;

int main(int argc, char **argv) {
  int port = argc > 1 ? std::atoi(argv[1]) : 5081;

  try {
    Gateway gw("localhost", port);

    auto shell = gw.agentForService(Services::SHELL);
    if (!shell) {
      std::cout << "no agent provides the shell service\n";
      return 1;
    }

    /* `<<` is a request with the default timeout, as in Groovy. The reply may be of any class. */
    ShellExecReq exec;
    exec.command = "ps";

    auto done = *shell << exec;
    if (done)
      std::cout << "command: " << toString(done->perf) << "\n";
    else
      std::cout << "command: no reply in time\n";

    std::string filename = "/tmp/fjage-example.txt";
    std::string text = "hello from C++\n";

    PutFileReq put;
    put.filename = filename;
    put.contents = std::vector<uint8_t>(text.begin(), text.end());

    auto written = shell->request(put);
    if (written)
      std::cout << "write " << filename << ": " << toString(written->perf) << "\n";

    /* Here the reply wanted is a GetFileRsp, so its fields are members. */
    GetFileReq get;
    get.filename = filename;

    auto file = shell->request<GetFileRsp>(get);
    if (file && file->contents) {
      std::string contents(file->contents->begin(), file->contents->end());
      std::cout << "read " << contents.size() << " bytes: " << contents;
    }

    DeleteFileReq del;
    del.filename = filename;

    auto deleted = shell->request(del, 1000);
    if (deleted)
      std::cout << "delete: " << toString(deleted->perf) << "\n";
  } catch (const FjageError &ex) {
    std::cerr << ex.what() << "\n";
    return 1;
  }

  return 0;
}
