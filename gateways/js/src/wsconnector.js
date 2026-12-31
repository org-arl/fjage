import { MAX_QUEUED_WRITES, MAX_BUFFERED } from './utils.js';

const DEFAULT_RECONNECT_TIME = 1000;       // ms, delay between retries to connect to the server.

/**
* @class
* @ignore
*/
class WSConnector {

  /**
  * Create an WSConnector to connect to a fjage master over WebSockets
  * @param {Object} opts
  * @param {string} [opts.hostname='localhost'] - hostname/ip address of the master container to connect to
  * @param {number} [opts.port=80] - port number of the master container to connect to
  * @param {string} [opts.pathname="/"] - path of the master container to connect to
  * @param {boolean} [opts.keepAlive=true] - try to reconnect if the connection is lost
  * @param {boolean} [opts.debug=false] - debug info to be logged to console?
  * @param {number} [opts.reconnectTime=1000] - time before reconnection is attempted after an error
  */
  constructor(opts = {}) {
    let host = opts.hostname || 'localhost';
    let port = opts.port || 80;
    this.url = new URL('ws://localhost');
    this.url.hostname = host;
    this.url.port = port.toString();
    this.url.pathname = opts.pathname || '/';
    this._keepAlive = opts.keepAlive;
    this._reconnectTime = opts.reconnectTime || DEFAULT_RECONNECT_TIME;
    this.debug = opts.debug || false;      // debug info to be logged to console?
    this._firstConn = true;               // if the Gateway has managed to connect to a server before
    this._connectionState = undefined;    // last reported connection state
    this._closed = false;
    this._holdWrites = false;
    this._reconnectTimer = null;
    this.pendingOnOpen = [];              // messages to send as soon as the connection opens
    this.connListeners = [];              // external listeners wanting to listen connection events
    this._websockSetup(this.url);
  }

  _sendConnEvent(val) {
    if (val && this._closed) return;
    const changed = this._connectionState !== val;
    this._connectionState = val;
    // Internal cleanup also runs when the public state has not changed.
    if (this._onConnection) this._onConnection(val);
    this._holdWrites = val;   // messages from listeners go after those already queued
    if (!changed) return;
    this.connListeners.forEach(l => {
      if (this._connectionState !== val) return;
      if (l && {}.toString.call(l) === '[object Function]') {
        try {
          l(val);
        } catch (error) {
          console.warn('Error in connection listener : ' + error);
        }
      }
    });
  }

  _websockSetup(url){
    if (this._closed) return;
    try {
      this.sock = new WebSocket(url);
      this.sock.onerror = error => { if (this.debug) console.log('Connection failed:', error); };
      this.sock.onopen = this._onWebsockOpen.bind(this);
      this.sock.onclose = this._onWebsockClose.bind(this);
    } catch (error) {
      if(this.debug) console.log('Connection failed to ', url);
      queueMicrotask(() => this._onWebsockClose());
    }
  }

  _websockReconnect(){
    if (this._closed || this._reconnectTimer !== null || this._firstConn || !this._keepAlive || this.sock.readyState == this.sock.CONNECTING || this.sock.readyState == this.sock.OPEN) return;
    if(this.debug) console.log('Reconnecting to ', this.sock.url);
    this._reconnectTimer = setTimeout(() => {
      this._reconnectTimer = null;
      this._websockSetup(this.sock.url);
    }, this._reconnectTime);
  }

  _onWebsockClose() {
    if (this._closed) return;
    this._sendConnEvent(false);
    this._websockReconnect();
  }

  _onWebsockOpen() {
    if (this._closed) return;
    if(this.debug) console.log('Connected to ', this.sock.url);
    this.sock.onmessage = event => { if (this._onWebsockRx) this._onWebsockRx.call(this,event.data); };
    this._firstConn = false;
    this._sendConnEvent(true);
    this._holdWrites = false;
    this.pendingOnOpen.splice(0).forEach(s => this.sock.send(s+'\n'));
  }

  toString(){
    let s = '';
    s += 'WSConnector [' + this.sock ? this.sock.url.toString() : '' + ']';
    return s;
  }

  /**
  * Write a string to the connector, or queue it until the connection opens
  * @param {string} s - string to be written out of the connector to the master
  * @param {boolean} [queue=true] - queue the string if there is no connection, instead of dropping it
  * @return {boolean} - true if the string was written or queued, false if the queue is full
  */
  write(s, queue=true){
    if (this._closed || this.full) return false;
    if (this.open && !this._holdWrites) this.sock.send(s+'\n');
    else if (this.open || queue) this.pendingOnOpen.push(s);
    else return false;
    return true;
  }

  /** @returns {boolean} - true if the connection is open */
  get open() {
    return !!this.sock && this.sock.readyState == this.sock.OPEN;
  }

  /** @returns {number} - amount of data that the open connection has not sent yet */
  get buffered() {
    return this.open && this.sock.bufferedAmount || 0;
  }

  /** @returns {boolean} - true if no more messages can be written or queued */
  get full() {
    return this.open && !this._holdWrites ? this.buffered >= MAX_BUFFERED : this.pendingOnOpen.length >= MAX_QUEUED_WRITES;
  }

  /** @returns {boolean} - true if there is nothing left to send */
  get drained() {
    return !this.pendingOnOpen.length && !this.buffered;
  }

  /**
  * @callback WSConnectorReadCallback
  * @ignore
  * @param {string} s - incoming message string
  */

  /**
  * Set a callback for receiving incoming strings from the connector
  * @param {WSConnectorReadCallback} cb - callback that is called when the connector gets a string
  * @ignore
  */
  setReadCallback(cb){
    if (cb && {}.toString.call(cb) === '[object Function]') this._onWebsockRx = cb;
  }

  /**
  * Set the internal callback for connection state and disconnect cleanup.
  * @param {function} cb - callback invoked before public connection listeners
  * @ignore
  */
  setConnectionCallback(cb){
    this._onConnection = cb;
  }

  /**
  * Add listener for connection events
  * @param {function} listener - a listener callback that is called when the connection is opened/closed
  */
  addConnectionListener(listener){
    this.connListeners.push(listener);
  }

  /**
  * Remove listener for connection events
  * @param {function} listener - remove the listener for connection
  * @return {boolean} - true if the listner was removed successfully
  */
  removeConnectionListener(listener) {
    let ndx = this.connListeners.indexOf(listener);
    if (ndx >= 0) {
      this.connListeners.splice(ndx, 1);
      return true;
    }
    return false;
  }

  /**
  * Close the connector, after sending what is queued if the connection is open
  */
  close(){
    if (this._closed) return;
    this._closed = true;
    clearTimeout(this._reconnectTimer);
    this._reconnectTimer = null;
    const queued = this.pendingOnOpen.splice(0);
    if (this.open) queued.forEach(s => this.sock.send(s+'\n'));
    if (this.sock) {
      this.sock.onopen = null;
      this.sock.onerror = null;
      this.sock.onclose = null;
      this.sock.onmessage = null;
      if (this.open) this.sock.send('{"alive": false}\n');
      this.sock.close();
    }
    this._sendConnEvent(false);
  }
}

export default WSConnector;
