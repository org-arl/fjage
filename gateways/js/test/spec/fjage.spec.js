/* global isBrowser isJsDom isNode Performative, AgentID, Message, MessageClass, Gateway, JSONMessage it expect expectAsync describe spyOn beforeAll afterAll beforeEach afterEach jasmine PutFileReq, GetFileReq, GetFileRsp, DeleteFileReq, ShellExecReq, ParameterRsp, FjageError, FjageTimeoutError, ParameterUnavailableError, GatewayClosedError, ConnectionFailedError, ConnectionLostError, ProtocolError, AuthFailureError */

const DIRNAME = '.';
const FILENAME = 'fjage-test.txt';
const TEST_STRING = 'this is a test';
const NEW_STRING = 'new test';

class TxFrameReq extends Message {}
Gateway.registerMessage('org.arl.unet.phy.TxFrameReq', TxFrameReq);

class SendMsgReq extends Message {
  num = 0;
  type = 0;
  constructor() {
    super();
    this.perf = Performative.REQUEST;
  }
}
Gateway.registerMessage('org.arl.fjage.test.SendMsgReq', SendMsgReq);

class SendMsgRsp extends Message {
  id = 0;
  type = 0;
}
Gateway.registerMessage('org.arl.fjage.test.SendMsgRsp', SendMsgRsp);

class TestCompleteNtf extends Message {
  status = null;
  trace = null;
  type = null;
}
Gateway.registerMessage('org.arl.fjage.test.TestCompleteNtf', TestCompleteNtf);

class TestMessage extends Message {
  data = null;
}
Gateway.registerMessage('org.arl.fjage.test.TestMessage', TestMessage);


const ValidFjageActions = ['agents', 'containsAgent', 'services', 'agentForService', 'agentsForService', 'send', 'shutdown'];
const ValidFjagePerformatives = ['REQUEST', 'AGREE', 'REFUSE', 'FAILURE', 'INFORM', 'CONFIRM', 'DISCONFIRM', 'QUERY_IF', 'NOT_UNDERSTOOD', 'CFP', 'PROPOSE', 'CANCEL', ];

var gwOpts;
var testType;
if (isBrowser){
  gwOpts = {
    hostname: 'localhost',
    port : '8080',
    pathname: '/ws/'
  };
  testType = 'browser';
} else if (isJsDom || isNode){
  gwOpts = {
    hostname: 'localhost',
    port : '5081',
    pathname: ''
  };
  testType = 'node';
}

function delay(ms) {
  return new Promise(resolve => setTimeout(resolve, ms));
}

function fjageMessageChecker() {
  return {
    asymmetricMatch: function(compareTo) {
      var ret = true;
      var msg;
      try{
        msg = JSON.parse(compareTo);
      }catch(e){
        return false;
      }
      // ret = ret && msg.id && msg.id.length == 32;
      ret = ret && msg.action && ValidFjageActions.includes(msg.action);
      ret = ret && msg.relay;

      if (!msg.message) return ret;

      ret = ret && (!msg.message.clazz || typeof msg.message.clazz === 'string');

      if (!msg.message.data) return ret;

      ret = ret && !!msg.message.data.msgID && msg.message.data.msgID.length >= 32;
      ret = ret && !!msg.message.data.sender;
      ret = ret && !!msg.message.data.recipient;
      ret = ret && msg.message.data.perf && ValidFjagePerformatives.includes(msg.message.data.perf);
      return ret;
    },
    jasmineToString: function() {
      return '<fjageMessageChecker>';
    }
  };
}

function ShellExecReqChecker() {
  return {
    asymmetricMatch: function(compareTo) {
      var ret = true;
      var msg;
      try{
        msg = JSON.parse(compareTo);
      }catch(e){
        return false;
      }
      // ret = ret && msg.id && msg.id.length == 32;
      ret = ret && msg.action && ValidFjageActions.includes(msg.action);
      ret = ret && msg.relay;

      ret = ret && !!msg.message;
      ret = ret && msg.message.clazz == 'org.arl.fjage.shell.ShellExecReq';
      ret = ret && !!msg.message.data;
      ret = ret && !!msg.message.data.msgID && msg.message.data.msgID.length >= 32;
      ret = ret && !!msg.message.data.sender;
      ret = ret && !!msg.message.data.recipient;
      ret = ret && msg.message.data.perf && ValidFjagePerformatives.includes(msg.message.data.perf);
      return ret;
    },
    jasmineToString: function() {
      return '<ShellExecReqChecker>';
    }
  };
}

