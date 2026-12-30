package org.arl.fjage.test

import org.arl.fjage.Agent
import org.arl.fjage.AgentID
import org.arl.fjage.Message
import org.arl.fjage.MessageBehavior
import org.arl.fjage.Performative
import org.arl.fjage.RealTimePlatform
import org.arl.fjage.param.Parameter
import org.arl.fjage.param.ParameterMessageBehavior
import org.arl.fjage.remote.EnumTypeAdapter
import org.arl.fjage.remote.MasterContainer
import org.arl.fjage.shell.EchoScriptEngine
import org.arl.fjage.shell.ShellAgent
import org.junit.Test

import static org.junit.Assert.assertEquals
import static org.junit.Assume.assumeTrue

class fjagersTest {

  static final int PORT = 5082

  private static boolean available(String... command) {
    try {
      def proc = new ProcessBuilder(command).redirectErrorStream(true).start()
      proc.consumeProcessOutput()
      return proc.waitFor() == 0
    } catch (IOException ex) {
      return false
    }
  }

  private static int run(String title, String dir, String... command) {
    def builder = new ProcessBuilder(command)
    builder.directory(new File(dir))
    builder.environment().put('FJAGE_TEST_PORT', PORT as String)
    builder.redirectErrorStream(true)
    def proc = builder.start()
    def out = new StringBuilder()
    proc.consumeProcessOutput(out, out)
    int ret = proc.waitFor()
    println "------------------- ${title} -------------------"
    println out.toString().trim()
    return ret
  }

  // Windows has no make, so the C and C++ tests are built with CMake there. Setting
  // FJAGE_TEST_CMAKE does the same on other systems, to try the CMake build.
  private int cAndCpp() {
    String dir = 'gateways/rust-c/fjage-c'
    boolean cmake = System.getProperty('os.name').startsWith('Windows') || System.getenv('FJAGE_TEST_CMAKE')
    if (!cmake) return available('make', '--version') ? run('C and C++', dir, 'make', 'test') : 0
    if (!available('cmake', '--version')) return 0
    // the debug profile is the one that the Rust tests have just built
    int configured = run('CMake', dir, 'cmake', '-S', '.', '-B', 'build/cmake', '-DFJAGE_CARGO_PROFILE=debug')
    if (configured != 0) return configured
    int built = run('CMake build', dir, 'cmake', '--build', 'build/cmake', '--config', 'Release')
    if (built != 0) return built
    return run('C and C++', dir, 'ctest', '--test-dir', 'build/cmake', '-C', 'Release', '-V')
  }

  @Test
  void fjageRustTest() {
    assumeTrue('cargo is not installed', available('cargo', '--version'))
    EnumTypeAdapter.enable(Mode)
    def platform = new RealTimePlatform()
    def container = new MasterContainer(platform, PORT)
    container.add('shell', new ShellAgent(new EchoScriptEngine()))
    platform.start()
    container.add('echo', new EchoServerAgent())
    container.add('S', new ParamServerAgent())
    container.add('pub', new PublishServerAgent())
    container.add('mode', new ModeAgent())
    container.add('lists', new ListsAgent())
    container.add('test', new Agent() {
      @Override
      protected void init() {
        add(new MessageBehavior() {
          @Override
          void onReceive(Message msg) {
            println "Received ${msg}"
          }
        })
      }
    })
    int rust = run('Rust', 'gateways/rust-c', 'cargo', 'test', '--test', 'live', '--', '--nocapture')
    int c = cAndCpp()
    container.shutdown()
    platform.shutdown()
    assertEquals(0, rust)
    assertEquals(0, c)
  }
}

class StatusNtf extends Message {
  Integer count
  Long when
  Float rssi
  Double level
  Boolean ok
  String label
  byte[] data
  int[] counts
  long[] times
  float[] samples
  double[] levels
  String[] names
  Priority priority
  Mode mode
  AgentID link
  Boolean armed
  Integer retries
  Long timeout
}

// an array of complex numbers travels with a second field that marks it
class SignalNtf extends Message {
  float[] signal
  Boolean signal__isComplex
  double[] wide
  Boolean wide__isComplex
}

// fields that Java reads from a plain JSON array only, and not from a packed one
class ListsMsg extends Message {
  List<Integer> hops
  List<Long> times
  Float[] gains
  Double[] location
  String summary
}

class ListsAgent extends Agent {
  @Override
  void init() {
    add(new MessageBehavior(ListsMsg) {
      @Override
      void onReceive(Message msg) {
        def rsp = new ListsMsg(hops: msg.hops, times: msg.times, gains: msg.gains, location: msg.location)
        rsp.summary = "${msg.hops} ${msg.times} ${msg.gains as List} ${msg.location as List}"
        rsp.recipient = msg.sender
        rsp.inReplyTo = msg.messageID
        rsp.performative = Performative.INFORM
        send rsp
      }
    })
  }
}

enum Priority { NORMAL, HIGH }

// registered with EnumTypeAdapter, so its values travel with the class name
enum Mode { IDLE, ACTIVE }

enum ModeParams implements Parameter { mode, priority }

class ModeAgent extends Agent {
  Mode mode = Mode.IDLE
  Priority priority = Priority.NORMAL

  @Override
  void init() {
    add(new ParameterMessageBehavior(ModeParams))
  }
}

class DetailedStatusNtf extends StatusNtf {
  Integer detail
}
