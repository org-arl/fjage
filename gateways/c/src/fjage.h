/******************************************************************************

Copyright (c) 2018, Mandar Chitre

This file is part of fjage which is released under Simplified BSD License.
See file LICENSE.txt or go to http://www.opensource.org/licenses/BSD-3-Clause
for full license details.

******************************************************************************/

#ifndef _FJAGE_H_
#define _FJAGE_H_

//////////////////////////////////////////
//  NOTE: This API is NOT thread-safe   //
//////////////////////////////////////////

#include <stdbool.h>
#include <stdint.h>

typedef void* fjage_gw_t;         ///< fjåge Gateway.
typedef char* fjage_aid_t;        ///< fjåge AgentID.
typedef void* fjage_msg_t;        ///< fjåge Message.

/// Message performatives.
typedef enum {
  FJAGE_NONE = 0,
  FJAGE_REQUEST = 1,
  FJAGE_AGREE = 2,
  FJAGE_REFUSE = 3,
  FJAGE_FAILURE = 4,
  FJAGE_INFORM = 5,
  FJAGE_CONFIRM = 6,
  FJAGE_DISCONFIRM = 7,
  FJAGE_QUERY_IF = 8,
  FJAGE_NOT_UNDERSTOOD = 9,
  FJAGE_CFP = 10,
  FJAGE_PROPOSE = 11,
  FJAGE_CANCEL = 12
} fjage_perf_t;

/// Open a gateway to a fjåge master container via TCP/IP.
///
/// The gateway has no thread of its own, and only uses the connection during calls to this API.
/// The master container drops a connection that is silent for over 60 s, so call a function that
/// uses the connection, such as fjage_receive(), fjage_send() or fjage_is_connected(), more often
/// than that. An application that is busy for longer is disconnected, and reconnects on its next call.
///
/// If the connection is lost later, the gateway reconnects during calls to this API, making an attempt
/// every 5 s. It keeps its AgentID, subscriptions and unread messages, but messages sent to it while it
/// is disconnected are lost. The host name is looked up only once. Use fjage_set_reconnect() to turn
/// this off.
///
/// If the master container asks the gateway to shut down, which it also does when it is shut down itself,
/// the gateway disconnects and does not reconnect. Unread messages can still be received.
///
/// @param hostname       Host name or IP address
/// @param port           TCP port number
/// @return               Gateway, or NULL if the connection fails

fjage_gw_t fjage_tcp_open(const char* hostname, int port);

/// Open a gateway to a fjåge master container via RS232. The gateway does not reconnect if the
/// device is lost.
///
/// @param devname        Device name
/// @param baud           Baud rate
/// @param settings       RS232 settings (NULL or "N81")
/// @return               Gateway, or NULL if the device can not be opened

fjage_gw_t fjage_rs232_open(const char* devname, int baud, const char* settings);

/// Wakeup a device running fjåge master container via RS232.
///
/// @param devname        Device name
/// @param baud           Baud rate
/// @param settings       RS232 settings (NULL or "N81")
/// @return               0 on success, error code otherwise

int fjage_rs232_wakeup(const char* devname, int baud, const char* settings);

/// Close a gateway to a fjåge master container. Once a gateway is closed,
/// the gateway object is invalid and should no longer be used.
///
/// @param gw             Gateway
/// @return               0 on success, error code otherwise

int fjage_close(fjage_gw_t gw);

/// Check if the gateway is connected to the fjåge master container. This also reads messages that have
/// arrived into the gateway's queue, replies to the master container's alive messages, and starts or
/// continues an attempt to reconnect. It does not wait.
///
/// Over RS232, only the loss of the device is noticed, and not that of the master container. Over TCP/IP,
/// a master container that disappears without closing the connection is noticed only when sending to it
/// fails.
///
/// With 256 or more unread messages, new data is read only every 10 s, so that a burst does not overflow
/// the queue. A lost connection may then be noticed late, and a message sent meanwhile may be lost.
///
/// @param gw             Gateway
/// @return               true if connected, false otherwise

bool fjage_is_connected(fjage_gw_t gw);

/// Set whether a TCP/IP gateway reconnects after its connection is lost. This is on by default. If it is
/// off, fjage_receive() and similar functions return as soon as the connection is lost.
///
/// @param gw             Gateway
/// @param enable         true to reconnect, false otherwise
/// @return               0 on success, error code otherwise (RS232 gateways, and those that the master container has
///                       shut down, can not reconnect)

