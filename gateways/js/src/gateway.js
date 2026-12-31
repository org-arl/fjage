import { isBrowser, isNode, isJsDom, isWebWorker } from 'browser-or-node';
import { AgentID } from './agentid.js';
import { Message, registerMessageClass } from './message.js';
import { _guid, UUID7 } from './utils.js';

import TCPConnector from './tcpconnector.js';
import WSConnector from './wsconnector.js';
import { JSONMessage, Actions } from './jsonmessage.js';
import { FjageTimeoutError, GatewayClosedError, ConnectionFailedError, ConnectionLostError, ProtocolError, AuthFailureError } from './errors.js';

const MAX_DENIED = 256;                      // max number of ids of denied messages to remember
const DEFAULT_QUEUE_SIZE = 128;              // max number of old unreceived messages to store
const DEFAULT_REQUEST_TIMEOUT = 1000;        // default timeout for request() in milliseconds
const DEFAULT_DIRECTORY_TIMEOUT = 6000;      // default timeout for directory queries in milliseconds
const DEFAULT_DRAIN_TIMEOUT = 5000;          // default timeout for drain() in milliseconds
const DRAIN_POLL_INTERVAL = 10;              // WebSockets have no event for this, so check every few milliseconds

const GATEWAY_DEFAULTS = {
  'timeout': DEFAULT_REQUEST_TIMEOUT,
  'directoryTimeout': DEFAULT_DIRECTORY_TIMEOUT,
  'keepAlive' : true,
  'queueSize': DEFAULT_QUEUE_SIZE
};

let DEFAULT_URL;

/**
*
* @private
*
* Initializes the Gateway module. This function should be called before using the Gateway class.
* It sets up the default values for the Gateway based on the environment (browser, Node.js, etc.).
* @returns {void}
*/
export function init(){
  if (isBrowser || isWebWorker){
    Object.assign(GATEWAY_DEFAULTS, {
      'hostname': window.location.hostname,
      'port': window.location.port,
      'pathname' : '/ws/'
    });
    DEFAULT_URL = new URL('ws://localhost');
  } else if (isJsDom || isNode){
    Object.assign(GATEWAY_DEFAULTS, {
      'hostname': 'localhost',
      'port': '1100',
      'pathname': ''
    });
    DEFAULT_URL = new URL('tcp://localhost');
  }
}

/**
* A gateway for connecting to a fjage master container. This class provides methods to
* send and receive messages, subscribe to topics, and manage connections to the master container.
* It can be used to connect to a fjage master container over WebSockets or TCP.
*
* @example <caption>Connects to the localhost:1100</caption>
* const gw = new Gateway({ hostname: 'localhost', port: 1100 });
*
* @example <caption>Connects to the origin</caption>
* const gw = new Gateway();
*
* Every construction opens a new connection to the master container, even if one already
* exists to the same master. Applications that want a shared connection should construct
* one gateway and reuse it, rather than constructing a second one.
*
* The gateway makes a single attempt to connect to the master container, and closes if it fails.
* After the first connection, it reconnects whenever the connection is lost, unless `keepAlive` is false.
* Messages sent while there is no connection are queued. At most 128 can wait, and more are refused.
* When the gateway closes for any reason, all pending operations reject, except drain() which resolves to false.
*
* @class
* @property {AgentID} aid - agent id of the gateway
* @property {Promise<void>} ready - resolves once the first connection succeeds, rejects with ConnectionFailedError if it
* fails, or with GatewayClosedError if the gateway is closed before that
* @property {boolean} connected - true if the gateway is connected to the master container
* @property {boolean} debug - true if debug messages should be logged to the console
*
* Constructor arguments:
* @param {Object} opts
* @param {string} [opts.hostname="localhost"] - hostname/ip address of the master container to connect to
* @param {number} [opts.port=1100]          - port number of the master container to connect to
* @param {string} [opts.pathname=""]        - path of the master container to connect to (for WebSockets)
* @param {boolean} [opts.keepAlive=true]     - try to reconnect if the connection is lost
* @param {number} [opts.queueSize=128]      - size of the _queue of received messages that haven't been consumed yet
* @param {number} [opts.timeout=1000]        - default timeout for request() in ms
* @param {number} [opts.directoryTimeout=6000] - default timeout for directory queries in ms
* @param {boolean} [opts.cancelPendingOnDisconnect=false] - reject pending request(), parameter and directory
* operations with ConnectionLostError as soon as the connection is lost, instead of waiting for their timeout
*/
export class Gateway {

