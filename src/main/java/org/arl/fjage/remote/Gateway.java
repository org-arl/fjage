/******************************************************************************

Copyright (c) 2016-2018, Mandar Chitre

This file is part of fjage which is released under Simplified BSD License.
See file LICENSE.txt or go to http://www.opensource.org/licenses/BSD-3-Clause
for full license details.

******************************************************************************/

package org.arl.fjage.remote;

import java.io.*;
import java.util.Objects;
import java.util.UUID;
import java.util.concurrent.TimeUnit;
import org.arl.fjage.*;

/**
 * Gateway to communicate with agents from Java classes. Only agents in a master
 * or slave container can be accessed using this gateway.
 *
 * @author  Mandar Chitre
 */
public class Gateway implements Messenger, Closeable {

  /////////////////////// Constants

  /**
   * Represents a non-blocking timeout of 0 seconds. Can be used with all
   * Agent methods that take a timeout parameter.
   */
  public static final long NON_BLOCKING = 0;

  /**
   * Represents a blocking timeout of infinite time. Can be used with all
   * Agent methods that take a timeout parameter.
   */
  public static final long BLOCKING = -1;

  /**
   * Extra time beyond the requested receive timeout that a non-gateway thread may wait
   * for the gateway agent to complete the receive, to avoid indefinite waits if the
   * scheduled behavior never runs (including for NON_BLOCKING receives).
   */
  private static final long RECEIVE_TIMEOUT_SLACK = 1000;

  //////////// Private attributes

  protected Container container = null;
  protected Agent agent = null;
  protected boolean shutdownContainer = true;
  private final AgentID aid = new AgentID("gateway-"+UUID.randomUUID());

  protected Gateway() {
    // empty constructor to allow extending gateway
  }

  /////////// Interface methods

  /**
   * Creates a gateway connecting to a specified master container over TCP/IP. The platform specified
   * in this call should not be started previously, and will be automatically started
   * by the gateway.
   *
   * @param platform platform to use
   * @param hostname hostname to connect to.
   * @param port TCP port to connect to.
   */
  public Gateway(Platform platform, String hostname, int port) throws IOException {
    container = new SlaveContainer(platform, getAgentID().getName(), hostname, port);
    init();
    platform.start();
  }

  /**
   * Creates a gateway connecting to a specified master container over TCP/IP.
   *
   * @param hostname hostname to connect to.
   * @param port TCP port to connect to.
   */
  public Gateway(String hostname, int port) throws IOException {
    Platform platform = new RealTimePlatform();
    container = new SlaveContainer(platform, getAgentID().getName(), hostname, port);
    init();
    platform.start();
  }

  /**
   * Creates a gateway connecting to a specified master container over RS232. The platform specified
   * in this call should not be started previously, and will be automatically started
   * by the gateway.
   *
   * @param platform platform to use
   * @param devname device name of the RS232 port.
   * @param baud baud rate for the RS232 port.
   * @param settings RS232 settings (null for defaults, or "N81" for no parity, 8 bits, 1 stop bit).
   */
  public Gateway(Platform platform, String devname, int baud, String settings) throws IOException {
    container = new SlaveContainer(platform, getAgentID().getName(), devname, baud, settings);
    init();
    platform.start();
  }

  /**
   * Creates a gateway connecting to a specified master container over RS232.
   *
   * @param devname device name of the RS232 port.
   * @param baud baud rate for the RS232 port.
   * @param settings RS232 settings (null for defaults, or "N81" for no parity, 8 bits, 1 stop bit).
   */
  public Gateway(String devname, int baud, String settings) throws IOException {
    Platform platform = new RealTimePlatform();
    container = new SlaveContainer(platform, getAgentID().getName(), devname, baud, settings);
    init();
    platform.start();
  }

  /**
   * Creates a gateway based on an existing container.
   */
  public Gateway(Container container) {
    this.container = container;
    shutdownContainer = false;
    init();
  }

