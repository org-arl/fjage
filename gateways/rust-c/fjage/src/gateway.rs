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
const DRAIN_TIMEOUT: Duration = Duration::from_secs(5);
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
    /// The number of messages kept for sending while reconnecting. When full, a new message is refused.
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
const CLOSED_BY_REFUSAL: u8 = 3;

const READ_BUFFER: usize = 256 * 1024;

enum Deadline {
    Now,
    Never,
    At(Instant),
}

enum Outgoing {
    Line(String),
    /// The watch list as it stands when it is written.
    Watch,
}

struct Outbox {
    stream: Option<Arc<TcpStream>>,
    sign_on: VecDeque<Outgoing>,
    outgoing: VecDeque<Outgoing>,
    // topics in their JSON form
    subscriptions: BTreeSet<String>,
    writer_running: bool,
    /// How many entries `outgoing` has ever been given, and how many of
    /// those are no longer waiting to be written.
    queued: u64,
    settled: u64,
}

/// What a waiting request got.
enum Answer {
    Reply(GenericMessage),
    Denied,
}

struct State {
    /// Each message with its arrival number, in order of arrival.
    queue: VecDeque<(u64, GenericMessage)>,
    arrivals: u64,
    answers: HashMap<String, Option<serde_json::Map<String, Json>>>,
    /// Requests that are waiting, by message ID.
    replies: HashMap<String, Option<Answer>>,
    /// The ID of the request that presented the credentials on this connection.
    sign_on: Option<String>,
    accepted: Option<bool>,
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
    outbox: Mutex<Outbox>,
    outgoing_changed: Condvar,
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
    closes_on_drop: bool,
}

