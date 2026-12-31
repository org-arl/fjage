/******************************************************************************

Copyright (c) 2026, Chinmay Pendharkar

This file is part of fjage which is released under Simplified BSD License.
See file LICENSE.txt or go to http://www.opensource.org/licenses/BSD-3-Clause
for full license details.

******************************************************************************/

package org.arl.fjage.remote;

import static org.junit.Assert.*;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.concurrent.BlockingQueue;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;
import java.util.logging.Handler;
import java.util.logging.Level;
import java.util.logging.LogRecord;
import java.util.logging.Logger;
import org.arl.fjage.*;
import org.junit.Test;

public class ReservedKeyRelayTest {

  private static class Sink extends Agent {
    final BlockingQueue<Message> received = new LinkedBlockingQueue<>();
    @Override
    protected void init() {
      add(new MessageBehavior(received::add));
    }
  }

  private static GenericMessage reserved(AgentID recipient) {
    GenericMessage msg = new GenericMessage(recipient, Performative.INFORM);
    msg.putAll(Collections.singletonMap("sentAt", 1));
    return msg;
  }

  private static GenericMessage normal(AgentID recipient) {
    GenericMessage msg = new GenericMessage(recipient, Performative.INFORM);
    msg.put("x", 1);
    return msg;
  }

  // relays keep their order, so the first message through is the normal one only if the reserved one was dropped
  @Test(timeout = 15000)
  public void relayOfReservedKeyIsSkipped() throws Exception {
    Platform platform = new RealTimePlatform();
    MasterContainer master = new MasterContainer(platform);
    Sink sink = new Sink();
    AgentID sinkID = master.add("sink", sink);
    platform.start();
    AgentID topic = new AgentID("events", true);
    try (Gateway gw = new Gateway("localhost", master.getPort())) {
      Container slave = gw.getContainer();
      gw.subscribe(topic);

      assertFalse(slave.send(reserved(sinkID)));
      assertFalse(slave.send(reserved(topic)));
      Message msg = normal(sinkID);
      assertTrue(slave.send(msg));
      assertEquals(msg.getMessageID(), sink.received.poll(5, TimeUnit.SECONDS).getMessageID());

      assertFalse(master.send(reserved(gw.getAgentID())));
      msg = normal(gw.getAgentID());
      assertTrue(master.send(msg));
      assertEquals(msg.getMessageID(), gw.receive(5000).getMessageID());

      assertTrue(master.send(reserved(topic)));   // delivered locally
      msg = normal(topic);
      assertTrue(master.send(msg));
      assertEquals(msg.getMessageID(), gw.receive(5000).getMessageID());

      assertNull(sink.received.poll(100, TimeUnit.MILLISECONDS));
    } finally {
      platform.shutdown();
    }
  }

  @Test(timeout = 15000)
  public void masterWithNoInterestedSlaveDoesNotWarn() throws Exception {
    Platform platform = new RealTimePlatform();
    MasterContainer master = new MasterContainer(platform);
    platform.start();
    Logger log = Logger.getLogger(MasterContainer.class.getName());
    List<LogRecord> warnings = new ArrayList<>();
    Handler handler = new Handler() {
      @Override public void publish(LogRecord r) { if (r.getLevel() == Level.WARNING) warnings.add(r); }
      @Override public void flush() { }
      @Override public void close() { }
    };
    log.addHandler(handler);
    try {
      master.send(reserved(new AgentID("nowhere")));
      master.send(reserved(new AgentID("events", true)));
      assertEquals(Collections.emptyList(), warnings);
    } finally {
      log.removeHandler(handler);
      platform.shutdown();
    }
  }

}