  protected void init() {
    agent = new Agent() {
      private final Object sync = new Object();
      @Override
      public Message receive(final MessageFilter filter, final long timeout) {
        if (Thread.currentThread().getId() == tid) return super.receive(filter, timeout);
        final Message[] rsp = new Message[1];
        final boolean[] done = new boolean[1];
        synchronized (sync) {
          try {
            add(new OneShotBehavior() {
              @Override
              public void action() {
                try {
                  rsp[0] = receive(filter, timeout);
                } finally {
                  // notify the waiter on all exit paths, including an exception out of
                  // receive(), so that it never sleeps past the requested timeout (issue #437)
                  synchronized (sync) {
                    done[0] = true;
                    sync.notifyAll();
                  }
                }
              }
            });
            // the notify above is the normal wake-up, and stop() notifies if the agent dies;
            // the deadline is a backstop for when the behavior cannot complete in time,
            // measured with nanoTime() and with the slack added without overflow
            long wait = Math.min(timeout, Long.MAX_VALUE - RECEIVE_TIMEOUT_SLACK) + RECEIVE_TIMEOUT_SLACK;
            long deadline = nanoTime() + TimeUnit.MILLISECONDS.toNanos(wait);
            while (!done[0] && getState() != AgentState.FINISHING && getState() != AgentState.FINISHED) {
              if (timeout == BLOCKING) sync.wait();
              else {
                long remaining = deadline - nanoTime();
                if (remaining <= 0) break;
                sync.wait((remaining - 1) / 1_000_000 + 1);
              }
            }
          } catch (InterruptedException ex) {
            Thread.currentThread().interrupt();
            Thread t = thread;
            if (t != null) t.interrupt();
          }
          return rsp[0];
        }
      }
      @Override
      public void stop() {
        super.stop();
        // wake any non-gateway thread waiting in receive(), as the behavior that would
        // have notified it may never run once the agent is stopped
        synchronized (sync) {
          sync.notifyAll();
        }
      }
    };
    container.add(getAgentID().getName(), agent);
  }

  /**
   * Gets the container for the gateway.
   */
  public Container getContainer() {
    return container;
  }

  /**
   * Gets the platform for the gateway.
   */
  public Platform getPlatform() {
    return container.getPlatform();
  }

  /**
   * Authenticate to server.
   *
   * @param creds credentials to authenticate with.
   * @return true if authenticated, false otherwise.
   */
  public boolean authenticate(String creds) {
    if (container != null && container instanceof SlaveContainer)
      return ((SlaveContainer)container).authenticate(creds);
    return false;
  }

  /**
   * Gets the agent ID associated with the gateway.
   *
   * @return agent ID
   */
  public AgentID getAgentID() {
    return aid;
  }

  /**
   * Flushes the incoming message queue.
   */
  public void flush() {
    while (receive() != null);
  }

  /**
   * Closes the gateway. The gateway functionality may no longer be accessed after
   * this method is called.
   */
  @Override
  public void close() {
    if (container != null) {
      if (shutdownContainer) container.shutdown();
      else container.kill(getAgentID());
    }
    agent = null;
    container = null;
  }

  @Override
  public boolean send(final Message m) {
    if (agent == null) return false;
    agent.add(new OneShotBehavior() {
      @Override
      public void action() {
        agent.send(m);
      }
    });
    return true;
  }

  @Override
  public synchronized Message receive(final MessageFilter filter, long timeout) {
    if (agent == null) return null;
    return agent.receive(filter, timeout);
  }

  public Message receive(final MessageFilter filter) {
    return receive(filter, NON_BLOCKING);
  }

  @Override
  public Message receive(long timeout) {
    return receive((MessageFilter)null, timeout);
  }

  @Override
  public final Message receive() {
    return receive((MessageFilter)null, NON_BLOCKING);
  }

  @Override
  public Message receive(final Class<?> cls, long timeout) {
    return receive(cls::isInstance, timeout);
  }

  @Override
  public Message receive(final Class<?> cls) {
    return receive(cls, NON_BLOCKING);
  }

  @Override
  public Message receive(final Message m, long timeout) {
    if (container instanceof SlaveContainer)
      ((SlaveContainer)container).checkAuthFailure(m.getMessageID());
    final String mid = m.getMessageID();
    Message rsp = receive(m1 -> Objects.equals(m1.getInReplyTo(), mid), timeout);
    if (rsp != null) return rsp;
    if (container instanceof SlaveContainer)
      ((SlaveContainer)container).checkAuthFailure(m.getMessageID());
    return null;
  }

  @Override
  public Message receive(final Message m) {
    return receive(m, NON_BLOCKING);
  }

  @Override
  public Message request(Message msg, long timeout) {
    send(msg);
    return receive(msg, timeout);
  }

  @Override
  public Message request(Message msg) {
    return request(msg, 1000);
  }

  /**
   * Returns an object representing the named topic.
   *
   * @param topic name of the topic.
   * @return object representing the topic.
   */
  public AgentID topic(String topic) {
    if (agent == null) return null;
    AgentID t = agent.topic(topic);
    if (t == null) return null;
    return new AgentID(t, this);
  }

  /**
   * Returns an object representing the named topic.
   *
   * @param topic name of the topic.
   * @return object representing the topic.
   */
  public AgentID topic(Enum<?> topic) {
    if (agent == null) return null;
    AgentID t = agent.topic(topic);
    if (t == null) return null;
    return new AgentID(t, this);
  }

