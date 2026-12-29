/******************************************************************************

Copyright (c) 2026, Mandar Chitre

This file is part of fjage which is released under Simplified BSD License.
See file LICENSE.txt or go to http://www.opensource.org/licenses/BSD-3-Clause
for full license details.

******************************************************************************/

package org.arl.fjage.remote;

import static org.junit.Assert.*;

import java.io.*;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.util.*;
import java.util.concurrent.ConcurrentLinkedQueue;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import org.arl.fjage.*;
import org.arl.fjage.auth.AllowAll;
import org.junit.After;
import org.junit.Test;

public class GatewayConnectionTest {

  private static final long TIMEOUT = 10000;
  private static final long PROMPT_TIMEOUT = 5000;
  private static final int FLOOD_SIZE = 8*1024;    // a message that cannot be sent is logged in full
  private static final int FLOOD_COUNT = 2048;

  private Platform platform;
  private MasterContainer master;
  private final List<Closeable> cleanup = new ArrayList<>();

  @After
  public void shutdown() throws IOException {
    for (Closeable c: cleanup) c.close();
    cleanup.clear();
    if (master != null) master.shutdown();
    if (platform != null) platform.shutdown();
    master = null;
    platform = null;
  }

  @Test
  public void gatewayConnectionIsClassified() throws Exception {
    setup();
    FakeGateway gw = connectFakeGateway("gateway-test1");
    ConnectionHandler handler = waitForClassification("gateway-test1");
    assertNotNull("Connection was not classified as gateway", handler);
    assertEquals("gateway-test1", handler.getGatewayAgent().getName());
    assertTrue("Classification probe (agents) was not received", gw.agentsRequests.get() >= 1);
  }

  @Test
  public void directoryQueriesAreSuppressedAfterClassification() throws Exception {
    setup();
    FakeGateway gw = connectFakeGateway("gateway-test2");
    assertNotNull(waitForClassification("gateway-test2"));
    int requestsAfterClassification = gw.directoryRequests.get();
    master.getServices();
    master.agentForService("some-service");
    master.agentsForService("some-service");
    master.getAgents();
    assertTrue(master.canLocateAgent(new AgentID("nonexistent-agent")) == false);
    Thread.sleep(250);    // allow any stray queries to arrive
    assertEquals("Gateway received directory queries after classification",
      requestsAfterClassification, gw.directoryRequests.get());
  }

  @Test
  public void gatewayAgentVisibleInDirectoryFromCache() throws Exception {
    setup();
    connectFakeGateway("gateway-test3");
    assertNotNull(waitForClassification("gateway-test3"));
    List<String> names = new ArrayList<>();
    for (AgentID aid: master.getAgents()) names.add(aid.getName());
    assertTrue("Gateway agent missing from getAgents()", names.contains("gateway-test3"));
    long started = System.nanoTime();
    assertTrue("canLocateAgent failed for gateway agent", master.canLocateAgent(new AgentID("gateway-test3")));
    long elapsed = System.nanoTime() - started;
    assertTrue("Gateway agent lookup was not answered locally", elapsed < TimeUnit.MILLISECONDS.toNanos(1000));
  }

  @Test
  public void gatewayAgentListedOnceWhenClassifiedByAgentsQuery() throws Exception {
    setup();
    if (!platform.isRunning()) platform.start();
    FakeGateway gw = new FakeGateway(master.getPort(), "gateway-test4", 1);
    cleanup.add(gw);
    assertTrue("Classification probe (agents) was not received", waitUntil(() -> gw.agentsRequests.get() >= 1));
    assertNull("Gateway was classified before it asked for the agent list", gw.classifiedBy(master));
    gw.sendLine("{\"action\": \"agents\", \"id\": \"agents-from-gateway\"}");
    assertTrue("Gateway got no reply to its agents request", waitUntil(() -> gw.responseTo("agents-from-gateway") != null));
    String rsp = gw.responseTo("agents-from-gateway");
    assertEquals("Gateway agent not listed exactly once in " + rsp, 1, rsp.split("gateway-test4", -1).length - 1);
    assertNotNull("Agents query did not classify the gateway", gw.classifiedBy(master));
  }