int fjage_set_reconnect(fjage_gw_t gw, bool enable);

/// Get the AgentID of the gateway. A gateway appears as a single agent in
/// a fjåge slave container. The AgentID returned by this function should not be
/// freed by the caller.
///
/// @param gw             Gateway
/// @return               The AgentID of the gateway agent

fjage_aid_t fjage_get_agent_id(fjage_gw_t gw);

/// Subscribe to a topic. If the gateway is reconnecting, the subscription takes effect once it is
/// connected.
///
/// @param gw             Gateway
/// @param topic          Topic to subscribe to, usually generated using fjage_aid_topic()
/// @return               0 on success, error code otherwise

int fjage_subscribe(fjage_gw_t gw, const fjage_aid_t topic);

/// Subscribe to an agent's default topic.
///
/// @param gw             Gateway
/// @param topic          AgentID
/// @return               0 on success, error code otherwise

int fjage_subscribe_agent(fjage_gw_t gw, const fjage_aid_t aid);

/// Unsubscribe from a topic.
///
/// @param gw             Gateway
/// @param topic          Topic to subscribe to, usually generated using fjage_aid_topic()
/// @return               0 on success, error code otherwise

int fjage_unsubscribe(fjage_gw_t gw, const fjage_aid_t topic);

/// Check if a topic is subscribed to.
///
/// @param gw             Gateway
/// @param topic          Topic to check, usually generated using fjage_aid_topic()
/// @return               true if subscribed to, false otherwise

bool fjage_is_subscribed(fjage_gw_t gw, const fjage_aid_t topic);

/// Find an agent providing a specified service. The AgentID returned by this function
/// should be freed by the caller using fjage_aid_destroy().
///
/// @param gw             Gateway
/// @param service        Fully qualified name of a service
/// @return               AgentID of an agent providing the service, NULL if none found or not connected

fjage_aid_t fjage_agent_for_service(fjage_gw_t gw, const char* service);

/// Find all agents providing a specified service. The list of agents is populated in an
/// array provided by the caller. If only the number of agents is desired, a NULL may be
/// passed in instead of an array, and max can be set to 0. All AgentIDs returned by this
/// function should be freed by the caller using fjage_aid_destroy().
///
/// @param gw             Gateway
/// @param service        Fully qualified name of a service
/// @param agents         An array of AgentIDs for the function to fill, or NULL
/// @param max            Size of the agents array, or 0 if agents is NULL
/// @return               Number of agents providing the service, or -1 if not connected

int fjage_agents_for_service(fjage_gw_t gw, const char* service, fjage_aid_t* agents, int max);

/// Send a message. The message object passed in is considered consumed after this call,
/// and should not be used or freed by the caller.
///
/// If the connection was lost, this may wait for up to 1 s to reconnect. If the master container stops
/// reading, it gives up after 10 s without progress and considers the connection lost. Success means that
/// the message was written to the connection, and not that it was delivered.
///
/// @param gw             Gateway
/// @param msg            Message to send
/// @return               0 on success, error code otherwise (such as when not connected)

int fjage_send(fjage_gw_t gw, const fjage_msg_t msg);

/// Receive a message. The received message should be freed by the caller using fjage_msg_destroy().
/// If clazz is not NULL, only the first message of a specified message class is received. If id is not
/// NULL, only the first message that is in response to the message specified by the id is received.
///
/// Received message are open in read-only mode, where the getter fjage_msg_get_* functions may
/// be called, but not the setters. Messages of class org.arl.fjage.GenericMessage are currently
/// unsupported.
///
/// If the connection is lost, this keeps waiting while the gateway reconnects. If the gateway does not
/// reconnect, it returns NULL at once, so check fjage_is_connected() before calling it again in a loop.
///
/// @param gw             Gateway
/// @param clazz          Fully qualified name of message class, or NULL
/// @param id             MessageID of the message being responded to, or NULL
/// @param timeout        Timeout in milliseconds, or 0 to only check for messages that have arrived
/// @return               The received message in read-only mode, or NULL on timeout, if interrupted,
///                       or if the connection is lost and the gateway does not reconnect

fjage_msg_t fjage_receive(fjage_gw_t gw, const char* clazz, const char* id, long timeout);