  /**
  * Registers a message class for JSON serialization and inflation. The registry is shared by
  * all gateways.
  *
  * @param {string} className - fully qualified message class name
  * @param {Function} messageClass - Message subclass to register
  * @returns {Function} registered message class
  */
  static registerMessage(className, messageClass) {
    return registerMessageClass(className, messageClass);
  }

  constructor(opts = {}) {
    // Similar to Object.assign but also overwrites `undefined` and empty strings with defaults
    for (var key in GATEWAY_DEFAULTS){
      if (opts[key] == undefined || opts[key] === '') opts[key] = GATEWAY_DEFAULTS[key];
    }
    var url = DEFAULT_URL;
    url.hostname = opts.hostname;
    url.port = opts.port;
    url.pathname = opts.pathname;
    this._timeout = opts.timeout;         // timeout for request() and receive()
    this._directoryTimeout = opts.directoryTimeout; // timeout for directory queries
    this._keepAlive = opts.keepAlive;     // reconnect if connection gets closed/errored
    this._queueSize = opts.queueSize;     // size of _queue
    this._cancelPendingOnDisconnect = opts.cancelPendingOnDisconnect; // cancel pending requests on disconnect
    this._pending_actions = {};            // msgid to pending response mapping for requests to the master
    this._subscriptions = {};              // map for all topics that are subscribed
    this._pending_receives = {};           // uuid to pending message mapping for receive() and request()
    this._pending_drains = {};             // uuid to pending drain() mapping
    this._eventListeners = {};             // external listeners wanting to listen internal events
    this._queue = [];                      // incoming message _queue
    this._denied = new Set();              // ids of messages denied by the master container
    this.connected = false;               // connection status
    this._everConnected = false;          // has the first connection succeeded?
    this._closed = false;                 // closed gateways cannot be used again
    this.ready = new Promise((resolve, reject) => {
      this._resolveReady = resolve;
      this._rejectReady = reject;
    });
    this.ready.catch(() => {});           // applications do not have to use `ready`
    this.debug = false;                   // debug info to be logged to console?
    this.aid = new AgentID('gateway-'+_guid(4));         // gateway agent name
    this.connector = this._createConnector(url);
  }

  /**
  * Sends an event to all registered listeners of the given type.
  * @private
  * @param {string} type - type of event
  * @param {Object|Message|string|boolean} val - value to be sent to the listeners
  */
  _sendEvent(type, val) {
    if (!Array.isArray(this._eventListeners[type])) return;
    this._eventListeners[type].forEach(l => {
      if (type === 'conn' && !!val !== this.connected) return;
      if (l && {}.toString.call(l) === '[object Function]'){
        try {
          l(val);
        } catch (error) {
          console.warn('Error in event listener : ' + error);
        }
      }
    });
  }

  /**
  * Adds a pending operation, which settles once with resolve(), reject() or on timeout.
  *
  * @private
  * @param {Object} pending - map to add the operation to
  * @param {string} id - key for the operation
  * @param {number} timeout - timeout in milliseconds, negative to wait forever
  * @param {function} onTimeout - called with the operation on timeout, must settle it
  * @param {Object} [props] - additional properties of the operation
  * @returns {Promise<any>}
  */
  _addPending(pending, id, timeout, onTimeout, props = {}) {
    return new Promise((resolve, reject) => {
      let timer;
      const settle = fn => value => {
        clearTimeout(timer);
        delete pending[id];
        fn(value);
      };
      const op = { ...props, resolve: settle(resolve), reject: settle(reject) };
      pending[id] = op;
      if (timeout >= 0) timer = setTimeout(() => onTimeout(op), timeout);
    });
  }

  /**
  * Gives a message to the first pending receiver that matches it. Pending request() calls come
  * first, so that a receive() with a broad filter does not take their responses.
  *
  * @private
  * @param {Message} msg
  * @returns {boolean} - true if the message was consumed by any receiver
  */
  _sendReceivers(msg) {
    const receivers = Object.values(this._pending_receives);
    const ordered = [...receivers.filter(r => r.isRequest), ...receivers.filter(r => !r.isRequest)];
    const receiver = ordered.find(r => {
      try {
        return this._matchMessage(r.filter, msg);
      } catch (error) {
        console.warn('Error in filter : ' + error);
        return false;
      }
    });
    if (receiver) receiver.resolve(msg);
    return !!receiver;
  }

