package org.arl.fjage.test

import org.arl.fjage.*
import org.arl.fjage.remote.*
import org.arl.fjage.shell.*
import org.arl.fjage.connectors.*
import org.junit.Test
import java.util.logging.Logger

import static org.junit.Assert.assertEquals

class fjagecTest {

  private static final Logger log = Logger.getLogger(fjagecTest.class.name)

  private static void logProcessOutput(String prefix, CharSequence output) {
    output.toString().eachLine { line ->
      log.info(prefix + line)
    }
  }

  private static final boolean WINDOWS = System.getProperty("os.name").startsWith("Windows")

  // Start a command, and return a closure that waits for it and returns its exit code.
  private static Closure<Integer> start(String... cmd) {
    def proc = cmd.toList().execute()
    def sout = new StringBuilder(), serr = new StringBuilder()
    def readers = [proc.consumeProcessOutputStream(sout), proc.consumeProcessErrorStream(serr)]
    return {
      def ret = proc.waitFor()
      readers*.join()
      logProcessOutput('C stdout> ', sout)
      logProcessOutput('C stderr> ', serr)
      log.info("C exit code for \"${cmd.join(' ')}\": $ret")
      if (ret != 0) println "\"${cmd.join(' ')}\" failed with exit code $ret:\n$sout\n$serr"    // CI does not show the log
      return ret
    }
  }

  private static int build() {
    if (!WINDOWS) return start('make', '-C', 'gateways/c', 'clean', 'test').call()
    return start('cmake', '-S', 'gateways/c', '-B', 'gateways/c/build', '-DBUILD_TESTING=ON').call() ?:
      start('cmake', '--build', 'gateways/c/build', '--config', 'Release', '--target', 'test_connection', 'test_fjage').call()
  }

  private static Closure<Integer> runTests() {
    // CI runs the rest of test_connection on Windows before this test
    return WINDOWS ? start(new File('gateways/c/test_fjage.exe').absolutePath) : start('make', '-C', 'gateways/c', 'runtest')
  }

  private static Closure<Integer> runIdleTest() {
    return WINDOWS ? start(new File('gateways/c/test_connection.exe').absolutePath, 'idle') : start('make', '-C', 'gateways/c', 'idletest')
  }

  @Test
  void fjageCTest() {
    def testResult = false
    def testPending = true
    def platform = new RealTimePlatform()
    def container = new MasterContainer(platform, 5081)
    WebServer.getInstance(8080).addStatic("/", "/org/arl/fjage/web")
    Connector conn = new WebSocketHubConnector(8080, "/shell/ws")
    def shell = new ShellAgent(new ConsoleShell(conn), new GroovyScriptEngine())
    container.addConnector(new WebSocketHubConnector(8080, "/ws", true))
    container.add 'shell', shell
    container.add('test', new Agent(){
      @Override
      protected void init() {
        add(new MessageBehavior(){
          @Override
          void onReceive(Message msg) {
            println("Received: " + msg.performative + ',' + msg.recipient + ',' + msg.sender)
            testResult = msg.performative == Performative.AGREE
            testPending = false
          }
        })
      }
    })
    platform.start()
    Thread.sleep(5)
    def ret = 0
    if (System.getProperty('manualCTest') == null){
      log.info('Running automated tests.')
      ret = build()
      if (ret == 0) {
        // the idle test takes 80 s, so run it only in CI and alongside the other tests
        def tests = [runTests()]
        if (System.getenv('CI') != null) tests << runIdleTest()
        ret = tests.collect { it.call() }.find { it != 0 } ?: 0    // a crash on Windows gives a negative code
      }
    }else{
      println "waiting for user to run manual tests"
      while (testPending){
        platform.delay(1000)
      }
      println "test complete " + testPending + " : " + testResult
    }
    container.shutdown()
    platform.shutdown()
    assertEquals(ret,0)
  }
}
