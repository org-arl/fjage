use crate::util::new_message_id;
use crate::{AgentID, FromValue, Value};
use serde_json::Value as Json;
use std::collections::{BTreeMap, HashMap};
use std::sync::RwLock;

/// The purpose of a message.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Performative {
    Request,
    Agree,
    Refuse,
    Failure,
    Inform,
    Confirm,
    Disconfirm,
    QueryIf,
    NotUnderstood,
    Cfp,
    Propose,
    Cancel,
}

impl Performative {
    const NAMES: [(Performative, &'static str); 12] = [
        (Performative::Request, "REQUEST"),
        (Performative::Agree, "AGREE"),
        (Performative::Refuse, "REFUSE"),
        (Performative::Failure, "FAILURE"),
        (Performative::Inform, "INFORM"),
        (Performative::Confirm, "CONFIRM"),
        (Performative::Disconfirm, "DISCONFIRM"),
        (Performative::QueryIf, "QUERY_IF"),
        (Performative::NotUnderstood, "NOT_UNDERSTOOD"),
        (Performative::Cfp, "CFP"),
        (Performative::Propose, "PROPOSE"),
        (Performative::Cancel, "CANCEL"),
    ];

    /// The name used in the JSON protocol, such as `QUERY_IF`.
    pub fn name(self) -> &'static str {
        Self::NAMES
            .iter()
            .find(|(p, _)| *p == self)
            .map(|(_, n)| *n)
            .unwrap()
    }

    pub fn from_name(name: &str) -> Option<Performative> {
        Self::NAMES
            .iter()
            .find(|(_, n)| *n == name)
            .map(|(p, _)| *p)
    }
}

impl std::fmt::Display for Performative {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(self.name())
    }
}

/// A message that can be sent and received through a gateway.
///
/// The `#[fjage::message]` attribute implements this for a struct.
pub trait Message: Sized {
    /// The fully qualified class name of this message.
    fn class_name(&self) -> &str;

    fn encode(&self) -> GenericMessage;

    /// Returns `None` if the message is not of this type or a child of it.
    fn decode(msg: &GenericMessage) -> Option<Self>;

    /// True if a message of the given class can be decoded as this type.
    fn accepts(class_name: &str) -> bool;

    #[doc(hidden)]
    fn register() {}
}

/// A message of any class, held as a class name and a set of named values.
#[derive(Clone, Debug, PartialEq)]
pub struct GenericMessage {
    pub message_id: String,
    pub perf: Option<Performative>,
    pub recipient: Option<AgentID>,
    pub sender: Option<AgentID>,
    pub in_reply_to: Option<String>,
    pub sent_at: Option<i64>,
    class_name: String,
    fields: BTreeMap<String, Value>,
}

pub(crate) const GENERIC_MESSAGE: &str = "org.arl.fjage.GenericMessage";

impl Default for GenericMessage {
    fn default() -> Self {
        GenericMessage::new(GENERIC_MESSAGE, Performative::Inform)
    }
}

impl GenericMessage {
    pub fn new(class_name: &str, perf: Performative) -> GenericMessage {
        GenericMessage {
            message_id: new_message_id(),
            perf: Some(perf),
            recipient: None,
            sender: None,
            in_reply_to: None,
            sent_at: None,
            class_name: class_name.to_string(),
            fields: BTreeMap::new(),
        }
    }

    /// Creates a reply to a message, addressed to its sender.
    pub fn reply_to(msg: &GenericMessage, class_name: &str, perf: Performative) -> GenericMessage {
        let mut reply = GenericMessage::new(class_name, perf);
        reply.recipient = msg.sender.clone();
        reply.in_reply_to = Some(msg.message_id.clone());
        reply
    }

    pub fn get(&self, field: &str) -> Option<&Value> {
        self.fields.get(field)
    }

    /// The value of a field as a Rust type, or `None` if the field is absent
    /// or of another type.
    pub fn get_as<T: FromValue>(&self, field: &str) -> Option<T> {
        self.fields
            .get(field)
            .and_then(|value| T::from_field(value, self))
    }

    pub fn set(&mut self, field: &str, value: impl Into<Value>) {
        self.fields.insert(field.to_string(), value.into());
    }

    pub fn remove(&mut self, field: &str) -> Option<Value> {
        self.fields.remove(field)
    }

