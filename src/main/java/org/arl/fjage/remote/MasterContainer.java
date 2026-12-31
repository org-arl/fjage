/******************************************************************************

Copyright (c) 2015-2019, Mandar Chitre

This file is part of fjage which is released under Simplified BSD License.
See file LICENSE.txt or go to http://www.opensource.org/licenses/BSD-3-Clause
for full license details.

******************************************************************************/

package org.arl.fjage.remote;

import java.io.UncheckedIOException;
import java.util.*;
import org.arl.fjage.*;
import org.arl.fjage.auth.*;
import org.arl.fjage.connectors.*;

import java.util.concurrent.CopyOnWriteArrayList;
import java.util.concurrent.*;
import java.util.function.Supplier;
import java.util.function.Function;
import java.util.function.Predicate;

/**
 * Master container supporting multiple remote slave containers. Agents in linked
 * master and slave containers function as if they were in the same container,
 * i.e., are able to communicate with each other through messaging, topics and
 * directory services.
 *
 * @author Mandar Chitre
 */
public class MasterContainer extends RemoteContainer implements ConnectionListener {

  ////////////// Private attributes

  private static final long QUERY_TIMEOUT = 5000;
  private static final long REQUEST_TIMEOUT_MARGIN = 100;
  private static final int ALIVE_TIMEOUT = 15000;
  private static final int ALIVE_POLL_INTERVAL = 100;

  private TcpServer tcpListener = null;
  private WebSocketServer websocketListener = null;
  private final CopyOnWriteArrayList<ConnectionHandler> slaves = new CopyOnWriteArrayList<>();
  private final ExecutorService queryExecutor = Executors.newCachedThreadPool();
  private Supplier<Firewall> fwSupplier = AllowAll.SUPPLIER;
  ////////////// Constructors

  /**
   * Creates a master container, runs its TCP server on an automatically selected port.
   *
   * @param platform platform on which the container runs.
   */
  public MasterContainer(Platform platform) {
    super(platform);
    openTcpServer(0);
  }

  /**
   * Creates a master container, runs its TCP server on an automatically selected port,
   * with a specified firewall supplier.
   *
   * @param platform platform on which the container runs.
   * @param fwSupplier firewall supplier to use.
   */
  public MasterContainer(Platform platform, Supplier<Firewall> fwSupplier) {
    super(platform);
    this.fwSupplier = fwSupplier;
    openTcpServer(0);
  }

  /**
   * Creates a master container, runs its TCP server on a specified port.
   *
   * @param platform platform on which the container runs.
   * @param port port on which the container's TCP server runs.
   */
  public MasterContainer(Platform platform, int port) {
    super(platform);
    openTcpServer(port);
  }

  /**
   * Creates a master container, runs its TCP server on a specified port,
   * with a specified firewall supplier.
   *
   * @param platform platform on which the container runs.
   * @param port port on which the container's TCP server runs.
   * @param fwSupplier firewall supplier to use.
   */
  public MasterContainer(Platform platform, int port, Supplier<Firewall> fwSupplier) {
    super(platform);
    this.fwSupplier = fwSupplier;
    openTcpServer(port);
  }

  /**
   * Creates a named master container, runs its TCP server on an automatically selected port.
   *
   * @param platform platform on which the container runs.
   * @param name name of the container.
   */
  public MasterContainer(Platform platform, String name) {
    super(platform, name);
    openTcpServer(0);
  }

  /**
   * Creates a named master container, runs its TCP server on an automatically selected port,
   * with a specified firewall supplier.
   *
   * @param platform platform on which the container runs.
   * @param name name of the container.
   * @param fwSupplier firewall supplier to use.
   */
  public MasterContainer(Platform platform, String name, Supplier<Firewall> fwSupplier) {
    super(platform, name);
    this.fwSupplier = fwSupplier;
    openTcpServer(0);
  }

  /**
   * Creates a named master container, runs its TCP server on a specified port.
   *
   * @param platform platform on which the container runs.
   * @param name of the container.
   * @param port port on which the container's TCP server runs.
   */
  public MasterContainer(Platform platform, String name, int port) {
    super(platform, name);
    openTcpServer(port);
  }

  /**
   * Creates a named master container, runs its TCP server on a specified port,
   * with a specified firewall supplier.
   *
   * @param platform platform on which the container runs.
   * @param name of the container.
   * @param port port on which the container's TCP server runs.
   * @param fwSupplier firewall supplier to use.
   */
  public MasterContainer(Platform platform, String name, int port, Supplier<Firewall> fwSupplier) {
    super(platform, name);
    this.fwSupplier = fwSupplier;
    openTcpServer(port);
  }

