use crate::message::{GenericMessage, Message};
use crate::util::{new_message_id, random_hex};
use crate::{AgentID, FjageError, Result};
use serde_json::{Value as Json, json};
use std::collections::{BTreeSet, HashMap, VecDeque};
use std::io::{BufRead, BufReader, Write};
use std::net::{Shutdown, TcpStream, ToSocketAddrs};
use std::sync::atomic::{AtomicU8, AtomicU64, Ordering};
use std::sync::{Arc, Condvar, Mutex, MutexGuard};
use std::time::{Duration, Instant};

const ALIVE: &str = r#"{"alive": true}"#;
const SIGN_OFF: &str = r#"{"alive": false}"#;
const AGENT_TYPE: &str = "org.arl.fjage.remote.Gateway";

/// Settings for a gateway. Each has a default, so only the ones that differ
/// need to be given:
///
/// ```
/// let options = fjage::Options { reconnect: false, ..Default::default() };
/// ```
#[derive(Clone, Debug)]
pub struct Options {
    /// The number of received messages kept for callers. When full, the oldest is dropped.
    pub queue_size: usize,
    /// The number of messages kept for sending while reconnecting. When full, the oldest is dropped.
    pub send_queue_size: usize,
    /// Whether to connect again when the connection is lost. If not, a lost connection closes the gateway.
    pub reconnect: bool,
    /// The wait between attempts to connect again.
    pub reconnect_delay: Duration,
    /// The longest wait for a connection attempt, and for a write to the connection.
    pub connect_timeout: Duration,
    /// The wait for a reply to a request when the caller asks for the default, and for parameter access.
    pub timeout: Duration,
    /// The wait for the answer to a directory query, such as `agent_for_service()`.
    pub directory_timeout: Duration,
    /// Credentials to present to the master container, if it asks for them.
    pub credentials: Option<String>,
    /// Whether a lost connection at once fails the requests, parameter calls and
    /// directory calls that are waiting. If not, they wait out their timeout,
    /// in case the connection comes back.
    pub fail_fast: bool,
}

impl Default for Options {
    fn default() -> Self {
        Options {
            queue_size: 256,
            send_queue_size: 256,
            reconnect: true,
            reconnect_delay: Duration::from_secs(1),
            connect_timeout: Duration::from_secs(10),
            timeout: Duration::from_secs(1),
            directory_timeout: Duration::from_secs(6),
            credentials: None,
            fail_fast: false,
        }
    }
}

/// How long a call waits for a message.
///
/// A number is taken as milliseconds, so `gw.receive(1000)` waits one second.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Timeout {
    /// Return at once if no message is waiting.
    NonBlocking,
    /// Wait until a message arrives or the gateway is closed.
    Blocking,
    /// Wait for the gateway's request timeout.
    Default,
    Millis(u64),
}

impl From<u64> for Timeout {
    fn from(millis: u64) -> Timeout {
        if millis == 0 {
            Timeout::NonBlocking
        } else {
            Timeout::Millis(millis)
        }
    }
}

impl From<Duration> for Timeout {
    fn from(duration: Duration) -> Timeout {
        Timeout::from(u64::try_from(duration.as_millis()).unwrap_or(u64::MAX))
    }
}

const OPEN: u8 = 0;
const CLOSED: u8 = 1;
const CLOSED_BY_LOSS: u8 = 2;

enum Deadline {
    Now,
    Never,
    At(Instant),
}

struct Writer {
    stream: Option<TcpStream>,
    outgoing: VecDeque<String>,
    // topics in their JSON form
    subscriptions: BTreeSet<String>,
}

struct State {
    queue: VecDeque<GenericMessage>,
    answers: HashMap<String, Option<serde_json::Map<String, Json>>>,
    timeout: Duration,
    directory_timeout: Duration,
}

pub(crate) struct Inner {
    name: String,
    hostname: String,
    port: u16,
    options: Options,
    closed: AtomicU8,
    losses: AtomicU64,
    writer: Mutex<Writer>,
    state: Mutex<State>,
    changed: Condvar,
}