  /**
  * Rejects the operations waiting for a response: request(), parameter and directory operations.
  * @private
  * @param {Error} error
  */
  _rejectRequests(error) {
    Object.values(this._pending_actions).forEach(op => op.reject(error));
    Object.values(this._pending_receives).filter(op => op.isRequest).forEach(op => op.reject(error));
  }

  /**
  * Closes the gateway for good.
  * @private
  * @param {Error} error - cause, with which all pending operations reject
  */
  _close(error) {
    if (this._closed) return;
    this._closed = true;
    this._queue.length = 0;
    this._rejectReady(error);
    this._rejectRequests(error);
    Object.values(this._pending_receives).forEach(op => op.reject(error));
    Object.values(this._pending_drains).forEach(op => op.resolve(false));
    this.connector.close();
  }

  /** @private */
  _checkOpen() {
    if (this._closed) throw new GatewayClosedError('Gateway is closed');
  }

  /**
  * @private
  * @param {string} data - stringfied JSON data received from the master container to be processed
  * @returns {void}
  */
  _onMsgRx(data) {
    if (this._closed) return;   // rest of the data that came with a shutdown
    try {
      this._processMsg(data);
    } catch (error) {
      console.warn('Failed to process message : ' + data, error);
    }
  }

  /**
  * @private
  * @param {string} data - stringfied JSON data received from the master container to be processed
  * @returns {void}
  */
  _processMsg(data) {
    if (this.debug) console.log('< '+data);
    this._sendEvent('rx', data);
    // handle alive messages from master container
    if (data.trim() == '{"alive": true}') {
      this.connector.write('{"alive": true}');
      return;
    }
    const jsonMsg = new JSONMessage(data, this);
    this._sendEvent('rxp', jsonMsg);
    if (jsonMsg.id && jsonMsg.id in this._pending_actions) {
      // response to a pending request to master
      this._pending_actions[jsonMsg.id].resolve(jsonMsg);
    } else if (jsonMsg.action == Actions.SEND) {
      // incoming message from master
      const msg = jsonMsg.message;
      if (!msg) return;
      if (!msg.recipient) throw new Error('Message has no recipient');
      this._sendEvent('rxmsg', msg);
      if ((msg.recipient.toJSON() == this.aid.toJSON())|| this._subscriptions[msg.recipient.toJSON()]) {
        // send to any "message" listeners
        this._sendEvent('message', msg);
        // send message to receivers, if not consumed, add to _queue
        if(!this._sendReceivers(msg)) {
          if (this._queue.length >= this._queueSize) this._queue.shift();
          this._queue.push(msg);
        }
      }
    } else if (!jsonMsg.action && jsonMsg.auth === false) {
      // master denied a message, which has the same id as the JSONMessage that carried it
      this._denied.add(jsonMsg.id);
      if (this._denied.size > MAX_DENIED) this._denied.delete(this._denied.values().next().value);
      Object.values(this._pending_receives).filter(op => this._isDenied(op.filter))
        .forEach(op => op.reject(new AuthFailureError('Master container denied the message')));
    } else if (jsonMsg.action == Actions.SHUTDOWN) {
      this._close(new ConnectionLostError('Master container asked the gateway to shut down'));
    } else {
      // respond to standard requests that every gateway must
      let rsp = new JSONMessage();
      rsp.id = jsonMsg.id;
      rsp.inResponseTo = jsonMsg.action;
      switch (jsonMsg.action) {
        case 'agents':
        rsp.agentIDs = [this.aid];
        rsp.agentTypes = ['Gateway'];
        break;
        case 'containsAgent':
        rsp.answer = !!jsonMsg.agentID && jsonMsg.agentID.toJSON() == this.aid.toJSON();
        break;
        case 'services':
        rsp.services = [];
        break;
        case 'agentForService':
        break;    // no agent
        case 'agentsForService':
        rsp.agentIDs = [];
        break;
        default:
        rsp = undefined;
      }
      if (rsp) this._msgTx(rsp);
    }
  }

