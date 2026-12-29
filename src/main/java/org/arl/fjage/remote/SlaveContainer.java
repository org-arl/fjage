/******************************************************************************

Copyright (c) 2015-2019, Mandar Chitre

This file is part of fjage which is released under Simplified BSD License.
See file LICENSE.txt or go to http://www.opensource.org/licenses/BSD-3-Clause
for full license details.

******************************************************************************/

package org.arl.fjage.remote;

import java.io.IOException;
import java.util.*;
import org.arl.fjage.*;
import org.arl.fjage.auth.AuthFailureException;
import org.arl.fjage.connectors.*;

/**
 * Slave container attached to a master container. Agents in linked
 * master and slave containers function as if they were in the same container,
 * i.e., are able to communicate with each other through messaging, topics and
 * directory services.
 *
 * @author Mandar Chitre
 */
public class SlaveContainer extends RemoteContainer {

  ////////////// Private attributes

  private static final long DIRECTORY_QUERY_TIMEOUT = 6000;
  private static final long REQUEST_TIMEOUT = 2000;

  private volatile ConnectionHandler master;
  private final String hostname;
  private String settings;
  private final int port;
  private final int baud;
  private volatile boolean quit = false;
  private volatile Thread connectionManager;
  private String watchListCache = null;

  ////////////// Constructors

  /**
   * Creates a slave container connecting over a TCP socket.
   *
   * @param platform platform on which the container runs.
   * @param hostname hostname of the master container.
   * @param port port on which the master container's TCP server runs.
   */
  public SlaveContainer(Platform platform, String hostname, int port) {
    super(platform);
    this.hostname = hostname;
    this.port = port;
    this.baud = -1;
    connectToMaster();
  }

  /**
   * Creates a named slave container connecting over a TCP socket.
   *
   * @param platform platform on which the container runs.
   * @param name name of the container.
   * @param hostname hostname of the master container.
   * @param port port on which the master container's TCP server runs.
   */
  public SlaveContainer(Platform platform, String name, String hostname, int port) {
    super(platform, name);
    this.hostname = hostname;
    this.port = port;
    this.baud = -1;
    connectToMaster();
  }

  /**
   * Creates a slave container connecting over a RS232 port.
   *
   * @param platform platform on which the container runs.
   * @param devname device name of the RS232 port.
   * @param baud baud rate for the RS232 port.
   * @param settings RS232 settings (null for defaults, or "N81" for no parity, 8 bits, 1 stop bit).
   */
  public SlaveContainer(Platform platform, String devname, int baud, String settings) {
    super(platform);
    this.hostname = devname;
    this.port = -1;
    this.baud = baud;
    this.settings = settings;
    connectToMaster();
  }

  /**
   * Creates a named slave container connecting over a RS232 port.
   *
   * The RS232 port is assumed to be working with 8 data bits, 1 stop bit and no parity.
   *
   * @param platform platform on which the container runs.
   * @param name name of the container.
   * @param devname device name of the RS232 port.
   * @param baud baud rate for the RS232 port.
   * @param settings RS232 settings (null for defaults, or "N81" for no parity, 8 bits, 1 stop bit).
   */
  public SlaveContainer(Platform platform, String name, String devname, int baud, String settings) {
    super(platform, name);
    this.hostname = devname;
    this.port = -1;
    this.baud = baud;
    this.settings = settings;
    connectToMaster();
  }

  /////////////// slave-specific methods

  /**
   * Authenticate to master container.
   *
   * @param creds credentials to authenticate with.
   * @return true if authenticated, false otherwise.
   */
  public boolean authenticate(String creds) {
    ConnectionHandler localMaster = master;
    if (localMaster == null) return false;
    JsonMessage rq = JsonMessage.createActionRequest(Action.AUTH);
    rq.creds = creds;
    JsonMessage rsp = localMaster.request(rq, REQUEST_TIMEOUT);
    return rsp != null && rsp.auth != null && rsp.auth;
  }

  /**
   * Checks for authentication failure on send.
   * <p>
   * INTERNAL USE ONLY.
   */
  public void checkAuthFailure(String id) {
    ConnectionHandler localMaster = master;    // master may be nulled on connection loss
    if (localMaster != null && localMaster.checkAuthFailure(id)) throw new AuthFailureException();
  }