  /**
   * Gets the TCP port on which the master container listens for connections.
   *
   * @return port on which the container's TCP server runs, -1 if none.
   */
  public int getPort() {
    if (tcpListener == null) return -1;
    return tcpListener.getPort();
  }

  /**
   * Adds a connector over which the master container listens. The connector uses
   * a firewall acquired from the firewall supplier configured for the container.
   *
   * @param conn connector.
   */
  public void addConnector(Connector conn) {
    log.info("Listening on "+conn.getName());
    ConnectionHandler t = new ConnectionHandler(conn, MasterContainer.this, fwSupplier.get());
    slaves.add(t);
    t.start();
  }

  /**
   * Adds a connector over which the master container listens, but with a custom
   * firewall for that connector.
   *
   * @param conn connector.
   * @param fw firewall.
   */
  public void addConnector(Connector conn, Firewall fw) {
    log.info("Listening on "+conn.getName());
    ConnectionHandler t = new ConnectionHandler(conn, MasterContainer.this, fw);
    slaves.add(t);
    t.start();
  }

  /**
   * Gets a list of connector URLs that slaves can use to access the master container.
   */
  public String[] getConnectors() {
    List<String> urls = new ArrayList<>();
    if (tcpListener != null) urls.add(tcpListener.toString());
    slaves.forEach(slave -> urls.add(slave.toString()));
    return urls.toArray(new String[0]);
  }

  /**
   * Gets a list of connection handlers for the slaves connected to this master container.
   *
   * @return array of connection handlers.
   */
  public ConnectionHandler[] getConnectionHandlers(){
    return slaves.toArray(new ConnectionHandler[0]);
  }

  /////////////// Container interface methods to override
  @Override
  protected boolean isDuplicate(AgentID aid) {
    if (super.isDuplicate(aid)) return true;
    for (ConnectionHandler slave: slaves) {
      AgentID gw = slave.getGatewayAgent();
      if (gw != null && gw.equals(aid)) return true;
    }
    final boolean[] duplicate = {false};
    querySlaves(slave -> {
      JsonMessage rq = JsonMessage.createActionRequest(Action.CONTAINS_AGENT);
      rq.agentID = aid;
      return rq;
    }, rsp -> {
      duplicate[0] = Boolean.TRUE.equals(rsp.answer);
      return duplicate[0];
    });
    return duplicate[0];
  }

  @Override
  public boolean send(Message m) {
    return send(m, true);
  }

  @Override
  public boolean send(Message m, boolean relay) {
    boolean sent = super.send(m, false);
    AgentID aid = m.getRecipient();
    if (aid == null) return false;
    if (sent && !aid.isTopic()) return true;
    if (!relay) return false;
    JsonMessage rq = JsonMessage.createActionRequest(Action.SEND);
    rq.message = m;
    rq.relay = false;
    String json = null;
    for (ConnectionHandler slave: slaves) {
      if (!slave.wantsMessagesFor(aid)) continue;
      if (json == null) {
        try {
          json = rq.toJson();
        } catch (IllegalArgumentException ex) {
          log.warning("Message " + m.getMessageID() + " not relayed: " + ex.getMessage());
          return sent;
        }
      }
      slave.sendAsync(json);
    }
    return true;
  }

  @Override
  public AgentID[] getAgents() {
    AgentID[] aids = super.getAgents();
    Set<AgentID> allAgents = new LinkedHashSet<>(Arrays.asList(aids));
    querySlaves(slave -> JsonMessage.createActionRequest(Action.AGENTS), rsp -> {
      if (rsp.agentIDs == null) return false;
      rsp.applyAgentTypes();
      allAgents.addAll(Arrays.asList(rsp.agentIDs));
      return false;
    });
    // A connection can become a gateway connection while it is being queried, so the gateway
    // agents are added last: added first, one that the query then skips would be left out.
    for (ConnectionHandler slave: slaves) {
      AgentID gw = slave.getGatewayAgent();
      if (gw != null) allAgents.add(gw);
    }
    return allAgents.toArray(new AgentID[0]);
  }

  @Override
  public String[] getServices() {
    String[] services = super.getServices();
    Set<String> allServices = new LinkedHashSet<>(Arrays.asList(services));
    querySlaves(slave -> JsonMessage.createActionRequest(Action.SERVICES), rsp -> {
      if (rsp.services != null) allServices.addAll(Arrays.asList(rsp.services));
      return false;
    });
    return allServices.toArray(new String[0]);
  }