/// A connection to a fjåge master container.
///
/// A gateway may be used from several threads through a shared reference. It
/// closes when [`Gateway::close`] is called or when it goes out of scope.
pub struct Gateway {
    inner: Arc<Inner>,
    agent_id: AgentID,
}

fn connect(hostname: &str, port: u16, timeout: Duration) -> std::io::Result<TcpStream> {
    let mut last = std::io::Error::new(
        std::io::ErrorKind::NotFound,
        format!("no address for {hostname}"),
    );
    for address in (hostname, port).to_socket_addrs()? {
        match TcpStream::connect_timeout(&address, timeout) {
            Ok(stream) => {
                stream.set_nodelay(true)?;
                stream.set_write_timeout(Some(timeout))?;
                return Ok(stream);
            }
            Err(e) => last = e,
        }
    }
    Err(last)
}

impl Gateway {
    /// Connects to a master container over TCP, with the default settings.
    pub fn new(hostname: &str, port: u16) -> Result<Gateway> {
        Gateway::with_options(hostname, port, Options::default())
    }

    /// Connects to a master container over TCP.
    pub fn with_options(hostname: &str, port: u16, options: Options) -> Result<Gateway> {
        let stream = connect(hostname, port, options.connect_timeout)
            .map_err(FjageError::ConnectionFailed)?;
        let reader = stream.try_clone().map_err(FjageError::ConnectionFailed)?;
        let inner = Arc::new(Inner {
            name: format!("gateway-{}", random_hex()),
            hostname: hostname.to_string(),
            port,
            closed: AtomicU8::new(OPEN),
            losses: AtomicU64::new(0),
            writer: Mutex::new(Writer {
                stream: None,
                outgoing: VecDeque::new(),
                subscriptions: BTreeSet::new(),
            }),
            state: Mutex::new(State {
                queue: VecDeque::new(),
                answers: HashMap::new(),
                timeout: options.timeout,
                directory_timeout: options.directory_timeout,
            }),
            changed: Condvar::new(),
            options,
        });
        inner.connected(stream);
        let thread_inner = inner.clone();
        std::thread::Builder::new()
            .name("fjage-gateway".into())
            .spawn(move || thread_inner.run(reader))
            .map_err(FjageError::ConnectionFailed)?;
        let agent_id = AgentID::owned(&inner.name, false, &inner);
        Ok(Gateway { inner, agent_id })
    }

    /// Makes a message class known as a child of its parent class, so that a
    /// filter by the parent class also matches it. A message with no parent
    /// class does not need to be registered.
    pub fn register_message<T: Message>() {
        T::register();
    }

    /// Closes the gateway. Calls that are waiting on it fail with [`FjageError::GatewayClosed`].
    pub fn close(&self) {
        self.inner.close();
    }

    /// The agent ID of the gateway itself.
    pub fn agent_id(&self) -> &AgentID {
        &self.agent_id
    }

    /// Sets the wait for a reply when a caller asks for the default, and for parameter access.
    pub fn set_timeout(&self, timeout: Duration) {
        self.inner.lock_state().timeout = timeout;
    }

    /// Sets the wait for the answer to a directory query.
    pub fn set_directory_timeout(&self, timeout: Duration) {
        self.inner.lock_state().directory_timeout = timeout;
    }

    pub fn agent(&self, name: &str) -> AgentID {
        AgentID::owned(name, false, &self.inner)
    }

    pub fn topic(&self, name: &str) -> AgentID {
        AgentID::owned(name, true, &self.inner)
    }

    /// The notification topic of an agent, or a named topic of that agent.
    pub fn topic_for_agent(&self, agent: &AgentID, name: Option<&str>) -> AgentID {
        let topic = match name {
            Some(name) => format!("{}__{}__ntf", agent.name(), name),
            None => format!("{}__ntf", agent.name()),
        };
        AgentID::owned(&topic, true, &self.inner)
    }

