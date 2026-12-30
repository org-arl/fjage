import { _queueWrite } from './utils.js';

const SOCKET_OPEN = 'open';
const SOCKET_OPENING = 'opening';
const DEFAULT_RECONNECT_TIME = 1000;       // ms, delay between retries to connect to the server.
const CLOSE_TIMEOUT = 500;                 // ms, time for the server to close its side after we sign off.

var createConnection;

/**
* @class
* @ignore
*/
class TCPConnector {

  /**
  * Create an TCPConnector to connect to a fjage master over TCP
  * @param {Object} opts
  * @param {string} [opts.hostname='localhost'] - hostname/ip address of the master container to connect to
  * @param {number} [opts.port=1100] - port number of the master container to connect to
  * @param {boolean} [opts.keepAlive=true] - try to reconnect if the connection is lost
  * @param {boolean} [opts.debug=false] - debug info to be logged to console?
  * @param {number} [opts.reconnectTime=1000] - time before reconnection is attempted after an error
  */
  constructor(opts = {}) {
    let host = opts.hostname || 'localhost';
    let port = opts.port || 1100;
    this._keepAlive = opts.keepAlive;
    this._reconnectTime = opts.reconnectTime || DEFAULT_RECONNECT_TIME;
    this.url = new URL('tcp://localhost');
    this.url.hostname = host;
    this.url.port = port.toString();
    this._buf = '';
    this._firstConn = true;               // if the Gateway has managed to connect to a server before
    this._connectionState = undefined;    // last reported connection state
    this._closed = false;
    this._holdWrites = false;
    this._reconnectTimer = null;
    this.pendingOnOpen = [];              // messages to send as soon as the connection opens
    this.connListeners = [];              // external listeners wanting to listen connection events
    this.debug = false;
    this._sockInit(host, port);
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

  _sockInit(host, port){
    if (!createConnection){
      // @ts-ignore
      import('net').then(module => {
        createConnection = module.createConnection;
        this._sockSetup(host, port);
      }, error => {
        if(this.debug) console.log('Unable to import net module', error);
        this._onSockClose();
      });
    }else{
      this._sockSetup(host, port);
    }
  }

  _sockSetup(host, port){
    if(this._closed || !createConnection) return;
    try{
      this.sock = createConnection({ 'host': host, 'port': port });
      this.sock.setEncoding('utf8');
      this.sock.on('connect', this._onSockOpen.bind(this));
      this.sock.on('error', error => { if (this.debug) console.log('Connection failed:', error); });
      this.sock.on('close', this._onSockClose.bind(this));
      this.sock.send = data => {this.sock.write(data);};
    } catch (error) {
      if(this.debug) console.log('Connection failed to ', host + ':' + port);
      queueMicrotask(() => this._onSockClose());
    }
  }

  _sockReconnect(){
    if (this._closed || this._reconnectTimer !== null || this._firstConn || !this._keepAlive || this.sock.readyState == SOCKET_OPENING || this.sock.readyState == SOCKET_OPEN) return;
    this._reconnectTimer = setTimeout(() => {
      this._reconnectTimer = null;
      this._sockSetup(this.url.hostname, this.url.port);
    }, this._reconnectTime);
  }

  _onSockClose() {
    if (this._closed) return;
    this._sendConnEvent(false);
    this._sockReconnect();
  }

  _onSockOpen() {
    if (this._closed) return;
    this._firstConn = false;
    this.sock.on('data', this._processSockData.bind(this));
    this._buf = '';
    this._sendConnEvent(true);
    this._holdWrites = false;
    this.pendingOnOpen.splice(0).forEach(s => this.sock.send(s+'\n'));
  }

  _processSockData(s){
    this._buf += s;
    const lines = this._buf.split('\n');
    this._buf = lines.pop();    // incomplete line
    for (const l of lines) {
      if (l && this._onSockRx) this._onSockRx.call(this,l);
    }
  }

  toString(){
    let s = '';
    s += 'TCPConnector [' + this.sock ? this.sock.remoteAddress.toString() + ':' + this.sock.remotePort.toString() : '' + ']';
    return s;
  }

  /**
  * Write a string to the connector, or queue it until the connection opens
  * @param {string} s - string to be written out of the connector to the master
  * @param {boolean} [queue=true] - queue the string if there is no connection, instead of dropping it
  * @return {boolean} - true if the string was written or queued
  */
  write(s, queue=true){
    if (this._closed) return false;
    const open = this.sock && this.sock.readyState == SOCKET_OPEN;
    if (open && !this._holdWrites) this.sock.send(s+'\n');
    else if (open || queue) _queueWrite(this.pendingOnOpen, s);
    else return false;
    return true;
  }

  /**
  * @callback TCPConnectorReadCallback
  * @ignore
  * @param {string} s - incoming message string
  */

  /**
  * Set a callback for receiving incoming strings from the connector
  * @param {TCPConnectorReadCallback} cb - callback that is called when the connector gets a string
  */
  setReadCallback(cb){
    if (cb && {}.toString.call(cb) === '[object Function]') this._onSockRx = cb;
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
  * Close the connector
  */
  close(){
    if (this._closed) return;
    this._closed = true;
    clearTimeout(this._reconnectTimer);
    this._reconnectTimer = null;
    this.pendingOnOpen.length = 0;
    if (this.sock) {
      this.sock.removeAllListeners('connect');
      this.sock.removeAllListeners('close');
      this.sock.removeAllListeners('data');
      // Keep the error listener to handle errors from an aborted connection.
      if (this.sock.readyState == SOCKET_OPEN) {
        const sock = this.sock;
        // Drain incoming data so the socket sees the server's FIN and closes gracefully.
        // Destroying it with unread data sends an RST, and on Windows the server then
        // drops any of our data it has not read yet.
        sock.resume();
        sock.end('{"alive": false}\n');
        // Force the close if the server keeps its side open.
        const timer = setTimeout(() => sock.destroy(), CLOSE_TIMEOUT);
        if (timer.unref) timer.unref();
        sock.once('close', () => clearTimeout(timer));
      } else this.sock.destroy();
    }
    this._sendConnEvent(false);
  }
}

export default TCPConnector;
