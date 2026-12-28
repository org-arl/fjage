/* Connects to a fjåge container and lists what is in it. */

#include <fjage.hpp>
#include <cstdlib>
#include <iostream>

int main(int argc, char **argv) {
  int port = argc > 1 ? std::atoi(argv[1]) : 5081;

  try {
    fjage::Gateway gw("localhost", port);
    std::cout << "connected as " << gw.getAgentID().getName() << "\n";

    for (const auto &agent : gw.agents())
      std::cout << "agent: " << agent.getName() << "\n";

    for (const auto &service : gw.services())
      std::cout << "service: " << service << "\n";

    auto shell = gw.agentForService(fjage::Services::SHELL);
    if (shell)
      std::cout << "the shell service is provided by " << shell->getName() << "\n";
    else
      std::cout << "no agent provides the shell service\n";

    gw.close();
  } catch (const fjage::FjageError &ex) {
    std::cerr << ex.what() << "\n";
    return 1;
  }

  return 0;
}
