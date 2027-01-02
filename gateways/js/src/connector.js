const MAX_QUEUED_MESSAGES = 128;             // messages held while there is no connection
const MAX_QUEUED_SIZE = 16*1024*1024;        // data held while the master is connected but not reading
const POLL_INTERVAL = 10;                    // ms, WebSockets have no event for written data

/**
* Outgoing queue shared by the connectors. Messages are handed to the socket a few at a time, as those that it holds
* are lost with the connection, and those in the queue are not.
*
* @class
* @ignore
*/
class Connector {

  constructor() {
    /** @type {any} */
    this.sock = undefined;
    this._closed = false;
    this._connected = false;              // true from when the connection opens until it is lost
    this._holdWrites = false;             // true while the connection listeners are being called
    this._queue = [];                     // messages that the socket does not have yet
    this._queuedSize = 0;
    this._unwritten = [];                 // messages that the socket has, but may not have written yet
    this._handedOver = 0;                 // amount of data that the socket could not write right away
    this._lastSeq = 0;
    this._drains = new Set();             // pending drain() calls
    this._pollTimer = null;
  }

  /** @returns {boolean} - true if the connection is open */
  get open() { return false; }

  /** @returns {boolean} - true if the socket is closed, and will not write anything more */
  get ended() { return true; }

  /** @returns {number} - amount of data that the socket has not written yet. It does not go to 0 if the connection is lost */
  get buffered() { return 0; }

  /** @returns {boolean} - true if the socket should not be given more messages yet */
  get busy() { return false; }

  /** @returns {boolean} - true if no more messages can be queued */
  get full() {
    return this.open ? this._queuedSize + this.buffered >= MAX_QUEUED_SIZE : this._queue.length >= MAX_QUEUED_MESSAGES;
  }

  /**
  * Queue a string to be written to the master
  * @param {string} s - string to be written out of the connector to the master
  * @param {Object} [opts]
  * @param {boolean} [opts.keep=true] - keep the string if there is no connection, instead of dropping it
  * @param {boolean} [opts.first=false] - write the string before those already queued, even if the queue is full
  * @return {boolean} - true if the string was queued, false if it was dropped, the queue is full or the connector is closed
  */
  write(s, { keep=true, first=false } = {}) {
    if (this._closed || (this.full && !first) || (!keep && !this.open)) return false;
    const item = { s, keep, seq: first ? 0 : ++this._lastSeq };
    if (first) this._queue.unshift(item);
    else this._queue.push(item);
    this._queuedSize += s.length;
    this._flush();
    return true;
  }

  /**
  * Wait until everything that is queued now is written, and what is sent on connecting if there is no connection
  * @param {number} timeout - timeout in milliseconds, negative to wait forever
  * @returns {Promise<boolean>} - false on timeout, or if something was lost or discarded
  */
  async drain(timeout) {
    this._flush();
    const last = this._lastSeq;
    if (this._connected && this._isWritten(last)) return true;
    if (timeout == 0) return false;
    return new Promise(resolve => {
      let timer;
      const drain = { last, settle: written => {
        clearTimeout(timer);
        this._drains.delete(drain);
        resolve(written);
      }};
      this._drains.add(drain);
      if (timeout > 0) timer = setTimeout(() => {
        this._flush();
        drain.settle(false);
      }, timeout);
    });
  }

  /** @protected */
  _isWritten(seq) {
    const next = this._unwritten[0] || this._queue[0];
    return !next || next.seq > seq;
  }

  /** @protected */
  _sockSend(s) {
    const before = this.buffered;
    this.sock.send(s+'\n');
    this._handedOver += this.buffered - before;
  }

  /** @protected */
  _handOver() {
    const { s, seq } = this._queue.shift();
    this._queuedSize -= s.length;
    this._sockSend(s);
    this._unwritten.push({ seq, end: this._handedOver });
  }

  /**
  * Hand over as many messages as the socket can take, and check what it has written
  * @protected
  */
  _flush() {
    while (this._queue.length && this.open && !this._holdWrites && !this.busy) this._handOver();
    const written = this._handedOver - this.buffered;
    while (this._unwritten.length && this._unwritten[0].end <= written) this._unwritten.shift();
    this._drains.forEach(d => { if (this._connected && this._isWritten(d.last)) d.settle(true); });
    if (this._closed && this.ended) this._discard();
    const waiting = this._unwritten.length || (this._queue.length && this.open && !this._holdWrites);
    if (waiting && this._pollTimer === null) this._pollTimer = setTimeout(() => {
      this._pollTimer = null;
      this._flush();
    }, POLL_INTERVAL);
  }

  /**
  * Forget what the socket could not write
  * @protected
  */
  _dropUnwritten() {
    const lost = this._unwritten;
    this._unwritten = [];
    this._handedOver = 0;
    this._failDrains(lost);
  }

  /**
  * Fail the drain() calls that wait for any of these messages. Those written first are not counted, as they are sent
  * again on every connection.
  * @protected
  */
  _failDrains(lost) {
    const first = lost.find(m => m.seq);
    if (first) this._drains.forEach(d => { if (d.last >= first.seq) d.settle(false); });
  }

  /**
  * Clean up after the connection is lost. Messages that the socket did not have yet stay in the queue.
  * @protected
  */
  _onDisconnect() {
    this._flush();
    this._connected = false;
    this._dropUnwritten();
    this._failDrains(this._queue.filter(m => !m.keep));
    this._queue = this._queue.filter(m => m.keep);
    this._queuedSize = this._queue.reduce((size, m) => size + m.s.length, 0);
  }

  /**
  * Discard everything that is not written
  * @protected
  */
  _discard() {
    this._queue = [];
    this._queuedSize = 0;
    this._dropUnwritten();
    this._drains.forEach(d => d.settle(false));
  }

  /**
  * Hand over everything that is queued if the connection is open, or else discard it
  * @protected
  */
  _finish() {
    if (this.open) while (this._queue.length) this._handOver();
    else this._discard();
  }
}

export default Connector;
