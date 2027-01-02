use crate::gateway::Inner;
use crate::message::{GenericMessage, Message};
use crate::{FjageError, FromValue, Parameters, Performative, Result, Timeout, Value};
use std::collections::BTreeMap;
use std::hash::{Hash, Hasher};
use std::sync::{Arc, Weak};

const PARAMETER_REQ: &str = "org.arl.fjage.param.ParameterReq";
const PARAMETER_RSP: &str = "org.arl.fjage.param.ParameterRsp";

/// The identity of an agent or a topic.
///
/// An agent ID obtained from a gateway can also send messages to the agent
/// and read or change its parameters.
#[derive(Clone)]
pub struct AgentID {
    name: String,
    topic: bool,
    owner: Weak<Inner>,
}

impl AgentID {
    pub fn new(name: &str) -> AgentID {
        AgentID {
            name: name.to_string(),
            topic: false,
            owner: Weak::new(),
        }
    }

    pub fn new_topic(name: &str) -> AgentID {
        AgentID {
            name: name.to_string(),
            topic: true,
            owner: Weak::new(),
        }
    }

    pub(crate) fn owned(name: &str, topic: bool, owner: &Arc<Inner>) -> AgentID {
        AgentID {
            name: name.to_string(),
            topic,
            owner: Arc::downgrade(owner),
        }
    }

    pub(crate) fn with_owner(mut self, owner: &Arc<Inner>) -> AgentID {
        self.owner = Arc::downgrade(owner);
        self
    }

    fn with_gateway_of(mut self, other: &AgentID) -> AgentID {
        self.owner = other.owner.clone();
        self
    }

    pub fn name(&self) -> &str {
        &self.name
    }

    pub fn is_topic(&self) -> bool {
        self.topic
    }

    pub(crate) fn to_json(&self) -> String {
        if self.topic {
            format!("#{}", self.name)
        } else {
            self.name.clone()
        }
    }

    pub(crate) fn from_json(text: &str) -> AgentID {
        match text.strip_prefix('#') {
            Some(name) => AgentID::new_topic(name),
            None => AgentID::new(text),
        }
    }

    /// The gateway that this agent ID is from, or `None` if it is not from one.
    fn gateway(&self) -> Result<Option<Arc<Inner>>> {
        if Weak::ptr_eq(&self.owner, &Weak::new()) {
            return Ok(None);
        }
        self.owner
            .upgrade()
            .map(Some)
            .ok_or(FjageError::GatewayClosed)
    }

    fn owning_gateway(&self) -> Result<Arc<Inner>> {
        self.gateway()?.ok_or_else(|| {
            FjageError::InvalidArgument(format!("agent ID {self} is not from a gateway"))
        })
    }

    /// Sends a message to this agent or topic. Returns false if the gateway
    /// is closed, or if this agent ID is not from a gateway.
    pub fn send(&self, msg: &impl Message) -> bool {
        let mut msg = msg.encode();
        msg.recipient = Some(self.clone());
        matches!(self.gateway(), Ok(Some(gw)) if gw.send_or_log(msg))
    }

    /// Sends a request to this agent and waits for the reply. Returns
    /// `Ok(None)` if no reply arrives in time.
    pub fn request<T: Message>(
        &self,
        msg: &impl Message,
        timeout: impl Into<Timeout>,
    ) -> Result<Option<T>> {
        let gateway = self.owning_gateway()?;
        let mut msg = msg.encode();
        msg.recipient = Some(self.clone());
        gateway.request(msg, timeout.into())
    }

    /// Reads a parameter of this agent. Ask for an `Option` if the parameter
    /// may have no value.
    pub fn get<T: FromValue>(&self, param: &str) -> Result<T> {
        self.get_indexed(param, -1)
    }

    /// Reads an indexed parameter of this agent, such as `agent[1].param`.
    pub fn get_indexed<T: FromValue>(&self, param: &str, index: i32) -> Result<T> {
        let value = self.parameter(param, index, None)?;
        T::from_value(&value)
            .ok_or_else(|| FjageError::Protocol(format!("parameter {param} is {value:?}")))
    }