/// Receive any message whose name is contained in the array 'clazzes'. The first message whose name
/// matches any of the message names in the array will be returned. If the array is NULL or it's
/// length is less than 1, no message will be returned. The received message should be freed by
/// the caller using fjage_msg_destroy(). A lost connection is handled as in fjage_receive().
///
/// Received message is open in read-only mode, where the getter fjage_msg_get_* functions may
/// be called, but not the setters. Messages of class org.arl.fjage.GenericMessage are currently
/// unsupported.
///
/// @param gw             Gateway
/// @param clazzes        An array of fully qualified name of message class.
/// @param clazzlen       Length of the array of fully qualified name of message class.
/// @param timeout        Timeout in milliseconds, or 0 to only check for messages that have arrived
/// @return               The received message in read-only mode, or NULL as in fjage_receive()

fjage_msg_t fjage_receive_any(fjage_gw_t gw, const char** clazzes, int clazzlen, long timeout);

/// Send a message and wait for a response. The message object passed in is considered consumed
/// after the call, and should not be used or freed by the caller. If a response is returned,
/// it should be freed by the caller using fjage_msg_destroy().
///
/// Received messages are open in read-only mode, where the getter fjage_msg_get_* functions may
/// be called, but not the setters. Messages of class org.arl.fjage.GenericMessage are currently
/// unsupported.
///
/// @param gw             Gateway
/// @param request        Request message to send
/// @param timeout        Timeout in milliseconds
/// @return               Response message in read-only mode, or NULL if the request could not be sent
///                       or as in fjage_receive()

fjage_msg_t fjage_request(fjage_gw_t gw, const fjage_msg_t request, long timeout);

/// Abort a fjage_receive() or fjage_request() operation before the timeout. This function may be
/// called from another thread to abort an ongoing blocking reception.
///
/// @param gw             Gateway
/// @return               0 on success, error code otherwise

int fjage_interrupt(fjage_gw_t gw);

/// Create an AgentID. The AgentID created using this function should be freed using
/// fjage_aid_destroy().
///
/// @param name           Name of the agent
/// @return               AgentID

fjage_aid_t fjage_aid_create(const char* name);

/// Create an topic. The topic AgentID created using this function should be freed using
/// fjage_aid_destroy().
///
/// @param name           Name of the topic
/// @return               AgentID for the specified topic

fjage_aid_t fjage_aid_topic(const char* topic);

/// Destroy an AgentID. Once destroyed, the AgentID is considered invalid and should no
/// longer be used.
///
/// @param aid            AgentID to destroy

void fjage_aid_destroy(fjage_aid_t aid);

/// Creates a new message. New messages are open in write-only mode for eventual sending.
/// Getters of the message should not be called. Only fjage_msg_set_* and fjage_msg_add_*
/// functions should be called on the message. If the message is eventually not
/// sent, it may be destroyed using fjage_msg_destroy().
///
/// Messages of class org.arl.fjage.GenericMessage are currently unsupported.
///
/// @param clazz          Fully qualified message class
/// @param perf           Performative of the message
/// @return               Message open in write-only mode

fjage_msg_t fjage_msg_create(const char* clazz, fjage_perf_t perf);

/// Destroy a message. Once destroyed, the message is considered invalid and should
/// no longer be used.
///
/// @param msg            Message to destroy

void fjage_msg_destroy(fjage_msg_t msg);

/// Set the recipient of a message.
///
/// @param msg            Message in write-only mode
/// @param aid            AgentID of the recipient

void fjage_msg_set_recipient(fjage_msg_t msg, fjage_aid_t aid);

/// Set the message ID of the request which is being responded to.
///
/// @param msg            Message in write-only mode
/// @param id             Message ID of the request being responded to

void fjage_msg_set_in_reply_to(fjage_msg_t msg, const char* id);

/// Add a string value to a message.
///
/// @param msg            Message in write-only mode
/// @param key            Key
/// @param value          Value

void fjage_msg_add_string(fjage_msg_t msg, const char* key, const char* value);

/// Add an integer value to a message.
///
/// @param msg            Message in write-only mode
/// @param key            Key
/// @param value          Value

void fjage_msg_add_int(fjage_msg_t msg, const char* key, int value);