/// A second handle to the connection of `gw`, which does not close it when dropped.
#[doc(hidden)]
pub fn shared(gw: &Gateway) -> Gateway {
    Gateway {
        inner: Arc::clone(&gw.inner),
        agent_id: gw.agent_id.clone(),
        closes_on_drop: false,
    }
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
        if options.reconnect && options.reconnect_delay.is_zero() {
            return Err(FjageError::InvalidArgument(
                "the reconnect delay is zero".into(),
            ));
        }
        let stream = connect(hostname, port, options.connect_timeout)
            .map_err(FjageError::ConnectionFailed)?;
        let reader = stream.try_clone().map_err(FjageError::ConnectionFailed)?;
        let inner = Arc::new(Inner {
            name: format!("gateway-{}", random_hex()),
            hostname: hostname.to_string(),
            port,
            closed: AtomicU8::new(OPEN),
            losses: AtomicU64::new(0),
            outbox: Mutex::new(Outbox {
                stream: None,
                sign_on: VecDeque::new(),
                outgoing: VecDeque::new(),
                subscriptions: BTreeSet::new(),
                writer_running: true,
                queued: 0,
                settled: 0,
            }),
            outgoing_changed: Condvar::new(),
            state: Mutex::new(State {
                queue: VecDeque::new(),
                arrivals: 0,
                answers: HashMap::new(),
                replies: HashMap::new(),
                sign_on: None,
                accepted: None,
                timeout: options.timeout,
                directory_timeout: options.directory_timeout,
            }),
            changed: Condvar::new(),
            options,
        });
        let presented = inner.connected(stream);
        let reading = inner.clone();
        let writing = inner.clone();
        let started = spawn("fjage-reader", move || reading.run(reader))
            .and_then(|_| spawn("fjage-writer", move || writing.write_lines()));
        if let Err(e) = started {
            let mut outbox = inner.lock_outbox();
            outbox.writer_running = false;
            outbox.disconnect();
            drop(outbox);
            inner.close();
            return Err(FjageError::ConnectionFailed(e));
        }
        if presented {
            if let Err(e) = inner.await_auth() {
                inner.close();
                return Err(e);
            }
        }
        let agent_id = AgentID::owned(&inner.name, false, &inner);
        Ok(Gateway {
            inner,
            agent_id,
            closes_on_drop: true,
        })
    }

    /// Makes a message class known as a child of its parent class, so that a
    /// filter by the parent class also matches it. A message with no parent
    /// class does not need to be registered.
    pub fn register_message<T: Message>() {
        T::register();
    }

    /// Closes the gateway. Calls that are waiting on it fail with [`FjageError::GatewayClosed`].
    /// Returns once the messages already handed to a live connection are
    /// written, or after the connect timeout if that comes first.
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
            .is_some()
    }

    /// Unsubscribes from a topic. Returns false if there was no such
    /// subscription, or if the gateway is closed.
    pub fn unsubscribe(&self, topic: &AgentID) -> bool {
        let topic = self.as_topic(topic);
        self.inner
            .watch(|subscriptions| subscriptions.remove(&topic.to_json()))
            == Some(true)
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
    /// Waits until the messages handed to the gateway so far are written to
    /// the connection. Returns false if the time runs out first, or if the
    /// gateway closes before they are written. The messages stay queued
    /// after a timeout. [`Timeout::Default`] is 5 seconds here.
    pub fn drain(&self, timeout: impl Into<Timeout>) -> bool {
        self.inner.drain(timeout.into())
    }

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
        self.inner.receive(|_| true, timeout.into())
    }

    /// Takes the oldest received message of a class, or of a registered child of it.
    pub fn receive_by_type<T: Message>(&self, timeout: impl Into<Timeout>) -> Result<Option<T>> {
        let msg = self
            .inner
            .receive(|m| T::accepts(m.class_name()), timeout.into())?;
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
    /// returns true.
    ///
    /// The filter runs while the gateway holds back incoming messages and
    /// other calls. It must be quick, must not call the gateway, and must not
    /// wait for another thread that uses the gateway.
    pub fn receive_if<T: Message>(
        &self,
        filter: impl Fn(&T) -> bool,
        timeout: impl Into<Timeout>,
    ) -> Result<Option<T>> {
        let matches = |m: &GenericMessage| {
            T::accepts(m.class_name()) && T::decode(m).is_some_and(|t| filter(&t))
        };
        let msg = self.inner.receive(matches, timeout.into())?;
        Ok(msg.and_then(|m| T::decode(&m)))
    }
}

/// Takes the oldest received message for which `matches` returns true, without copying those it
/// passes over.
#[doc(hidden)]
pub fn receive_matching(
    gw: &Gateway,
    matches: impl Fn(&GenericMessage) -> bool,
    timeout: Timeout,
) -> Result<Option<GenericMessage>> {
    gw.inner.receive(matches, timeout)
}

impl Drop for Gateway {
    fn drop(&mut self) {
        if self.closes_on_drop {
            self.inner.close();
        }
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

fn spawn(name: &str, run: impl FnOnce() + Send + 'static) -> std::io::Result<()> {
    std::thread::Builder::new()
        .name(name.into())
        .spawn(run)
        .map(|_| ())
}

fn write_line(stream: &TcpStream, line: &str) -> bool {
    log::debug!(">>> {line}");
    let mut stream = stream;
    match stream.write_all(format!("{line}\n").as_bytes()) {
        Ok(()) => true,
        Err(e) => {
            log::info!("connection lost while writing: {e}");
            false
        }
    }
}

impl Outbox {
    fn watch_line(&self, name: &str) -> String {
        let mut watch: Vec<&str> = self.subscriptions.iter().map(String::as_str).collect();
        watch.push(name);
        json!({"action": "wantsMessagesFor", "agentIDs": watch}).to_string()
    }

    fn text(&self, outgoing: &Outgoing, name: &str) -> String {
        match outgoing {
            Outgoing::Line(line) => line.clone(),
            Outgoing::Watch => self.watch_line(name),
        }
    }

    /// Drops the connection, which also wakes the reader thread.
    fn disconnect(&mut self) {
        if let Some(stream) = self.stream.take() {
            let _ = stream.shutdown(Shutdown::Both);
        }
        self.sign_on.clear();
    }

    fn queue(&mut self, outgoing: Outgoing) {
        self.outgoing.push_back(outgoing);
        self.queued += 1;
    }
}

impl Inner {
    fn lock_state(&self) -> MutexGuard<'_, State> {
        self.state.lock().unwrap_or_else(|e| e.into_inner())
    }

    fn lock_outbox(&self) -> MutexGuard<'_, Outbox> {
        self.outbox.lock().unwrap_or_else(|e| e.into_inner())
    }