  @Test
  public void collisionWithLocalAgentShutsDownGateway() throws Exception {
    setup();
    master.add("gateway-dup", new Agent());
    FakeGateway gw = connectFakeGateway("gateway-dup");
    assertTrue("Gateway was not asked to shut down on name collision",
      gw.shutdownReceived.await(TIMEOUT, TimeUnit.MILLISECONDS));
    assertTrue("Gateway connection was not closed on name collision",
      waitUntil(() -> !gw.isConnected()));
  }

  @Test
  public void reconnectingGatewayReplacesItsOldConnection() throws Exception {
    setup();
    FakeGateway first = connectFakeGateway("gateway-dup2");
    ConnectionHandler firstHandler = waitForClassification("gateway-dup2");
    assertNotNull(firstHandler);
    FakeGateway second = connectFakeGateway("gateway-dup2");
    assertTrue("Old gateway connection was not asked to shut down",
      first.shutdownReceived.await(TIMEOUT, TimeUnit.MILLISECONDS));
    assertTrue("Old gateway connection was not closed", waitUntil(() -> !first.isConnected()));
    assertTrue("New gateway connection was not classified", waitUntil(() -> {
      ConnectionHandler[] handlers = master.getConnectionHandlers();
      return handlers.length == 1 && handlers[0] != firstHandler && handlers[0].isGateway();
    }));
    int listed = 0;
    for (AgentID aid: master.getAgents())
      if (aid.getName().equals("gateway-dup2")) listed++;
    assertEquals("Reconnected gateway agent should be listed once", 1, listed);
    assertTrue(master.send(new Message(new AgentID("gateway-dup2"), Performative.INFORM)));
    assertTrue("Message did not reach the new gateway connection", waitUntil(() -> second.hasReceived("send")));
    assertEquals("Reconnecting gateway was asked to shut down", 1, second.shutdownReceived.getCount());
    assertTrue("Reconnecting gateway lost its connection", second.isConnected());
  }

  @Test
  public void newerConnectionIsKeptWhenOlderOneIsClassifiedLast() throws Exception {
    setup();
    FakeGateway older = connectFakeGateway("gateway-dup3", false);
    assertTrue("Older connection was not asked for its agents", waitUntil(() -> older.agentsRequests.get() >= 1));
    FakeGateway newer = connectFakeGateway("gateway-dup3");
    ConnectionHandler newerHandler = waitForClassification("gateway-dup3");
    assertNotNull(newerHandler);
    older.answerAgentsRequests();
    assertTrue("Older gateway connection was not asked to shut down",
      older.shutdownReceived.await(TIMEOUT, TimeUnit.MILLISECONDS));
    assertTrue("Older gateway connection was not closed", waitUntil(() -> !older.isConnected()));
    assertTrue("Newer gateway connection was not kept", waitUntil(() -> {
      ConnectionHandler[] handlers = master.getConnectionHandlers();
      return handlers.length == 1 && handlers[0] == newerHandler;
    }));
    assertTrue(master.send(new Message(new AgentID("gateway-dup3"), Performative.INFORM)));
    assertTrue("Message did not reach the newer gateway connection", waitUntil(() -> newer.hasReceived("send")));
    assertEquals("Newer gateway connection was asked to shut down", 1, newer.shutdownReceived.getCount());
    assertTrue("Newer gateway connection was closed", newer.isConnected());
  }

