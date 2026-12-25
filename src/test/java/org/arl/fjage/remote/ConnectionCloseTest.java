/******************************************************************************

Copyright (c) 2026, Mandar Chitre

This file is part of fjage which is released under Simplified BSD License.
See file LICENSE.txt or go to http://www.opensource.org/licenses/BSD-3-Clause
for full license details.

******************************************************************************/

package org.arl.fjage.remote;

import static org.junit.Assert.*;

import java.io.*;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.util.Set;
import java.util.concurrent.ConcurrentHashMap;
import java.util.function.BooleanSupplier;
import org.arl.fjage.*;
import org.junit.*;

/**
 * Regression tests for issue #595: requests already read from a connection must
 * still be carried out when the connection closes.
 */
public class ConnectionCloseTest {

  private static final long TIMEOUT = 10000;
  private static final int CONNECTIONS = 200;

  private final Set<String> received = ConcurrentHashMap.newKeySet();
  private Platform platform;
  private MasterContainer master;

  @Before
  public void setup() {
    platform = new RealTimePlatform();
    master = new MasterContainer(platform);
    platform.start();
  }

  @After
  public void shutdown() {
    master.shutdown();
    platform.shutdown();
  }

  @Test(timeout = 30000)
  public void queuedMessageIsDeliveredAfterClose() throws Exception {
    // hold up the first message until the connection has closed, with the second one queued behind it
    master.addListener(msg -> {
      if (msg.getMessageID().equals("first")) waitUntil(() -> master.getConnectionHandlers().length == 0);
      return received.add(msg.getMessageID());
    });
    sendAndClose("first", "second");
    assertTrue("Queued message was lost", waitUntil(() -> received.contains("second")));
  }

  @Test(timeout = 30000)
  public void messagesSentJustBeforeCloseAreDelivered() throws Exception {
    master.addListener(msg -> received.add(msg.getMessageID()));
    for (int i = 0; i < CONNECTIONS; i++) sendAndClose("msg" + i);
    waitUntil(() -> received.size() == CONNECTIONS);
    assertEquals(CONNECTIONS, received.size());
  }

  @Test(timeout = 30000)
  public void slaveWaitsForAgentsWhenShutdownByMaster() throws Exception {
    SlowAgent agent = new SlowAgent();
    Platform slavePlatform = new RealTimePlatform();
    try {
      SlaveContainer slave = new SlaveContainer(slavePlatform, "localhost", master.getPort());
      slave.add("slow", agent);
      slavePlatform.start();
      assertTrue("Slave did not start", waitUntil(() -> agent.started));
      master.shutdown();
      assertTrue("Slave did not shut down", waitUntil(() -> !slave.isRunning()));
      assertTrue("Slave did not wait for its agent to stop", agent.stopped);
    } finally {
      slavePlatform.shutdown();
    }
  }

  //////// helpers

  /**
   * Connects as a gateway, sends messages, signs off, and waits for the master to close the connection.
   */
  private void sendAndClose(String... ids) throws IOException {
    StringBuilder s = new StringBuilder("{\"alive\": true}\n");
    s.append("{\"action\": \"wantsMessagesFor\", \"agentIDs\": [\"gateway-test\"]}\n");
    for (String id: ids)
      s.append("{\"action\": \"send\", \"relay\": true, \"message\": {\"clazz\": \"org.arl.fjage.Message\", \"data\": {")
       .append("\"msgID\": \"").append(id).append("\", \"perf\": \"INFORM\", \"recipient\": \"test\", \"sender\": \"gateway-test\"}}}\n");
    s.append("{\"alive\": false}\n");
    try (Socket sock = new Socket("localhost", master.getPort())) {
      sock.getOutputStream().write(s.toString().getBytes(StandardCharsets.UTF_8));
      sock.shutdownOutput();
      InputStream in = sock.getInputStream();
      while (in.read() >= 0);
    }
  }

  private static boolean waitUntil(BooleanSupplier condition) {
    long deadline = System.currentTimeMillis() + TIMEOUT;
    while (!condition.getAsBoolean()) {
      if (System.currentTimeMillis() > deadline) return false;
      try {
        Thread.sleep(10);
      } catch (InterruptedException ex) {
        Thread.currentThread().interrupt();
        return false;
      }
    }
    return true;
  }

  private static class SlowAgent extends Agent {

    volatile boolean started = false;
    volatile boolean stopped = false;

    @Override
    protected void init() {
      add(new OneShotBehavior(() -> started = true));
    }

    @Override
    protected void shutdown() {
      try {
        Thread.sleep(500);
        stopped = true;
      } catch (InterruptedException ex) {
        Thread.currentThread().interrupt();
      }
    }

  }

}