    /// Subscribes to a topic. An agent ID that is not a topic stands for that
    /// agent's notification topic.
    /// Returns false only if the gateway is closed.
    pub fn subscribe(&self, topic: &AgentID) -> bool {
        let topic = self.as_topic(topic);
        self.inner
            .watch(|subscriptions| subscriptions.insert(topic.to_json()))
    }

    /// Unsubscribes from a topic. Returns false only if the gateway is closed.
    pub fn unsubscribe(&self, topic: &AgentID) -> bool {
        let topic = self.as_topic(topic);
        self.inner
            .watch(|subscriptions| subscriptions.remove(&topic.to_json()))
    }

    fn as_topic(&self, topic: &AgentID) -> AgentID {
        if topic.is_topic() {
            topic.clone()
        } else {
            self.topic_for_agent(topic, None)
        }
    }

    /// Finds an agent that provides a service. Returns `Ok(None)` if no agent does.
    pub fn agent_for_service(&self, service: &str) -> Result<Option<AgentID>> {
        let answer = self
            .inner
            .query("agentForService", [("service", json!(service))])?;
        Ok(answer
            .get("agentID")
            .and_then(Json::as_str)
            .map(|name| self.inner.agent_from_json(name)))
    }

    /// Finds all agents that provide a service.
    pub fn agents_for_service(&self, service: &str) -> Result<Vec<AgentID>> {
        let answer = self
            .inner
            .query("agentsForService", [("service", json!(service))])?;
        Ok(self.inner.agents_in(&answer))
    }

    /// Lists all agents visible through the gateway.
    pub fn agents(&self) -> Result<Vec<AgentID>> {
        let answer = self.inner.query("agents", [])?;
        Ok(self.inner.agents_in(&answer))
    }

    /// Lists all services visible through the gateway.
    pub fn services(&self) -> Result<Vec<String>> {
        let answer = self.inner.query("services", [])?;
        Ok(strings_in(&answer, "services"))
    }

    /// Checks whether an agent is visible through the gateway.
    pub fn can_locate_agent(&self, agent: &AgentID) -> Result<bool> {
        Ok(self.agents()?.contains(agent))
    }

    /// Discards all received messages that no caller has taken.
    pub fn flush(&self) {
        self.inner.lock_state().queue.clear();
    }

    /// Sends a message to the recipient named in it. Returns false if the
    /// gateway is closed or the message has no recipient.
    pub fn send(&self, msg: &impl Message) -> bool {
        self.inner.send_or_log(msg.encode())
    }

    /// Sends a request and waits for the reply. Returns `Ok(None)` if no
    /// reply arrives in time.
    pub fn request<T: Message>(
        &self,
        msg: &impl Message,
        timeout: impl Into<Timeout>,
    ) -> Result<Option<T>> {
        self.inner.request(msg.encode(), timeout.into())
    }

    /// Takes the oldest received message. Returns `Ok(None)` if none arrives in time.
    pub fn receive(&self, timeout: impl Into<Timeout>) -> Result<Option<GenericMessage>> {
        self.inner.receive(|_| true, timeout.into(), false)
    }

    /// Takes the oldest received message of a class, or of a registered child of it.
    pub fn receive_by_type<T: Message>(&self, timeout: impl Into<Timeout>) -> Result<Option<T>> {
        let msg = self
            .inner
            .receive(|m| T::accepts(m.class_name()), timeout.into(), false)?;
        Ok(msg.and_then(|m| T::decode(&m)))
    }

    /// Takes the oldest received message of a class that is a reply to the
    /// message with the given ID.
    pub fn receive_reply<T: Message>(
        &self,
        message_id: &str,
        timeout: impl Into<Timeout>,
    ) -> Result<Option<T>> {
        self.inner.receive_reply(message_id, timeout.into())
    }