  @Test
  public void reconnectingGatewayIsNotHeldUpByAnOldConnectionThatStoppedReading() throws Exception {
    setup();
    FakeGateway first = connectFakeGateway("gateway-stuck");
    ConnectionHandler firstHandler = waitForClassification("gateway-stuck");
    assertNotNull(firstHandler);
    first.stopReading();
    GenericMessage flood = new GenericMessage(new AgentID("gateway-stuck"), Performative.INFORM);
    flood.put("data", new String(new char[FLOOD_SIZE]).replace('\0', 'x'));
    for (int i = 0; i < FLOOD_COUNT; i++)
      assertTrue(master.send(flood));
    Thread.sleep(500);    // any write that is still in progress now is blocked on the full buffers
    assertTrue("Write to the old gateway connection is not blocked", isRunning(ConnectionHandler.class, "send"));
    long started = System.currentTimeMillis();
    FakeGateway second = connectFakeGateway("gateway-stuck");
    assertTrue("New gateway connection was not classified", waitUntil(() -> {
      for (ConnectionHandler h: master.getConnectionHandlers())
        if (h != firstHandler && h.isGateway()) return true;
      return false;
    }, PROMPT_TIMEOUT));
    assertTrue(master.send(new Message(new AgentID("gateway-stuck"), Performative.INFORM)));
    assertTrue("Message did not reach the new gateway connection",
      waitUntil(() -> second.hasReceived("send"), PROMPT_TIMEOUT));
    Thread.sleep(500);    // a thread that is still handling the reconnection now is waiting on the old connection
    assertFalse("Thread serving the new gateway connection is waiting on the old connection",
      isRunning(MasterContainer.class, "gatewayClassified"));
    assertTrue("New gateway connection was held up", System.currentTimeMillis() - started < PROMPT_TIMEOUT);
    assertEquals("Reconnecting gateway was asked to shut down", 1, second.shutdownReceived.getCount());
    assertTrue("Reconnecting gateway lost its connection", second.isConnected());
  }

  @Test
  public void emptySlaveIsNotClassifiedAsGateway() throws Exception {
    setup();
    SlaveContainer slave = new SlaveContainer(platform, "localhost", master.getPort());
    platform.start();
    // slave is empty at probe time: must be classified as a regular slave, not a gateway
    assertTrue("Slave connection not established", waitUntil(() -> master.getConnectionHandlers().length == 1));
    ConnectionHandler handler = master.getConnectionHandlers()[0];
    master.getAgents();     // triggers classification from AGENTS traffic if probe was missed
    assertFalse("Empty slave misclassified as gateway", handler.isGateway());
    // agents added later must be visible through directory queries
    slave.add("late-agent", new Agent());
    assertTrue("Agent added after classification not visible", waitUntil(() -> {
      for (AgentID aid: master.getAgents())
        if (aid.getName().equals("late-agent")) return true;
      return false;
    }));
    slave.shutdown();
  }

  @Test
  public void realGatewayClassifiedAndStillReceivesMessages() throws Exception {
    setup();
    master.add("echo", new Agent() {
      @Override
      public void init() {
        add(new MessageBehavior() {
          @Override
          public void onReceive(Message msg) {
            send(new Message(msg, Performative.INFORM));
          }
        });
      }
    });
    platform.start();
    Gateway gw = new Gateway("localhost", master.getPort());
    try {
      assertTrue("Real gateway was not classified", waitUntil(() -> {
        for (ConnectionHandler h: master.getConnectionHandlers())
          if (h.isGateway()) return true;
        return false;
      }));
      Message rsp = gw.request(new Message(new AgentID("echo"), Performative.REQUEST), 5000);
      assertNotNull("Gateway request got no response after classification", rsp);
      assertEquals(Performative.INFORM, rsp.getPerformative());
    } finally {
      gw.close();
    }
  }

  @Test
  public void platformWithMasterAndSlaveStartsWithoutDelay() throws Exception {
    setup();
    master.add("in-master", new Agent());
    SlaveContainer slave = new SlaveContainer(platform, "localhost", master.getPort());
    slave.add("in-slave", new Agent());
    assertTrue("Slave connection not established", waitUntil(() -> master.getConnectionHandlers().length == 1));
    long started = System.nanoTime();
    platform.start();
    long elapsed = System.nanoTime() - started;
    try {
      assertTrue("Platform start waited for a slave on the same platform", elapsed < TimeUnit.MILLISECONDS.toNanos(5000));
      assertTrue("Slave was not alive when the master started", master.getConnectionHandlers()[0].isConnectionAlive());
      assertTrue(master.canLocateAgent(new AgentID("in-slave")));
      assertTrue(slave.canLocateAgent(new AgentID("in-master")));
    } finally {
      slave.shutdown();
    }
  }