    pub fn fields(&self) -> impl Iterator<Item = (&str, &Value)> {
        self.fields.iter().map(|(k, v)| (k.as_str(), v))
    }

    /// The same message as a typed message, or `None` if it is of another class.
    pub fn to<T: Message>(&self) -> Option<T> {
        T::decode(self)
    }

    pub(crate) fn from_json(message: Json) -> Option<GenericMessage> {
        let Json::Object(mut message) = message else {
            return None;
        };
        let Some(Json::String(class_name)) = message.remove("clazz") else {
            return None;
        };
        let Some(Json::Object(data)) = message.remove("data") else {
            return None;
        };
        let mut msg = GenericMessage {
            message_id: String::new(),
            perf: None,
            recipient: None,
            sender: None,
            in_reply_to: None,
            sent_at: None,
            class_name,
            fields: BTreeMap::new(),
        };
        for (key, json) in data {
            match (key.as_str(), json) {
                (_, Json::Null) => {}
                ("msgID", Json::String(s)) => msg.message_id = s,
                ("perf", Json::String(s)) => msg.perf = Performative::from_name(&s),
                ("recipient", Json::String(s)) => msg.recipient = Some(AgentID::from_json(&s)),
                ("sender", Json::String(s)) => msg.sender = Some(AgentID::from_json(&s)),
                ("inReplyTo", Json::String(s)) => msg.in_reply_to = Some(s),
                ("sentAt", Json::Number(n)) => msg.sent_at = n.as_i64(),
                (_, json) => {
                    msg.fields.insert(key, Value::from_json(json));
                }
            }
        }
        msg.join_complex_markers();
        Some(msg)
    }

    /// A complex array arrives as an array of real and imaginary parts in turn, with a second
    /// field that marks it. This makes the two into one value, and drops the mark of an array
    /// that is not complex.
    fn join_complex_markers(&mut self) {
        let marks: Vec<String> = self
            .fields
            .iter()
            .filter(|(key, value)| key.ends_with(COMPLEX_MARKER) && matches!(value, Value::Bool(_)))
            .map(|(key, _)| key.clone())
            .collect();
        for mark in marks {
            let name = &mark[..mark.len() - COMPLEX_MARKER.len()];
            let Some(parts) = self.fields.remove(name) else {
                continue;
            };
            if self.fields.get(&mark) != Some(&Value::Bool(true)) {
                self.fields.remove(&mark);
                self.fields.insert(name.to_string(), parts);
                continue;
            }
            match parts.into_complex() {
                Ok(complex) => {
                    self.fields.insert(name.to_string(), complex);
                    self.fields.remove(&mark);
                }
                Err(parts) => {
                    self.fields.insert(name.to_string(), parts);
                }
            }
        }
    }

    // The protocol requires `clazz` to come before `data`, so the text is put
    // together here and not left to the ordering of a JSON map.
    pub(crate) fn to_json_text(&self) -> String {
        let mut data = serde_json::Map::new();
        for (key, value) in &self.fields {
            if !value.is_absent() {
                data.insert(key.clone(), value.to_json());
            }
            if !value.is_complex() && value.holds_complex() {
                log::warn!(
                    "field {key} holds a complex array inside a map or list, which is sent as its real and imaginary parts in turn"
                );
            }
        }
        for (key, value) in &self.fields {
            if value.is_complex() {
                data.insert(format!("{key}{COMPLEX_MARKER}"), Json::Bool(true));
            }
        }
        data.insert("msgID".into(), Json::String(self.message_id.clone()));
        if let Some(perf) = self.perf {
            data.insert("perf".into(), Json::String(perf.name().into()));
        }
        if let Some(recipient) = &self.recipient {
            data.insert("recipient".into(), Json::String(recipient.to_json()));
        }
        if let Some(sender) = &self.sender {
            data.insert("sender".into(), Json::String(sender.to_json()));
        }
        if let Some(in_reply_to) = &self.in_reply_to {
            data.insert("inReplyTo".into(), Json::String(in_reply_to.clone()));
        }
        crate::value::with_bare_infinity(format!(
            r#"{{"clazz":{},"data":{}}}"#,
            Json::String(self.class_name.clone()),
            Json::Object(data)
        ))
    }
}

impl Message for GenericMessage {
    fn class_name(&self) -> &str {
        &self.class_name
    }