describe('Gateway lifecycle', function () {
  const setup = isBrowser ? '_websockSetup' : '_sockSetup';
  const onOpen = isBrowser ? '_onWebsockOpen' : '_onSockOpen';
  const onClose = isBrowser ? '_onWebsockClose' : '_onSockClose';
  const opening = isBrowser ? 0 : 'opening';
  const open = isBrowser ? 1 : 'open';
  const closed = isBrowser ? 3 : 'closed';
  const buffered = isBrowser ? 'bufferedAmount' : 'unwritten';
  let Connector, gw, socket;

  beforeAll(async function () {
    const gateway = new Gateway(gwOpts);
    Connector = gateway.connector.constructor;
    gateway.close();
    await delay(0);
  });

  beforeEach(function () {
    jasmine.clock().install();
    socket = jasmine.createSpyObj('socket', ['send', 'close', 'destroy', 'end', 'on', 'once', 'resume', 'removeAllListeners']);
    Object.assign(socket, { CONNECTING: 0, OPEN: 1, CLOSED: 3, readyState: opening });
    for (const method of ['close', 'destroy']) {
      socket[method].and.callFake(() => { socket.readyState = closed; });
    }
    spyOn(Connector.prototype, setup).and.callFake(function () {
      this.sock = socket;
      socket.readyState = opening;
    });
    if (!isBrowser) spyOn(Connector.prototype, '_sockInit').and.callFake(function () {
      this._sockSetup();
    });
  });

  afterEach(function () {
    if (gw) gw.close();
    gw = undefined;
    jasmine.clock().uninstall();
  });

  function createGateway(opts = {}) {
    gw = new Gateway({ ...gwOpts, ...opts });
    gw.connector._reconnectTime = 100;
    return gw.connector;
  }

  function openConnection() {
    socket.readyState = open;
    gw.connector[onOpen]();
  }

  function disconnect() {
    socket.readyState = closed;
    gw.connector[onClose]();
  }

  // data sent on the socket, without the watch list and goodbyes
  function sentMessages() {
    return socket.send.calls.allArgs().map(args => JSON.parse(args[0])).filter(m => m.action && m.action != 'wantsMessagesFor');
  }

  function messageTo(name) {
    const msg = new Message();
    msg.recipient = new AgentID(name);
    return msg;
  }

  it('should reject pending requests but not receives on disconnect when enabled', async function () {
    createGateway({ cancelPendingOnDisconnect: true });
    openConnection();
    const pending = [gw.request(messageTo('a'), -1), gw.agent('a').get('x', -1, -1), gw.agents(-1), gw.agentForService('s', -1)];
    const receive = gw.receive(Message, -1);
    disconnect();
    for (const p of pending) await expectAsync(p).toBeRejectedWithError(ConnectionLostError);
    await expectAsync(receive).toBePending();
    const msg = new Message();
    gw._sendReceivers(msg);
    expect(await receive).toBe(msg);
  });

  it('should keep operations started while reconnecting when a retry fails', async function () {
    createGateway({ cancelPendingOnDisconnect: true });
    openConnection();
    disconnect();
    const pending = gw.agents(-1);
    jasmine.clock().tick(100);
    disconnect();
    await expectAsync(pending).toBePending();
    pending.catch(() => {});
  });

  it('should leave operations pending on disconnect by default', async function () {
    createGateway();
    openConnection();
    const pending = [gw.receive(Message, -1), gw.request(messageTo('a'), -1), gw.agents(-1)];
    disconnect();
    for (const p of pending) await expectAsync(p).toBePending();
    pending.forEach(p => p.catch(() => {}));
  });

  it('should keep received messages across a reconnect', async function () {
    createGateway();
    openConnection();
    const msg = new Message();
    gw._queue.push(msg);
    disconnect();
    jasmine.clock().tick(100);
    openConnection();
    expect(await gw.receive()).toBe(msg);
  });

  it('should deliver a normal message to only one matching receive', async function () {
    createGateway();
    const first = gw.receive(Message, -1);
    const second = gw.receive(Message, -1);
    const message = new Message();
    expect(gw._sendReceivers(message)).toBeTrue();
    expect(await first).toBe(message);
    expect(Object.keys(gw._pending_receives).length).toBe(1);
    const message2 = new Message();
    expect(gw._sendReceivers(message2)).toBeTrue();
    expect(await second).toBe(message2);
    expect(gw._sendReceivers(message2)).toBeFalse();
  });

  it('should give a response to the pending request before any pending receive', async function () {
    createGateway();
    openConnection();
    const receive = gw.receive(null, -1);
    const req = messageTo('a');
    const request = gw.request(req, -1);
    const rsp = new Message(req);
    gw._sendReceivers(rsp);
    expect(await request).toBe(rsp);
    const other = new Message();
    gw._sendReceivers(other);
    expect(await receive).toBe(other);
  });

  it('should skip a pending receive with a broken filter', async function () {
    createGateway();
    spyOn(console, 'warn');
    const broken = gw.receive({}, -1);
    const receive = gw.receive(Message, -1);
    const msg = new Message();
    gw._sendReceivers(msg);
    expect(await receive).toBe(msg);
    expect(console.warn).toHaveBeenCalledTimes(1);
    broken.catch(() => {});
  });

  it('should abort an opening connection and discard queued writes on close', function () {
    const connector = createGateway();
    const listener = jasmine.createSpy('connection listener');
    gw.addConnListener(listener);
    const lateOpen = connector[onOpen].bind(connector);
    expect(connector.write('queued')).toBeTrue();
    gw.close();
    lateOpen();
    expect(isBrowser ? socket.close : socket.destroy).toHaveBeenCalledTimes(1);
    expect(socket.send).not.toHaveBeenCalled();
    expect(socket.end).not.toHaveBeenCalled();
    expect(connector._queue.length).toBe(0);
    expect(connector.write('after close')).toBeFalse();
    expect(gw.connected).toBeFalse();
    expect(listener.calls.allArgs()).toEqual([[false]]);
  });

  it('should send one goodbye and reject receives when an open gateway is closed twice', async function () {
    createGateway({ cancelPendingOnDisconnect: true });
    const listener = jasmine.createSpy('connection listener');
    gw.addConnListener(listener);
    openConnection();
    socket.send.calls.reset();
    const receive = gw.receive(Message, -1);
    gw.close();
    gw.close();
    await expectAsync(receive).toBeRejectedWithError(GatewayClosedError);
    expect((isBrowser ? socket.send : socket.end).calls.allArgs()).toEqual([['{"alive": false}\n']]);
    if (isBrowser) expect(socket.close).toHaveBeenCalledTimes(1);
    else {
      // TCP waits for the server to close its side before forcing the close
      expect(socket.resume).toHaveBeenCalledTimes(1);
      expect(socket.destroy).not.toHaveBeenCalled();
      jasmine.clock().tick(500);
      expect(socket.destroy).toHaveBeenCalledTimes(1);
    }
    expect(gw.connected).toBeFalse();
    expect(listener.calls.allArgs()).toEqual([[true], [false]]);
  });

  it('should cancel a scheduled reconnect on close', function () {
    createGateway();
    openConnection();
    const setupSpy = Connector.prototype[setup];
    setupSpy.calls.reset();
    disconnect();
    disconnect();
    gw.close();
    jasmine.clock().tick(200);
    expect(setupSpy).not.toHaveBeenCalled();
    expect(gw.connected).toBeFalse();
  });

  it('should abort a reconnect already in progress on close', function () {
    const connector = createGateway();
    openConnection();
    const setupSpy = Connector.prototype[setup];
    setupSpy.and.callFake(() => { socket.readyState = opening; });
    disconnect();
    jasmine.clock().tick(100);
    connector.write('queued');
    gw.close();
    connector[onOpen]();
    jasmine.clock().tick(200);
    expect(isBrowser ? socket.close : socket.destroy).toHaveBeenCalledTimes(1);
    expect(connector._queue.length).toBe(0);
    expect(gw.connected).toBeFalse();
  });

  it('should allow a disconnect listener to close and cancel reconnection', function () {
    const connector = createGateway();
    openConnection();
    const setupSpy = Connector.prototype[setup];
    setupSpy.calls.reset();
    const closingListener = jasmine.createSpy('closing listener').and.callFake(connected => {
      if (!connected) gw.close();
    });
    const gatewayListener = jasmine.createSpy('later gateway listener');
    const connectorListener = jasmine.createSpy('connector listener');
    gw.addConnListener(closingListener);
    gw.addConnListener(gatewayListener);
    connector.addConnectionListener(connectorListener);
    disconnect();
    jasmine.clock().tick(200);
    expect(setupSpy).not.toHaveBeenCalled();
    expect(gw.connected).toBeFalse();
    expect(closingListener.calls.allArgs()).toEqual([[false]]);
    expect(gatewayListener.calls.allArgs()).toEqual([[false]]);
    expect(connectorListener.calls.allArgs()).toEqual([[false]]);
  });

  it('should report every reconnect cycle once', function () {
    createGateway();
    const listener = jasmine.createSpy('connection listener');
    gw.addConnListener(listener);
    for (let i = 0; i < 2; i++) {
      openConnection();
      disconnect();
      jasmine.clock().tick(100);
    }
    expect(listener.calls.allArgs()).toEqual([[true], [false], [true], [false]]);
  });

  it('should reject new receives on close while already disconnected without another notification', async function () {
    createGateway({ cancelPendingOnDisconnect: true });
    openConnection();
    const listener = jasmine.createSpy('connection listener');
    gw.addConnListener(listener);
    disconnect();
    const receive = gw.receive(Message, -1);
    gw.close();
    await expectAsync(receive).toBeRejectedWithError(GatewayClosedError);
    expect(listener.calls.allArgs()).toEqual([[false]]);
  });

  it('should close when the first connection fails', async function () {
    createGateway();
    const listener = jasmine.createSpy('connection listener');
    gw.addConnListener(listener);
    const pending = [gw.receive(null, -1), gw.request(messageTo('a'), -1), gw.agents(-1)];
    Connector.prototype[setup].calls.reset();
    disconnect();
    await expectAsync(gw.ready).toBeRejectedWithError(ConnectionFailedError);
    for (const p of pending) await expectAsync(p).toBeRejectedWithError(ConnectionFailedError);
    gw.close();
    jasmine.clock().tick(200);
    expect(gw.send(messageTo('a'))).toBeFalse();
    expect(listener.calls.allArgs()).toEqual([[false]]);
    expect(Connector.prototype[setup]).not.toHaveBeenCalled();
  });

  it('should resolve ready when connected, and reject it when closed before that', async function () {
    createGateway();
    openConnection();
    await expectAsync(gw.ready).toBeResolved();
    gw.close();
    await expectAsync(gw.ready).toBeResolved();
    createGateway();
    gw.close();
    await expectAsync(gw.ready).toBeRejectedWithError(GatewayClosedError);
  });

  it('should close without retrying when the connection is lost and keepAlive is false', async function () {
    createGateway({ keepAlive: false });
    openConnection();
    const listener = jasmine.createSpy('connection listener');
    gw.addConnListener(listener);
    const pending = [gw.receive(Message, -1), gw.request(messageTo('a'), -1), gw.agents(-1)];
    Connector.prototype[setup].calls.reset();
    disconnect();
    for (const p of pending) await expectAsync(p).toBeRejectedWithError(ConnectionLostError);
    await expectAsync(gw.receive()).toBeRejectedWithError(GatewayClosedError);
    jasmine.clock().tick(200);
    expect(listener.calls.allArgs()).toEqual([[false]]);
    expect(Connector.prototype[setup]).not.toHaveBeenCalled();
  });

  it('should close without retrying when the master container sends a shutdown', async function () {
    createGateway();
    openConnection();
    const listener = jasmine.createSpy('connection listener');
    gw.addConnListener(listener);
    const pending = [gw.receive(Message, -1), gw.request(messageTo('a'), -1), gw.agents(-1)];
    Connector.prototype[setup].calls.reset();
    gw._onMsgRx('{"id": "1", "action": "shutdown"}');
    for (const p of pending) await expectAsync(p).toBeRejectedWithError(ConnectionLostError);
    jasmine.clock().tick(200);
    expect(gw.connected).toBeFalse();
    expect(listener.calls.allArgs()).toEqual([[false]]);
    expect(Connector.prototype[setup]).not.toHaveBeenCalled();
  });

  it('should ignore data that arrives after it is closed', function () {
    createGateway();
    openConnection();
    const listener = jasmine.createSpy('rx listener');
    gw.addEventListener('rx', listener);
    gw.close();
    gw._onMsgRx('{"id": "1", "action": "agents"}');
    expect(listener).not.toHaveBeenCalled();
  });

  it('should reject or refuse every operation once closed', async function () {
    createGateway();
    openConnection();
    gw._queue.push(new Message());
    gw.close();
    socket.send.calls.reset();
    const agent = gw.agent('a');
    expect(gw.send(messageTo('a'))).toBeFalse();
    expect(agent.send(new Message())).toBeFalse();
    expect(gw.subscribe(gw.topic('t'))).toBeFalse();
    expect(gw.unsubscribe(gw.topic('t'))).toBeFalse();
    expect(() => gw.flush()).not.toThrow();
    for (const p of [gw.receive(), gw.receive(null, -1), gw.request(messageTo('a')), agent.request(new Message()), agent.get('x'), agent.set('x', 1),
      gw.agents(), gw.services(), gw.canLocateAgent(gw.agent('a')), gw.agentForService('s'), gw.agentsForService('s')]) {
      await expectAsync(p).toBeRejectedWithError(GatewayClosedError);
    }
    expect(socket.send).not.toHaveBeenCalled();
  });

  it('should queue messages while connecting and reconnecting, and send them in order', function () {
    createGateway();
    expect(gw.send(messageTo('a'))).toBeTrue();
    openConnection();
    disconnect();
    expect(gw.send(messageTo('b'))).toBeTrue();
    jasmine.clock().tick(100);
    expect(gw.send(messageTo('c'))).toBeTrue();
    gw.addConnListener(connected => { if (connected) gw.send(messageTo('d')); });
    openConnection();
    expect(sentMessages().map(m => m.message.data.recipient)).toEqual(['a', 'b', 'c', 'd']);
  });

  // every operation that sends something is refused, and nothing changes
  async function expectQueueFull() {
    expect(gw.send(messageTo('extra'))).toBeFalse();
    expect(await gw.request(messageTo('extra'), -1)).toBeNull();
    for (const p of [gw.agent('a').get('x', -1, -1), gw.agent('a').set('x', 1, -1, -1), gw.agents(-1), gw.agentForService('s', -1)]) {
      await expectAsync(p).toBeRejectedWithError(FjageTimeoutError);
    }
    expect(gw._pending_actions).toEqual({});
    const subscriptions = { ...gw._subscriptions };
    expect(gw.subscribe(gw.topic('new'))).toBeFalse();
    expect(gw.subscribe(gw.topic('old'))).toBeTrue();
    expect(gw.unsubscribe(gw.topic('old'))).toBeFalse();
    expect(gw._subscriptions).toEqual(subscriptions);
  }

  it('should refuse to send when the queue is full while disconnected', async function () {
    createGateway();
    expect(gw.subscribe(gw.topic('old'))).toBeTrue();
    for (let i = 0; i < 128; i++) expect(gw.send(messageTo('a' + i))).toBeTrue();
    await expectQueueFull();
    openConnection();
    expect(sentMessages().map(m => m.message.data.recipient)).toEqual(Array.from({ length: 128 }, (_, i) => 'a' + i));
    expect(gw.send(messageTo('b'))).toBeTrue();
  });

  it('should refuse to send when the master container does not read', async function () {
    createGateway();
    openConnection();
    expect(gw.subscribe(gw.topic('old'))).toBeTrue();
    socket[buffered] = 16*1024*1024;
    socket.send.calls.reset();
    await expectQueueFull();
    expect(socket.send).not.toHaveBeenCalled();
    socket[buffered] = 0;
    expect(gw.send(messageTo('b'))).toBeTrue();
  });

  it('should wait in drain() until everything is written', async function () {
    createGateway();
    gw.send(messageTo('a'));
    expect(await gw.drain(0)).toBeFalse();
    const drained = gw.drain(-1);
    jasmine.clock().tick(10000);
    await expectAsync(drained).toBePending();
    socket[buffered] = 10;
    openConnection();
    jasmine.clock().tick(100);
    await expectAsync(drained).toBePending();
    socket[buffered] = 0;
    jasmine.clock().tick(100);
    expect(await drained).toBeTrue();
    socket.send.and.callFake(data => { socket[buffered] += data.length; });
    gw.send(messageTo('b'));
    const written = gw.drain(5);
    socket[buffered] = 0;
    jasmine.clock().tick(5);
    expect(await written).toBeTrue();
  });

  it('should wait in drain() for the subscriptions sent when it connects', async function () {
    createGateway();
    gw.subscribe(gw.topic('t'));
    expect(await gw.drain(0)).toBeFalse();
    const drained = gw.drain(-1);
    for (const written of [false, true]) {
      socket.send.and.callFake(data => { socket[buffered] = (socket[buffered] || 0) + data.length; });
      openConnection();
      jasmine.clock().tick(10);
      await expectAsync(drained).toBePending();
      if (written) socket[buffered] = 0;
      else {
        disconnect();
        await expectAsync(drained).toBePending();
        jasmine.clock().tick(100);
        socket[buffered] = 0;
      }
      jasmine.clock().tick(10);
    }
    expect(await drained).toBeTrue();
    expect(await gw.drain(0)).toBeTrue();
  });

  it('should keep queued messages when drain() times out', async function () {
    createGateway();
    gw.send(messageTo('a'));
    const drained = gw.drain();
    jasmine.clock().tick(4999);
    await expectAsync(drained).toBePending();
    jasmine.clock().tick(1);
    expect(await drained).toBeFalse();
    openConnection();
    expect(sentMessages().length).toBe(1);
  });

  it('should resolve drain() to false when messages are lost or discarded', async function () {
    createGateway();
    openConnection();
    socket.send.and.callFake(data => { socket[buffered] = (socket[buffered] || 0) + data.length; });
    gw.send(messageTo('a'));
    const lost = gw.drain(-1);
    disconnect();
    expect(await lost).toBeFalse();
    openConnection();
    socket[buffered] = 0;
    jasmine.clock().tick(10);
    gw.subscribe(gw.topic('t'));
    const lostSubscription = gw.drain(-1);
    disconnect();
    expect(await lostSubscription).toBeFalse();
    gw.send(messageTo('b'));
    const discarded = gw.drain(-1);
    gw.close();
    expect(await discarded).toBeFalse();
    expect(await gw.drain()).toBeFalse();
  });

  it('should not wait in drain() for messages that are queued later', async function () {
    createGateway();
    openConnection();
    socket.send.and.callFake(data => { socket[buffered] = (socket[buffered] || 0) + data.length; });
    gw.send(messageTo('a'));
    const size = socket[buffered];
    const drained = gw.drain(-1);
    gw.send(messageTo('b'));
    jasmine.clock().tick(10);
    await expectAsync(drained).toBePending();
    socket[buffered] -= size;
    jasmine.clock().tick(10);
    expect(await drained).toBeTrue();
    expect(await gw.drain(0)).toBeFalse();
  });

  it('should keep waiting in drain() while close() sends the messages', async function () {
    for (const written of [true, false]) {
      createGateway();
      openConnection();
      socket[buffered] = 0;
      socket.destroyed = false;
      socket.close.and.stub();
      socket.send.and.callFake(data => { socket[buffered] += data.length; });
      gw.send(messageTo('a'));
      const drained = gw.drain(-1);
      const timedOut = gw.drain(50);
      const size = socket[buffered];
      gw.close();
      expect(await gw.drain()).toBeFalse();
      jasmine.clock().tick(100);
      await expectAsync(drained).toBePending();
      expect(await timedOut).toBeFalse();
      if (written) socket[buffered] -= size;
      Object.assign(socket, { readyState: closed, destroyed: true });
      jasmine.clock().tick(10);
      expect(await drained).toBe(written);
    }
  });

  it('should send only the latest watch list when it connects', function () {
    createGateway();
    expect(gw.subscribe(gw.topic('t1'))).toBeTrue();
    expect(gw.subscribe(gw.topic('t2'))).toBeTrue();
    expect(gw.unsubscribe(gw.topic('t1'))).toBeTrue();
    openConnection();
    const sent = socket.send.calls.allArgs().map(args => JSON.parse(args[0]));
    expect(sent.length).toBe(1);
    expect(sent[0].agentIDs).toEqual(['#t2', gw.aid.toJSON()]);
    // the gateway does not know yet that the connection is lost
    socket.readyState = closed;
    gw.subscribe(gw.topic('t3'));
    disconnect();
    gw.subscribe(gw.topic('t4'));
    gw.addConnListener(connected => { if (connected) gw.subscribe(gw.topic('t5')); });
    jasmine.clock().tick(100);
    socket.send.calls.reset();
    openConnection();
    expect(socket.send.calls.allArgs().map(args => JSON.parse(args[0]).agentIDs)).toEqual([
      ['#t2', '#t3', '#t4', gw.aid.toJSON()],
      ['#t2', '#t3', '#t4', '#t5', gw.aid.toJSON()]
    ]);
  });

  it('should reject with a timeout error when a queued directory query gets no response', async function () {
    createGateway();
    openConnection();
    disconnect();
    const agents = gw.agents(1000);
    jasmine.clock().tick(1000);
    await expectAsync(agents).toBeRejectedWithError(FjageTimeoutError);
    await expectAsync(agents).toBeRejectedWithError(FjageError);
  });

  it('should resolve receive and request to null on timeout', async function () {
    createGateway();
    openConnection();
    const pending = [gw.receive(), gw.receive(null, 1000), gw.request(messageTo('a'), 0), gw.request(messageTo('a'), 1000)];
    jasmine.clock().tick(1000);
    expect(await Promise.all(pending)).toEqual([null, null, null, null]);
    expect(sentMessages().length).toBe(2);
  });

  it('should receive a message that arrives while waiting without a filter', async function () {
    createGateway();
    openConnection();
    const receive = gw.receive(null, 1000);
    const msg = messageTo(gw.aid.name);
    gw._onMsgRx(JSONMessage.createSend(msg).toJSON());
    expect((await receive).msgID).toBe(msg.msgID);
    expect(gw._queue.length).toBe(0);
  });

  it('should not send messages without a recipient', async function () {
    createGateway();
    openConnection();
    expect(gw.send(new Message())).toBeFalse();
    await expectAsync(gw.request(new Message())).toBeRejectedWithError(TypeError);
    expect(sentMessages()).toEqual([]);
    expect(gw.agent('a').send(new Message())).toBeTrue();
  });

  it('should answer directory queries from the master container', function () {
    createGateway();
    openConnection();
    socket.send.calls.reset();
    for (const action of ['agents', 'services', 'agentForService', 'agentsForService']) gw._onMsgRx(JSON.stringify({ id: action, action, service: 's' }));
    expect(sentMessages()).toEqual([]);
    expect(socket.send.calls.allArgs().map(args => JSON.parse(args[0]))).toEqual([
      { id: 'agents', inResponseTo: 'agents', agentIDs: [gw.aid.toJSON()], agentTypes: ['Gateway'] },
      { id: 'services', inResponseTo: 'services', services: [] },
      { id: 'agentForService', inResponseTo: 'agentForService' },
      { id: 'agentsForService', inResponseTo: 'agentsForService', agentIDs: [] }
    ]);
  });

  it('should carry on after a message that it cannot process', async function () {
    createGateway();
    openConnection();
    spyOn(console, 'warn');
    socket.send.calls.reset();
    const receive = gw.receive(null, -1);
    const msg = messageTo(gw.aid.name);
    const bad = ['{"id": "1", "action": "send", "message": {"clazz": "Test", "data": {"msgID": "1"}}}', 'not json'];
    const lines = [...bad, '{"id": "2", "action": "containsAgent"}', JSONMessage.createSend(msg).toJSON()];
    if (isBrowser) lines.forEach(data => socket.onmessage({ data }));
    else gw.connector._processSockData(lines.join('\n') + '\n');
    expect((await receive).msgID).toBe(msg.msgID);
    expect(console.warn).toHaveBeenCalledTimes(bad.length);
    expect(socket.send.calls.allArgs().map(args => JSON.parse(args[0]))).toEqual([{ id: '2', inResponseTo: 'containsAgent', answer: false }]);
  });

  it('should reject directory queries that the master container denies', async function () {
    createGateway();
    openConnection();
    for (const query of [() => gw.agents(), () => gw.services(), () => gw.canLocateAgent(gw.agent('a')), () => gw.agentForService('s'), () => gw.agentsForService('s')]) {
      socket.send.calls.reset();
      const result = query();
      const [{ id, action }] = sentMessages();
      gw._onMsgRx(JSON.stringify({ id, inResponseTo: action, auth: false }));
      await expectAsync(result).toBeRejectedWithError(AuthFailureError, /denied/);
    }
  });

  it('should reject requests that the master container denies', async function () {
    createGateway();
    openConnection();
    const aid = gw.agent('a');
    const others = [gw.request(messageTo('b'), -1), gw.receive(null, -1)];
    for (const request of [() => aid.request(new Message()), () => aid.get('x'), () => aid.set('x', 1)]) {
      socket.send.calls.reset();
      const result = request();
      const [{ id, message }] = sentMessages();
      expect(id).toBe(message.data.msgID);
      gw._onMsgRx(JSON.stringify({ id, inResponseTo: 'send', auth: false }));
      await expectAsync(result).toBeRejectedWithError(AuthFailureError, /denied/);
    }
    for (const other of others) await expectAsync(other).toBePending();
    others.forEach(other => other.catch(() => {}));   // rejects when the gateway closes
  });

  it('should not reject a receive for the response to a message that the master container denies', async function () {
    createGateway();
    openConnection();
    const msg = messageTo('a');
    gw.send(msg);
    const pending = [gw.receive(msg, 1000), gw.receive(msg.msgID, 1000)];
    gw._onMsgRx(JSON.stringify({ id: msg.msgID, inResponseTo: 'send', auth: false }));
    for (const p of pending) await expectAsync(p).toBePending();
    jasmine.clock().tick(1000);
    for (const p of [...pending, gw.receive(msg)]) expect(await p).toBeNull();
  });

  it('should report whether a subscription was removed', function () {
    createGateway();
    openConnection();
    expect(gw.unsubscribe(gw.topic('t'))).toBeFalse();
    gw.subscribe(gw.agent('a'));
    socket.send.calls.reset();
    expect(gw.unsubscribe(gw.topic('t'))).toBeFalse();
    expect(socket.send).not.toHaveBeenCalled();
    expect(gw.unsubscribe(gw.agent('a'))).toBeTrue();
    expect(socket.send).toHaveBeenCalledTimes(1);
    expect(gw.unsubscribe(gw.agent('a'))).toBeFalse();
  });

  it('should not send anything from an AgentID without an owner', async function () {
    const aid = new AgentID('a');
    expect(aid.send(new Message())).toBeFalse();
    for (const call of [aid.request(new Message()), aid.get('x'), aid.get(), aid.set('x', 1)]) {
      await expectAsync(call).toBeRejectedWithError(TypeError, /no owner/);
    }
  });

  it('should only send messages', async function () {
    createGateway();
    openConnection();
    expect(() => gw.send({ recipient: 'a' })).toThrowError(TypeError);
    expect(() => gw.send({})).toThrowError(TypeError);
    await expectAsync(gw.request({ recipient: 'a' })).toBeRejectedWithError(TypeError);
    expect(sentMessages()).toEqual([]);
  });

  it('should look for an agent in the list of agents', async function () {
    createGateway();
    openConnection();
    for (const [arg, expected] of [[new AgentID('S'), true], [new AgentID('S', true), false], [new AgentID('T'), false]]) {
      socket.send.calls.reset();
      const result = gw.canLocateAgent(arg);
      const [query] = sentMessages();
      expect(query.action).toBe('agents');
      gw._onMsgRx(JSON.stringify({ id: query.id, inResponseTo: 'agents', agentIDs: ['S', 'shell'] }));
      expect(await result).toBe(expected);
    }
    socket.send.calls.reset();
    for (const arg of [undefined, 'S', {}]) await expectAsync(gw.canLocateAgent(arg)).toBeRejectedWithError(TypeError);
    expect(sentMessages()).toEqual([]);
    spyOn(gw, 'canLocateAgent').and.resolveTo(true);
    const aid = gw.agent('S');
    expect(await gw.containsAgent(aid, 500)).toBeTrue();
    expect(gw.canLocateAgent).toHaveBeenCalledOnceWith(aid, 500);
  });

  it('should reject a directory response without a list', async function () {
    createGateway();
    openConnection();
    const agents = gw.agents();
    gw._onMsgRx(JSON.stringify({ id: sentMessages()[0].id, inResponseTo: 'agents' }));
    await expectAsync(agents).toBeRejectedWithError(ProtocolError);
  });

  it('should keep notifying and retrying when a connector listener throws', function () {
    const connector = createGateway();
    openConnection();
    spyOn(console, 'warn');
    const listener = jasmine.createSpy('later listener');
    connector.addConnectionListener(() => { throw new Error('listener failed'); });
    connector.addConnectionListener(listener);
    Connector.prototype[setup].calls.reset();
    disconnect();
    expect(listener.calls.allArgs()).toEqual([[false]]);
    expect(console.warn).toHaveBeenCalledTimes(1);
    jasmine.clock().tick(100);
    expect(Connector.prototype[setup]).toHaveBeenCalledTimes(1);
  });

  it('should send queued messages before the goodbye when a connection listener closes the gateway', function () {
    const connector = createGateway();
    connector.write('queued');
    gw.addConnListener(connected => { if (connected) gw.close(); });
    openConnection();
    const goodbye = isBrowser ? socket.send : socket.end;
    expect(socket.send.calls.allArgs().map(args => args[0]).filter(s => !s.includes('wantsMessagesFor'))[0]).toBe('queued\n');
    expect(gw.connected).toBeFalse();
    expect(goodbye.calls.allArgs().filter(args => args[0] === '{"alive": false}\n').length).toBe(1);
    if (isBrowser) {
      expect(socket.send.calls.mostRecent().args[0]).toBe('{"alive": false}\n');
      expect(socket.onclose).toBeNull();
      expect(socket.onmessage).toBeNull();
    } else {
      expect(socket.send).toHaveBeenCalledBefore(socket.end);
      expect(socket.removeAllListeners).toHaveBeenCalledWith('close');
      expect(socket.removeAllListeners).toHaveBeenCalledWith('data');
    }
    expect(connector._queue.length).toBe(0);
  });

  it('should stop a connected event when a listener closes the gateway', function () {
    const connector = createGateway();
    const closingListener = jasmine.createSpy('closing listener').and.callFake(connected => {
      if (connected) gw.close();
    });
    const gatewayListener = jasmine.createSpy('later gateway listener');
    const connectorListener = jasmine.createSpy('later connector listener');
    gw.addConnListener(closingListener);
    gw.addConnListener(gatewayListener);
    connector.addConnectionListener(connectorListener);
    openConnection();
    expect(closingListener.calls.allArgs()).toEqual([[true], [false]]);
    expect(gatewayListener.calls.allArgs()).toEqual([[false]]);
    expect(connectorListener.calls.allArgs()).toEqual([[false]]);
    expect(gw.connected).toBeFalse();
  });
});