  @Test
  public void slaveLocatesAgentsInAllContainers() throws Exception {
    setup();
    master.add("in-master", new Agent());
    SlaveContainer slave1 = new SlaveContainer(platform, "localhost", master.getPort());
    SlaveContainer slave2 = new SlaveContainer(platform, "localhost", master.getPort());
    platform.start();
    Gateway gw = new Gateway("localhost", master.getPort());
    try {
      assertTrue("Slave connections not established", waitUntil(() -> master.getConnectionHandlers().length == 3));
      assertTrue("Slaves not connected", waitUntil(() ->
        slave1.canLocateAgent(new AgentID("in-master")) && slave2.canLocateAgent(new AgentID("in-master"))));
      assertNotNull(slave1.add("in-slave1", new Agent()));
      assertTrue(slave1.canLocateAgent(new AgentID("in-slave1")));
      assertTrue("Agent in another slave not located", slave2.canLocateAgent(new AgentID("in-slave1")));
      assertTrue("Gateway agent not located", slave2.canLocateAgent(gw.getAgentID()));
      assertFalse(slave2.canLocateAgent(new AgentID("nonexistent-agent")));
      assertFalse("containsAgent() must only check the container itself", slave2.containsAgent(new AgentID("in-slave1")));
      assertNull("Agent name in use in another slave was accepted", slave2.add("in-slave1", new Agent()));
      assertNull("Agent name in use in master was accepted", slave2.add("in-master", new Agent()));
      assertNotNull(slave2.add("in-slave2", new Agent()));
    } finally {
      gw.close();
      slave1.shutdown();
      slave2.shutdown();
    }
  }

  @Test
  public void gatewayDirectoryCoversAllContainers() throws Exception {
    setup();
    master.add("in-master", new Agent());
    SlaveContainer slave = new SlaveContainer(platform, "localhost", master.getPort());
    platform.start();
    Gateway gw = new Gateway("localhost", master.getPort());
    try {
      assertTrue("Gateway not connected", waitUntil(() -> gw.canLocateAgent(new AgentID("in-master"))));
      assertTrue("Slave not connected", waitUntil(() -> slave.canLocateAgent(new AgentID("in-master"))));
      assertNotNull(slave.add("in-slave", new Agent()));
      assertTrue("Agent in slave not visible through gateway", gw.canLocateAgent(new AgentID("in-slave")));
      assertTrue(gw.canLocateAgent(gw.getAgentID()));
      assertFalse(gw.canLocateAgent(new AgentID("nonexistent-agent")));
      assertFalse(gw.canLocateAgent(null));
      List<String> names = new ArrayList<>();
      for (AgentID aid: gw.agents()) names.add(aid.getName());
      assertTrue(names.containsAll(Arrays.asList("in-master", "in-slave", gw.getAgentID().getName())));
      assertFalse(names.contains("nonexistent-agent"));
      assertNotNull("Agents found through a gateway must be usable for messaging", gw.agents()[0].getOwner());
      for (AgentID aid: gw.agents())
        if (!aid.equals(gw.getAgentID())) assertEquals("Agent type lost for " + aid, Agent.class.getName(), aid.getType());
      master.register(new AgentID("in-master"), "master-service");
      slave.register(new AgentID("in-slave"), "slave-service");
      List<String> services = Arrays.asList(gw.services());
      assertTrue(services.containsAll(Arrays.asList("master-service", "slave-service")));
    } finally {
      gw.close();
      slave.shutdown();
    }
  }