  /**
   * Returns an object representing the notification topic for an agent.
   *
   * @param topic agent to get notification topic for.
   * @return object representing the topic.
   */
  public AgentID topic(AgentID topic) {
    if (agent == null) return null;
    AgentID t = agent.topic(topic);
    if (t == null) return null;
    return new AgentID(t, this);
  }

  /**
   * Returns an object representing a named notification topic for an agent.
   *
   * @param aid agent to get notification topic for.
   * @param topic name for the notification topic.
   * @return object representing the topic.
   */
  public AgentID topic(AgentID aid, String topic) {
    if (agent == null) return null;
    AgentID t = agent.topic(aid, topic);
    if (t == null) return null;
    return new AgentID(t, this);
  }

  /**
   * Returns an object representing a named notification topic for an agent.
   *
   * @param aid agent to get notification topic for.
   * @param topic name for the notification topic.
   * @return object representing the topic.
   */
  public AgentID topic(AgentID aid, Enum<?> topic) {
    if (agent == null) return null;
    AgentID t = agent.topic(aid, topic);
    if (t == null) return null;
    return new AgentID(t, this);
  }

  /**
   * Returns an object representing a named agent.
   *
   * @param name name of the agent.
   * @return object representing the agent.
   */
  public AgentID agent(String name) {
    return new AgentID(name, this);
  }

  /**
   * Subscribes the gateway to receive all messages sent to the given topic.
   *
   * @param topic the topic to subscribe to.
   * @return true if the subscription is successful, false otherwise.
   */
  public boolean subscribe(AgentID topic) {
    if (agent == null) return false;
    return agent.subscribe(topic);
  }

  /**
   * Unsubscribes the gateway from a given topic.
   *
   * @param topic the topic to unsubscribe.
   * @return true if the unsubscription is successful, false otherwise.
   */
  public boolean unsubscribe(AgentID topic) {
    if (agent == null) return false;
    return agent.unsubscribe(topic);
  }

  /**
   * Finds all agents visible through the gateway. This includes agents in the
   * master container, and in any container or gateway connected to it.
   *
   * @return an array of agent ids, or null if the agents cannot be determined.
   */
  public AgentID[] agents() {
    if (container == null) return null;
    AgentID[] t = container.getAgents();
    if (t == null) return null;
    for (int i = 0; i < t.length; i++)
      t[i] = new AgentID(t[i], this);
    return t;
  }

  /**
   * Finds all services visible through the gateway. This includes services provided
   * by agents in the master container, and in any container connected to it.
   *
   * @return an array of service names, or null if the services cannot be determined.
   */
  public String[] services() {
    if (container == null) return null;
    return container.getServices();
  }

  /**
   * Checks if an agent is visible through the gateway. This includes agents in the
   * master container, and in any container or gateway connected to it.
   *
   * @param aid agent id to check.
   * @return true if the agent is visible, false otherwise.
   */
  public boolean canLocateAgent(AgentID aid) {
    if (container == null || aid == null) return false;
    return container.canLocateAgent(aid);
  }

  /**
   * Finds an agent that provides a named service. If multiple agents are registered
   * to provide a given service, any of the agents' id may be returned.
   *
   * @param service the named service of interest.
   * @return an agent id for an agent that provides the service.
   */
  public AgentID agentForService(String service) {
    if (container == null) return null;
    AgentID t = container.agentForService(service);
    if (t == null) return null;
    return new AgentID(t, this);
  }

  /**
   * Finds an agent that provides a named service. If multiple agents are registered
   * to provide a given service, any of the agents' id may be returned.
   *
   * @param service the named service of interest.
   * @return an agent id for an agent that provides the service.
   */
  public AgentID agentForService(Enum<?> service) {
    if (container == null) return null;
    AgentID t = container.agentForService(service.getClass().getName()+"."+service);
    if (t == null) return null;
    return new AgentID(t, this);
  }

  /**
   * Finds all agents that provides a named service.
   *
   * @param service the named service of interest.
   * @return an array of agent ids representing all agent that provide the service.
   */
  public AgentID[] agentsForService(String service) {
    if (container == null) return null;
    AgentID[] t = container.agentsForService(service);
    if (t == null) return null;
    for (int i = 0; i < t.length; i++)
      t[i] = new AgentID(t[i], this);
    return t;
  }

  /**
   * Finds all agents that provides a named service.
   *
   * @param service the named service of interest.
   * @return an array of agent ids representing all agent that provide the service.
   */
  public AgentID[] agentsForService(Enum<?> service) {
    if (container == null) return null;
    AgentID[] t = container.agentsForService(service.getClass().getName()+"."+service);
    if (t == null) return null;
    for (int i = 0; i < t.length; i++)
      t[i] = new AgentID(t[i], this);
    return t;
  }

  ////////////// Private methods

  @Override
  public void finalize() {
    close();
  }

}