/// Add a long value to a message.
///
/// @param msg            Message in write-only mode
/// @param key            Key
/// @param value          Value

void fjage_msg_add_long(fjage_msg_t msg, const char* key, long value);

/// Add a floating point value to a message.
///
/// @param msg            Message in write-only mode
/// @param key            Key
/// @param value          Value

void fjage_msg_add_float(fjage_msg_t msg, const char* key, float value);

/// Add a boolean value to a message.
///
/// @param msg            Message in write-only mode
/// @param key            Key
/// @param value          Value

void fjage_msg_add_bool(fjage_msg_t msg, const char* key, bool value);

/// Add a byte array value to a message.
///
/// @param msg            Message in write-only mode
/// @param key            Key
/// @param value          Pointer to the byte array
/// @param len            Length of the byte array

void fjage_msg_add_byte_array(fjage_msg_t msg, const char* key, uint8_t* value, int len);

/// Add an integer array value to a message.
///
/// @param msg            Message in write-only mode
/// @param key            Key
/// @param value          Pointer to the int array
/// @param len            Length of the int array (number of ints)

void fjage_msg_add_int_array(fjage_msg_t msg, const char* key, int32_t* value, int len);

/// Add a 2D integer array value to a message.
/// @param msg            Message in write-only mode
/// @param key            Key
/// @param value          Pointer to the 2D int array (flattened)
/// @param vallen         Length of the flattened int array (number of ints)
/// @param lengths        Pointer to an array of lengths for each row (number of rows = number of elements in lengths array)
/// @param lenlen         Length of the lengths array (number of rows)
void fjage_msg_add_int_array_2d(fjage_msg_t msg, const char* key, int32_t* values, int vallen, int* lengths, int lenlen);

/// Add a floating point array value to a message.
///
/// @param msg            Message in write-only mode
/// @param key            Key
/// @param value          Pointer to the floating point array
/// @param len            Length of the array (in floats)

void fjage_msg_add_float_array(fjage_msg_t msg, const char* key, float* value, int len);

/// Get the message ID. The string returned by this function should
/// not be freed by the caller. However, it will be invalid after the message
/// is destroyed.
///
/// @param msg            Message in read-only mode
/// @return               Message ID

const char* fjage_msg_get_id(fjage_msg_t msg);

/// Get the message class. The string returned by this function should
/// not be freed by the caller. However, it will be invalid after the message
/// is destroyed.
///
/// @param msg            Message in read-only mode
/// @return               Fully qualified message class name

const char* fjage_msg_get_clazz(fjage_msg_t msg);

/// Get the message performative.
///
/// @param msg            Message in read-only mode
/// @return               Message performative

fjage_perf_t fjage_msg_get_performative(fjage_msg_t msg);

/// Get the message recipient. The AgentID returned by this function should
/// not be freed by the caller. However, it will be invalid after the message
/// is destroyed.
///
/// @param msg            Message in read-only mode
/// @return               AgentID of the recipient

fjage_aid_t fjage_msg_get_recipient(fjage_msg_t msg);

/// Get the message sender. The AgentID returned by this function should
/// not be freed by the caller. However, it will be invalid after the message
/// is destroyed.
///
/// @param msg            Message in read-only mode
/// @return               AgentID of the sender

fjage_aid_t fjage_msg_get_sender(fjage_msg_t msg);

/// Get the message ID of the request corresponding to this response.
/// The string returned by this function should not be freed by the caller.
/// However, it will be invalid after the message is destroyed.
///
/// @param msg            Message in read-only mode
/// @return               Message ID of the corresponding request

const char* fjage_msg_get_in_reply_to(fjage_msg_t msg);

/// Get a string value. The string returned by this function should not
/// be freed by the caller. However, it will be invalid after the message
/// is destroyed.
///
/// @param msg            Message in read-only mode
/// @param key            Key
/// @return               String value

const char* fjage_msg_get_string(fjage_msg_t msg, const char* key);

/// Get an integer value.
///
/// @param msg            Message in read-only mode
/// @param key            Key
/// @param defval         Default value, if value unavailable
/// @return               Integer value

int fjage_msg_get_int(fjage_msg_t msg, const char* key, int defval);

/// Get a long value.
///
/// @param msg            Message in read-only mode
/// @param key            Key
/// @param defval         Default value, if value unavailable
/// @return               Long value