describe('Connection failures', function () {
  it('should reject ready when there is no server', async function () {
    const gw = new Gateway({ ...gwOpts, port: 1 });
    await expectAsync(gw.ready).toBeRejectedWithError(ConnectionFailedError);
    await expectAsync(gw.receive(null, -1)).toBeRejectedWithError(GatewayClosedError);
  });

  it('should reject ready when the socket cannot be created', async function () {
    // a port that createConnection() refuses, and a scheme or fragment that WebSocket() refuses
    const gw = new Gateway(gwOpts);
    const Connector = gw.connector.constructor;
    gw.close();
    await delay(100);
    const connector = isBrowser ? Object.create(Connector.prototype) : new Connector({ hostname: 'localhost', port: 99999 });
    if (isBrowser) {
      Object.assign(connector, gw.connector, { sock: undefined, connListeners: [], _onConnection: undefined, _connectionState: undefined, _closed: false, _firstConn: true });
      connector._websockSetup('ftp://localhost/#x');
    }
    const states = [];
    connector.addConnectionListener(state => states.push(state));
    await delay(100);
    expect(states).toEqual([false]);
  });
});

if (isNode) {
  it('should close TCP after sending the goodbye even when the peer keeps its sending side open', async function () {
    const { createServer } = await import('net');
    const { once } = await import('events');
    let peer, gw, timer;
    let received = '';
    const server = createServer({ allowHalfOpen: true }, socket => {
      peer = socket;
      socket.setEncoding('utf8');
      socket.on('data', data => { received += data; });
    });
    await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
    try {
      const accepted = once(server, 'connection');
      gw = new Gateway({ hostname: '127.0.0.1', port: server.address().port, keepAlive: false });
      await accepted;
      if (!gw.connected) await new Promise(resolve => gw.addConnListener(state => { if (state) resolve(); }));
      const ended = once(peer, 'end');
      gw.close();
      const closed = new Promise((resolve, reject) => {
        timer = setTimeout(() => reject(new Error('TCP socket did not close')), 1000);
        gw.connector.sock.once('close', resolve);
      });
      await Promise.all([ended, closed]);
      expect(received.split('\n').filter(line => line === '{"alive": false}').length).toBe(1);
      expect(peer.writableEnded).toBeFalse();
      expect(gw.connector.sock.destroyed).toBeTrue();
    } finally {
      clearTimeout(timer);
      if (gw) gw.close();
      if (peer) peer.destroy();
      await new Promise(resolve => server.close(resolve));
    }
  });

  it('should bound what it holds for a master container that does not read, and send it before closing', async function () {
    const { createServer } = await import('net');
    let peer, gw;
    let received = '';
    const server = createServer(socket => {
      peer = socket;
      socket.setEncoding('utf8');
      socket.pause();
      socket.on('data', data => { received += data; });
      socket.on('end', () => socket.end());
    });
    await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
    try {
      gw = new Gateway({ hostname: '127.0.0.1', port: server.address().port });
      await gw.ready;
      let accepted = 0;
      for (; accepted < 100; accepted++) {
        const msg = new TestMessage();
        msg.recipient = gw.agent('a');
        msg.data = 'x'.repeat(1024*1024);
        if (!gw.send(msg)) break;
      }
      expect(accepted).toBeGreaterThan(15);
      expect(accepted).toBeLessThan(40);
      expect(await gw.drain(50)).toBeFalse();
      gw.close();
      await delay(700);    // longer than the wait for a server that has read everything
      const ended = new Promise(resolve => peer.once('end', resolve));
      peer.resume();
      await ended;
      const lines = received.trim().split('\n');
      expect(lines.filter(l => l.includes('TestMessage')).length).toBe(accepted);
      expect(lines.pop()).toBe('{"alive": false}');
    } finally {
      if (gw) gw.close();
      if (peer) peer.destroy();
      await new Promise(resolve => server.close(resolve));
    }
  });

  it('should keep the messages that the socket does not have yet when the connection is lost', async function () {
    const { createServer } = await import('net');
    const { once } = await import('events');
    let peer, gw;
    let received = '';
    const server = createServer(socket => {
      const first = !peer;
      peer = socket;
      socket.setEncoding('utf8');
      socket.on('error', () => {});
      if (first) socket.pause();
      else socket.on('data', data => { received += data; });
    });
    await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
    try {
      gw = new Gateway({ hostname: '127.0.0.1', port: server.address().port });
      gw.connector._reconnectTime = 50;
      await gw.ready;
      if (!peer) await once(server, 'connection');
      for (let i = 0; i < 15; i++) {
        const msg = new TestMessage();
        msg.recipient = gw.agent('a' + i);
        msg.data = 'x'.repeat(1024*1024);
        expect(gw.send(msg)).toBeTrue();
      }
      const reconnected = once(server, 'connection');
      peer.destroy();
      await reconnected;
      expect(await gw.drain()).toBeTrue();
      await delay(100);
      const lines = received.trim().split('\n').map(l => JSON.parse(l));
      expect(lines[0].action).toBe('wantsMessagesFor');
      const recipients = lines.filter(l => l.action == 'send').map(l => l.message.data.recipient);
      expect(recipients.length).toBeGreaterThan(5);
      expect(recipients).toEqual(Array.from({ length: 15 }, (_, i) => 'a' + i).slice(-recipients.length));
    } finally {
      if (gw) gw.close();
      if (peer) peer.destroy();
      await new Promise(resolve => server.close(resolve));
    }
  });

  it('should close TCP without a reset when the server writes after the goodbye', async function () {
    const { createServer } = await import('net');
    const { once } = await import('events');
    let peer, gw;
    const server = createServer({ allowHalfOpen: true }, socket => {
      peer = socket;
      socket.setEncoding('utf8');
      // Write after the goodbye, as the master container's late replies do, and then close.
      socket.on('data', data => {
        if (!data.includes('{"alive": false}')) return;
        setTimeout(() => socket.write('{"alive": true}\n'), 50);
        setTimeout(() => socket.end('{"alive": true}\n'), 100);
      });
    });
    await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
    try {
      const accepted = once(server, 'connection');
      gw = new Gateway({ hostname: '127.0.0.1', port: server.address().port, keepAlive: false });
      await accepted;
      if (!gw.connected) await new Promise(resolve => gw.addConnListener(state => { if (state) resolve(); }));
      const errors = [];
      peer.on('error', err => errors.push(err.code));
      const peerClosed = once(peer, 'close');
      gw.close();
      await peerClosed;
      expect(errors).toEqual([]);
    } finally {
      if (gw) gw.close();
      if (peer) peer.destroy();
      await new Promise(resolve => server.close(resolve));
    }
  });

  it('should prevent TCP socket creation when closed before the deferred import completes', async function () {
    // The ESM bundle has a fresh TCP connector alongside the CJS suite.
    const { Gateway: FreshGateway } = await import('../../dist/esm/fjage.js');
    const gw = new FreshGateway(gwOpts);
    const setup = spyOn(gw.connector, '_sockSetup').and.callThrough();
    expect(gw.connector.sock).toBeUndefined();
    gw.close();
    await import('net');
    await delay(0);
    expect(setup).toHaveBeenCalled();
    expect(gw.connector.sock).toBeUndefined();
    expect(gw.connector.write('queued')).toBeFalse();
  });
}