  /**
  * Sends a message out to the master container. This method is used for sending
  * fjage level actions that do not require a response, such as alive, wantMessages, etc.
  * @private
  * @param {JSONMessage} msg - JSONMessage to be sent to the master container
  * @param {boolean} [queue=true] - queue the message if there is no connection, instead of dropping it
  * @returns {boolean} - true if the message was written or queued, false if the queue is full
  */
  _msgTx(msg, queue=true) {
    if (this.connector.full) return false;
    const s = msg.toJSON();
    if(this.debug) console.log('> '+s);
    this._sendEvent('tx', s);
    return this.connector.write(s, queue);
  }

  /**
  * Send a message to the master container and wait for a response. This method is used for sending
  * fjage level actions that require a response, such as agentForService, agents, etc.
  * @private
  * @param {JSONMessage} rq - JSONMessage to be sent to the master container
  * @param {number} [timeout=opts.timeout] - timeout in milliseconds for the response
  * @returns {Promise<JSONMessage>} - a promise which returns the response from the master container
  */
  async _msgTxRx(rq, timeout = this._timeout) {
    this._checkOpen();
    rq.id = UUID7.generate().toString();
    const pending = this._addPending(this._pending_actions, rq.id, timeout, op => {
      if (this.debug) console.log('Receive Timeout : ' + JSON.stringify(rq));
      op.reject(new FjageTimeoutError(`No response to ${rq.action} within ${timeout} ms`));
    });
    if (!this._msgTx(rq)) this._pending_actions[rq.id]?.reject(new FjageTimeoutError(`${rq.action} not sent: outgoing queue is full`));
    const rsp = await pending;
    if (rsp.auth === false) throw new AuthFailureError(`Master container denied the request for ${rq.action}`);
    return rsp;
  }

  /**
  * @private
  * @param {URL} url - URL object of the master container to connect to
  * @returns {TCPConnector|WSConnector} - connector object to connect to the master container
  */
  _createConnector(url){
    let conn;
    if (url.protocol.startsWith('ws')){
      conn =  new WSConnector({
        'hostname':url.hostname,
        'port':parseInt(url.port),
        'pathname':url.pathname,
        'keepAlive': this._keepAlive,
        'debug': this.debug
      });
    }else if (url.protocol.startsWith('tcp')){
      conn = new TCPConnector({
        'hostname':url.hostname,
        'port':parseInt(url.port),
        'keepAlive': this._keepAlive,
        'debug': this.debug
      });
    } else return null;
    conn.setReadCallback(this._onMsgRx.bind(this));
    conn.setConnectionCallback(state => {
      const wasConnected = this.connected;
      this.connected = !!state;
      if (state) {
        this._everConnected = true;
        this._update_watch();
        this._resolveReady();
      } else if (!this._everConnected) {
        this._close(new ConnectionFailedError(`Unable to connect to ${conn.url}`));
      } else if (!this._keepAlive) {
        this._close(new ConnectionLostError(`Connection to ${conn.url} was lost`));
      } else if (wasConnected && this._cancelPendingOnDisconnect) {
        this._rejectRequests(new ConnectionLostError(`Connection to ${conn.url} was lost`));
      }
    });
    conn.addConnectionListener(state => this._sendEvent('conn', state));
    return conn;
  }

  /**
  * Checks if the object is a constructor.
  *
  * @private
  * @param {Object} value - an object to be checked if it is a constructor
  * @returns {boolean} - if the object is a constructor
  */
  _isConstructor(value) {
    try {
      new new Proxy(value, {construct() { return {}; }});
      return true;
    } catch (err) {
      return false;
    }
  }

  /**
  * Matches a message with a filter.
  * @private
  * @param {string|Object|function} filter - filter to be matched, matches every message if empty
  * @param {Message} msg - message to be matched to the filter
  * @returns {boolean} - true if the message matches the filter
  */
  _matchMessage(filter, msg){
    if (!filter) return true;
    if (typeof filter == 'string' || filter instanceof String) {
      return 'inReplyTo' in msg && msg.inReplyTo == filter;
    } else if (Object.prototype.hasOwnProperty.call(filter, 'msgID')) {
      return 'inReplyTo' in msg && msg.inReplyTo == filter.msgID;
    } else if (typeof filter == 'function' && !this._isConstructor(filter)) {
      try {
        return filter(msg);
      }catch(e){
        console.warn('Error in filter : ' + e);
        return false;
      }
    } else {
      return msg instanceof filter;
    }
  }

  /**
  * Checks if a filter waits for the response to a message that the master container denied.
  * @private
  * @param {string|Object|function} filter
  * @returns {boolean}
  */
  _isDenied(filter) {
    return this._denied.has(filter instanceof Message ? filter.msgID : filter);
  }

