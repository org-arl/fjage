import { ParameterReq, ParameterRsp } from './message.js';
import { FjageTimeoutError, ParameterUnavailableError, ProtocolError } from './errors.js';

/** @typedef {import('./gateway.js').Gateway} Gateway */
/** @typedef {import('./message.js').Message} Message */

const DEFAULT_TIMEOUT = 1000; // Default timeout for non-owned AgentIDs


/**
* Finds the key for a parameter. Names match with or without their qualifier, but not with a different one.
*
* @private
* @param {Object.<string, *>} values - parameter values by name
* @param {string} name - parameter name
* @returns {string|undefined}
*/
function _findParam(values, name) {
  if (Object.hasOwn(values, name)) return name;
  const short = n => n.slice(n.lastIndexOf('.') + 1);
  return Object.keys(values).find(k => k.includes('.') != name.includes('.') && short(k) == short(name));
}

/**
* Checks parameter names before anything is sent.
*
* @private
* @param {string|string[]} params - parameter name(s)
*/
function _checkNames(params) {
  const names = Array.isArray(params) ? params : [params];
  if (!names.every(p => p && typeof p == 'string')) throw new TypeError('Parameter names must be non-empty strings');
}

/**
* An identifier for an agent or a topic. This can be to send, receive messages, and set or get parameters
* on an agent or topic on the fjåge master container.
*
* @class
* @param {string} name - name of the agent
* @param {boolean} [topic=false] - name of topic
* @param {Gateway} [owner] - Gateway owner for this AgentID
*/
export class AgentID {

  constructor(name, topic=false, owner) {
    this.name = name;
    this.topic = topic;
    this.owner = owner;
    this._timeout = owner ? owner._timeout : DEFAULT_TIMEOUT; // Default timeout if owner is not provided
  }

  /**
  * Gets the name of the agent or topic.
  *
  * @returns {string} - name of agent or topic
  */
  getName() {
    return this.name;
  }

  /**
  * Returns true if the agent id represents a topic.
  *
  * @returns {boolean} - true if the agent id represents a topic, false if it represents an agent
  */
  isTopic() {
    return this.topic;
  }

  /**
  * Sends a message to the agent represented by this id.
  *
  * @param {Message} msg - message to send
  * @returns {boolean} - true if the message was accepted for transmission, false if this AgentID has no owner
  */
  send(msg) {
    if (!this.owner) return false;
    msg.recipient = this;
    return this.owner.send(msg);
  }

  /**
  * Sends a request to the agent represented by this id and waits for a reponse.
  *
  * @param {Message} msg - request to send
  * @param {number} [timeout=owner.timeout] - timeout in milliseconds
  * @returns {Promise<Message|null>} - response, null on timeout. It rejects with TypeError if this AgentID has no owner
  */
  async request(msg, timeout=this._timeout) {
    if (!this.owner) throw new TypeError(`Request to ${this.name} not sent: AgentID has no owner`);
    msg.recipient = this;
    return this.owner.request(msg, timeout);
  }

  /**
  * Gets a string representation of the agent id.
  *
  * @returns {string} - string representation of the agent id
  */
  toString() {
    return this.toJSON() + ((this.owner && this.owner.connector) ? ` on ${this.owner.connector.url}` : '');
  }

  /**
  * Gets a JSON string representation of the agent id.
  *
  * @returns {string} - JSON string representation of the agent id
  */
  toJSON() {
    return (this.topic ? '#' : '') + this.name;
  }

  /**
   * Inflate the AgentID from a JSON string or object.
   *
   * @param {string} json - JSON string or object to be converted to an AgentID
   * @param {Gateway} [owner] - Gateway owner for this AgentID
   * @returns {AgentID} - AgentID created from the JSON string or object
   */
  static fromJSON(json, owner) {
    if (typeof json !== 'string') {
      throw new Error('Invalid JSON for AgentID');
    }
    json = json.trim();
    if (json.startsWith('#')) {
      return new AgentID(json.substring(1), true, owner);
    } else {
      return new AgentID(json, false, owner);
    }
  }