    fn after(duration: Duration) -> Deadline {
        Instant::now()
            .checked_add(duration)
            .map_or(Deadline::Never, Deadline::At)
    }

    fn is_closed(&self) -> bool {
        self.closed.load(Ordering::SeqCst) != OPEN
    }

    /// The error for a call on a gateway that has closed. `by_loss` is the
    /// error if a lost connection closed it.
    fn ended(&self, by_loss: FjageError) -> FjageError {
        match self.closed.load(Ordering::SeqCst) {
            CLOSED_BY_LOSS => by_loss,
            CLOSED_BY_REFUSAL => FjageError::AuthFailure(
                "the master container refused the credentials after reconnecting".into(),
            ),
            _ => FjageError::GatewayClosed,
        }
    }

    /// The error for a call that was waiting when the gateway closed.
    fn closed_error(&self) -> FjageError {
        self.ended(FjageError::ConnectionLost)
    }

    fn close(&self) {
        self.close_as(CLOSED);
        let deadline = Self::after(self.options.connect_timeout);
        let mut outbox = self.lock_outbox();
        while outbox.writer_running {
            let remaining = match deadline {
                Deadline::At(at) => at.saturating_duration_since(Instant::now()),
                _ => Duration::MAX,
            };
            if remaining.is_zero() {
                log::warn!("closed before everything was written");
                if let Some(stream) = &outbox.stream {
                    let _ = stream.shutdown(Shutdown::Both);
                }
                break;
            }
            outbox = self
                .outgoing_changed
                .wait_timeout(outbox, remaining)
                .unwrap_or_else(|e| e.into_inner())
                .0;
        }
    }

    fn close_as(&self, how: u8) {
        if self
            .closed
            .compare_exchange(OPEN, how, Ordering::SeqCst, Ordering::SeqCst)
            .is_err()
        {
            return;
        }
        drop(self.lock_outbox());
        self.outgoing_changed.notify_all();
        drop(self.lock_state());
        self.changed.notify_all();
    }

    /// Takes a new connection into use. Returns whether it presents credentials.
    fn connected(&self, stream: TcpStream) -> bool {
        let sign_on = self.options.credentials.as_ref().map(|_| new_message_id());
        let mut state = self.lock_state();
        state.sign_on = sign_on.clone();
        state.accepted = None;
        drop(state);
        let mut outbox = self.lock_outbox();
        if self.is_closed() {
            let _ = stream.shutdown(Shutdown::Both);
            return false;
        }
        let mut auth = json!({"action": "auth", "name": self.name});
        if let (Some(credentials), Some(id)) = (&self.options.credentials, &sign_on) {
            auth["creds"] = json!(credentials);
            auth["id"] = json!(id);
        }
        outbox.stream = Some(Arc::new(stream));
        outbox.sign_on = VecDeque::from([Outgoing::Line(auth.to_string()), Outgoing::Watch]);
        self.outgoing_changed.notify_all();
        sign_on.is_some()
    }

