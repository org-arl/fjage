/*
 * Reads and changes parameters of an agent. The shell agent has one
 * parameter, `language`, which cannot be changed.
 */

#include <fjage.hpp>
#include <cstdlib>
#include <iostream>

using namespace fjage;

int main(int argc, char **argv) {
  int port = argc > 1 ? std::atoi(argv[1]) : 5081;

  try {

    Gateway gw("localhost", port);
    AgentID shell = gw.agent("shell");

    /* Some calls below fail on purpose, and the library would log a warning for each. */
    setLogLevel(FJAGE_LOG_ERROR);

    /* get() names the type wanted. The result is empty only if the parameter has no value. */
    auto language = shell.get<std::string>("language");
    if (language) std::cout << "language: " << *language << "\n";

    /* set() returns the value the agent reports afterwards. */
    try {
      auto value = shell.set("language", "Python");
      std::cout << "language is now " << value.value_or("(no value)") << "\n";
    } catch (const ParameterUnavailableError &) {
      std::cout << "not changed: the agent does not report language\n";
    }

    try {
      shell.get<int32_t>("volume");
    } catch (const ParameterUnavailableError &) {
      std::cout << "the shell agent has no parameter named volume\n";
    }

    /* An indexed parameter, such as agent[1].gain, takes the index as a last argument. */
    try {
      auto gain = shell.get<double>("gain", 1);
      std::cout << "gain 1: " << gain.value_or(0) << "\n";
    } catch (const FjageError &ex) {
      std::cout << ex.what() << "\n";
    }

    /* getAll() reads every parameter into a map. Its keys are the names the agent reports. Most are
       qualified, such as org.arl.fjage.shell.ShellParam.language. */
    Map all = shell.getAll();
    for (const auto &key : all.keys())
      std::cout << "the agent has " << key << "\n";

    /* get() on this map also accepts the short name. */
    auto found = all.get<std::string>("language");
    if (found) std::cout << "language, from the map: " << *found << "\n";

  } catch (const FjageError &ex) {
    std::cerr << ex.what() << "\n";
    return 1;
  }

  return 0;
}