long fjage_msg_get_long(fjage_msg_t msg, const char* key, long defval);

/// Get a floating point value.
///
/// @param msg            Message in read-only mode
/// @param key            Key
/// @param defval         Default value, if value unavailable
/// @return               Floating point value

float fjage_msg_get_float(fjage_msg_t msg, const char* key, float defval);

/// Get a boolean value.
///
/// @param msg            Message in read-only mode
/// @param key            Key
/// @param defval         Default value, if value unavailable
/// @return               Boolean value

bool fjage_msg_get_bool(fjage_msg_t msg, const char* key, bool defval);

/// Get a byte array value. If only the length of the array is desired (so that
/// an array can be allocated), passing NULL as value and 0 as maxlen returns
/// the array length.
///
/// @param msg            Message in read-only mode
/// @param key            Key
/// @param value          Pointer to a byte array to receive data, or NULL
/// @param maxlen         The maximum number of bytes to receive, or 0 if value is NULL
/// @return               Number of bytes in the byte array

int fjage_msg_get_byte_array(fjage_msg_t msg, const char* key, uint8_t* value, int maxlen);

/// Get an integer array value. If only the length of the array is desired (so that
/// an array can be allocated), passing NULL as value and 0 as maxlen returns
/// the array length.
///
/// @param msg            Message in read-only mode
/// @param key            Key
/// @param value          Pointer to an int array to receive data, or NULL
/// @param maxlen         The maximum number of ints to receive, or 0 if value is NULL
/// @return               Number of ints in the byte array

int fjage_msg_get_int_array(fjage_msg_t msg, const char* key, int32_t* value, int maxlen);

/// Get a 2D integer array value encoded as a JSON list of lists. The array is
/// returned in flattened row-major order in value, and the length of each row
/// is returned in lengths. If only the lengths are desired, value may be NULL
/// and maxlen set to 0. If only the total number of values is desired, lengths
/// may be NULL and maxrows set to 0.
///
/// @param msg            Message in read-only mode
/// @param key            Key
/// @param value          Pointer to a flattened int array to receive data, or NULL
/// @param maxlen         The maximum number of ints to receive, or 0 if value is NULL
/// @param lengths        Pointer to an array to receive row lengths, or NULL
/// @param maxrows        The maximum number of rows to receive, or 0 if lengths is NULL
/// @return               Total number of ints in the 2D array

int fjage_msg_get_int_array_2d(fjage_msg_t msg, const char* key, int32_t* value, int maxlen, int* lengths, int maxrows);


/// Get a floating point array value. If only the length of the array is desired (so that
/// an array can be allocated), passing NULL as value and 0 as maxlen returns
/// the array length.
///
/// @param msg            Message in read-only mode
/// @param key            Key
/// @param value          Pointer to a floating point array to receive data, or NULL
/// @param maxlen         The maximum number of floats to receive, or 0 if value is NULL
/// @return               Number of floats in the array

int fjage_msg_get_float_array(fjage_msg_t msg, const char* key, float* value, int maxlen);

/// Get an integer parameter from an agent. This is a utility function that sends a ParameterReq to an
/// agent, and returns the value from the agent's response.
///
/// @param aid            AgentID of the target agent
/// @param param          Name of the parameter
/// @param ndx            Index of the parameter (-1 for non-indexed parameters)
/// @param defval         Default value, if value unavailable
/// @return               Parameter value, NULL

int fjage_param_get_int(fjage_gw_t gw, fjage_aid_t aid, const char* param, int ndx, int defval);

/// Get a long parameter from an agent. This is a utility function that sends a ParameterReq to an
/// agent, and returns the value from the agent's response.
///
/// @param gw             Gateway
/// @param aid            AgentID of the target agent
/// @param param          Name of the parameter
/// @param ndx            Index of the parameter (-1 for non-indexed parameters)
/// @param defval         Default value, if value unavailable
/// @return               Parameter value

long fjage_param_get_long(fjage_gw_t gw, fjage_aid_t aid, const char* param, int ndx, long defval);

/// Get a float parameter from an agent. This is a utility function that sends a ParameterReq to an
/// agent, and returns the value from the agent's response.
///
/// @param gw             Gateway
/// @param aid            AgentID of the target agent
/// @param param          Name of the parameter
/// @param ndx            Index of the parameter (-1 for non-indexed parameters)
/// @param defval         Default value, if value unavailable
/// @return               Parameter value