  @Test
  public void slaveRefusesMasterAgentNameWhenAgentListIsDenied() throws Exception {
    platform = new RealTimePlatform();
    master = new MasterContainer(platform, () -> new AllowAll() {
      @Override
      public boolean permit(JsonMessage rq) {
        return rq.action != Action.AGENTS;
      }
    });
    master.add("in-master", new Agent());
    SlaveContainer slave = new SlaveContainer(platform, "localhost", master.getPort());
    platform.start();
    try {
      assertTrue("Slave not connected", waitUntil(() -> slave.canLocateAgent(new AgentID("in-master"))));
      assertFalse(slave.canLocateAgent(new AgentID("nonexistent-agent")));
      assertNull("Agent name in use in master was accepted", slave.add("in-master", new Agent()));
      assertNotNull(slave.add("in-slave", new Agent()));
    } finally {
      slave.shutdown();
    }
  }

  //////// helpers

  private void setup() {
    platform = new RealTimePlatform();
    master = new MasterContainer(platform);
  }

  private FakeGateway connectFakeGateway(String name) throws IOException {
    return connectFakeGateway(name, true);
  }

  private FakeGateway connectFakeGateway(String name, boolean answerAgentsRequests) throws IOException {
    if (!platform.isRunning()) platform.start();
    FakeGateway gw = new FakeGateway(master.getPort(), name, answerAgentsRequests);
    cleanup.add(gw);
    return gw;
  }

  private ConnectionHandler waitForClassification(String name) throws InterruptedException {
    long deadline = System.currentTimeMillis() + TIMEOUT;
    while (System.currentTimeMillis() < deadline) {
      for (ConnectionHandler h: master.getConnectionHandlers()) {
        AgentID gw = h.getGatewayAgent();
        if (gw != null && gw.getName().equals(name)) return h;
      }
      Thread.sleep(50);
    }
    return null;
  }

  private boolean isRunning(Class<?> cls, String method) {
    for (StackTraceElement[] stack: Thread.getAllStackTraces().values())
      for (StackTraceElement frame: stack)
        if (frame.getClassName().equals(cls.getName()) && frame.getMethodName().equals(method)) return true;
    return false;
  }

  private boolean waitUntil(java.util.concurrent.Callable<Boolean> condition) throws Exception {
    return waitUntil(condition, TIMEOUT);
  }

  private boolean waitUntil(java.util.concurrent.Callable<Boolean> condition, long timeout) throws Exception {
    long deadline = System.currentTimeMillis() + timeout;
    while (System.currentTimeMillis() < deadline) {
      if (Boolean.TRUE.equals(condition.call())) return true;
      Thread.sleep(50);
    }
    return false;
  }

  /**
   * Raw TCP client presenting itself as a gateway (single agent with a chosen name),
   * so that classification and collision behavior can be tested with deterministic names.
   */
  private static class FakeGateway implements Closeable {

    private static final String ALIVE = "{\"alive\": true}";
    private static final int RECEIVE_BUFFER_SIZE = 4096;
    private static final Pattern ID = Pattern.compile("\"id\"\\s*:\\s*\"([^\"]+)\"");
    private static final Pattern ACTION = Pattern.compile("\"action\"\\s*:\\s*\"([^\"]+)\"");

    private final Socket sock;
    private final OutputStream out;
    private final Thread reader;
    private final String name;
    private final int ignoredAgentsRequests;
    private volatile boolean reading = true;
    private boolean answeringAgentsRequests;
    private final List<String> unansweredAgentsRequests = new ArrayList<>();

    final Queue<String> received = new ConcurrentLinkedQueue<>();
    final AtomicInteger agentsRequests = new AtomicInteger();
    final AtomicInteger directoryRequests = new AtomicInteger();
    final CountDownLatch shutdownReceived = new CountDownLatch(1);

    FakeGateway(int port, String name, int ignoredAgentsRequests) throws IOException {
      this(port, name, ignoredAgentsRequests, true);
    }

    FakeGateway(int port, String name, boolean answerAgentsRequests) throws IOException {
      this(port, name, 0, answerAgentsRequests);
    }