  /**
  * Gets the next message from the _queue that matches the filter.
  * @private
  * @param {string|Object|function} filter - filter to be matched
  */
  _getMessageFromQueue(filter) {
    if (!this._queue.length) return;
    let matchedMsg = this._queue.find( msg => this._matchMessage(filter, msg));
    if (matchedMsg) this._queue.splice(this._queue.indexOf(matchedMsg), 1);
    return matchedMsg;
  }

  /** @private */
  _update_watch() {
    if (!this.connected) return;    // sent whenever a connection opens
    let watch = Object.keys(this._subscriptions);
    watch.push(this.aid.toJSON());
    const jsonMsg = JSONMessage.createWantsMessagesFor(watch.map(id => AgentID.fromJSON(id)));
    this._msgTx(jsonMsg, false);
  }

  /**
  * Add an event listener to listen to various events happening on this Gateway
  *
  * @param {string} type - type of event to be listened to
  * @param {function} listener - new callback/function to be called when the event happens
  * @returns {void}
  */
  addEventListener(type, listener) {
    if (!Array.isArray(this._eventListeners[type])){
      this._eventListeners[type] = [];
    }
    this._eventListeners[type].push(listener);
  }

  /**
  * Remove an event listener.
  *
  * @param {string} type - type of event the listener was for
  * @param {function} listener - callback/function which was to be called when the event happens
  * @returns {void}
  */
  removeEventListener(type, listener) {
    if (!this._eventListeners[type]) return;
    let ndx = this._eventListeners[type].indexOf(listener);
    if (ndx >= 0) this._eventListeners[type].splice(ndx, 1);
  }

  /**
  * Add a new listener to listen to all {Message}s sent to this Gateway
  *
  * @param {function} listener - new callback/function to be called when a {Message} is received
  * @returns {void}
  */
  addMessageListener(listener) {
    this.addEventListener('message',listener);
  }

  /**
  * Remove a message listener.
  *
  * @param {function} listener - removes a previously registered listener/callback
  * @returns {void}
  */
  removeMessageListener(listener) {
    this.removeEventListener('message', listener);
  }

  /**
  * Add a new listener to get notified when the connection to master is created and terminated.
  *
  * @param {function} listener - new callback/function to be called connection to master is created and terminated
  * @returns {void}
  */
  addConnListener(listener) {
    this.addEventListener('conn', listener);
  }

  /**
  * Remove a connection listener.
  *
  * @param {function} listener - removes a previously registered listener/callback
  * @returns {void}
  */
  removeConnListener(listener) {
    this.removeEventListener('conn', listener);
  }

  /**
  * Gets the agent ID associated with the gateway.
  *
  * @returns {AgentID} - agent ID
  */
  getAgentID() {
    return this.aid;
  }

  /**
  * Get an AgentID for a given agent name.
  *
  * @param {string} name - name of agent
  * @returns {AgentID} - AgentID for the given name
  */
  agent(name) {
    return new AgentID(name, false, this);
  }

  /**
  * Returns an object representing the named topic.
  *
  * @param {string|AgentID} topic - name of the topic or AgentID
  * @param {string} [topic2] - name of the topic if the topic param is an AgentID
  * @returns {AgentID} - object representing the topic
  */
  topic(topic, topic2) {
    if (typeof topic == 'string' || topic instanceof String) return new AgentID(topic, true, this);
    if (topic instanceof AgentID) {
      if (topic.isTopic()) return topic;
      return new AgentID(topic.getName()+(topic2 ? '__' + topic2 : '')+'__ntf', true, this);
    }
  }

  /**
  * Subscribes the gateway to receive all messages sent to the given topic.
  *
  * @param {AgentID} topic - the topic to subscribe to
  * @returns {boolean} - true if subscribed, false if the gateway is closed or the outgoing queue is full
  */
  subscribe(topic) {
    if (this._closed || this.connector.full) return false;
    if (!topic.isTopic()) topic = new AgentID(topic.getName() + '__ntf', true, this);
    this._subscriptions[topic.toJSON()] = true;
    this._update_watch();
    return true;
  }