describe('A Gateway', function () {
  it('should be able to be constructed', async function () {
    var gw;
    var createGW = function () {
      gw = new Gateway(gwOpts);
    };
    expect(createGW).not.toThrow();
    expect(gw).toBeDefined();
    gw.close();
  });

  it('should have a successfully opened the underlying connector', async function () {
    const gw = new Gateway(gwOpts);
    await delay(700);
    expect([1, 'open']).toContain(gw.connector.sock.readyState);
    gw.close();
  });

  it('should create independent gateways for the same url+port', async function () {
    const gw = new Gateway(gwOpts);
    const gw2 = new Gateway(Object.assign({}, gwOpts, { timeout: 2500 }));
    expect(gw2).not.toBe(gw);
    expect(gw2.connector).not.toBe(gw.connector);
    expect(gw._timeout).toBe(1000);
    expect(gw2._timeout).toBe(2500);
    gw.close();
    gw2.close();
  });

  it('should use split default timeouts for requests and directory queries', async function () {
    const gw = new Gateway(gwOpts);
    expect(gw._timeout).toBe(1000);
    expect(gw._directoryTimeout).toBe(6000);
    expect(gw.agent('test')._timeout).toBe(1000);
    gw.close();
  });

  it('should close the socket when close is called on it', async function () {
    const gw = new Gateway(gwOpts);
    await delay(700);
    expect(gw.connected).toBe(true);
    gw.close();
    await delay(300);
    expect([gw.connector.sock.CLOSED, 'closed']).toContain(gw.connector.sock.readyState);
  });

  it('should match a registered message class used as a receive filter', function () {
    const gw = new Gateway(gwOpts);
    const req = new ShellExecReq();
    expect(gw._matchMessage(ShellExecReq, req)).toBeTrue();
    expect(gw._matchMessage(GetFileReq, req)).toBeFalse();
    gw.close();
  });

  it('should send a message over a socket', async function() {
    const shell = new AgentID('shell');
    const gw = new Gateway(gwOpts);
    await delay(300); // delay allow for imports
    spyOn(gw.connector.sock, 'send').and.callThrough();
    gw.connector.sock.send.calls.reset();
    const req = new ShellExecReq();
    req.recipient = shell;
    req.command = 'boo';
    gw.request(req).catch(() => {});   // may still be pending when the gateway closes
    await delay(300);
    expect(gw.connector.sock.send).toHaveBeenCalled();
    gw.close();
  });

  it('should send a socket message of valid fjage message structure', async function() {
    const shell = new AgentID('shell');
    const gw = new Gateway(gwOpts);
    await delay(300); // delay allow for imports
    spyOn(gw.connector.sock, 'send').and.callThrough();
    gw.connector.sock.send.calls.reset();
    const req = new ShellExecReq();
    req.recipient = shell;
    req.command = 'boo';
    gw.request(req).catch(() => {});   // may still be pending when the gateway closes
    await delay(300);
    expect(gw.connector.sock.send).toHaveBeenCalledWith(fjageMessageChecker());
    gw.close();
  });

  it('should send correct ShellExecReq of valid fjage message structure', async function() {
    const shell = new AgentID('shell');
    const gw = new Gateway(gwOpts);
    await delay(300); // delay allow for imports
    spyOn(gw.connector.sock, 'send').and.callThrough();
    gw.connector.sock.send.calls.reset();
    const req = new ShellExecReq();
    req.recipient = shell;
    req.command = 'boo';
    gw.request(req).catch(() => {});   // may still be pending when the gateway closes
    await delay(300);
    expect(gw.connector.sock.send).toHaveBeenCalledWith(ShellExecReqChecker());
    gw.close();
  });

  it('should only store the latest 128 messages in the receive queue', async function() {
    const gw = new Gateway(gwOpts);
    gw.flush();
    let smr = new SendMsgReq();
    smr.num = 256;
    smr.type = 0;
    smr.perf = Performative.REQUEST;
    smr.recipient = gw.agent('echo');
    gw.send(smr);
    await delay(3800); // allow time for all messages to be received
    expect(gw._queue.length).toBe(128);
    var ids = gw._queue.map(m => m.id).filter( id => !!id).sort((a,b) => a-b);
    expect(ids[ids.length-1]-ids[0]).toBe(ids.length-1);
    expect(ids[ids.length-1]).toBeGreaterThanOrEqual(128);
    gw.close();
  });

  it('should be able to send and receive many messages asynchronously', async function() {
    const NMSG = (128/2) - 2; // leaving some room for other messages in the queue
    const gw = new Gateway(gwOpts);
    gw.flush();
    var rxed = new Array(NMSG).fill(false);

    for (var type = 1; type <= NMSG; type++){
      let smr = new SendMsgReq();
      smr.num = 1;
      smr.type = type;
      smr.perf = Performative.REQUEST;
      smr.recipient = gw.agent('echo');
      gw.send(smr);
    }

    for (type = 1; type <= NMSG; type++){
      let m = await gw.receive(m => m instanceof SendMsgRsp, 2000);
      if (m && m.type){
        rxed[m.type-1] = true;
      }else{
        console.warn('Error getting SendMsgRsp #'+type+' : ' + m);
      }
    }
    expect(rxed.filter(r => !r).length).toBe(0);
    gw.close();
  });

  it('should update the connected property when the underlying transport is disconnected/reconnected', async function() {
    const gw = new Gateway(gwOpts);
    gw.connector._reconnectTime = 300;
    await delay(700);
    expect([1, 'open']).toContain(gw.connector.sock.readyState);
    if (isBrowser) gw.connector.sock.close();
    else gw.connector.sock.destroy();
    await delay(100);
    expect(gw.connected).toBe(false);
    await delay(1000);
    expect(gw.connected).toBe(true);
    gw.connector._reconnectTime = 1000;
    gw.close();
  });

  it('should notify once per transition across native disconnect/reconnect cycles', async function() {
    const gw = new Gateway(gwOpts);
    let spy = jasmine.createSpy('connListener');
    gw.addConnListener(spy);
    gw.connector._reconnectTime = 300;
    await delay(700);
    expect([1, 'open']).toContain(gw.connector.sock.readyState);
    expect(spy.calls.allArgs()).toEqual([[true]]);
    for (let i = 0; i < 2; i++) {
      spy.calls.reset();
      if (isBrowser) gw.connector.sock.close();
      else gw.connector.sock.destroy(new Error('test disconnect'));
      await delay(100);
      expect(spy.calls.allArgs()).toEqual([[false]]);
      await delay(1000);
      expect(spy.calls.allArgs()).toEqual([[false], [true]]);
    }
    gw.connector._reconnectTime = 1000;
    gw.close();
  });

  it('should notify once when a native disconnect listener closes the gateway', async function() {
    const gw = new Gateway(gwOpts);
    const closingListener = jasmine.createSpy('closing listener').and.callFake(connected => {
      if (!connected) gw.close();
    });
    const listener = jasmine.createSpy('later listener');
    gw.addConnListener(closingListener);
    gw.addConnListener(listener);
    gw.connector._reconnectTime = 100;
    await delay(700);
    expect(gw.connected).toBeTrue();
    closingListener.calls.reset();
    listener.calls.reset();
    if (isBrowser) gw.connector.sock.close();
    else gw.connector.sock.destroy();
    await delay(300);
    expect(closingListener.calls.allArgs()).toEqual([[false]]);
    expect(listener.calls.allArgs()).toEqual([[false]]);
    expect(gw.connected).toBeFalse();
    expect(gw.connector._reconnectTimer).toBeNull();
    gw.close();
  });

  it('should be able to subscribe to topics', async function() {
    const gw = new Gateway(gwOpts);
    const pub = gw.agent('pub');
    // The publisher agent publishes a message every 500ms
    let pubCount = 0;
    gw.addMessageListener(m => {
      if (m.__clazz__ == 'org.arl.fjage.GenericMessage' && m.sender == 'pub') {
        pubCount++;
      }
    });
    await delay(600);
    // Since the 'tick' property is not yet enabled, we should not receive any messages
    expect(pubCount).toBe(0);
    // Enable publishing
    await pub.set('tick', true);
    await delay(600);
    // Since we're not subscribing to any topics, we should not receive any messages
    expect(pubCount).toBe(0);
    // Subscribe to the topic
    gw.subscribe(gw.topic('test-topic'));
    await delay(600);
    // We should receive messages now
    expect(pubCount).toBeGreaterThan(0);
    // Unsubscribe from the topic
    gw.unsubscribe(gw.topic('test-topic'));
    await pub.set('tick', false);
    gw.close();
  });

  it('should cancel requests when disconnected', async function() {
    const gw = new Gateway(Object.assign({}, gwOpts, {cancelPendingOnDisconnect: true}));
    if (!gw.connected) await new Promise(resolve => gw.addConnListener(state => { if (state) resolve(); }));
    // Keep the request pending until disconnect, with no reply or timeout.
    const pending = gw.agent('missing').get('language', -1, -1);
    if (isBrowser) gw.connector.sock.close();
    else gw.connector.sock.destroy();
    await expectAsync(pending).toBeRejectedWithError(ConnectionLostError);
    gw.close();
  });

  it('should be able to request for all agents from the master container', async function() {
    const gw = new Gateway(gwOpts);
    let agents = await gw.agents();
    expect(agents).toBeDefined();
    expect(Array.isArray(agents)).toBeTruthy();
    expect(agents.length).toBeGreaterThan(0);
    let aids = agents.map(a => a.name);
    expect(aids).toContain('shell');
    expect(aids).toContain('S');
    expect(aids).toContain('echo');
    expect(aids).toContain('test');
    gw.close();
  });

  it('should be able to request for all services from the master container', async function() {
    const gw = new Gateway(gwOpts);
    let services = await gw.services();
    expect(services).toBeDefined();
    expect(Array.isArray(services)).toBeTruthy();
    expect(services.length).toBeGreaterThan(0);
    expect(services).toContain('server');
    expect(services).toContain('org.arl.fjage.test.Services.TEST');
    gw.close();
  });

  it('should be able to locate an agent in another container', async function() {
    const gw = new Gateway(gwOpts);
    expect(await gw.canLocateAgent(gw.agent('remote'))).toBeTrue();
    expect(await gw.canLocateAgent(gw.agent('S'))).toBeTrue();
    expect(await gw.canLocateAgent(gw.agent('T'))).toBeFalse();
    gw.close();
  });

  it('should be able to check if an agent exists on the master container', async function() {
    const gw = new Gateway(gwOpts);
    let aid = new AgentID('S', false, gw);
    let exists = await gw.containsAgent(aid);
    expect(exists).toEqual(true);
    aid = new AgentID('T', false, gw);
    exists = await gw.containsAgent(aid);
    expect(exists).toEqual(false);
    gw.close();
  });

  it('should be able to get the agent for a service', async function() {
    const gw = new Gateway(gwOpts);
    let aid = await gw.agentForService('server');
    expect(aid).toBeDefined();
    expect(aid.name).toBe('S');
    gw.close();
  });

  it('should be able to get all agents for a service', async function() {
    const gw = new Gateway(gwOpts);
    let aids = await gw.agentsForService('org.arl.fjage.test.Services.TEST');
    expect(aids).toBeDefined();
    expect(Array.isArray(aids)).toBeTruthy();
    expect(aids.length).toBeGreaterThan(0);
    // it should contain ParamServerAgent and EchoServerAgent only
    let aidNames = aids.map(a => a.name);
    expect(aidNames).toContain('S');
    expect(aidNames).toContain('echo');
    gw.close();
  });

  it('should reject a directory lookup without a service name', async function() {
    const gw = new Gateway(gwOpts);
    await expectAsync(gw.agentForService('')).toBeRejectedWithError(TypeError);
    await expectAsync(gw.agentsForService()).toBeRejectedWithError(TypeError);
    gw.close();
  });

  it('should find no agents for an unknown service', async function() {
    const gw = new Gateway(gwOpts);
    expect(await gw.agentForService('unknown')).toBeNull();
    expect(await gw.agentsForService('unknown')).toEqual([]);
    gw.close();
  });

});

