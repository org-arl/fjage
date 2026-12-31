/******************************************************************************

Copyright (c) 2015, Mandar Chitre

This file is part of fjage which is released under Simplified BSD License.
See file LICENSE.txt or go to http://www.opensource.org/licenses/BSD-3-Clause
for full license details.

******************************************************************************/

package org.arl.fjage.remote;

import java.lang.reflect.ReflectPermission;
import java.security.AccessController;
import java.security.PrivilegedAction;
import java.util.Date;
import java.util.Objects;
import java.time.Instant;
import java.time.Duration;
import java.util.UUID;
import com.google.gson.*;
import com.google.gson.stream.JsonReader;
import com.google.gson.stream.JsonWriter;
import com.google.gson.stream.JsonToken;
import org.arl.fjage.AgentID;
import org.arl.fjage.Message;
import org.arl.fjage.param.Parameter;

/**
 * Class representing a JSON request/response message.
 */
public class JsonMessage {

  public String id;
  public Action action;
  public Action inResponseTo;
  public AgentID agentID;
  public AgentID[] agentIDs;
  public String[] agentTypes;
  public String service;
  public String[] services;
  public Boolean answer;
  public Message message;
  public Boolean relay;
  public String creds;
  public Boolean auth;
  public String name;

  private static final GsonBuilder gsonBuilder = new GsonBuilder()
    .setFieldNamingPolicy(FieldNamingPolicy.IDENTITY)
    .registerTypeAdapter(Float.class, (JsonSerializer<Float>) (value, type, jsonSerializationContext) -> value.isNaN()?null:new JsonPrimitive(value))
    .registerTypeAdapter(Double.class, (JsonSerializer<Double>) (value, type, jsonSerializationContext) -> value.isNaN()?null:new JsonPrimitive(value))
    .registerTypeAdapter(Date.class, (JsonDeserializer<Date>) (json, typeOfT, context) -> new Date(json.getAsJsonPrimitive().getAsLong()))
    .registerTypeAdapter(Date.class, (JsonSerializer<Date>) (date, type, jsonSerializationContext) -> new JsonPrimitive(date.getTime()))
    .registerTypeAdapter(Instant.class, new InstantTypeAdapter())
    .registerTypeAdapter(Duration.class, new DurationTypeAdapter())
    .registerTypeHierarchyAdapter(AgentID.class, new AgentIDAdapter())
    .registerTypeHierarchyAdapter(Parameter.class, new EnumTypeAdapter())
    .registerTypeAdapterFactory(new MessageAdapterFactory())
    .registerTypeAdapterFactory(new ArrayAdapterFactory())
    .registerTypeAdapterFactory(new GenericValueAdapterFactory())
    .setObjectToNumberStrategy(ToNumberPolicy.LONG_OR_DOUBLE)
    .setNumberToNumberStrategy(ToNumberPolicy.LONG_OR_DOUBLE)
    .serializeSpecialFloatingPointValues()
    .disableHtmlEscaping()
    .enableComplexMapKeySerialization();

  private static volatile Gson gson = gsonBuilder.create();

  public static synchronized void addTypeHierarchyAdapter(Class<?> cls, Object adapter) {
    gsonBuilder.registerTypeHierarchyAdapter(cls, adapter);
    gson = gsonBuilder.create();
  }

  public static synchronized void addTypeAdapterFactory(TypeAdapterFactory factory) {
    gsonBuilder.registerTypeAdapterFactory(factory);
    gson = gsonBuilder.create();
  }

  // Gson reflects over fields, which needs suppressAccessChecks under a SecurityManager. Assert
  // only that permission from fjage, so that a caller without it (e.g. a sandboxed script) can
  // still send and receive messages, while all other checks still apply to the caller.

  private static final ReflectPermission SUPPRESS_ACCESS_CHECKS = new ReflectPermission("suppressAccessChecks");

  public static JsonMessage fromJson(String s) {
    return AccessController.doPrivileged((PrivilegedAction<JsonMessage>) () -> gson.fromJson(s, JsonMessage.class),
      null, SUPPRESS_ACCESS_CHECKS);
  }

  public String toJson() {
    return AccessController.doPrivileged((PrivilegedAction<String>) () -> gson.toJson(this),
      null, SUPPRESS_ACCESS_CHECKS);
  }

  void applyAgentTypes() {
    if (agentIDs == null || agentTypes == null || agentTypes.length != agentIDs.length) return;
    for (int i = 0; i < agentIDs.length; i++)
      agentIDs[i].setType(agentTypes[i]);
  }

  static JsonMessage createActionRequest(Action action) {
    Objects.requireNonNull(action, "action must not be null");
    final JsonMessage msg = new JsonMessage();
    msg.id = UUID.randomUUID().toString();
    msg.action = action;
    return msg;
  }

}