  /**
  * Unsubscribes the gateway from a given topic.
  *
  * @param {AgentID} topic - the topic to unsubscribe
  * @returns {boolean} - true if unsubscribed, false if there was no subscription, the gateway is closed
  * or the outgoing queue is full
  */
  unsubscribe(topic) {
    if (this._closed || this.connector.full) return false;
    if (!topic.isTopic()) topic = new AgentID(topic.getName() + '__ntf', true, this);
    if (!this._subscriptions[topic.toJSON()]) return false;
    delete this._subscriptions[topic.toJSON()];
    this._update_watch();
    return true;
  }

  /**
  * Gets a list of all agents visible through the gateway. This and the other directory queries
  * reject with FjageTimeoutError if there is no response within the timeout, and with AuthFailureError if the
  * master container denies them.
  *
  * @param {number} [timeout=opts.directoryTimeout] - timeout in milliseconds
  * @returns {Promise<AgentID[]>} - a promise which returns an array of all agent ids when resolved
  */
  async agents(timeout=this._directoryTimeout) {
    let jsonMsg = JSONMessage.createAgents();
    let rsp = await this._msgTxRx(jsonMsg, timeout);
    if (!Array.isArray(rsp.agentIDs)) throw new ProtocolError('Response has no list of agents');
    return rsp.agentIDs;
  }

  /**
  * Gets a list of all services visible through the gateway.
  *
  * @param {number} [timeout=opts.directoryTimeout] - timeout in milliseconds
  * @returns {Promise<string[]>} - a promise which returns an array of all service names when resolved
  */
  async services(timeout=this._directoryTimeout) {
    let jsonMsg = JSONMessage.createServices();
    let rsp = await this._msgTxRx(jsonMsg, timeout);
    if (!Array.isArray(rsp.services)) throw new ProtocolError('Response has no list of services');
    return rsp.services;
  }

  /**
  * Checks if an agent is visible through the gateway: in the master container, or in any
  * container or gateway connected to it.
  *
  * @param {AgentID} agentID - the agent id to check
  * @param {number} [timeout=opts.directoryTimeout] - timeout in milliseconds
  * @returns {Promise<boolean>} - a promise which returns true if the agent is visible when resolved
  */
  async canLocateAgent(agentID, timeout=this._directoryTimeout) {
    if (!(agentID instanceof AgentID)) throw new TypeError('agentID must be an AgentID');
    const agents = await this.agents(timeout);
    return agents.some(aid => aid.toJSON() === agentID.toJSON());
  }

  /**
  * @deprecated since version 3.0.0. Use `canLocateAgent()` instead.
  *
  * @param {AgentID} agentID - the agent id to check
  * @param {number} [timeout=opts.directoryTimeout] - timeout in milliseconds
  * @returns {Promise<boolean>} - a promise which returns true if the agent is visible when resolved
  */
  async containsAgent(agentID, timeout=this._directoryTimeout) {
    return this.canLocateAgent(agentID, timeout);
  }

  /**
  * Finds an agent that provides a named service. If multiple agents are registered
  * to provide a given service, any of the agents' id may be returned.
  *
  * @param {string} service - the named service of interest
  * @param {number} [timeout=opts.directoryTimeout] - timeout in milliseconds
  * @returns {Promise<?AgentID>} - a promise which returns an agent id for an agent that provides the service when resolved, null if there is none
  */
  async agentForService(service, timeout=this._directoryTimeout) {
    let jsonMsg = JSONMessage.createAgentForService(service);
    let rsp = await this._msgTxRx(jsonMsg, timeout);
    return rsp.agentID;
  }

  /**
  * Finds all agents that provides a named service.
  *
  * @param {string} service - the named service of interest
  * @param {number} [timeout=opts.directoryTimeout] - timeout in milliseconds
  * @returns {Promise<AgentID[]>} - a promise which returns an array of all agent ids that provides the service when resolved
  */
  async agentsForService(service, timeout=this._directoryTimeout) {
    let jsonMsg = JSONMessage.createAgentsForService(service);
    let rsp = await this._msgTxRx(jsonMsg, timeout);
    const agentIDs = rsp.agentIDs ?? [];
    if (!Array.isArray(agentIDs)) throw new ProtocolError('Response has no list of agents');
    return agentIDs;
  }