    /// Waits for the master's verdict on the credentials of the first connection.
    fn await_auth(&self) -> Result<()> {
        let failed = |kind, why: &str| {
            FjageError::ConnectionFailed(std::io::Error::new(kind, why.to_string()))
        };
        let deadline = Self::after(self.options.connect_timeout);
        let mut state = self.lock_state();
        loop {
            match state.accepted {
                Some(true) => return Ok(()),
                Some(false) => {
                    return Err(failed(
                        std::io::ErrorKind::PermissionDenied,
                        "the master container refused the credentials",
                    ));
                }
                None => {}
            }
            if self.is_closed() || self.losses.load(Ordering::SeqCst) != 0 {
                return Err(failed(
                    std::io::ErrorKind::ConnectionAborted,
                    "the connection was lost before the credentials were accepted",
                ));
            }
            match self.wait(state, &deadline) {
                Some(guard) => state = guard,
                None => {
                    log::warn!(
                        "the master container did not say whether it accepts the credentials"
                    );
                    return Ok(());
                }
            }
        }
    }

    /// Hands a line to the writer thread. While the connection is down, the
    /// line is kept for when it is back. Returns false if the line was not
    /// taken because too many are already waiting for the connection.
    fn write_or_queue(&self, line: String) -> Result<bool> {
        let mut outbox = self.lock_outbox();
        if self.is_closed() {
            return Err(self.ended(FjageError::GatewayClosed));
        }
        if outbox.stream.is_none() && outbox.outgoing.len() >= self.options.send_queue_size {
            return Ok(false);
        }
        outbox.queue(Outgoing::Line(line));
        self.outgoing_changed.notify_all();
        Ok(true)
    }

    fn drain(&self, timeout: Timeout) -> bool {
        let deadline = match timeout {
            Timeout::Default => Self::after(DRAIN_TIMEOUT),
            timeout => self.deadline(timeout),
        };
        let mut outbox = self.lock_outbox();
        if self.is_closed() {
            return false;
        }
        let target = outbox.queued;
        while outbox.settled < target && outbox.writer_running {
            let remaining = match deadline {
                Deadline::Now => Duration::ZERO,
                Deadline::Never => Duration::MAX,
                Deadline::At(at) => at.saturating_duration_since(Instant::now()),
            };
            if remaining.is_zero() {
                break;
            }
            outbox = self
                .outgoing_changed
                .wait_timeout(outbox, remaining)
                .unwrap_or_else(|e| e.into_inner())
                .0;
        }
        outbox.settled >= target
    }

    /// Changes the watch list. Returns whether it changed, or `None` if the gateway is closed.
    fn watch(&self, change: impl FnOnce(&mut BTreeSet<String>) -> bool) -> Option<bool> {
        let mut outbox = self.lock_outbox();
        if self.is_closed() {
            return None;
        }
        let changed = change(&mut outbox.subscriptions);
        // while the connection is down, signing on again sends the list
        if changed && outbox.stream.is_some() {
            outbox.queue(Outgoing::Watch);
            self.outgoing_changed.notify_all();
        }
        Some(changed)
    }