  /////////////// Container interface methods to override

  @Override
  protected boolean isDuplicate(AgentID aid) {
    if (super.isDuplicate(aid)) return true;
    ConnectionHandler localMaster = master;
    if (localMaster == null) return false;
    JsonMessage rq = JsonMessage.createActionRequest(Action.AGENTS);
    JsonMessage rsp = localMaster.request(rq, DIRECTORY_QUERY_TIMEOUT);
    if (rsp == null) return false;
    if (rsp.agentIDs != null) return Arrays.asList(rsp.agentIDs).contains(aid);
    if (rsp.auth == null || rsp.auth) return false;
    rq = JsonMessage.createActionRequest(Action.CONTAINS_AGENT);
    rq.agentID = aid;
    rsp = localMaster.request(rq, DIRECTORY_QUERY_TIMEOUT);
    return rsp != null && rsp.answer != null && rsp.answer;
  }

  @Override
  public boolean send(Message m) {
    return send(m, true);
  }

  @Override
  public boolean send(Message m, boolean relay) {
    if (!running) return false;
    ConnectionHandler localMaster = master;
    if (localMaster == null) return false;
    AgentID aid = m.getRecipient();
    if (aid == null) return false;
    if (aid.isTopic()) {
      if (!relay) return super.send(m, false);
      JsonMessage rq = JsonMessage.createActionRequest(Action.SEND);
      rq.id = m.getMessageID();
      rq.message = m;
      rq.relay = true;
      String json = rq.toJson();
      localMaster.send(json);
    } else {
      if (super.send(m, false)) return true;
      if (!relay) return false;
      JsonMessage rq = JsonMessage.createActionRequest(Action.SEND);
      rq.id = m.getMessageID();
      rq.message = m;
      rq.relay = true;
      String json = rq.toJson();
      localMaster.send(json);
    }
    return true;
  }

  @Override
  public AgentID[] getAgents() {
    ConnectionHandler localMaster = master;
    if (localMaster == null) return null;
    JsonMessage rq = JsonMessage.createActionRequest(Action.AGENTS);
    JsonMessage rsp = localMaster.request(rq, DIRECTORY_QUERY_TIMEOUT);
    if (rsp == null) return null;
    if (rsp.auth != null && !rsp.auth) throw new AuthFailureException();
    rsp.applyAgentTypes();
    return rsp.agentIDs;
  }

  @Override
  public String[] getServices() {
    ConnectionHandler localMaster = master;
    if (localMaster == null) return null;
    JsonMessage rq = JsonMessage.createActionRequest(Action.SERVICES);
    JsonMessage rsp = localMaster.request(rq, DIRECTORY_QUERY_TIMEOUT);
    if (rsp == null) return null;
    if (rsp.auth != null && !rsp.auth) throw new AuthFailureException();
    return rsp.services;
  }

  @Override
  public AgentID agentForService(String service) {
    ConnectionHandler localMaster = master;
    if (localMaster == null) return null;
    JsonMessage rq = JsonMessage.createActionRequest(Action.AGENT_FOR_SERVICE);
    rq.service = service;
    JsonMessage rsp = localMaster.request(rq, DIRECTORY_QUERY_TIMEOUT);
    if (rsp == null) return null;
    if (rsp.auth != null && !rsp.auth) throw new AuthFailureException();
    return rsp.agentID;
  }

  @Override
  public AgentID[] agentsForService(String service) {
    ConnectionHandler localMaster = master;
    if (localMaster == null) return null;
    JsonMessage rq = JsonMessage.createActionRequest(Action.AGENTS_FOR_SERVICE);
    rq.service = service;
    JsonMessage rsp = localMaster.request(rq, DIRECTORY_QUERY_TIMEOUT);
    if (rsp == null) return null;
    if (rsp.auth != null && !rsp.auth) throw new AuthFailureException();
    return rsp.agentIDs;
  }

  @Override
  AgentID[] getLocalAgents() {
    return super.getAgents();
  }
  @Override
  String[] getLocalServices() {
    return super.getServices();
  }

  @Override
  AgentID localAgentForService(String service) {
    return super.agentForService(service);
  }

  @Override
  AgentID[] localAgentsForService(String service) {
    return super.agentsForService(service);
  }