    /// Takes the oldest received message of a class for which the filter
    /// returns true. The filter must not call the gateway.
    pub fn receive_if<T: Message>(
        &self,
        filter: impl Fn(&T) -> bool,
        timeout: impl Into<Timeout>,
    ) -> Result<Option<T>> {
        let matches = |m: &GenericMessage| {
            T::accepts(m.class_name()) && T::decode(m).is_some_and(|t| filter(&t))
        };
        let msg = self.inner.receive(matches, timeout.into(), false)?;
        Ok(msg.and_then(|m| T::decode(&m)))
    }
}

impl Drop for Gateway {
    fn drop(&mut self) {
        self.inner.close();
    }
}

impl std::fmt::Debug for Gateway {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(
            f,
            "Gateway({} at {}:{})",
            self.inner.name, self.inner.hostname, self.inner.port
        )
    }
}

fn strings_in(answer: &serde_json::Map<String, Json>, key: &str) -> Vec<String> {
    let Some(Json::Array(items)) = answer.get(key) else {
        return Vec::new();
    };
    items
        .iter()
        .filter_map(Json::as_str)
        .map(str::to_string)
        .collect()
}

impl Writer {
    fn write(&mut self, line: &str) -> bool {
        let Some(stream) = self.stream.as_mut() else {
            return false;
        };
        log::debug!(">>> {line}");
        let written = stream
            .write_all(line.as_bytes())
            .and_then(|_| stream.write_all(b"\n"));
        if let Err(e) = written {
            log::info!("connection lost while writing: {e}");
            // wakes the reader thread, which then reconnects or closes
            let _ = stream.shutdown(Shutdown::Both);
            self.stream = None;
            return false;
        }
        true
    }

    fn watch_line(&self, name: &str) -> String {
        let mut watch: Vec<&str> = self.subscriptions.iter().map(String::as_str).collect();
        watch.push(name);
        json!({"action": "wantsMessagesFor", "agentIDs": watch}).to_string()
    }
}