  @Override
  public AgentID agentForService(String service) {
    AgentID aid = super.agentForService(service);
    if (aid != null) return aid;
    final AgentID[] agent = {null};
    querySlaves(slave -> {
      JsonMessage rq = JsonMessage.createActionRequest(Action.AGENT_FOR_SERVICE);
      rq.service = service;
      return rq;
    }, rsp -> {
      if (rsp.agentID == null || rsp.agentID.getName().isEmpty()) return false;
      agent[0] = rsp.agentID;
      return true;
    });
    return agent[0];
  }

  /**
   * Gets the agent IDs of all agents that provide a given service.
   * @param service name of the service.
   * @return array of agent IDs, empty if no agents provide the service.
   */
  @Override
  public AgentID[] agentsForService(String service) {
    AgentID[] aids = super.agentsForService(service);
    if (aids == null) aids = new AgentID[0];
    List<AgentID> allAgents = new ArrayList<>(Arrays.asList(aids));
    querySlaves(slave -> {
      JsonMessage rq = JsonMessage.createActionRequest(Action.AGENTS_FOR_SERVICE);
      rq.service = service;
      return rq;
    }, rsp -> {
      if (rsp.agentIDs != null) allAgents.addAll(Arrays.asList(rsp.agentIDs));
      return false;
    });
    return allAgents.toArray(new AgentID[0]);
  }

  /**
   * Queries all connected slave containers with a request and waits for responses until the timeout expires.
   * The request is generated by the requestFactory function, and the responseHandler function is called
   * for each response received. If the responseHandler returns true, the query is terminated early.
   * @param requestFactory - a function that takes a ConnectionHandler and returns a JsonMessage request to send to that slave.
   * @param responseHandler - a function that takes a JsonMessage response and returns true if the query should terminate early, false otherwise.
   */
  private void querySlaves(Function<ConnectionHandler, JsonMessage> requestFactory, Predicate<JsonMessage> responseHandler) {
    long deadline = System.nanoTime() + TimeUnit.MILLISECONDS.toNanos(QUERY_TIMEOUT);
    CompletionService<JsonMessage> completion = new ExecutorCompletionService<>(queryExecutor);
    List<Future<JsonMessage>> futures = new ArrayList<>();
    try {
      for (ConnectionHandler slave: new ArrayList<>(slaves)) {
        if (slave.isGateway()) continue;      // lightweight gateway connections hold no directory info
        if (deadline - System.nanoTime() <= 0) break;
        try {
          futures.add(completion.submit(() -> {
            long remaining = deadline - System.nanoTime();
            if (remaining <= 0) return null;
            long timeout = TimeUnit.NANOSECONDS.toMillis(remaining) - REQUEST_TIMEOUT_MARGIN;
            if (timeout <= 0) return null;
            JsonMessage rq = requestFactory.apply(slave);
            JsonMessage rsp = slave.request(rq, timeout);
            if (rsp != null && rq.action == Action.AGENTS) slave.classify(rsp);
            return rsp;
          }));
        } catch (RejectedExecutionException ex) {
          break;
        }
      }
      for (int pending = futures.size(); pending > 0; pending--) {
        long remaining = deadline - System.nanoTime();
        if (remaining <= 0) break;
        Future<JsonMessage> future;
        try {
          future = completion.poll(remaining, TimeUnit.NANOSECONDS);
        } catch (InterruptedException ex) {
          Thread.currentThread().interrupt();
          break;
        }
        if (future == null) break;
        try {
          JsonMessage rsp = future.get();
          if (rsp != null && responseHandler.test(rsp)) break;
        } catch (CancellationException | ExecutionException ex) {
          // A disconnected or failed slave contributes no result.
        } catch (InterruptedException ex) {
          Thread.currentThread().interrupt();
          break;
        }
      }
    } finally {
      for (Future<JsonMessage> future: futures)
        if (!future.isDone()) future.cancel(true);
    }
  }

  /**
   * Called by a ConnectionHandler when it classifies its connection as a lightweight gateway
   * connection. If the gateway agent's name is held by an agent, the connection is asked to
   * shut down and closed, since two holders of one agent name would make message routing
   * ambiguous. If the name is held by another gateway connection, the two are the same gateway
   * reconnecting, typically before the loss of its old connection has been detected, so the
   * older of the two connections is asked to shut down and closed instead. The shutdown is lost
   * on a dead connection, and stops a different gateway that is using the same name.
   */
  void gatewayClassified(ConnectionHandler handler) {
    AgentID aid = handler.getGatewayAgent();
    if (aid == null) return;
    String shutdown = JsonMessage.createActionRequest(Action.SHUTDOWN).toJson();
    if (super.isDuplicate(aid)) {
      log.warning("Gateway agent name collision: "+aid.getName()+" on connection "+handler.getName()+
        " conflicts with an existing agent, shutting down connection");
      handler.send(shutdown);
      handler.close();
      return;
    }
    for (ConnectionHandler slave: slaves) {
      if (slave == handler || !aid.equals(slave.getGatewayAgent())) continue;
      ConnectionHandler older = slave.isOlderThan(handler) ? slave : handler;
      ConnectionHandler newer = older == slave ? handler : slave;
      log.info("Gateway "+aid.getName()+" reconnected on connection "+newer.getName()+
        ", shutting down its old connection "+older.getName());
      older.sendAsyncAndClose(shutdown);
    }
  }