  /**
  * Sets parameter(s) on the Agent referred to by this AgentID.
  *
  * @param {(string|string[])} params - parameters name(s) to be set
  * @param {(Object|Object[])} values - parameters value(s) to be set
  * @param {number} [index=-1] - index of parameter(s) to be set
  * @param {number} [timeout=owner.timeout] - timeout for the response
  * @returns {Promise<(Object|Object[])>} - a promise which returns the new value(s) of the parameters, as reported
  * by the agent. It rejects with FjageTimeoutError if there is no response, ParameterUnavailableError if the response
  * does not contain the parameter, and ProtocolError if the response is not a ParameterRsp. It rejects with TypeError if a value is null
  * or this AgentID has no owner. For an array of parameters,
  * the ones that are not available are undefined, and the promise rejects only if none of them are available.
  * A timeout does not cancel the request, so the agent may still set the parameter later.
  */
  async set (params, values, index=-1, timeout=this._timeout) {
    _checkNames(params);
    let msg = new ParameterReq();
    if (Array.isArray(params)){
      if (params.length != values.length) throw new TypeError(`Parameters and values arrays must have the same length: ${params.length} != ${values.length}`);
      if (values.includes(null) || values.includes(undefined)) throw new TypeError('Parameter values must not be null');
      const clonedParams = params.slice(); // Clone the array to avoid side effects
      const clonedValues = values.slice(); // Clone the values array
      msg.param = clonedParams.shift();
      msg.value = clonedValues.shift();
      msg.requests = clonedParams.map((p, i) => {
        /** @type {ParameterReq.Entry} */
        const entry  = {
          'param': p,
          'value': clonedValues[i]
        };
        return entry;
      });
    } else {
      if (values == null) throw new TypeError(`Value of ${params} must not be null`);
      msg.param = params;
      msg.value = values;
    }
    return this._requestParams(msg, params, index, timeout, `Unable to set ${this.name}.${params}`);
  }

  /**
  * Gets parameter(s) on the Agent referred to by this AgentID.
  *
  * @param {(string|string[])} params - parameters name(s) to be get, null implies get value of all parameters on the Agent
  * @param {number} [index=-1] - index of parameter(s) to be get
  * @param {number} [timeout=owner.timeout] - timeout for the response
  * @returns {Promise<(Object|Object[])>} - a promise which returns the value(s) of the parameters. It rejects in the
  * same way as set().
  */
  async get(params, index=-1, timeout=this._timeout) {
    let msg = new ParameterReq();
    if (params != null){
      _checkNames(params);
      if (Array.isArray(params)) {
        const clonedParams = params.slice(); // Clone the array to avoid side effects
        msg.param = clonedParams.shift();
        msg.requests = clonedParams.map(p => {
          /** @type {ParameterReq.Entry} */
          const pEntry = {'param': p};
          return pEntry;
        });
      }
      else msg.param = params;
    }
    return this._requestParams(msg, params, index, timeout, `Unable to get ${this.name}.${params || 'parameters'}`);
  }

  /**
  * Sends a parameter request, and extracts the values of the parameters from the response.
  *
  * @private
  * @param {ParameterReq} msg - request to send
  * @param {string|string[]} params - parameter name(s) to extract, null for all
  * @param {number} index - index of the parameter(s)
  * @param {number} timeout - timeout for the response
  * @param {string} failure - description of the failure to use in errors
  * @returns {Promise<(Object|Object[])>}
  */
  async _requestParams(msg, params, index, timeout, failure) {
    msg.index = index ?? -1;
    if (!Number.isInteger(msg.index)) throw new TypeError(`Parameter index must be an integer, not ${index}`);
    const rsp = await this.request(msg, timeout);
    if (!rsp) throw new FjageTimeoutError(`${failure}: no response within ${timeout} ms`);
    if (!(rsp instanceof ParameterRsp)) throw new ProtocolError(`${failure}: response is ${rsp}, not a ParameterRsp`);
    const values = rsp.param ? {[rsp.param]: rsp.value, ...rsp.values} : {...rsp.values};
    if (!params) return values;
    const names = Array.isArray(params) ? params : [params];
    const keys = names.map(p => _findParam(values, p));
    if (names.length && keys.every(k => k === undefined)) throw new ParameterUnavailableError(`${failure}: not available`);
    const found = keys.map(k => k === undefined ? undefined : values[k]);
    return Array.isArray(params) ? found : found[0];
  }
}