  /**
  * Sends a message to the recipient indicated in the message. The recipient
  * may be an agent or a topic. The message is queued, and this method does not wait for it to be sent. Use drain() for that.
  *
  * @param {Message} msg - message to be sent
  * @returns {boolean} - true if the message was queued, false if the gateway is closed, the outgoing
  * queue is full or the message has no recipient
  */
  send(msg) {
    if (this._closed) return false;
    if (!(msg instanceof Message)) throw new TypeError('Only a Message can be sent');
    if (!msg.recipient || this.connector.full) return false;
    msg.sender = this.aid;
    this._denied.delete(msg.msgID);   // it may be allowed this time
    this._sendEvent('txmsg', msg);
    const jsonMsg = JSONMessage.createSend(msg, true);
    return !!this._msgTx(jsonMsg);
  }

  /**
  * Waits for the messages that are queued to be written to the transport. If there is no connection, this includes
  * waiting for it. Messages that are not written in time stay in the queue.
  *
  * @param {number} [timeout=5000] - timeout in milliseconds
  * @returns {Promise<boolean>} - a promise which resolves to true if all messages were written, and false on timeout,
  * if the gateway is closed, or if messages were lost with the connection
  */
  async drain(timeout=DEFAULT_DRAIN_TIMEOUT) {
    if (this._closed) return false;
    if (this.connector.drained) return true;
    if (timeout == 0) return false;
    const id = UUID7.generate().toString();
    const pending = this._addPending(this._pending_drains, id, timeout, op => op.resolve(false));
    let buffered = this.connector.buffered;
    const poll = setInterval(() => {
      const lost = buffered && !this.connector.open;
      buffered = this.connector.buffered;
      if (lost || this.connector.drained) this._pending_drains[id]?.resolve(!lost);
    }, DRAIN_POLL_INTERVAL);
    return pending.finally(() => clearInterval(poll));
  }

  /**
  * Discards all received messages that were not consumed yet.
  * @returns {void}
  *
  */
  flush() {
    this._queue.length = 0;
  }

  /**
  * Sends a request and waits for a response. This method returns a {Promise} which resolves when a response
  * is received or if no response is received after the timeout. It rejects if the gateway is closed, or closes
  * while waiting, and with AuthFailureError if the master container denies the request.
  *
  * @param {Message} msg - message to send
  * @param {number} [timeout=opts.timeout] - timeout in milliseconds
  * @returns {Promise<Message|null>} - a promise which resolves with the received response message, null on timeout
  * or if the outgoing queue is full
  */
  async request(msg, timeout=this._timeout) {
    this._checkOpen();
    if (!msg.recipient) throw new TypeError('Message has no recipient');
    if (!this.send(msg)) {
      this._checkOpen();    // a listener may have closed the gateway
      return null;
    }
    return this._receive(msg, timeout, true);
  }

  /**
  * Returns a response message received by the gateway. This method returns a {Promise} which resolves when
  * a response is received or if no response is received after the timeout. It rejects if the gateway is closed, or
  * closes while waiting, and with AuthFailureError if the master container denied the original message.
  *
  * @param {Function|Message|string} [filter] - original message to which a response is expected, or a message constructor for the type
  * of message to match, or a closure to use to match against the message. Matches any message if not specified
  * @param {number} [timeout=0] - timeout in milliseconds
  * @returns {Promise<Message|null>} - received response message, null on timeout
  */
  async receive(filter, timeout=0) {
    return this._receive(filter, timeout);
  }

  /**
  * @private
  * @param {Function|Message|string} filter
  * @param {number} timeout
  * @param {boolean} [isRequest=false] - is this waiting for the response to a request()?
  * @returns {Promise<Message|null>}
  */
  async _receive(filter, timeout, isRequest=false) {
    this._checkOpen();
    const msg = this._getMessageFromQueue(filter);
    if (msg) return msg;
    if (this._isDenied(filter)) throw new AuthFailureError('Master container denied the message');
    if (timeout == 0) return null;
    this._checkOpen();    // the filter may have closed the gateway
    return this._addPending(this._pending_receives, UUID7.generate().toString(), timeout, op => {
      if (this.debug) console.log('Receive Timeout : ' + filter);
      op.resolve(null);
    }, { filter, isRequest });
  }

  /**
  * Closes the gateway and stops reconnection. If the gateway is connected, messages that are queued are sent first, as
  * far as possible. Otherwise they are discarded. Use drain() before this to make sure that they are sent. Pending
  * operations reject with GatewayClosedError, except drain() which resolves to false. The gateway may no longer be used after this call.
  * @returns {void}
  */
  close() {
    this._close(new GatewayClosedError('Gateway was closed'));
  }

}