impl Inner {
    fn lock_state(&self) -> MutexGuard<'_, State> {
        self.state.lock().unwrap_or_else(|e| e.into_inner())
    }

    fn lock_writer(&self) -> MutexGuard<'_, Writer> {
        self.writer.lock().unwrap_or_else(|e| e.into_inner())
    }

    fn is_closed(&self) -> bool {
        self.closed.load(Ordering::SeqCst) != OPEN
    }

    /// The error for a call that was waiting when the gateway closed.
    fn closed_error(&self) -> FjageError {
        if self.closed.load(Ordering::SeqCst) == CLOSED_BY_LOSS {
            FjageError::ConnectionLost
        } else {
            FjageError::GatewayClosed
        }
    }

    fn close(&self) {
        self.close_as(CLOSED);
    }

    fn close_as(&self, how: u8) {
        if self
            .closed
            .compare_exchange(OPEN, how, Ordering::SeqCst, Ordering::SeqCst)
            .is_err()
        {
            return;
        }
        let mut writer = self.lock_writer();
        writer.write(SIGN_OFF);
        writer.outgoing.clear();
        if let Some(stream) = writer.stream.take() {
            let _ = stream.shutdown(Shutdown::Both);
        }
        drop(writer);
        let _state = self.lock_state();
        self.changed.notify_all();
    }

    fn connected(&self, stream: TcpStream) {
        let mut writer = self.lock_writer();
        writer.stream = Some(stream);
        let mut auth = json!({"action": "auth", "name": self.name});
        if let Some(credentials) = &self.options.credentials {
            auth["creds"] = json!(credentials);
            auth["id"] = json!(new_message_id());
        }
        writer.write(&auth.to_string());
        let watch = writer.watch_line(&self.name);
        writer.write(&watch);
        while let Some(line) = writer.outgoing.pop_front() {
            if !writer.write(&line) {
                writer.outgoing.push_front(line);
                break;
            }
        }
    }

    /// Writes a line now, or keeps it for when the connection is back.
    fn write_or_queue(&self, line: String) -> Result<()> {
        let mut writer = self.lock_writer();
        if self.is_closed() {
            return Err(FjageError::GatewayClosed);
        }
        if !writer.write(&line) {
            if writer.outgoing.len() >= self.options.send_queue_size {
                writer.outgoing.pop_front();
                log::warn!("outgoing queue is full, dropped the oldest message");
            }
            writer.outgoing.push_back(line);
        }
        Ok(())
    }

    fn watch(&self, change: impl FnOnce(&mut BTreeSet<String>) -> bool) -> bool {
        let mut writer = self.lock_writer();
        if self.is_closed() {
            return false;
        }
        if change(&mut writer.subscriptions) {
            // if this write fails, the list is sent again after reconnecting
            let line = writer.watch_line(&self.name);
            writer.write(&line);
        }
        true
    }

    fn agent_from_json(self: &Arc<Self>, name: &str) -> AgentID {
        AgentID::from_json(name).with_owner(self)
    }

    fn agents_in(self: &Arc<Self>, answer: &serde_json::Map<String, Json>) -> Vec<AgentID> {
        strings_in(answer, "agentIDs")
            .iter()
            .map(|name| self.agent_from_json(name))
            .collect()
    }

    fn deadline(&self, timeout: Timeout) -> Deadline {
        match timeout {
            Timeout::NonBlocking => Deadline::Now,
            Timeout::Blocking => Deadline::Never,
            Timeout::Default => Deadline::At(Instant::now() + self.lock_state().timeout),
            Timeout::Millis(ms) => Instant::now()
                .checked_add(Duration::from_millis(ms))
                .map_or(Deadline::Never, Deadline::At),
        }
    }

    /// Waits for a change to the state. Returns `None` once the deadline has passed.
    fn wait<'a>(
        &self,
        state: MutexGuard<'a, State>,
        deadline: &Deadline,
    ) -> Option<MutexGuard<'a, State>> {
        match deadline {
            Deadline::Now => None,
            Deadline::Never => Some(self.changed.wait(state).unwrap_or_else(|e| e.into_inner())),
            Deadline::At(at) => {
                let remaining = at
                    .checked_duration_since(Instant::now())
                    .filter(|d| !d.is_zero())?;
                Some(
                    self.changed
                        .wait_timeout(state, remaining)
                        .unwrap_or_else(|e| e.into_inner())
                        .0,
                )
            }
        }
    }

    pub(crate) fn send(self: &Arc<Self>, mut msg: GenericMessage) -> Result<()> {
        if msg.recipient.is_none() {
            return Err(FjageError::InvalidArgument(format!(
                "message {} has no recipient",
                msg.class_name()
            )));
        }
        msg.sender = Some(AgentID::owned(&self.name, false, self));
        self.write_or_queue(format!(
            r#"{{"action":"send","relay":true,"message":{}}}"#,
            msg.to_json_text()
        ))
    }

    pub(crate) fn send_or_log(self: &Arc<Self>, msg: GenericMessage) -> bool {
        match self.send(msg) {
            Ok(()) => true,
            Err(FjageError::GatewayClosed) => false,
            Err(e) => {
                log::warn!("message not sent: {e}");
                false
            }
        }
    }

    pub(crate) fn request<T: Message>(
        self: &Arc<Self>,
        msg: GenericMessage,
        timeout: Timeout,
    ) -> Result<Option<T>> {
        let message_id = msg.message_id.clone();
        self.send(msg)?;
        let fail_fast = self.options.fail_fast;
        let Some(reply) = self.receive(
            |m| m.in_reply_to.as_deref() == Some(message_id.as_str()),
            timeout,
            fail_fast,
        )?
        else {
            return Ok(None);
        };
        match T::decode(&reply) {
            Some(typed) => Ok(Some(typed)),
            None => Err(FjageError::Protocol(format!(
                "reply is a {} ({})",
                reply.class_name(),
                reply.perf.map_or("no performative", |p| p.name())
            ))),
        }
    }

    fn receive_reply<T: Message>(&self, message_id: &str, timeout: Timeout) -> Result<Option<T>> {
        let matches = |m: &GenericMessage| {
            m.in_reply_to.as_deref() == Some(message_id) && T::accepts(m.class_name())
        };
        Ok(self
            .receive(matches, timeout, false)?
            .and_then(|m| T::decode(&m)))
    }

    /// Fails a waiting call if the gateway closed, or if the connection was
    /// lost since `losses` was read and the call asked to fail fast.
    fn check_waiting(&self, losses: Option<u64>) -> Result<()> {
        if self.is_closed() {
            return Err(self.closed_error());
        }
        if losses.is_some_and(|before| before != self.losses.load(Ordering::SeqCst)) {
            return Err(FjageError::ConnectionLost);
        }
        Ok(())
    }

    fn receive(
        &self,
        matches: impl Fn(&GenericMessage) -> bool,
        timeout: Timeout,
        fail_fast: bool,
    ) -> Result<Option<GenericMessage>> {
        if self.is_closed() {
            return Err(FjageError::GatewayClosed);
        }
        let losses = fail_fast.then(|| self.losses.load(Ordering::SeqCst));
        let deadline = self.deadline(timeout);
        let mut state = self.lock_state();
        loop {
            self.check_waiting(losses)?;
            if let Some(index) = state.queue.iter().position(&matches) {
                return Ok(state.queue.remove(index));
            }
            match self.wait(state, &deadline) {
                Some(guard) => state = guard,
                None => return Ok(None),
            }
        }
    }

    fn query<const N: usize>(
        &self,
        action: &str,
        fields: [(&str, Json); N],
    ) -> Result<serde_json::Map<String, Json>> {
        let id = new_message_id();
        let mut request = json!({"action": action, "id": id});
        for (key, value) in fields {
            request[key] = value;
        }
        let losses = self
            .options
            .fail_fast
            .then(|| self.losses.load(Ordering::SeqCst));
        let mut state = self.lock_state();
        let deadline = Deadline::At(Instant::now() + state.directory_timeout);
        state.answers.insert(id.clone(), None);
        drop(state);
        let written = self.write_or_queue(request.to_string());
        let mut state = self.lock_state();
        let result = loop {
            if let Err(e) = written {
                break Err(e);
            }
            if let Err(e) = self.check_waiting(losses) {
                break Err(e);
            }
            if let Some(answer) = state.answers.get_mut(&id).and_then(Option::take) {
                break Ok(answer);
            }
            match self.wait(state, &deadline) {
                Some(guard) => state = guard,
                None => {
                    state = self.lock_state();
                    break Err(FjageError::Timeout);
                }
            }
        };
        state.answers.remove(&id);
        result
    }

    fn run(self: Arc<Self>, stream: TcpStream) {
        let mut stream = Some(stream);
        while let Some(connection) = stream.take() {
            let keep = self.read(connection);
            self.lock_writer().stream = None;
            if self.is_closed() {
                break;
            }
            if !keep {
                self.close_as(CLOSED_BY_LOSS);
                break;
            }
            if !self.options.reconnect {
                log::error!("connection to {}:{} lost", self.hostname, self.port);
                self.close_as(CLOSED_BY_LOSS);
                break;
            }
            self.losses.fetch_add(1, Ordering::SeqCst);
            drop(self.lock_state());
            self.changed.notify_all();
            log::info!(
                "connection to {}:{} lost, reconnecting",
                self.hostname,
                self.port
            );
            stream = self.reconnect();
        }
    }

    fn reconnect(&self) -> Option<TcpStream> {
        loop {
            let deadline = Deadline::At(Instant::now() + self.options.reconnect_delay);
            let mut state = self.lock_state();
            while !self.is_closed() {
                match self.wait(state, &deadline) {
                    Some(guard) => state = guard,
                    None => break,
                }
            }
            if self.is_closed() {
                return None;
            }
            let attempt = connect(&self.hostname, self.port, self.options.connect_timeout)
                .and_then(|s| Ok((s.try_clone()?, s)));
            match attempt {
                Ok((reader, stream)) => {
                    if self.is_closed() {
                        return None;
                    }
                    log::info!("reconnected to {}:{}", self.hostname, self.port);
                    self.connected(stream);
                    return Some(reader);
                }
                Err(e) => log::debug!("reconnect failed: {e}"),
            }
        }
    }

    /// Reads lines until the connection ends. Returns false if the gateway
    /// must not connect again.
    fn read(self: &Arc<Self>, stream: TcpStream) -> bool {
        let mut reader = BufReader::new(stream);
        let mut line = Vec::new();
        loop {
            line.clear();
            match reader.read_until(b'\n', &mut line) {
                Ok(0) | Err(_) => return true,
                Ok(_) => {}
            }
            let text = String::from_utf8_lossy(&line);
            let text = text.trim();
            if text.is_empty() {
                continue;
            }
            log::debug!("<<< {text}");
            if !self.handle(text) {
                return false;
            }
        }
    }

    /// Handles one line from the master. Returns false on a shutdown request.
    fn handle(self: &Arc<Self>, text: &str) -> bool {
        let Ok(Json::Object(mut object)) = serde_json::from_str::<Json>(text) else {
            log::warn!("ignored a line that is not a JSON object");
            return true;
        };
        if let Some(alive) = object.get("alive") {
            if alive == &Json::Bool(true) {
                self.lock_writer().write(ALIVE);
            }
            return true;
        }
        let id = object.get("id").cloned().unwrap_or(Json::Null);
        let action = object
            .get("action")
            .and_then(Json::as_str)
            .map(str::to_string);
        let answer = |body: Json| {
            let mut rsp = body;
            rsp["id"] = id.clone();
            rsp["inResponseTo"] = json!(action);
            self.lock_writer().write(&rsp.to_string());
        };
        match action.as_deref() {
            Some("send") => match object.remove("message").and_then(GenericMessage::from_json) {
                Some(msg) => self.deliver(msg),
                None => log::warn!("ignored a message that could not be read"),
            },
            Some("agents") => answer(json!({"agentIDs": [self.name], "agentTypes": [AGENT_TYPE]})),
            Some("agentForService") => answer(json!({})),
            Some("agentsForService") => answer(json!({"agentIDs": []})),
            Some("services") => answer(json!({"services": []})),
            Some("containsAgent") => answer(
                json!({"answer": object.get("agentID").and_then(Json::as_str) == Some(self.name.as_str())}),
            ),
            Some("shutdown") => {
                log::error!("the master container asked the gateway to shut down");
                return false;
            }
            Some(_) => {}
            None => {
                if object.get("auth") == Some(&Json::Bool(false)) {
                    log::error!(
                        "the master container refused a request for lack of authentication"
                    );
                }
                if let Json::String(id) = &id {
                    let mut state = self.lock_state();
                    if let Some(slot) = state.answers.get_mut(id) {
                        *slot = Some(object);
                        self.changed.notify_all();
                    }
                }
            }
        }
        true
    }

    // The master sends a gateway every message until it has read the gateway's
    // watch list, so messages meant for others can arrive just after connecting.
    fn wants(&self, msg: &GenericMessage) -> bool {
        match &msg.recipient {
            Some(recipient) if recipient.is_topic() => self
                .lock_writer()
                .subscriptions
                .contains(&recipient.to_json()),
            Some(recipient) => recipient.name() == self.name,
            None => false,
        }
    }

    fn deliver(self: &Arc<Self>, mut msg: GenericMessage) {
        if !self.wants(&msg) {
            log::debug!("ignored message {} meant for another", msg.message_id);
            return;
        }
        msg.sender = msg.sender.map(|a| a.with_owner(self));
        msg.recipient = msg.recipient.map(|a| a.with_owner(self));
        let mut state = self.lock_state();
        if state.queue.len() >= self.options.queue_size {
            state.queue.pop_front();
            log::warn!("incoming queue is full, dropped the oldest message");
        }
        state.queue.push_back(msg);
        self.changed.notify_all();
    }
}