describe('An AgentID', function () {
  var gw;

  beforeAll(() => {
    gw = new Gateway(gwOpts);
  });

  afterAll(async () => {
    gw.close();
  });

  it('should be able to be constructed', function () {
    var aid;
    const createAID = function () {
      aid = new AgentID('agent-name', true, gw);
    };
    expect(createAID).not.toThrow();
    expect(aid).toBeDefined();
  });

  it('should have working getters and toString', function () {
    const aid = new AgentID('agent-name', true, gw);
    expect(aid.getName()).toBe('agent-name');
    expect(aid.isTopic()).toBe(true);
    expect(aid.toJSON()).toBe('#agent-name');
  });

  it('should get the value of a single parameter', async function () {
    const aid = new AgentID('S', false, gw);
    let val = await aid.get('y');
    expect(val).toEqual(2);
  });

  it('should reject if asked to get the value of unknown parameter', async function () {
    spyOn(gw, 'request').and.resolveTo(null);
    const aid = new AgentID('S', false, gw);
    await expectAsync(aid.get('k')).toBeRejectedWithError(FjageTimeoutError);
  });

  it('should set the value of a single parameter and return the new value', async function () {
    const aid = new AgentID('S', false, gw);
    let val = await aid.set('a', 42);
    expect(val).toEqual(42);
    val = await aid.set('a', 0);
    expect(val).toEqual(0);
  });

  it('should reject if asked to set the value of unknown parameter',  async function () {
    spyOn(gw, 'request').and.resolveTo(null);
    const aid = new AgentID('S', false, gw);
    await expectAsync(aid.set('k', 42)).toBeRejectedWithError(FjageTimeoutError);
  });

  it('should reject if the agent does not have the parameter', async function () {
    const aid = new AgentID('S', false, gw);
    await expectAsync(aid.get('k')).toBeRejectedWithError(ParameterUnavailableError);
    await expectAsync(aid.set('k', 42)).toBeRejectedWithError(ParameterUnavailableError);
    await expectAsync(aid.get('k', 1)).toBeRejectedWithError(ParameterUnavailableError);
    await expectAsync(aid.get(['k', 'l'])).toBeRejectedWithError(ParameterUnavailableError);
    expect(await aid.get(['y', 'k'])).toEqual([2, undefined]);
  });

  it('should reject if there is no such agent', async function () {
    await expectAsync(gw.agent('missing').get('y', -1, 100)).toBeRejectedWithError(FjageTimeoutError);
  });

  it('should reject a set without a parameter name', async function () {
    spyOn(gw, 'request');
    await expectAsync(gw.agent('S').set(null, 1)).toBeRejectedWithError(TypeError);
    await expectAsync(gw.agent('S').set(['a', 'b'], [1])).toBeRejectedWithError(TypeError);
    await expectAsync(gw.agent('S').set([null, 'b'], [1, 2])).toBeRejectedWithError(TypeError);
    for (const value of [null, undefined]) {
      await expectAsync(gw.agent('S').set('a', value)).toBeRejectedWithError(TypeError);
      await expectAsync(gw.agent('S').set(['a', 'b'], [1, value])).toBeRejectedWithError(TypeError);
    }
    await expectAsync(gw.agent('S').get(['a', ''])).toBeRejectedWithError(TypeError);
    await expectAsync(gw.agent('S').get('')).toBeRejectedWithError(TypeError);
    expect(gw.request).not.toHaveBeenCalled();
  });

  it('should reject an index that is not an integer', async function () {
    const aid = gw.agent('S');
    const request = spyOn(gw, 'request').and.callThrough();
    for (const index of ['1', 1.5, NaN]) {
      await expectAsync(aid.get('z', index)).toBeRejectedWithError(TypeError);
      await expectAsync(aid.set('z', 1, index)).toBeRejectedWithError(TypeError);
    }
    expect(request).not.toHaveBeenCalled();
    expect(await aid.get('z', null)).toBe(2);
  });

  it('should pick the requested parameter from the response', async function () {
    const respond = fields => gw.request = async () => Object.assign(new ParameterRsp(), fields);
    const aid = new AgentID('S', false, gw);
    try {
      respond({ param: 'p.other', value: 5, values: { 'p.x': 7, 'q.nil': null } });
      expect(await aid.get('x')).toBe(7);
      expect(await aid.set('x', 1)).toBe(7);
      expect(await aid.get('p.x')).toBe(7);
      expect(await aid.get('other')).toBe(5);
      expect(await aid.get('nil')).toBeNull();
      expect(await aid.get(['x', 'other', 'y'])).toEqual([7, 5, undefined]);
      await expectAsync(aid.get('q.x')).toBeRejectedWithError(ParameterUnavailableError);
      await expectAsync(aid.get('a.p.x')).toBeRejectedWithError(ParameterUnavailableError);
      await expectAsync(aid.get('y')).toBeRejectedWithError(ParameterUnavailableError);
      await expectAsync(aid.set('y', 1)).toBeRejectedWithError(ParameterUnavailableError);
      respond({ param: 'x', value: 0 });
      expect(await aid.get('p.x')).toBe(0);
      respond({ values: null });
      expect(await aid.get(null)).toEqual({});
      gw.request = async () => new Message();
      await expectAsync(aid.get('x')).toBeRejectedWithError(ProtocolError);
      await expectAsync(aid.get()).toBeRejectedWithError(ProtocolError);
    } finally {
      delete gw.request;
    }
  });

  it('should get the values of an array of parameters', async function () {
    const aid = new AgentID('S', false, gw);
    let val = await aid.get(['y', 's']);
    expect(val).toEqual([2, 'xxx']);
  });

  it('should set the values of an array of parameters and return the new values',  async function () {
    const aid = new AgentID('S', false, gw);
    let val = await aid.set(['a','b'], [42, -32.876]);
    expect(val).toEqual([42, -32.876]);
    val = await aid.set(['a','b'], [0, 42]);
    expect(val).toEqual([0, 42]);
  });

  it('should get the values of all parameter on a Agent', async function () {
    const aid = new AgentID('S', false, gw);
    let val = await aid.get();
    expect(val).toEqual({
      'org.arl.fjage.test.Params.x': 1,
      'org.arl.fjage.test.Params.y': 2,
      'org.arl.fjage.test.Params.z': 2,
      'org.arl.fjage.test.Params.s': 'xxx',
      'org.arl.fjage.test.Params.a': 0,
      'org.arl.fjage.test.Params.b': 42
    });
  });

  it('should get the value of a single indexed parameter', async function () {
    const aid = new AgentID('S', false, gw);
    let val = await aid.get('z', 1);
    expect(val).toEqual(4);
  });

  it('should reject if asked to get the value of unknown indexed parameter', async function () {
    spyOn(gw, 'request').and.resolveTo(null);
    const aid = new AgentID('S', false, gw);
    await expectAsync(aid.get('k', 1)).toBeRejectedWithError(FjageTimeoutError);
  });

  it('should set the value of a single indexed parameter and return the new value',  async function () {
    const aid = new AgentID('S', false, gw);
    let val = await aid.set('z', 42, 1);
    expect(val).toEqual(42);
    val = await aid.set('z', 4, 1);
    expect(val).toEqual(4);
  });

  it('should reject if asked to set the value of unknown indexed parameter', async function () {
    spyOn(gw, 'request').and.resolveTo(null);
    const aid = new AgentID('S', false, gw);
    await expectAsync(aid.set('k', 42, 1)).toBeRejectedWithError(FjageTimeoutError);
  });

  it('should get the values of an array of indexed parameters',  async function () {
    const aid = new AgentID('S', false, gw);
    let val = await aid.get(['y', 's'], 1);
    expect(val).toEqual([3, 'yyy']);
  });

  it('should set the values of an array of indexed parameters and return the new values', async function () {
    const aid = new AgentID('S', false, gw);
    let val = await aid.set(['z', 's'], [42, 'boo'], 1);
    expect(val).toEqual([42, 'yyy']);
    val = await aid.set('z', 4, 1);
    expect(val).toEqual(4);
  });

  it('should get the values of all indexed parameter on a Agent', async function () {
    const aid = new AgentID('S', false, gw);
    let val = await aid.get(null, 1);
    expect(val).toEqual({
      'org.arl.fjage.test.Params.z': 4,
      'org.arl.fjage.test.Params.s': 'yyy',
      'org.arl.fjage.test.Params.y': 3
    });
  });

  it('should be able to get all the agents on the platform', async function () {
    let val = await gw.agents();
    let aids = val.map(a => a.name);
    expect(aids).toContain('shell');
    expect(aids).toContain('S');
    expect(aids).toContain('echo');
    expect(aids).toContain('test');
  });

  it('should be able to check if an agent exists on the container', async function () {
    let aid = new AgentID('S', false, gw);
    let val = await gw.containsAgent(aid);
    expect(val).toEqual(true);
    aid = new AgentID('T', false, gw);
    val = await gw.containsAgent(aid);
    expect(val).toEqual(false);
  });

});