float fjage_param_get_float(fjage_gw_t gw, fjage_aid_t aid, const char* param, int ndx, float defval);

/// Get a boolean parameter from an agent. This is a utility function that sends a ParameterReq to an
/// agent, and returns the value from the agent's response.
///
/// @param gw             Gateway
/// @param aid            AgentID of the target agent
/// @param param          Name of the parameter
/// @param ndx            Index of the parameter (-1 for non-indexed parameters)
/// @param defval         Default value, if value unavailable
/// @return               Parameter value

bool fjage_param_get_bool(fjage_gw_t gw, fjage_aid_t aid, const char* param, int ndx, bool defval);

/// Get a string parameter from an agent. This is a utility function that sends a ParameterReq to an
/// agent, and copies the value from the agent's response into a caller-owned buffer.
/// The buffer is NUL-terminated only if the value is shorter than len; otherwise len bytes are copied without a terminator.
/// Pass NULL to query the value length, then allow one extra byte for the NUL terminator when allocating a buffer.
///
/// @param gw             Gateway
/// @param aid            AgentID of the target agent
/// @param param          Name of the parameter
/// @param ndx            Index of the parameter (-1 for non-indexed parameters)
/// @param strval         Caller-owned writable buffer, or NULL to query the value length
/// @param len            Buffer capacity in bytes, or 0 if strval is NULL
/// @return               Number of value bytes copied, excluding any NUL terminator; full value length if strval is NULL or len <= 0; or -1 on error.

int fjage_param_get_string(fjage_gw_t gw, fjage_aid_t aid, const char* param, int ndx, char* strval, int len);

/// Set an integer parameter on an agent. This is a utility function that sends a ParameterReq to an
/// agent, and returns the value from the agent's response.
///
/// @param gw             Gateway
/// @param aid            AgentID of the target agent
/// @param param          Name of the parameter
/// @param value          Value of the parameter
/// @param ndx            Index of the parameter (-1 for non-indexed parameters)
/// @return               0 on success, error code otherwise

int fjage_param_set_int(fjage_gw_t gw, fjage_aid_t aid, const char* param, int value, int ndx);

/// Set a long parameter on an agent. This is a utility function that sends a ParameterReq to an
/// agent, and returns the value from the agent's response.
///
/// @param gw             Gateway
/// @param aid            AgentID of the target agent
/// @param param          Name of the parameter
/// @param value          Value of the parameter
/// @param ndx            Index of the parameter (-1 for non-indexed parameters)
/// @return               0 on success, error code otherwise

int fjage_param_set_long(fjage_gw_t gw, fjage_aid_t aid, const char* param, long value, int ndx);

/// Set a float parameter on an agent. This is a utility function that sends a ParameterReq to an
/// agent, and returns the value from the agent's response.
///
/// @param gw             Gateway
/// @param aid            AgentID of the target agent
/// @param param          Name of the parameter
/// @param value          Value of the parameter
/// @param ndx            Index of the parameter (-1 for non-indexed parameters)
/// @return               0 on success, error code otherwise

int fjage_param_set_float(fjage_gw_t gw, fjage_aid_t aid, const char* param, float value, int ndx);

/// Set a boolean parameter on an agent. This is a utility function that sends a ParameterReq to an
/// agent, and returns the value from the agent's response.
///
/// @param gw             Gateway
/// @param aid            AgentID of the target agent
/// @param param          Name of the parameter
/// @param value          Value of the parameter
/// @param ndx            Index of the parameter (-1 for non-indexed parameters)
/// @return               0 on success, error code otherwise

int fjage_param_set_bool(fjage_gw_t gw, fjage_aid_t aid, const char* param, bool value, int ndx);

/// Set a string parameter on an agent. This is a utility function that sends a ParameterReq to an
/// agent, and returns the value from the agent's response.
///
/// @param gw             Gateway
/// @param aid            AgentID of the target agent
/// @param param          Name of the parameter
/// @param value          Value of the parameter
/// @param ndx            Index of the parameter (-1 for non-indexed parameters)
/// @return               0 on success, error code otherwise

int fjage_param_set_string(fjage_gw_t gw, fjage_aid_t aid, const char* param, const char* value, int ndx);

#endif