    fn encode(&self) -> GenericMessage {
        self.clone()
    }

    fn decode(msg: &GenericMessage) -> Option<Self> {
        Some(msg.clone())
    }

    fn accepts(_class_name: &str) -> bool {
        true
    }
}

const COMPLEX_MARKER: &str = "__isComplex";

static PARENTS: RwLock<Option<HashMap<&'static str, &'static str>>> = RwLock::new(None);

#[doc(hidden)]
/// What a typed message keeps of a message that arrived as a child of its
/// class: the child's class name and the fields the type does not declare.
#[doc(hidden)]
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Origin(Option<Box<GenericMessage>>);

impl Origin {
    pub fn of(msg: &GenericMessage, class_name: &str, declared: &[&str]) -> Origin {
        if msg.class_name == class_name {
            return Origin(None);
        }
        let mut kept = GenericMessage::new(&msg.class_name, Performative::Inform);
        kept.message_id.clear();
        kept.fields = msg
            .fields
            .iter()
            .filter(|(name, _)| !declared.contains(&name.as_str()))
            .map(|(name, value)| (name.clone(), value.clone()))
            .collect();
        Origin(Some(Box::new(kept)))
    }

    pub fn class_name<'a>(&'a self, declared: &'a str) -> &'a str {
        match &self.0 {
            Some(kept) => &kept.class_name,
            None => declared,
        }
    }

    pub fn message(&self, class_name: &str, perf: Performative) -> GenericMessage {
        match &self.0 {
            Some(kept) => (**kept).clone(),
            None => GenericMessage::new(class_name, perf),
        }
    }
}

pub fn register_class(class_name: &'static str, parent: Option<&'static str>) {
    if let Some(parent) = parent {
        PARENTS
            .write()
            .unwrap()
            .get_or_insert_with(HashMap::new)
            .insert(class_name, parent);
    }
}

#[doc(hidden)]
pub fn is_class_or_child(class_name: &str, wanted: &str) -> bool {
    if class_name == wanted {
        return true;
    }
    let parents = PARENTS.read().unwrap();
    let Some(parents) = parents.as_ref() else {
        return false;
    };
    let mut current = class_name;
    for _ in 0..parents.len() {
        match parents.get(current) {
            Some(&parent) if parent == wanted => return true,
            Some(&parent) => current = parent,
            None => return false,
        }
    }
    false
}