  @Override
  protected void initComplete() {
    log.fine("Waiting for master...");
    while (!quit) {
      ConnectionHandler localMaster = master;
      if (localMaster != null && localMaster.isConnectionAlive()) break;
      try {
        Thread.sleep(100);
      } catch(InterruptedException e) {
        Thread.currentThread().interrupt();
      }
    }
    log.fine("Connection to master OK");
  }

  @Override
  public void shutdown() {
    quit = true;
    ConnectionHandler localMaster = master;
    if (localMaster != null) localMaster.close();
    Thread t = connectionManager;
    if (t != null) {
      t.interrupt();
      if (t != Thread.currentThread()) {
        try {
          t.join(REQUEST_TIMEOUT);
        } catch (InterruptedException ex) {
          Thread.currentThread().interrupt();
        }
      }
    }
    super.shutdown();
  }

  @Override
  public String getState() {
    if (!running) return "Not running";
    if (master == null) return "Running, connecting to " + displayhost(hostname, port, baud);
    return "Running, connected to "+ displayhost(hostname, port, baud);
  }

  @Override
  public String toString() {
    String s = getClass().getName()+"@"+name;
    s += "/slave/"+platform;
    return s;
  }

  @Override
  public void connectionClosed(ConnectionHandler handler) {
    // do nothing
  }

  /////////////// Observers

  public AgentID add(String name, Agent agent) {
    AgentID aid = super.add(name, agent);
    if (aid != null) updateWatchList();
    return aid;
  }

  protected void start() {
    super.start();
    updateWatchList();
  }

  public boolean kill(AgentID aid) {
    boolean rv = super.kill(aid);
    if (rv) updateWatchList();
    return rv;
  }

  public boolean subscribe(AgentID aid, AgentID topic) {
    boolean rv = super.subscribe(aid, topic);
    if (rv) updateWatchList();
    return rv;
  }

  public boolean unsubscribe(AgentID aid, AgentID topic) {
    boolean rv = super.unsubscribe(aid, topic);
    if (rv) updateWatchList();
    return rv;
  }

  public void unsubscribe(AgentID aid) {
    super.unsubscribe(aid);
    updateWatchList();
  }

  /////////////// Private stuff

  private void tryConnecting() throws IOException {
    Connector conn;
    if (port >= 0) conn = new TcpConnector(hostname, port);
    else conn = new SerialPortConnector(hostname, baud, settings);
    master = new ConnectionHandler(conn, SlaveContainer.this);
  }

  private void connectToMaster() {
    connectionManager = new Thread(getClass().getSimpleName()+">"+hostname) {
      @Override
      public void run() {
        try {
          while (!quit) {
            try {
              tryConnecting();
              log.info("Connected to "+ displayhost(hostname, port, baud));
              while (!quit && !inited) Thread.sleep(100);
              master.start();
              master.join();
              log.info("Connection to "+  displayhost(hostname, port, baud) + " lost");
              synchronized (SlaveContainer.this) {
                master = null;
              }
            } catch (IOException ex) {
              // do nothing
            }
            if (!quit) Thread.sleep(1000);
          }
        } catch (InterruptedException ex) {
          if (!quit) log.warning("Connection manager interrupted!");
        } finally {
          synchronized (SlaveContainer.this) {
            if (connectionManager == Thread.currentThread()) connectionManager = null;
          }
        }
      }
    };
    connectionManager.setDaemon(true);
    connectionManager.start();
  }

  private synchronized void updateWatchList() {
    if (master == null) return;
    List<AgentID> watchList = new ArrayList<>();
    Collections.addAll(watchList, getLocalAgents());
    for (AgentID aid: topics.keySet())
      if (!topics.get(aid).isEmpty())
        watchList.add(aid);
    JsonMessage rq = JsonMessage.createActionRequest(Action.WANTS_MESSAGES_FOR);
    rq.agentIDs = watchList.toArray(new AgentID[watchList.size()]);
    String json = rq.toJson();
    if (watchListCache == null || !watchListCache.equals(json)) {
      master.send(json);
      watchListCache = json;
    }
  }

  private static String displayhost(String hostname, int port, int baud) {
    return hostname + (port >= 0 ? ":" + port : "@" + baud);
  }

}
