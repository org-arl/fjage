/******************************************************************************

Copyright (c) 2026, Mandar Chitre

This file is part of fjage which is released under Simplified BSD License.
See file LICENSE.txt or go to http://www.opensource.org/licenses/BSD-3-Clause
for full license details.

******************************************************************************/

package org.arl.fjage.test;

import org.arl.fjage.Agent;
import org.arl.fjage.AgentID;
import org.arl.fjage.Container;
import org.arl.fjage.DiscreteEventSimulator;
import org.arl.fjage.Platform;
import org.arl.fjage.RealTimePlatform;
import org.junit.Test;

import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

public class AgentStopTest {

  private static final long TIMEOUT = 5000;
  private static final long INIT_DELAY = 60000;

  @Test(timeout = 2*TIMEOUT)
  public void agentStoppedBeforeItsThreadStartsTerminates() throws InterruptedException {
    assertStoppedAgentTerminates(new RealTimePlatform(), 0);
  }

  @Test(timeout = 2*TIMEOUT)
  public void agentStoppedBeforeItsThreadStartsEndsDelayInInit() throws InterruptedException {
    assertStoppedAgentTerminates(new RealTimePlatform(), INIT_DELAY);
  }

  @Test(timeout = 2*TIMEOUT)
  public void agentStoppedBeforeItsThreadStartsEndsDelayInInitOnSimulator() throws InterruptedException {
    assertStoppedAgentTerminates(new DiscreteEventSimulator(), INIT_DELAY);
  }

  private static void assertStoppedAgentTerminates(Platform platform, long initDelay) throws InterruptedException {
    Container container = new Container(platform);
    CountDownLatch terminated = new CountDownLatch(1);
    Agent agent = new Agent() {
      @Override
      protected void init() {
        if (initDelay > 0) delay(initDelay);
      }
      @Override
      protected void shutdown() {
        terminated.countDown();
      }
    };
    AgentID aid = container.add("early-stop", agent);
    try {
      agent.stop();
      platform.start();
      assertTrue("Agent stopped before its thread started did not terminate", terminated.await(TIMEOUT, TimeUnit.MILLISECONDS));
      long deadline = System.currentTimeMillis() + TIMEOUT;
      while (container.containsAgent(aid) && System.currentTimeMillis() < deadline)
        Thread.sleep(10);
      assertFalse("Terminated agent is still in the container", container.containsAgent(aid));
    } finally {
      platform.shutdown();
    }
  }

}