describe('A JSONMessage', function () {
  it('should serialise and deserialise correctly', function () {
    const txMsg = new TxFrameReq();
    const jsonMsg = new JSONMessage();
    jsonMsg.action = 'send';
    jsonMsg.relay = false;
    jsonMsg.message = txMsg;
    const raw = jsonMsg.toJSON();
    const parsedJsonMsg = new JSONMessage(raw);
    expect(parsedJsonMsg.action).toEqual('send');
    expect(parsedJsonMsg.message instanceof TxFrameReq).toBeTruthy();
    expect(parsedJsonMsg.message.msgID).toEqual(txMsg.msgID);
    expect(parsedJsonMsg.message.perf).toEqual(txMsg.perf);
  });

  it('should be able to deserialise base64 encoded numeric arrays', function () {
    const DATA_ARRAY = [72, 101, 108, 108, 111, 44, 32, 87, 111, 114, 108, 100, 33];
    const str = '{"action":"send","relay":false,"message":{"clazz":"org.arl.fjage.test.TestMessage","data":{"msgID":"12345678901234567890123456789012","sender":"test","recipient":"echo","perf":"REQUEST","data":{"clazz":"[B","data":"SGVsbG8sIFdvcmxkIQ=="}}}}';
    const jsonMsg = new JSONMessage(str);
    expect(jsonMsg.message.data).toEqual(DATA_ARRAY);
  });

  it('should decode byte arrays as signed values', function () {
    const msg = new JSONMessage('{"action": "send", "message": {"clazz": "Test", "data": {"x": {"clazz": "[B", "data": "AH+A/w=="}}}}');
    expect(msg.message.x).toEqual([0, 127, -128, -1]);
  });

  it('should set the name of each error', function () {
    for (const [name, cls] of Object.entries({ FjageError, FjageTimeoutError, ParameterUnavailableError, GatewayClosedError, ConnectionFailedError, ConnectionLostError, ProtocolError, AuthFailureError })) {
      const error = new cls('reason');
      expect(error.toString()).toBe(name + ': reason');
      expect(error).toBeInstanceOf(FjageError);
    }
  });

  it('should retain an unregistered embedded message', function () {
    const jsonMsg = new JSONMessage(JSON.stringify({
      action: 'send',
      relay: false,
      message: {clazz: 'org.example.UnknownMessage', data: {value: 1}}
    }));
    expect(jsonMsg.message).toEqual(jasmine.any(Message));
    expect(jsonMsg.message.__clazz__).toBe('org.example.UnknownMessage');
    expect(jsonMsg.message.value).toBe(1);
  });

  it('should reserialise decoded long arrays without losing precision', function () {
    const cases = [
      [[1n], 'AQAAAAAAAAA='],
      [[1n, -1n], 'AQAAAAAAAAD//////////w=='],
      [[1n, -1n, 0n], 'AQAAAAAAAAD//////////wAAAAAAAAAA'],
      [[0n, 1n, -1n, 9007199254740993n, -9007199254740993n, -9223372036854775808n, 9223372036854775807n],
        'AAAAAAAAAAABAAAAAAAAAP//////////AQAAAAAAIAD////////f/wAAAAAAAACA/////////38=']
    ];
    for (const [values, data] of cases) {
      const encoded = {clazz: '[J', data};
      const received = new JSONMessage(JSON.stringify({
        action: 'send', message: {clazz: 'org.arl.fjage.test.TestMessage', data: {data: encoded}}
      }));
      const decoded = Object.freeze(received.message.data);
      expect(decoded).toEqual(values);
      expect(JSON.parse(received.toJSON()).message.data.data).toEqual(encoded);
      expect(received.message.data).toBe(decoded);

      const forwarded = new TestMessage();
      forwarded.data = decoded.slice();
      const raw = JSONMessage.createSend(forwarded).toJSON();
      expect(JSON.parse(raw).message.data.data).toEqual(encoded);
      expect(new JSONMessage(raw).message.data).toEqual(values);
    }
  });

  it('should serialise nested BigInt arrays', function () {
    const msg = new TestMessage();
    msg.data = {values: [1n], rows: [[-1n]]};
    const raw = JSONMessage.createSend(msg).toJSON();
    expect(JSON.parse(raw).message.data.data).toEqual({
      values: {clazz: '[J', data: 'AQAAAAAAAAA='},
      rows: [{clazz: '[J', data: '//////////8='}]
    });
    expect(new JSONMessage(raw).message.data).toEqual(msg.data);
  });

  it('should leave empty and ordinary arrays unchanged', function () {
    for (const data of [[], [1, 2], [1.5, null, 'text']]) {
      const msg = new TestMessage();
      msg.data = data;
      const raw = JSONMessage.createSend(msg).toJSON();
      expect(JSON.parse(raw).message.data.data).toEqual(data);
    }
  });

  it('should reject BigInt values outside dense BigInt arrays', function () {
    for (const data of [1n, [1n, 2], [1, 2n], [1n, , 2n], new BigInt64Array([1n])]) {
      const msg = new TestMessage();
      msg.data = data;
      expect(() => JSONMessage.createSend(msg).toJSON()).toThrowError(TypeError);
    }
  });

  it('should reject BigInt array values outside the signed 64-bit range', function () {
    for (const value of [-9223372036854775809n, 9223372036854775808n]) {
      const msg = new TestMessage();
      msg.data = [value];
      expect(() => JSONMessage.createSend(msg).toJSON()).toThrowError(RangeError);
    }
  });

  it('should serialise large BigInt arrays', function () {
    const msg = new TestMessage();
    msg.data = Array.from({length: 32768}, (_, i) => BigInt(i));
    const raw = JSONMessage.createSend(msg).toJSON();
    expect(new JSONMessage(raw).message.data).toEqual(msg.data);
  });
});

describe('A Message', function () {
  it('should be able to be consuctured', function () {
    var msg;
    const createMSG = function () {
      msg = new Message();
    };
    expect(createMSG).not.toThrow();
    expect(msg).toBeDefined();
  });

  it('should have a unique msgID', function () {
    const msg1 = new Message();
    const msg2 = new Message();
    expect(msg1.msgID).not.toBe(msg2.msgID);
  });

  it('should serialise and deserialise correctly', function () {
    const msg1 = new Message();
    const msg2 = Message.fromJSON(msg1.toJSON());
    const txMsg = new TxFrameReq();
    expect(msg1).toEqual(msg2);
    expect(Message.fromJSON(txMsg.toJSON())).toEqual(txMsg);
  });

  it('should support a reply constructor', function () {
    const request = new Message();
    request.sender = new AgentID('sender');
    const reply = new Message(request, Performative.CONFIRM);
    expect(reply.recipient).toEqual(request.sender);
    expect(reply.inReplyTo).toEqual(request.msgID);
    expect(reply.perf).toEqual(Performative.CONFIRM);
  });

  it('should reject a fields-object constructor', function () {
    expect(() => new Message({recipient: new AgentID('recipient')})).toThrowError(TypeError);
  });

  it('should use the registered class name for the default performative', function () {
    const CustomMessage = Gateway.registerMessage('org.example.CustomReq', class extends Message {});
    expect(new CustomMessage().perf).toEqual(Performative.REQUEST);
    expect(new CustomMessage(undefined, Performative.INFORM).perf).toEqual(Performative.INFORM);
  });
});