    /// Reads all parameters of this agent, by the names the agent reports.
    pub fn get_all(&self) -> Result<Parameters> {
        self.get_all_indexed(-1)
    }

    /// Reads all indexed parameters of this agent at an index.
    pub fn get_all_indexed(&self, index: i32) -> Result<Parameters> {
        let mut req = GenericMessage::new(PARAMETER_REQ, Performative::Request);
        req.set("index", index);
        let rsp = self.parameter_rsp(req)?;
        Ok(reported(&rsp))
    }

    /// Changes a parameter of this agent, and returns the value the agent
    /// reports after the change.
    pub fn set(&self, param: &str, value: impl Into<Value>) -> Result<Value> {
        self.set_indexed(param, -1, value)
    }

    /// Changes an indexed parameter of this agent, such as `agent[1].param`.
    pub fn set_indexed(&self, param: &str, index: i32, value: impl Into<Value>) -> Result<Value> {
        self.parameter(param, index, Some(value.into()))
    }

    fn parameter(&self, param: &str, index: i32, value: Option<Value>) -> Result<Value> {
        let mut req = GenericMessage::new(PARAMETER_REQ, Performative::Request);
        req.set("index", index);
        req.set("param", param);
        if let Some(value) = value {
            if value == Value::Null {
                return Err(FjageError::InvalidArgument(format!(
                    "parameter {param} cannot be set to no value"
                )));
            }
            if matches!(value, Value::Float(f) if !f.is_finite()) {
                return Err(FjageError::InvalidArgument(format!(
                    "parameter {param} cannot be set to a number that is not finite"
                )));
            }
            req.set("value", value);
        }
        let rsp = self.parameter_rsp(req)?;
        parameter_value(&rsp, param)
            .ok_or_else(|| FjageError::ParameterUnavailable(format!("parameter {param} of {self}")))
    }

    fn parameter_rsp(&self, mut req: GenericMessage) -> Result<GenericMessage> {
        let gateway = self.owning_gateway()?;
        req.recipient = Some(self.clone());
        let rsp: GenericMessage = gateway
            .request(req, Timeout::Default)?
            .ok_or(FjageError::Timeout)?;
        if rsp.class_name() != PARAMETER_RSP {
            return Err(FjageError::Protocol(format!(
                "answer to a parameter request is a {}",
                rsp.class_name()
            )));
        }
        Ok(rsp)
    }
}

// An agent may report a parameter under its fully qualified name, such as
// `org.arl.fjage.test.Params.x` for `x`. A parameter with no value arrives
// with its name but without a value.
pub(crate) fn parameter_value(rsp: &GenericMessage, param: &str) -> Option<Value> {
    reported(rsp).get(param).cloned()
}

fn reported(rsp: &GenericMessage) -> Parameters {
    let mut all = match rsp.get("values") {
        Some(Value::Map(values)) => values.clone(),
        _ => BTreeMap::new(),
    };
    if let Some(Value::String(name)) = rsp.get("param") {
        all.insert(name.clone(), rsp.get("value").cloned().unwrap_or_default());
    }
    all.into()
}

impl PartialEq for AgentID {
    fn eq(&self, other: &AgentID) -> bool {
        self.name == other.name && self.topic == other.topic
    }
}

impl Eq for AgentID {}

impl Hash for AgentID {
    fn hash<H: Hasher>(&self, state: &mut H) {
        self.name.hash(state);
        self.topic.hash(state);
    }
}

impl std::fmt::Display for AgentID {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.to_json())
    }
}

impl std::fmt::Debug for AgentID {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "AgentID({self})")
    }
}

/// An agent ID held in a field of a message, tied to the gateway that the message came through.
#[doc(hidden)]
pub fn agent_in(msg: &GenericMessage, value: &Value) -> Option<AgentID> {
    let agent = AgentID::from_value(value)?;
    Some(match msg.sender.as_ref().or(msg.recipient.as_ref()) {
        Some(known) => agent.with_gateway_of(known),
        None => agent,
    })
}