  @Override
  AgentID[] getLocalAgents() {
    return getAgents();
  }

  @Override
  String[] getLocalServices() {
    return getServices();
  }

  @Override
  AgentID localAgentForService(String service) {
    return agentForService(service);
  }

  @Override
  AgentID[] localAgentsForService(String service) {
    return agentsForService(service);
  }

  @Override
  protected void initComplete() {
    for (ConnectionHandler slave: slaves)
      if (!slave.isAlive()) slave.start();
  }

  @Override
  protected void start() {
    if (!running) waitForSlaves();
    super.start();
  }

  @Override
  public void shutdown() {
    if (!running) return;
    queryExecutor.shutdownNow();
    String json = JsonMessage.createActionRequest(Action.SHUTDOWN).toJson();
    for (ConnectionHandler slave: slaves) {
      slave.send(json);
      slave.close();
    }
    slaves.clear();
    if (tcpListener != null) {
      tcpListener.close();
      tcpListener = null;
    }
    if (websocketListener != null){
      websocketListener.close();
      websocketListener = null;
    }
    super.shutdown();
  }

  @Override
  public String toString() {
    String s = getClass().getName()+"@"+name;
    s += "/master/"+platform;
    return s;
  }

  @Override
  public void connectionClosed(ConnectionHandler handler) {
    log.info("Connection "+handler.getName()+" closed");
    slaves.remove(handler);
  }

  /**
   * Opens a WebSocket server at the given context on the web server running on a port.
   * If a web server isn't already created, this will start the web server.
   *
   * @param port web server port.
   * @param context context path for the WebSocket server.
   * @return true if opened, false if already open, the web server cannot be started,
   *         or the context is already in use.
   */
  public boolean openWebSocketServer( int port, String context) {
    return openWebSocketServer(port, context, -1);
  }

  /**
   * Opens a WebSocket server at the given context on the web server running on a port.
   * If a web server isn't already created, this will start the web server.
   *
   * @param port web server port.
   * @param context context path for the WebSocket server.
   * @param maxMsgSize maximum text message size, or -1 for the default.
   * @return true if opened, false if already open, the web server cannot be started,
   *         or the context is already in use.
   */
  public boolean openWebSocketServer( int port, String context, int maxMsgSize) {
    if (websocketListener != null) {
      log.warning("WebSocket server already running at :" + websocketListener.getPort() + websocketListener.getContext());
      return false;
    }
    if (!context.startsWith("/")) throw new IllegalArgumentException("Context must start with '/'");
    try {
      websocketListener = new WebSocketServer(port, context, this, maxMsgSize);
    } catch (UncheckedIOException ex) {
      log.warning(ex.getMessage());
      return false;
    }
    log.info("WebSocketServer running at :" + websocketListener.getPort() + websocketListener.getContext());
    return true;
  }

  public boolean closeWebSocketServer() {
    if (websocketListener == null) {
      log.warning("WebSocket server not running");
      return false;
    }
    websocketListener.close();
    websocketListener = null;
    return true;
  }

  /////////////// ConnectionListener interface method

  @Override
  public void connected(Connector conn) {
    log.info("Incoming connection "+conn.toString());
    ConnectionHandler t = new ConnectionHandler(conn, MasterContainer.this, fwSupplier.get());
    slaves.add(t);
    if (inited) t.start();
  }

  /////////////// Private stuff

  private void waitForSlaves() {
    if (slaves.isEmpty()) return;
    log.fine("Waiting for slaves...");
    boolean allAlive = false;
    for (int i = 0; !allAlive && i < ALIVE_TIMEOUT/ALIVE_POLL_INTERVAL; i++) {
      try {
        Thread.sleep(ALIVE_POLL_INTERVAL);
      } catch(InterruptedException e) {
        Thread.currentThread().interrupt();
      }
      allAlive = true;
      for (ConnectionHandler slave: slaves) {
        if (!slave.isConnectionAlive()) {
          allAlive = false;
          break;
        }
      }
    }
    if (allAlive) log.fine("All slaves are alive");
    else log.warning("Some slaves timed out!");
  }

  private void openTcpServer(int port) {
    tcpListener = new TcpServer(port, this);
    log.info("Listening on port "+ tcpListener.getPort());
  }

}
