/******************************************************************************

Copyright (c) 2015, Mandar Chitre

This file is part of fjage which is released under Simplified BSD License.
See file LICENSE.txt or go to http://www.opensource.org/licenses/BSD-3-Clause
for full license details.

******************************************************************************/

package org.arl.fjage.remote;

import com.google.gson.Gson;
import com.google.gson.JsonElement;
import com.google.gson.JsonObject;
import com.google.gson.JsonPrimitive;
import com.google.gson.JsonSyntaxException;
import com.google.gson.TypeAdapter;
import com.google.gson.TypeAdapterFactory;
import com.google.gson.reflect.TypeToken;
import com.google.gson.stream.JsonReader;
import com.google.gson.stream.JsonToken;
import com.google.gson.stream.JsonWriter;
import org.arl.fjage.GenericValue;
import org.arl.fjage.Message;

import java.io.IOException;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.List;

/**
 * Handles conversion of various data types to JSON.
 */
@SuppressWarnings({"unchecked", "rawtypes"})
class GenericValueAdapterFactory implements TypeAdapterFactory {

  private static final JsonClassResolver resolver = new JsonClassResolver(GenericValueAdapterFactory.class.getClassLoader(), Object.class);
  private static final JsonClassResolver messages = new JsonClassResolver(JsonClassResolver.scriptLoader, Message.class);

  // Groovy-only classes resolve only if they are messages, so a peer cannot initialize other Groovy classes
  private static Class<?> resolve(String name) {
    Class<?> cls = resolver.resolve(name);
    if (cls != null) return cls;
    try {
      return messages.resolve(name);
    } catch (JsonSyntaxException ex) {
      return null;
    }
  }

  public <T> TypeAdapter<T> create(final Gson gson, TypeToken<T> type) {
    final Class<T> rawType = (Class<T>)type.getRawType();
    if (!rawType.equals(GenericValue.class)) return null;
    final GenericValueAdapterFactory parent = this;
    final TypeAdapter<Number> numberDelegate = gson.getAdapter(Number.class);
    final TypeAdapter<JsonElement> treeDelegate = gson.getAdapter(JsonElement.class);
    return new TypeAdapter<T>() {

      @Override
      public void write(JsonWriter out, T value) throws IOException {
        if (value == null) {
          out.nullValue();
          return;
        }
        Class type = ((GenericValue)value).getType();
        if (type == null) {
          out.nullValue();
          return;
        }
        if (Number.class.isAssignableFrom(type)) out.value((Number)((GenericValue)value).getValue());
        else if (type.equals(String.class)) out.value((String)((GenericValue)value).getValue());
        else if (type.equals(Boolean.class)) out.value((Boolean)((GenericValue)value).getValue());
        else if (List.class.isAssignableFrom(type) || (type.isArray() && type.getComponentType().isPrimitive())) {
          TypeAdapter delegate = gson.getAdapter(TypeToken.get(type));
          Object v = ((GenericValue)value).getValue();
          delegate.write(out, v);
        }
        else if (Map.class.isAssignableFrom(type)) {
          TypeAdapter delegate = gson.getAdapter(TypeToken.get(type));
          Object v = ((GenericValue)value).getValue();
          delegate.write(out, v);
        }
        else {
          out.beginObject();
          out.name("clazz").value(type.getName());
          out.name("data");
          TypeAdapter delegate = gson.getAdapter(TypeToken.get(type));
          Object v = ((GenericValue)value).getValue();
          delegate.write(out, v);
          out.endObject();
        }
      }

      @Override
      public T read(JsonReader in) throws IOException {
        if (in.peek() == JsonToken.NULL) {
          in.nextNull();
          return null;
        }
        return (T) new GenericValue(value(in));
      }

      private Object value(JsonReader in) throws IOException {
        switch (in.peek()) {
          case NUMBER: return numberDelegate.read(in);
          case STRING: return in.nextString();
          case BOOLEAN: return in.nextBoolean();
          case BEGIN_ARRAY:
            List<Object> list = new ArrayList<>();
            in.beginArray();
            while (in.hasNext()) list.add(value(in));
            in.endArray();
            return list;
          case BEGIN_OBJECT: return object(in);
          default:
            in.skipValue();
            return null;
        }
      }

      private Object object(JsonReader in) throws IOException {
        Map<String,Object> map = new LinkedHashMap<>();
        String clazz = null;
        Class<?> cls;
        JsonElement early = null;
        in.beginObject();
        while (in.hasNext()) {
          String name = in.nextName();
          if (name.equals("clazz") && in.peek() == JsonToken.STRING) {
            clazz = in.nextString();
            map.put(name, clazz);
          } else if (name.equals("data") && clazz != null && (cls = resolve(clazz)) != null) {
            Object v = Message.class.isAssignableFrom(cls) ? typed(cls, clazz, treeDelegate.read(in)) : gson.getAdapter(cls).read(in);
            while (in.hasNext()) {
              in.nextName();
              in.skipValue();
            }
            in.endObject();
            return v;
          } else if (name.equals("data") && !map.containsKey("clazz")) {
            early = treeDelegate.read(in);
            map.put(name, null);
          } else map.put(name, value(in));
        }
        in.endObject();
        if (early == null) return map;
        cls = clazz == null ? null : resolve(clazz);
        if (cls != null) return typed(cls, clazz, early);
        map.put("data", value(early));
        return map;
      }

      private Object typed(Class<?> cls, String clazz, JsonElement data) {
        JsonElement json = data;
        if (Message.class.isAssignableFrom(cls)) {
          JsonObject wrapper = new JsonObject();
          wrapper.addProperty("clazz", clazz);
          wrapper.add("data", data);
          json = wrapper;
        }
        return gson.fromJson(json.toString(), cls);
      }

      private Object value(JsonElement e) {
        if (e.isJsonNull()) return null;
        if (e.isJsonArray()) {
          List<Object> list = new ArrayList<>();
          for (JsonElement x: e.getAsJsonArray()) list.add(value(x));
          return list;
        }
        if (e.isJsonObject()) {
          JsonObject obj = e.getAsJsonObject();
          JsonElement clazz = obj.get("clazz");
          Class<?> cls = obj.has("data") && clazz != null && clazz.isJsonPrimitive() && clazz.getAsJsonPrimitive().isString() ? resolve(clazz.getAsString()) : null;
          if (cls != null) return typed(cls, clazz.getAsString(), obj.get("data"));
          Map<String,Object> map = new LinkedHashMap<>();
          for (Map.Entry<String,JsonElement> x: obj.entrySet()) map.put(x.getKey(), value(x.getValue()));
          return map;
        }
        JsonPrimitive p = e.getAsJsonPrimitive();
        if (p.isBoolean()) return p.getAsBoolean();
        if (p.isNumber()) return gson.fromJson(p, Number.class);
        return p.getAsString();
      }

    };
  }

}