    private FakeGateway(int port, String name, int ignoredAgentsRequests, boolean answerAgentsRequests) throws IOException {
      this.name = name;
      this.ignoredAgentsRequests = ignoredAgentsRequests;
      answeringAgentsRequests = answerAgentsRequests;
      sock = new Socket();
      sock.setReceiveBufferSize(RECEIVE_BUFFER_SIZE);
      sock.connect(new InetSocketAddress("localhost", port));
      sock.setTcpNoDelay(true);
      out = sock.getOutputStream();
      final BufferedReader in = new BufferedReader(new InputStreamReader(sock.getInputStream(), StandardCharsets.UTF_8));
      reader = new Thread("fakegateway-reader") {
        @Override
        public void run() {
          try {
            String line;
            while (reading && (line = in.readLine()) != null) {
              received.add(line);
              handle(line);
            }
          } catch (IOException ex) {
            // connection closed
          }
        }
      };
      reader.setDaemon(true);
      reader.start();
      sendLine(ALIVE);
    }

    private void handle(String line) {
      if (line.equals(ALIVE)) {
        sendLine(ALIVE);
        return;
      }
      Matcher am = ACTION.matcher(line);
      if (!am.find()) return;
      String action = am.group(1);
      if (action.equals("shutdown")) {
        shutdownReceived.countDown();
        return;
      }
      Matcher im = ID.matcher(line);
      String id = im.find() ? im.group(1) : null;
      if (id == null) return;
      if (action.equals("agents")) {
        directoryRequests.incrementAndGet();
        if (agentsRequests.incrementAndGet() <= ignoredAgentsRequests) return;
        answerAgentsRequest(id);
      } else if (action.equals("containsAgent")) {
        directoryRequests.incrementAndGet();
        sendLine("{\"id\": \"" + id + "\", \"inResponseTo\": \"containsAgent\", \"answer\": false}");
      } else if (action.equals("services")) {
        directoryRequests.incrementAndGet();
        sendLine("{\"id\": \"" + id + "\", \"inResponseTo\": \"services\", \"services\": []}");
      } else if (action.equals("agentForService")) {
        directoryRequests.incrementAndGet();
        sendLine("{\"id\": \"" + id + "\", \"inResponseTo\": \"agentForService\"}");
      } else if (action.equals("agentsForService")) {
        directoryRequests.incrementAndGet();
        sendLine("{\"id\": \"" + id + "\", \"inResponseTo\": \"agentsForService\", \"agentIDs\": []}");
      }
    }

    private synchronized void answerAgentsRequest(String id) {
      if (answeringAgentsRequests)
        sendLine("{\"id\": \"" + id + "\", \"inResponseTo\": \"agents\", \"agentIDs\": [\"" + name + "\"], \"agentTypes\": [\"org.arl.fjage.Agent\"]}");
      else unansweredAgentsRequests.add(id);
    }

    synchronized void answerAgentsRequests() {
      answeringAgentsRequests = true;
      for (String id: unansweredAgentsRequests)
        answerAgentsRequest(id);
      unansweredAgentsRequests.clear();
    }

    private synchronized void sendLine(String s) {
      try {
        out.write((s + "\n").getBytes(StandardCharsets.UTF_8));
        out.flush();
      } catch (IOException ex) {
        // connection closed
      }
    }

    String responseTo(String id) {
      for (String line: received) {
        Matcher im = ID.matcher(line);
        if (im.find() && im.group(1).equals(id)) return line;
      }
      return null;
    }

    ConnectionHandler classifiedBy(MasterContainer master) {
      for (ConnectionHandler h: master.getConnectionHandlers()) {
        AgentID gw = h.getGatewayAgent();
        if (gw != null && gw.getName().equals(name)) return h;
      }
      return null;
    }

    void stopReading() {
      reading = false;
    }

    boolean hasReceived(String action) {
      for (String line: received) {
        Matcher m = ACTION.matcher(line);
        if (m.find() && m.group(1).equals(action)) return true;
      }
      return false;
    }

    boolean isConnected() {
      return sock.isConnected() && !sock.isClosed() && reader.isAlive();
    }

    @Override
    public void close() throws IOException {
      sock.close();
    }

  }

}