describe('Message registration', function () {

  it('should reject an unqualified class name', function () {
    class UnqualifiedMessage extends Message {}
    expect(() => Gateway.registerMessage('UnqualifiedMessage', UnqualifiedMessage)).toThrow();
  });

  it('should inflate a qualified registration from its unqualified name', function () {
    class QualifiedMessage extends Message {}
    expect(Gateway.registerMessage('org.example.QualifiedMessage', QualifiedMessage)).toBe(QualifiedMessage);
    expect(new QualifiedMessage().toJSON().clazz).toBe('org.example.QualifiedMessage');
    expect(Message.fromJSON({clazz: 'QualifiedMessage', data: {}}))
      .toEqual(jasmine.any(QualifiedMessage));
  });

  it('should reject an unqualified name for deprecated MessageClass', function () {
    expect(() => MessageClass('LegacyUnqualified')).toThrow();
  });

  it('should retain fields-object construction for deprecated MessageClass', function () {
    const LegacyMessage = MessageClass('org.example.LegacyMessage');
    const message = new LegacyMessage({value: 1});
    expect(message.value).toBe(1);
  });

  it('should resolve an exact class name before a short class name', function () {
    class FirstFoo extends Message { first = null; }
    class SecondFoo extends Message { second = null; }
    expect(Gateway.registerMessage('a.Foo', FirstFoo)).toBe(FirstFoo);
    expect(Gateway.registerMessage('b.Foo', SecondFoo)).toBe(SecondFoo);
    expect(Message.fromJSON({clazz: 'a.Foo', data: {first: 1}})).toEqual(jasmine.any(FirstFoo));
    expect(Message.fromJSON({clazz: 'b.Foo', data: {second: 2}})).toEqual(jasmine.any(SecondFoo));
    expect(Message.fromJSON({clazz: 'Foo', data: {second: 2}})).toEqual(jasmine.any(SecondFoo));
    const other = Message.fromJSON({clazz: 'c.Foo', data: {third: 3}});
    expect(other.constructor).toBe(Message);
    expect(other.toJSON().clazz).toBe('c.Foo');
    expect(new FirstFoo().toJSON().clazz).toBe('a.Foo');
    expect(new SecondFoo().toJSON().clazz).toBe('b.Foo');
  });

  it('should inflate all fields from registered messages', function () {
    class CustomMessage extends Message { value = null; }
    Gateway.registerMessage('org.example.CustomMessage', CustomMessage);
    const message = Message.fromJSON({clazz: 'org.example.CustomMessage', data: {value: 1, extra: 2}});
    expect(message.value).toBe(1);
    expect(message.extra).toBe(2);
  });

  it('should validate registrations before changing the registry', function () {
    class ValidMessage extends Message {}
    expect(() => Gateway.registerMessage('', ValidMessage)).toThrow();
    expect(() => Gateway.registerMessage('InvalidMessage', ValidMessage)).toThrow();
    expect(() => Gateway.registerMessage('org.example.InvalidMessage', class {})).toThrow();
  });

  it('should inflate an unregistered message without warning', function () {
    const json = {
      clazz: 'org.example.UnknownMessage',
      data: {
        msgID: '12345678901234567890123456789012',
        perf: Performative.INFORM,
        sender: 'sender',
        recipient: '#topic',
        inReplyTo: 'reply-id',
        sentAt: 1,
        value: {nested: true}
      }
    };
    spyOn(console, 'warn');
    const message = Message.fromJSON(json);
    expect(message).toEqual(jasmine.any(Message));
    expect(message.__clazz__).toBe(json.clazz);
    expect(message.sender).toEqual(jasmine.any(AgentID));
    expect(message.sender.name).toBe('sender');
    expect(message.recipient).toEqual(jasmine.any(AgentID));
    expect(message.recipient.isTopic()).toBeTrue();
    expect(message.value).toEqual({nested: true});
    expect(JSON.parse(JSON.stringify(message.toJSON()))).toEqual(json);
    expect(console.warn).not.toHaveBeenCalled();
  });

  it('should inflate an unregistered unqualified message', function () {
    const message = Message.fromJSON({clazz: 'UnknownMessage', data: {value: 1}});
    expect(message).toEqual(jasmine.any(Message));
    expect(message.__clazz__).toBe('UnknownMessage');
    expect(message.value).toBe(1);
  });

  it('should serialize an unregistered message with its original class name', function () {
    class UnregisteredMessage extends Message { value = null; }
    const message = new UnregisteredMessage();
    message.value = 1;
    const json = message.toJSON();
    expect(json.clazz).toBe('UnregisteredMessage');
    expect(json.data.value).toBe(1);
  });

  it('should serialize an unregistered leaf with its own class name', function () {
    class RegisteredMessage extends Message { parentValue = null; }
    Gateway.registerMessage('org.example.RegisteredMessage', RegisteredMessage);
    class UnregisteredMessage extends RegisteredMessage { childValue = null; }
    const message = new UnregisteredMessage();
    message.parentValue = 1;
    message.childValue = 2;
    const json = message.toJSON();
    expect(json.clazz).toBe('UnregisteredMessage');
    expect(json.data.parentValue).toBe(1);
    expect(json.data.childValue).toBe(2);
  });

  it('should retain the class name of an unregistered incoming message', function () {
    const json = {clazz: 'org.example.UnknownMessage', data: {value: 1}};
    const message = Message.fromJSON(json);
    expect(message.toJSON().clazz).toBe(json.clazz);
    expect(message.value).toBe(1);
  });
});

