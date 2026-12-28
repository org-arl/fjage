/*
 * The messages defined by fjåge, for C.
 *
 * The value fields of ParameterReq and ParameterRsp can hold any type, so
 * they are not listed here. The AgentID parameter functions reach
 * parameters; the raw fields are reached by name with fjage_Message_getX().
 */

#ifndef FJAGE_MESSAGES_H
#define FJAGE_MESSAGES_H

#include <fjage.h>

#ifndef __cplusplus

/* clang-format off */
#define fjage_ShellExecReq_FIELDS(F)  \
  F(String,        command,    NULL)  \
  F(String,        script,     NULL)  \
  F(array(String), scriptArgs, NULL)  \
  F(bool,          ans,        false)
FJAGE_MESSAGE(fjage_ShellExecReq, "org.arl.fjage.shell.ShellExecReq", fjage_Performative_REQUEST,
              fjage_ShellExecReq_FIELDS);

#define fjage_GetFileReq_FIELDS(F) \
  F(String,  filename, NULL)       \
  F(int64_t, offset,   0)          \
  F(int64_t, length,   0)
FJAGE_MESSAGE(fjage_GetFileReq, "org.arl.fjage.shell.GetFileReq", fjage_Performative_REQUEST,
              fjage_GetFileReq_FIELDS);

#define fjage_PutFileReq_FIELDS(F)  \
  F(String,         filename, NULL) \
  F(array(uint8_t), contents, NULL) \
  F(int64_t,        offset,   0)
FJAGE_MESSAGE(fjage_PutFileReq, "org.arl.fjage.shell.PutFileReq", fjage_Performative_REQUEST,
              fjage_PutFileReq_FIELDS);

#define fjage_DeleteFileReq_FIELDS(F) \
  F(String, filename, NULL)
FJAGE_MESSAGE(fjage_DeleteFileReq, "org.arl.fjage.shell.DeleteFileReq", fjage_Performative_REQUEST,
              fjage_DeleteFileReq_FIELDS);

#define fjage_GetFileRsp_FIELDS(F)    \
  F(String,         filename,  NULL)  \
  F(int64_t,        offset,    0)     \
  F(array(uint8_t), contents,  NULL)  \
  F(bool,           directory, false)
FJAGE_MESSAGE(fjage_GetFileRsp, "org.arl.fjage.shell.GetFileRsp", fjage_Performative_INFORM,
              fjage_GetFileRsp_FIELDS);

#define fjage_ParameterReq_FIELDS(F) \
  F(int32_t, index, -1)              \
  F(String,  param, NULL)
FJAGE_MESSAGE(fjage_ParameterReq, "org.arl.fjage.param.ParameterReq", fjage_Performative_REQUEST,
              fjage_ParameterReq_FIELDS);

#define fjage_ParameterRsp_FIELDS(F) \
  F(int32_t,       index,    -1)     \
  F(String,        param,    NULL)   \
  F(array(String), readonly, NULL)
FJAGE_MESSAGE(fjage_ParameterRsp, "org.arl.fjage.param.ParameterRsp", fjage_Performative_INFORM,
              fjage_ParameterRsp_FIELDS);
/* clang-format on */

#define fjage_new_ShellExecReq(...) FJAGE_NEW_(fjage_ShellExecReq, __VA_ARGS__)
#define fjage_new_GetFileReq(...) FJAGE_NEW_(fjage_GetFileReq, __VA_ARGS__)
#define fjage_new_PutFileReq(...) FJAGE_NEW_(fjage_PutFileReq, __VA_ARGS__)
#define fjage_new_DeleteFileReq(...) FJAGE_NEW_(fjage_DeleteFileReq, __VA_ARGS__)
#define fjage_new_GetFileRsp(...) FJAGE_NEW_(fjage_GetFileRsp, __VA_ARGS__)
#define fjage_new_ParameterReq(...) FJAGE_NEW_(fjage_ParameterReq, __VA_ARGS__)
#define fjage_new_ParameterRsp(...) FJAGE_NEW_(fjage_ParameterRsp, __VA_ARGS__)

#ifndef FJAGE_NO_SHORT_NAMES

#define FJAGE_SHORT_MESSAGE_(T) typedef fjage_##T T

FJAGE_SHORT_MESSAGE_(ShellExecReq);
FJAGE_SHORT_MESSAGE_(GetFileReq);
FJAGE_SHORT_MESSAGE_(PutFileReq);
FJAGE_SHORT_MESSAGE_(DeleteFileReq);
FJAGE_SHORT_MESSAGE_(GetFileRsp);
FJAGE_SHORT_MESSAGE_(ParameterReq);
FJAGE_SHORT_MESSAGE_(ParameterRsp);

#define ShellExecReq_type fjage_ShellExecReq_type
#define GetFileReq_type fjage_GetFileReq_type
#define PutFileReq_type fjage_PutFileReq_type
#define DeleteFileReq_type fjage_DeleteFileReq_type
#define GetFileRsp_type fjage_GetFileRsp_type
#define ParameterReq_type fjage_ParameterReq_type
#define ParameterRsp_type fjage_ParameterRsp_type

#define new_ShellExecReq fjage_new_ShellExecReq
#define new_GetFileReq fjage_new_GetFileReq
#define new_PutFileReq fjage_new_PutFileReq
#define new_DeleteFileReq fjage_new_DeleteFileReq
#define new_GetFileRsp fjage_new_GetFileRsp
#define new_ParameterReq fjage_new_ParameterReq
#define new_ParameterRsp fjage_new_ParameterRsp

#endif /* !FJAGE_NO_SHORT_NAMES */

#endif /* !__cplusplus */

#endif /* FJAGE_MESSAGES_H */