    /// The writer thread: the only place that writes to the connection, so
    /// that no caller waits on the network.
    fn write_lines(self: Arc<Self>) {
        let mut outbox = self.lock_outbox();
        while !self.is_closed() {
            let next = outbox.stream.clone().and_then(|stream| {
                let (outgoing, sign_on) = match outbox.sign_on.pop_front() {
                    Some(outgoing) => (outgoing, true),
                    None => (outbox.outgoing.pop_front()?, false),
                };
                Some((stream, outgoing, sign_on))
            });
            let Some((stream, outgoing, sign_on)) = next else {
                outbox = self
                    .outgoing_changed
                    .wait(outbox)
                    .unwrap_or_else(|e| e.into_inner());
                continue;
            };
            let line = outbox.text(&outgoing, &self.name);
            drop(outbox);
            let written = write_line(&stream, &line);
            outbox = self.lock_outbox();
            if written {
                if !sign_on {
                    outbox.settled += 1;
                    self.outgoing_changed.notify_all();
                }
                continue;
            }
            if outbox
                .stream
                .as_ref()
                .is_some_and(|s| Arc::ptr_eq(s, &stream))
            {
                outbox.disconnect();
            }
            if !sign_on {
                outbox.outgoing.push_front(outgoing);
            }
        }
        let stream = outbox.stream.clone();
        let mut waiting = std::mem::take(&mut outbox.sign_on);
        waiting.append(&mut outbox.outgoing);
        let lines: Vec<String> = waiting
            .iter()
            .map(|outgoing| outbox.text(outgoing, &self.name))
            .collect();
        drop(outbox);
        let mut all_written = false;
        if let Some(stream) = stream {
            all_written = lines.iter().all(|line| write_line(&stream, line));
            let _ = all_written && write_line(&stream, SIGN_OFF);
            let _ = stream.shutdown(Shutdown::Both);
        }
        let mut outbox = self.lock_outbox();
        if all_written {
            outbox.settled = outbox.queued;
        }
        outbox.stream = None;
        outbox.writer_running = false;
        drop(outbox);
        self.outgoing_changed.notify_all();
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
            Timeout::Default => Self::after(self.lock_state().timeout),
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

    /// Returns false if the message was not taken because the outgoing queue is full.
    pub(crate) fn send(self: &Arc<Self>, mut msg: GenericMessage) -> Result<bool> {
        if msg.recipient.is_none() {
            return Err(FjageError::InvalidArgument(format!(
                "message {} has no recipient",
                msg.class_name()
            )));
        }
        msg.sender = Some(AgentID::owned(&self.name, false, self));
        self.write_or_queue(format!(
            r#"{{"action":"send","relay":true,"id":{},"message":{}}}"#,
            Json::String(msg.message_id.clone()),
            msg.to_json_text()
        ))
    }

    pub(crate) fn send_or_log(self: &Arc<Self>, msg: GenericMessage) -> bool {
        match self.send(msg) {
            Ok(true) => true,
            Ok(false) => {
                log::warn!("message not sent: the outgoing queue is full");
                false
            }
            Err(FjageError::GatewayClosed | FjageError::AuthFailure(_)) => false,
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
        let id = msg.message_id.clone();
        let losses = self
            .options
            .fail_fast
            .then(|| self.losses.load(Ordering::SeqCst));
        let deadline = self.deadline(timeout);
        self.lock_state().replies.insert(id.clone(), None);
        let sent = self.send(msg);
        let mut state = self.lock_state();
        let answer = loop {
            match sent {
                Err(e) => break Err(e),
                Ok(false) => break Ok(None),
                Ok(true) => {}
            }
            if let Some(answer) = state.replies.get_mut(&id).and_then(Option::take) {
                break Ok(Some(answer));
            }
            if let Err(e) = self.check_waiting(losses) {
                break Err(e);
            }
            match self.wait(state, &deadline) {
                Some(guard) => state = guard,
                None => {
                    state = self.lock_state();
                    break Ok(None);
                }
            }
        };
        state.replies.remove(&id);
        drop(state);
        let reply = match answer? {
            Some(Answer::Reply(reply)) => reply,
            Some(Answer::Denied) => {
                return Err(FjageError::AuthFailure(
                    "the master container denied the request".into(),
                ));
            }
            None => return Ok(None),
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
        Ok(self.receive(matches, timeout)?.and_then(|m| T::decode(&m)))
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
    ) -> Result<Option<GenericMessage>> {
        if self.is_closed() {
            return Err(self.ended(FjageError::GatewayClosed));
        }
        let deadline = self.deadline(timeout);
        let mut state = self.lock_state();
        let mut tested = 0;
        loop {
            let untested = state
                .queue
                .partition_point(|(arrival, _)| *arrival <= tested);
            let found = (untested..state.queue.len()).find(|&i| matches(&state.queue[i].1));
            if let Some(index) = found {
                return Ok(state.queue.remove(index).map(|(_, msg)| msg));
            }
            tested = state.arrivals;
            if self.is_closed() {
                return Err(self.closed_error());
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
        let deadline = Self::after(state.directory_timeout);
        state.answers.insert(id.clone(), None);
        drop(state);
        let written = self.write_or_queue(request.to_string());
        let mut state = self.lock_state();
        let result = loop {
            match written {
                Err(e) => break Err(e),
                Ok(false) => break Err(FjageError::Timeout),
                Ok(true) => {}
            }
            if let Some(answer) = state.answers.get_mut(&id).and_then(Option::take) {
                break if answer.get("inResponseTo").and_then(Json::as_str) != Some(action) {
                    Err(FjageError::Protocol(format!(
                        "the answer to {action} is an answer to something else"
                    )))
                } else if answer.get("auth") == Some(&Json::Bool(false)) {
                    Err(FjageError::AuthFailure(format!(
                        "the master container denied {action}"
                    )))
                } else {
                    Ok(answer)
                };
            }
            if let Err(e) = self.check_waiting(losses) {
                break Err(e);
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
            self.lock_outbox().disconnect();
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
            let deadline = Self::after(self.options.reconnect_delay);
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
                    self.connected(stream);
                    if self.is_closed() {
                        return None;
                    }
                    log::info!("reconnected to {}:{}", self.hostname, self.port);
                    return Some(reader);
                }
                Err(e) => log::debug!("reconnect failed: {e}"),
            }
        }
    }

    /// Reads lines until the connection ends. Returns false if the gateway
    /// must not connect again.
    fn read(self: &Arc<Self>, stream: TcpStream) -> bool {
        let mut reader = BufReader::with_capacity(READ_BUFFER, stream);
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
        let Some(Json::Object(mut object)) = crate::value::parse_line(text) else {
            log::warn!("ignored a line that is not a JSON object");
            return true;
        };
        if let Some(alive) = object.get("alive") {
            if alive == &Json::Bool(true) {
                let _ = self.write_or_queue(ALIVE.to_string());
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
            let _ = self.write_or_queue(rsp.to_string());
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
                let denied = object.get("auth") == Some(&Json::Bool(false));
                if let Json::String(id) = &id {
                    let mut state = self.lock_state();
                    if state.sign_on.as_deref() == Some(id.as_str()) {
                        let accepted = object.get("auth") == Some(&Json::Bool(true));
                        state.accepted = Some(accepted);
                        drop(state);
                        self.changed.notify_all();
                        if !accepted {
                            log::error!("the master container refused the credentials");
                            self.close_as(CLOSED_BY_REFUSAL);
                        }
                        return accepted;
                    }
                    if let Some(slot) = state.answers.get_mut(id) {
                        *slot = Some(object);
                        self.changed.notify_all();
                        return true;
                    }
                    if denied {
                        if let Some(slot) = state.replies.get_mut(id) {
                            *slot = Some(Answer::Denied);
                            self.changed.notify_all();
                            return true;
                        }
                    }
                }
                if denied {
                    log::error!(
                        "the master container denied {}",
                        object
                            .get("inResponseTo")
                            .and_then(Json::as_str)
                            .unwrap_or("a request")
                    );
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
                .lock_outbox()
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
        let awaited = msg
            .in_reply_to
            .clone()
            .filter(|id| matches!(state.replies.get(id), Some(None)));
        if let Some(id) = awaited {
            state.replies.insert(id, Some(Answer::Reply(msg)));
            self.changed.notify_all();
            return;
        }
        if state.queue.len() >= self.options.queue_size {
            state.queue.pop_front();
            log::warn!("incoming queue is full, dropped the oldest message");
        }
        state.arrivals += 1;
        let arrival = state.arrivals;
        state.queue.push_back((arrival, msg));
        self.changed.notify_all();
    }
}