#[doc(hidden)]
pub fn field_mismatch(class_name: &str, field: &str) {
    log::warn!("field {field} of {class_name} has an unexpected value, which is ignored");
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::Complex;

    fn parse(text: &str) -> GenericMessage {
        GenericMessage::from_json(serde_json::from_str(text).unwrap()).unwrap()
    }

    #[test]
    fn reads_a_message_from_the_protocol_examples() {
        let msg = parse(
            r#"{"clazz": "org.arl.unet.phy.TxFrameNtf", "data": {"txTime": 3329986666, "type": 1,
            "msgID": "dc227a96", "perf": "INFORM", "recipient": "MyCustomInterface", "sender": "phy",
            "inReplyTo": "a2fbff38", "sentAt": 12, "extra": null}}"#,
        );
        assert_eq!(msg.class_name(), "org.arl.unet.phy.TxFrameNtf");
        assert_eq!(msg.message_id, "dc227a96");
        assert_eq!(msg.perf, Some(Performative::Inform));
        assert_eq!(msg.recipient, Some(AgentID::new("MyCustomInterface")));
        assert_eq!(msg.sender, Some(AgentID::new("phy")));
        assert_eq!(msg.in_reply_to.as_deref(), Some("a2fbff38"));
        assert_eq!(msg.sent_at, Some(12));
        assert_eq!(msg.get("txTime"), Some(&Value::Int(3329986666)));
        assert_eq!(msg.get("type"), Some(&Value::Int(1)));
        assert_eq!(msg.get("extra"), None);
    }

    #[test]
    fn finds_a_complex_array_inside_a_map() {
        let complex = Value::ComplexFloats(vec![Complex::new(1.0, 2.0)]);
        assert!(!complex.holds_complex());
        let map = Value::Map([("signal".to_string(), complex)].into());
        assert!(map.holds_complex());
        assert!(Value::List(vec![map]).holds_complex());
        assert!(!Value::List(vec![Value::Floats(vec![1.0])]).holds_complex());
    }

    #[test]
    fn a_field_made_complex_after_receipt_is_sent_as_complex() {
        let mut msg =
            parse(r#"{"clazz": "X", "data": {"signal": [1, 2], "signal__isComplex": false}}"#);
        msg.set("signal", vec![Complex::new(1.0f32, 2.0)]);
        msg.set("gain", f64::INFINITY);
        let text = msg.to_json_text();
        assert!(text.contains(r#""signal__isComplex":true"#));
        assert!(!text.contains("false"));
        assert!(text.contains(r#""gain":Infinity"#));
    }

    #[test]
    fn joins_a_complex_array_with_its_marker() {
        let msg = parse(
            r##"{"clazz": "X", "data": {"signal": {"clazz": "[F", "data": "AACAPwAAAEA="}, "signal__isComplex": true, "plain": [1, 2, 3, 4], "plain__isComplex": true, "real": [1, 2], "real__isComplex": false, "lone__isComplex": true}}"##,
        );
        assert_eq!(
            msg.get("signal"),
            Some(&Value::ComplexFloats(vec![Complex::new(1.0, 2.0)]))
        );
        assert_eq!(
            msg.get("plain"),
            Some(&Value::ComplexDoubles(vec![
                Complex::new(1.0, 2.0),
                Complex::new(3.0, 4.0)
            ]))
        );
        assert_eq!(msg.get("signal__isComplex"), None);
        assert_eq!(msg.get("plain__isComplex"), None);
        assert!(matches!(msg.get("real"), Some(Value::List(_))));
        assert_eq!(msg.get("real__isComplex"), None);
        assert_eq!(msg.get("lone__isComplex"), Some(&Value::Bool(true)));

        let text = msg.to_json_text();
        assert!(text.contains(r#""signal__isComplex":true"#));
        assert!(text.contains(r#""plain__isComplex":true"#));
        assert_eq!(parse(&text).get("signal"), msg.get("signal"));
    }

    #[test]
    fn reads_topics_and_packed_arrays() {
        let msg = parse(
            r##"{"clazz": "X", "data": {"recipient": "#news", "signal": {"clazz": "[F", "data": "AACAPwAAAEA="}}}"##,
        );
        assert_eq!(msg.recipient, Some(AgentID::new_topic("news")));
        assert_eq!(msg.get("signal"), Some(&Value::Floats(vec![1.0, 2.0])));
    }

    #[test]
    fn rejects_text_that_is_not_a_message() {
        for text in [
            "3",
            "{}",
            r#"{"clazz": "X"}"#,
            r#"{"clazz": 3, "data": {}}"#,
            r#"{"clazz": "X", "data": []}"#,
        ] {
            assert!(GenericMessage::from_json(serde_json::from_str(text).unwrap()).is_none());
        }
    }

    #[test]
    fn writes_clazz_first_and_leaves_out_sent_at_and_absent_fields() {
        let mut msg = GenericMessage::new("com.example.Ntf", Performative::Inform);
        msg.recipient = Some(AgentID::new_topic("news"));
        msg.sent_at = Some(99);
        msg.set("rssi", f64::NAN);
        msg.set("nothing", Value::Null);
        msg.set("count", 3);
        let text = msg.to_json_text();
        assert!(text.starts_with(r#"{"clazz":"com.example.Ntf","data":{"#));
        assert!(!text.contains("sentAt"));
        assert!(!text.contains("rssi"));
        assert!(!text.contains("nothing"));
        assert!(text.contains(r##""recipient":"#news""##));
        let back = parse(&text);
        assert_eq!(back.get("count"), Some(&Value::Int(3)));
        assert_eq!(back.message_id, msg.message_id);
    }

    #[test]
    fn unknown_class_round_trips_unchanged() {
        let text = r#"{"clazz":"com.example.Unknown","data":{"a":[1,"x",{"b":true}],"msgID":"m1","perf":"CFP"}}"#;
        assert_eq!(parse(text).to_json_text(), text);
    }

    #[test]
    fn performative_names() {
        assert_eq!(Performative::QueryIf.name(), "QUERY_IF");
        assert_eq!(
            Performative::from_name("NOT_UNDERSTOOD"),
            Some(Performative::NotUnderstood)
        );
        assert_eq!(Performative::from_name("nope"), None);
    }
}