describe('Shell GetFile/PutFile', function () {
  var gw, shell;
  beforeAll(() => {
    gw = new Gateway(gwOpts);
    shell = new AgentID('shell');
  });

  // Delete the test file after running
  // the GetFile/PutFile tests
  afterAll(async () => {
    const pfr = new PutFileReq();
    pfr.recipient = shell;
    pfr.filename = DIRNAME + '/' + FILENAME;
    const rsp = await gw.request(pfr);
    expect(rsp).not.toBeNull();
    gw.close();
  });

  // Create a new file with the contents of TEST_STRING
  beforeEach(async () => {
    const pfr = new PutFileReq();
    pfr.recipient = shell;
    pfr.filename = DIRNAME + '/' + FILENAME;
    pfr.contents = Array.from((new TextEncoder('utf-8').encode(TEST_STRING)));
    const rsp = await gw.request(pfr, 3000);
    expect(rsp).toBeDefined();
    expect(rsp.perf).toBeDefined();
    expect(rsp.perf).toEqual(Performative.AGREE);
  });

  it('should be able to send a ShellExecReq', async function () {
    const req = new ShellExecReq();
    req.recipient = shell;
    req.command = 'boo';
    const rsp = await gw.request(req);
    expect(rsp).toBeDefined();
    expect(rsp.perf).toBeDefined();
    expect(rsp.perf).toEqual(Performative.AGREE);
  });

  it('should be able get a file using GetFileReq', async function () {
    var gfr = new GetFileReq();
    gfr.recipient = shell;
    gfr.filename = DIRNAME + '/' + FILENAME;
    const rsp = await gw.request(gfr);
    expect(rsp).toBeTruthy();
    expect(rsp instanceof GetFileRsp).toBeTruthy();
    expect(rsp.contents).not.toBeUndefined();
    expect(new TextDecoder('utf-8').decode(new Uint8Array(rsp.contents))).toEqual(TEST_STRING);
  });

  it('should be able get a section of a file using GetFileReq using offset and length', async function () {
    var gfr = new GetFileReq();
    gfr.recipient = shell;
    gfr.filename = DIRNAME + '/' + FILENAME;
    gfr.offset = 5;
    gfr.length = 4;
    const rsp = await gw.request(gfr);
    expect(rsp).toBeTruthy();
    expect(rsp instanceof GetFileRsp).toBeTruthy();
    expect(rsp.contents).not.toBeUndefined();
    expect(rsp.contents.length).toBe(4);
    expect(rsp.offset).toBe(5);
    expect(new TextDecoder('utf-8').decode(new Uint8Array(rsp.contents))).toEqual(TEST_STRING.substr(5, rsp.contents.length));
  });

  it('should be able get a section of a file using GetFileReq using offset and 0 length', async function () {
    var gfr = new GetFileReq();
    gfr.recipient = shell;
    gfr.filename = DIRNAME + '/' + FILENAME;
    gfr.offset = 9;
    gfr.length = 0;
    const rsp = await gw.request(gfr, 3000);
    expect(rsp).toBeTruthy();
    expect(rsp instanceof GetFileRsp).toBeTruthy();
    expect(rsp.contents).not.toBeUndefined();
    expect(rsp.contents.length).toBe(TEST_STRING.length-9);
    expect(rsp.offset).toBe(9);
    expect(new TextDecoder('utf-8').decode(new Uint8Array(rsp.contents))).toEqual(TEST_STRING.substr(9));
  });

  it('should refuse to return the contents of the file if offset is beyond file length using GetFileReq', async function () {
    var gfr = new GetFileReq();
    gfr.recipient = shell;
    gfr.filename = DIRNAME + '/' + FILENAME;
    gfr.offset = 27;
    gfr.length = 1;
    const rsp = await gw.request(gfr, 3000);
    expect(rsp).toBeTruthy();
    expect(rsp.perf).toEqual(Performative.REFUSE);
  });

  it('should be able to list all files in a directory using GetFileReq', async function () {
    var gfr = new GetFileReq();
    gfr.recipient = shell;
    gfr.filename = DIRNAME ;
    const rsp = await gw.request(gfr, 3000);
    expect(rsp).toBeTruthy();
    expect(rsp instanceof GetFileRsp).toBeTruthy();
    const content = new TextDecoder('utf-8').decode(new Uint8Array(rsp.contents));
    const lines = content.split('\n');
    expect(lines.map(line => { return line.substr(0,line.indexOf('\t')); })).toContain(FILENAME);
  });

  it('should be delete files using PutFileReq', async function () {
    const pfr = new PutFileReq();
    pfr.recipient = shell;
    pfr.filename = DIRNAME + '/' + FILENAME;
    const rsp = await gw.request(pfr, 3000);
    expect(rsp).toBeTruthy();
    expect(rsp.perf).toEqual(Performative.AGREE);
    var gfr = new GetFileReq();
    gfr.recipient = shell;
    gfr.filename = DIRNAME + '/' + FILENAME;
    const rsp2 = await gw.request(gfr);
    expect(rsp2.perf).toEqual(Performative.FAILURE);
  });

  it('should be able to edit the file correctly using PutFileReq when offset is 0', async function () {
    const pfr = new PutFileReq();
    pfr.recipient = shell;
    pfr.filename = DIRNAME + '/' + FILENAME;
    pfr.contents = Array.from((new TextEncoder('utf-8').encode(TEST_STRING + ' ' + TEST_STRING)));
    const rsp = await gw.request(pfr, 3000);
    expect(rsp).toBeTruthy();
    expect(rsp.perf).toEqual(Performative.AGREE);
    var gfr = new GetFileReq();
    gfr.recipient = shell;
    gfr.filename = DIRNAME + '/' + FILENAME;
    const rsp2 = await gw.request(gfr);
    expect(rsp2 instanceof GetFileRsp).toBeTruthy();
    expect(rsp2.contents).not.toBeUndefined();
    expect(new TextDecoder('utf-8').decode(new Uint8Array(rsp2.contents))).toEqual(TEST_STRING + ' ' + TEST_STRING);
  });

  it('should be able to update the file correctly using PutFileReq when some content is removed', async function () {
    const pfr = new PutFileReq();
    pfr.recipient = shell;
    pfr.filename = DIRNAME + '/' + FILENAME;
    pfr.contents = Array.from((new TextEncoder('utf-8').encode(TEST_STRING.slice(-4))));
    const rsp = await gw.request(pfr, 3000);
    expect(rsp).toBeTruthy();
    expect(rsp.perf).toEqual(Performative.AGREE);
    var gfr = new GetFileReq();
    gfr.recipient = shell;
    gfr.filename = DIRNAME + '/' + FILENAME;
    const rsp2 = await gw.request(gfr);
    expect(rsp2 instanceof GetFileRsp).toBeTruthy();
    expect(rsp2.contents).not.toBeUndefined();
    expect(new TextDecoder('utf-8').decode(new Uint8Array(rsp2.contents))).toEqual(TEST_STRING.slice(-4));
  });

  it('should be able to edit the file correctly using PutFileReq when offset greater than 0', async function () {
    const pfr = new PutFileReq();
    pfr.recipient = shell;
    pfr.filename = DIRNAME + '/' + FILENAME;
    pfr.offset = 10;
    pfr.contents = Array.from((new TextEncoder('utf-8').encode(TEST_STRING)));
    const rsp = await gw.request(pfr, 3000);
    expect(rsp).toBeTruthy();
    expect(rsp.perf).toEqual(Performative.AGREE);
    var gfr = new GetFileReq();
    gfr.recipient = shell;
    gfr.filename = DIRNAME + '/' + FILENAME;
    const rsp2 = await gw.request(gfr);
    expect(rsp2 instanceof GetFileRsp).toBeTruthy();
    expect(rsp2.contents).not.toBeUndefined();
    expect(new TextDecoder('utf-8').decode(new Uint8Array(rsp2.contents))).toEqual(TEST_STRING.substring(0,10)+TEST_STRING);
  });

  it('should be able to edit the file correctly using PutFileReq when offset less than 0', async function () {
    const pfr = new PutFileReq();
    pfr.recipient = shell;
    pfr.filename = DIRNAME + '/' + FILENAME;
    pfr.offset = -4;
    pfr.contents = Array.from((new TextEncoder('utf-8').encode(NEW_STRING)));
    const rsp = await gw.request(pfr, 3000);
    expect(rsp).toBeTruthy();
    expect(rsp.perf).toEqual(Performative.AGREE);
    var gfr = new GetFileReq();
    gfr.recipient = shell;
    gfr.filename = DIRNAME + '/' + FILENAME;
    const rsp2 = await gw.request(gfr, 3000);
    expect(rsp2 instanceof GetFileRsp).toBeTruthy();
    expect(rsp2.contents).not.toBeUndefined();
    expect(rsp2.contents.length).toBe(TEST_STRING.length-4+NEW_STRING.length);
    expect(new TextDecoder('utf-8').decode(new Uint8Array(rsp2.contents))).toEqual(TEST_STRING.substring(0,10) + NEW_STRING);
  });

  it('should be able to append a file using PutFileReq', async function () {
    const pfr = new PutFileReq();
    pfr.recipient = shell;
    pfr.filename = DIRNAME + '/' + FILENAME;
    pfr.contents = Array.from((new TextEncoder('utf-8').encode(TEST_STRING + ' ' + TEST_STRING)));
    const rsp = await gw.request(pfr, 3000);
    expect(rsp).toBeTruthy();
    expect(rsp.perf).toEqual(Performative.AGREE);
    var gfr = new GetFileReq();
    gfr.recipient = shell;
    gfr.filename = DIRNAME + '/' + FILENAME;
    const rsp2 = await gw.request(gfr);
    expect(rsp2 instanceof GetFileRsp).toBeTruthy();
    expect(rsp2.contents).not.toBeUndefined();
    expect(new TextDecoder('utf-8').decode(new Uint8Array(rsp2.contents))).toEqual(TEST_STRING + ' ' + TEST_STRING);
  });

  it('should be able to save the file using PutFileReq when some content is removed', async function () {
    const pfr = new PutFileReq();
    pfr.recipient = shell;
    pfr.filename = DIRNAME + '/' + FILENAME;
    pfr.contents = Array.from((new TextEncoder('utf-8').encode(TEST_STRING.slice(-4))));
    const rsp = await gw.request(pfr, 3000);
    expect(rsp).toBeTruthy();
    expect(rsp.perf).toEqual(Performative.AGREE);
    var gfr = new GetFileReq();
    gfr.recipient = shell;
    gfr.filename = DIRNAME + '/' + FILENAME;
    const rsp2 = await gw.request(gfr);
    expect(rsp2 instanceof GetFileRsp).toBeTruthy();
    expect(rsp2.contents).not.toBeUndefined();
    expect(new TextDecoder('utf-8').decode(new Uint8Array(rsp2.contents))).toEqual(TEST_STRING.slice(-4));
  });

  it('should be able to append the file using PutFileReq using offset', async function () {
    const pfr = new PutFileReq();
    pfr.recipient = shell;
    pfr.filename = DIRNAME + '/' + FILENAME;
    pfr.offset = 10;
    pfr.contents = Array.from((new TextEncoder('utf-8').encode(TEST_STRING)));
    const rsp = await gw.request(pfr, 3000);
    expect(rsp).toBeTruthy();
    expect(rsp.perf).toEqual(Performative.AGREE);
    var gfr = new GetFileReq();
    gfr.recipient = shell;
    gfr.filename = DIRNAME + '/' + FILENAME;
    const rsp2 = await gw.request(gfr);
    expect(rsp2 instanceof GetFileRsp).toBeTruthy();
    expect(rsp2.contents).not.toBeUndefined();
    expect(new TextDecoder('utf-8').decode(new Uint8Array(rsp2.contents))).toEqual(TEST_STRING.substring(0,10)+TEST_STRING);
  });

  it('should be able to append the file using PutFileReq using offset less than 0', async function () {
    const pfr = new PutFileReq();
    pfr.recipient = shell;
    pfr.filename = DIRNAME + '/' + FILENAME;
    pfr.offset = -4;
    pfr.contents = Array.from((new TextEncoder('utf-8').encode(NEW_STRING)));
    const rsp = await gw.request(pfr, 3000);
    expect(rsp).toBeTruthy();
    expect(rsp.perf).toEqual(Performative.AGREE);
    var gfr = new GetFileReq();
    gfr.recipient = shell;
    gfr.filename = DIRNAME + '/' + FILENAME;
    const rsp2 = await gw.request(gfr);
    expect(rsp2 instanceof GetFileRsp).toBeTruthy();
    expect(rsp2.contents).not.toBeUndefined();
    expect(rsp2.contents.length).toBe(TEST_STRING.length-4+NEW_STRING.length);
    expect(new TextDecoder('utf-8').decode(new Uint8Array(rsp2.contents))).toEqual(TEST_STRING.substring(0,10) + NEW_STRING);
  });

  it('should be able to delete a file using DeleteFileReq', async function () {
    const dfr = new DeleteFileReq();
    dfr.recipient = shell;
    dfr.filename = DIRNAME + '/' + FILENAME;
    const rsp = await gw.request(dfr, 3000);
    expect(rsp).toBeTruthy();
    expect(rsp.perf).toEqual(Performative.AGREE);
    var gfr = new GetFileReq();
    gfr.recipient = shell;
    gfr.filename = DIRNAME + '/' + FILENAME;
    const rsp2 = await gw.request(gfr);
    expect(rsp2.perf).toEqual(Performative.FAILURE);
  });

  it('should fail to delete a file using DeleteFileReq if the file does not exist', async function () {
    const dfr = new DeleteFileReq();
    dfr.recipient = shell;
    dfr.filename = DIRNAME + '/' + FILENAME;
    const rsp = await gw.request(dfr, 3000);
    expect(rsp).toBeTruthy();
    expect(rsp.perf).toEqual(Performative.AGREE);
    const rsp2 = await gw.request(dfr, 3000);
    expect(rsp2).toBeTruthy();
    expect(rsp2.perf).toEqual(Performative.FAILURE);
  });

  it('should refuse a DeleteFileReq with no filename set', async function () {
    const dfr = new DeleteFileReq();
    dfr.recipient = shell;
    const rsp = await gw.request(dfr, 3000);
    expect(rsp).toBeTruthy();
    expect(rsp.perf).toEqual(Performative.REFUSE);
  });

  it('should be able to recursively delete a directory using DeleteFileReq', async function () {
    const dirPath = DIRNAME + '/fjage-test-delete-dir';

    let pfr = new PutFileReq();
    pfr.recipient = shell;
    pfr.filename = dirPath + '/';
    pfr.contents = [];
    let rsp = await gw.request(pfr, 3000);
    expect(rsp.perf).toEqual(Performative.AGREE);

    pfr = new PutFileReq();
    pfr.recipient = shell;
    pfr.filename = dirPath + '/nested.txt';
    pfr.contents = Array.from((new TextEncoder('utf-8').encode(TEST_STRING)));
    rsp = await gw.request(pfr, 3000);
    expect(rsp.perf).toEqual(Performative.AGREE);

    pfr = new PutFileReq();
    pfr.recipient = shell;
    pfr.filename = dirPath + '/nesteddir/';
    pfr.contents = [];
    rsp = await gw.request(pfr, 3000);
    expect(rsp.perf).toEqual(Performative.AGREE);

    const dfr = new DeleteFileReq();
    dfr.recipient = shell;
    dfr.filename = dirPath + '/';
    const rsp2 = await gw.request(dfr, 3000);
    expect(rsp2).toBeTruthy();
    expect(rsp2.perf).toEqual(Performative.AGREE);

    const gfr = new GetFileReq();
    gfr.recipient = shell;
    gfr.filename = dirPath;
    const rsp3 = await gw.request(gfr, 3000);
    expect(rsp3.perf).toEqual(Performative.FAILURE);
  });

  it('should fail to delete a file using DeleteFileReq when the filename has a trailing separator', async function () {
    const dfr = new DeleteFileReq();
    dfr.recipient = shell;
    dfr.filename = DIRNAME + '/' + FILENAME + '/';
    const rsp = await gw.request(dfr, 3000);
    expect(rsp).toBeTruthy();
    expect(rsp.perf).toEqual(Performative.FAILURE);
  });

  it('should fail to delete a directory using DeleteFileReq without a trailing separator', async function () {
    const dirPath = DIRNAME + '/fjage-test-delete-mismatch-dir';
    const pfr = new PutFileReq();
    pfr.recipient = shell;
    pfr.filename = dirPath + '/';
    pfr.contents = [];
    const rsp = await gw.request(pfr, 3000);
    expect(rsp.perf).toEqual(Performative.AGREE);

    const dfr = new DeleteFileReq();
    dfr.recipient = shell;
    dfr.filename = dirPath;
    const rsp2 = await gw.request(dfr, 3000);
    expect(rsp2).toBeTruthy();
    expect(rsp2.perf).toEqual(Performative.FAILURE);

    const cleanup = new DeleteFileReq();
    cleanup.recipient = shell;
    cleanup.filename = dirPath + '/';
    await gw.request(cleanup, 3000);
  });
});

async function sendTestStatus(status, trace, type) {
  var gw = new Gateway(gwOpts);
  await new Promise(resolve => gw.addConnListener(connected => {
    if (connected) resolve();
  }));
  let msg = new TestCompleteNtf();
  msg.recipient = gw.agent('test');
  msg.perf = Performative.INFORM;
  msg.status = status;
  msg.trace = trace;
  msg.type = type;
  gw.send(msg);
  gw.close();
}

var failedSpecs = [];
const autoReporter = {
  specDone: function (result) {
    result.status == 'failed' && failedSpecs.push(result);
  },

  jasmineDone: async function(result){
    let trace = `# ${failedSpecs.length} test(s) failed ${result.order && result.order.random ? '- with seed ' + result.order.seed : ''}\n`;
    failedSpecs.forEach(f =>{
      trace += `## ${f.fullName}\n`;
      f.failedExpectations.forEach(e => {
        trace += `### ${e.message}\n`;
        trace += e.stack;
        trace += '\n';
      });
    });
    if (isBrowser){
      const params = new URLSearchParams(window.location.search);
      if (params && params.get('refresh') == 'true' && result.overallStatus == 'passed') {
        setTimeout(() => window.location.reload(),3000);
        return;
      }
      if (params && params.get('send') == 'false') return;
    }
    // console.log("Jasmine Result : ", result);
    // let passed = result.overallStatus == 'passed' || result.overallStatus == 'incomplete';
    let passed = result.overallStatus == 'passed';
    await sendTestStatus(passed, trace, testType);
    await delay(500);
  }
};

jasmine.getEnv().addReporter(autoReporter);
