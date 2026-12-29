/*
 * The messages defined by fjåge, for C++.
 *
 * The value fields of ParameterReq and ParameterRsp can hold any type, so
 * they are not listed here. AgentID::get() and AgentID::set() reach
 * parameters; the raw fields are reached by name through a GenericMessage.
 */

#ifndef FJAGE_MESSAGES_HPP
#define FJAGE_MESSAGES_HPP

#include <fjage.hpp>

namespace fjage {

struct ShellExecReq : Message {
  std::optional<std::string> command;
  std::optional<std::string> script;
  std::optional<std::vector<std::string>> scriptArgs;
  bool ans = false;
  FJAGE_MESSAGE(ShellExecReq, "org.arl.fjage.shell.ShellExecReq", Performative::REQUEST, command,
                script, scriptArgs, ans)
};

struct GetFileReq : Message {
  std::optional<std::string> filename;
  int64_t offset = 0;
  int64_t length = 0;
  FJAGE_MESSAGE(GetFileReq, "org.arl.fjage.shell.GetFileReq", Performative::REQUEST, filename,
                offset, length)
};

struct GetFileRsp : Message {
  std::optional<std::string> filename;
  int64_t offset = 0;
  std::optional<std::vector<uint8_t>> contents;
  bool directory = false;
  FJAGE_MESSAGE(GetFileRsp, "org.arl.fjage.shell.GetFileRsp", Performative::INFORM, filename,
                offset, contents, directory)
};

struct PutFileReq : Message {
  std::optional<std::string> filename;
  std::optional<std::vector<uint8_t>> contents;
  int64_t offset = 0;
  FJAGE_MESSAGE(PutFileReq, "org.arl.fjage.shell.PutFileReq", Performative::REQUEST, filename,
                contents, offset)
};

struct DeleteFileReq : Message {
  std::optional<std::string> filename;
  FJAGE_MESSAGE(DeleteFileReq, "org.arl.fjage.shell.DeleteFileReq", Performative::REQUEST, filename)
};

struct ParameterReq : Message {
  int32_t index = -1;
  std::optional<std::string> param;
  FJAGE_MESSAGE(ParameterReq, "org.arl.fjage.param.ParameterReq", Performative::REQUEST, index,
                param)
};

struct ParameterRsp : Message {
  int32_t index = -1;
  std::optional<std::string> param;
  std::optional<std::vector<std::string>> readonly;
  FJAGE_MESSAGE(ParameterRsp, "org.arl.fjage.param.ParameterRsp", Performative::INFORM, index,
                param, readonly)
};

} // namespace fjage

#endif /* FJAGE_MESSAGES_HPP */
