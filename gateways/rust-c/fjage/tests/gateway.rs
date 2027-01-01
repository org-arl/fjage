//! Tests of the gateway against a stand-in master container that runs inside
//! the test, so that connection loss and closing can be exercised.

use fjage::messages::{GetFileReq, GetFileRsp};
use fjage::{
    AgentID, FjageError, Gateway, GenericMessage, Message, Options, Performative, Timeout, Value,
};
use serde_json::{Value as Json, json};
use std::io::{BufRead, BufReader, Write};
use std::net::{TcpListener, TcpStream};
use std::sync::Arc;
use std::time::{Duration, Instant};

struct Master {
    listener: TcpListener,
}

struct Peer {
    reader: BufReader<TcpStream>,
    stream: TcpStream,
    gateway: String,
}

impl Master {
    fn new() -> Master {
        Master {
            listener: TcpListener::bind("127.0.0.1:0").unwrap(),
        }
    }

    fn port(&self) -> u16 {
        self.listener.local_addr().unwrap().port()
    }

    fn accept(&self) -> Peer {
        let (stream, _) = self.listener.accept().unwrap();
        stream
            .set_read_timeout(Some(Duration::from_secs(5)))
            .unwrap();
        Peer {
            reader: BufReader::new(stream.try_clone().unwrap()),
            stream,
            gateway: String::new(),
        }
    }

    /// Connects a gateway and returns it with the master's side of the
    /// connection, after the sign-on lines have been read.
    fn connect(&self, options: Options) -> (Gateway, Peer, String) {
        let gw = Gateway::with_options("127.0.0.1", self.port(), options).unwrap();
        let mut peer = self.accept();
        let name = peer.sign_on();
        (gw, peer, name)
    }
}

impl Peer {
    fn read(&mut self) -> Json {
        let mut line = String::new();
        let n = self
            .reader
            .read_line(&mut line)
            .expect("no line from the gateway in time");
        assert!(n > 0, "the gateway closed the connection");
        serde_json::from_str(&line).unwrap()
    }

    fn write(&mut self, json: Json) {
        self.stream
            .write_all(format!("{json}\n").as_bytes())
            .unwrap();
    }

    fn is_closed(&mut self) -> bool {
        let mut line = String::new();
        matches!(self.reader.read_line(&mut line), Ok(0))
    }

    /// Reads the auth and subscription lines, and returns the gateway's name.
    fn sign_on(&mut self) -> String {
        let auth = self.read();
        assert_eq!(auth["action"], "auth");
        let name = auth["name"].as_str().unwrap().to_string();
        let watch = self.read();
        assert_eq!(watch["action"], "wantsMessagesFor");
        self.gateway = name.clone();
        name
    }

    /// Sends a message to the gateway, addressed to it unless `data` names a recipient.
    fn deliver(&mut self, class_name: &str, mut data: Json) {
        if data.get("recipient").is_none() {
            data["recipient"] = json!(self.gateway);
        }
        self.write(json!({"action": "send", "message": {"clazz": class_name, "data": data}}));
    }
}

fn quick() -> Options {
    Options {
        reconnect_delay: Duration::from_millis(50),
        ..Default::default()
    }
}

#[test]
fn first_connection_failure_is_an_error() {
    let port = Master::new().port();
    assert!(matches!(
        Gateway::new("127.0.0.1", port),
        Err(FjageError::ConnectionFailed(_))
    ));
}

#[test]
fn signs_on_with_a_gateway_name_and_its_watch_list() {
    let master = Master::new();
    let gw = Gateway::new("127.0.0.1", master.port()).unwrap();
    let mut peer = master.accept();
    let auth = peer.read();
    assert_eq!(auth["action"], "auth");
    assert!(auth.get("creds").is_none());
    let name = auth["name"].as_str().unwrap();
    let suffix = name.strip_prefix("gateway-").unwrap();
    assert_eq!(suffix.len(), 32);
    assert!(suffix.chars().all(|c| c.is_ascii_hexdigit()));
    assert_eq!(gw.agent_id().name(), name);
    assert_eq!(
        peer.read(),
        json!({"action": "wantsMessagesFor", "agentIDs": [name]})
    );
}

#[test]
fn presents_credentials_when_given() {
    let master = Master::new();
    let port = master.port();
    let opening =
        std::thread::spawn(move || Gateway::with_options("127.0.0.1", port, with_credentials()));
    let mut peer = master.accept();
    let auth = peer.read();
    assert_eq!(auth["creds"], "secret");
    peer.write(json!({"id": auth["id"], "inResponseTo": "auth", "auth": true}));
    assert!(opening.join().unwrap().is_ok());
}

#[test]
fn answers_alive_and_directory_queries_from_the_master() {
    let master = Master::new();
    let (_gw, mut peer, name) = master.connect(Options::default());
    peer.write(json!({"alive": true}));
    assert_eq!(peer.read(), json!({"alive": true}));
    peer.write(json!({"action": "agents", "id": "q1"}));
    let rsp = peer.read();
    assert_eq!(rsp["id"], "q1");
    assert_eq!(rsp["inResponseTo"], "agents");
    assert_eq!(rsp["agentIDs"], json!([name]));
    assert_eq!(rsp["agentTypes"].as_array().unwrap().len(), 1);
    peer.write(json!({"action": "containsAgent", "id": "q2", "agentID": name}));
    assert_eq!(peer.read()["answer"], true);
    peer.write(json!({"action": "containsAgent", "id": "q3", "agentID": "other"}));
    assert_eq!(peer.read()["answer"], false);
    peer.write(json!({"action": "services", "id": "q4"}));
    assert_eq!(peer.read()["services"], json!([]));
    peer.write(json!({"action": "agentsForService", "id": "q5", "service": "s"}));
    assert_eq!(peer.read()["agentIDs"], json!([]));
    peer.write(json!({"action": "agentForService", "id": "q6", "service": "s"}));
    let rsp = peer.read();
    assert_eq!(rsp["id"], "q6");
    assert!(rsp.get("agentID").is_none());
}

#[test]
fn ignores_lines_it_cannot_read() {
    let master = Master::new();
    let (gw, mut peer, _) = master.connect(Options::default());
    peer.stream
        .write_all(
            b"not json\n\n[1,2]\n{\"action\":\"send\"}\n{\"action\":\"send\",\"message\":3}\n",
        )
        .unwrap();
    peer.deliver("X", json!({"msgID": "m"}));
    assert_eq!(gw.receive(2000).unwrap().unwrap().message_id, "m");
}

#[test]
fn send_writes_the_message_with_the_gateway_as_sender() {
    let master = Master::new();
    let (gw, mut peer, name) = master.connect(Options::default());
    let mut req = GetFileReq {
        filename: Some("log.txt".into()),
        ..Default::default()
    };
    req.sent_at = Some(5);
    assert!(!gw.send(&req));
    req.recipient = Some(gw.agent("shell"));
    assert!(gw.send(&req));
    let line = peer.read();
    assert_eq!(line["action"], "send");
    assert_eq!(line["relay"], true);
    assert_eq!(line["message"]["clazz"], "org.arl.fjage.shell.GetFileReq");
    let data = &line["message"]["data"];
    assert_eq!(data["filename"], "log.txt");
    assert_eq!(data["recipient"], "shell");
    assert_eq!(data["sender"], name);
    assert_eq!(data["perf"], "REQUEST");
    assert_eq!(data["msgID"], req.message_id);
    assert!(data.get("sentAt").is_none());
}

#[test]
fn receive_forms() {
    let master = Master::new();
    let (gw, mut peer, _) = master.connect(Options::default());
    assert!(gw.receive(Timeout::NonBlocking).unwrap().is_none());
    assert!(gw.receive(0).unwrap().is_none());

    peer.deliver("com.example.Other", json!({"msgID": "1", "n": 1}));
    peer.deliver(
        "org.arl.fjage.shell.GetFileRsp",
        json!({"msgID": "2", "offset": 10, "inReplyTo": "r2"}),
    );
    peer.deliver(
        "org.arl.fjage.shell.GetFileRsp",
        json!({"msgID": "3", "offset": 20, "inReplyTo": "r3"}),
    );
    peer.deliver("com.example.Other", json!({"msgID": "4", "n": 4}));

    let reply: GetFileRsp = gw.receive_reply("r3", 2000).unwrap().unwrap();
    assert_eq!(reply.offset, 20);
    let typed: GetFileRsp = gw.receive_by_type(2000).unwrap().unwrap();
    assert_eq!(typed.message_id, "2");
    assert!(gw.receive_by_type::<GetFileRsp>(0).unwrap().is_none());
    let picked = gw
        .receive_if(|m: &GenericMessage| m.get_as::<i32>("n") == Some(4), 2000)
        .unwrap()
        .unwrap();
    assert_eq!(picked.message_id, "4");
    assert_eq!(gw.receive(2000).unwrap().unwrap().message_id, "1");
    assert!(gw.receive(0).unwrap().is_none());
}

#[test]
fn receive_times_out() {
    let master = Master::new();
    let (gw, _peer, _) = master.connect(Options::default());
    let start = Instant::now();
    assert!(gw.receive(150).unwrap().is_none());
    assert!(start.elapsed() >= Duration::from_millis(150));
    assert!(start.elapsed() < Duration::from_secs(2));
    gw.set_timeout(Duration::from_millis(100));
    let start = Instant::now();
    assert!(gw.receive(Timeout::Default).unwrap().is_none());
    assert!(start.elapsed() >= Duration::from_millis(100));
}

#[test]
fn received_agent_ids_can_reply() {
    let master = Master::new();
    let (gw, mut peer, _) = master.connect(Options::default());
    peer.deliver("X", json!({"msgID": "1", "sender": "weather"}));
    let msg = gw.receive(2000).unwrap().unwrap();
    let reply = GenericMessage::reply_to(&msg, "Y", Performative::Agree);
    assert!(msg.sender.unwrap().send(&reply));
    let data = &peer.read()["message"]["data"];
    assert_eq!(data["recipient"], "weather");
    assert_eq!(data["inReplyTo"], "1");
    assert!(!AgentID::new("nobody").send(&reply));
}

#[fjage::message("com.example.LinkNtf", perf = Inform)]
struct LinkNtf {
    link: Option<AgentID>,
}

#[test]
fn agent_ids_in_received_fields_can_send() {
    let master = Master::new();
    let (gw, mut peer, _) = master.connect(Options::default());
    let hello = GenericMessage::new("Y", Performative::Inform);

    peer.deliver(
        "com.example.LinkNtf",
        json!({"msgID": "1", "sender": "weather", "link": "modem"}),
    );
    let ntf: LinkNtf = gw.receive_by_type(2000).unwrap().unwrap();
    assert!(ntf.link.unwrap().send(&hello));
    assert_eq!(peer.read()["message"]["data"]["recipient"], "modem");

    peer.deliver(
        "X",
        json!({"msgID": "2", "sender": "weather", "link": "#alerts"}),
    );
    let msg = gw.receive(2000).unwrap().unwrap();
    assert!(msg.get_as::<AgentID>("link").unwrap().send(&hello));
    assert_eq!(peer.read()["message"]["data"]["recipient"], "#alerts");
}

#[test]
fn request_takes_only_its_own_reply() {
    let master = Master::new();
    let (gw, mut peer, name) = master.connect(Options::default());
    let gw = Arc::new(gw);
    let requester = {
        let gw = gw.clone();
        std::thread::spawn(move || {
            let shell = gw.agent("shell");
            let req = GetFileReq {
                filename: Some("a".into()),
                ..Default::default()
            };
            shell.request::<GetFileRsp>(&req, 5000)
        })
    };
    let request = peer.read();
    let id = request["message"]["data"]["msgID"].as_str().unwrap();
    assert_eq!(request["message"]["data"]["recipient"], "shell");
    peer.deliver("com.example.Ntf", json!({"msgID": "n1", "recipient": name}));
    peer.deliver(
        "org.arl.fjage.shell.GetFileRsp",
        json!({"msgID": "r1", "inReplyTo": id, "contents": {"clazz": "[B", "data": "aGk="}}),
    );
    let rsp = requester.join().unwrap().unwrap().unwrap();
    assert_eq!(rsp.contents, Some(b"hi".to_vec()));
    assert_eq!(gw.receive(2000).unwrap().unwrap().message_id, "n1");
}

#[test]
fn request_reports_a_reply_of_another_class() {
    let master = Master::new();
    let (gw, mut peer, _) = master.connect(Options::default());
    let gw = Arc::new(gw);
    let ask = |gw: Arc<Gateway>| {
        std::thread::spawn(move || {
            let req = GetFileReq::default();
            (
                gw.agent("shell").request::<GetFileRsp>(&req, 5000),
                gw.agent("shell").request::<GenericMessage>(&req, 5000),
            )
        })
    };
    let requester = ask(gw.clone());
    for _ in 0..2 {
        let id = peer.read()["message"]["data"]["msgID"]
            .as_str()
            .unwrap()
            .to_string();
        peer.deliver(
            "org.arl.fjage.Message",
            json!({"msgID": "r", "inReplyTo": id, "perf": "REFUSE"}),
        );
    }
    let (typed, generic) = requester.join().unwrap();
    assert!(matches!(typed, Err(FjageError::Protocol(_))));
    assert_eq!(generic.unwrap().unwrap().perf, Some(Performative::Refuse));
    assert!(
        gw.agent("shell")
            .request::<GetFileRsp>(&GetFileReq::default(), 50)
            .unwrap()
            .is_none()
    );
}

#[test]
fn directory_queries() {
    let master = Master::new();
    let options = Options {
        directory_timeout: Duration::from_millis(300),
        ..Default::default()
    };
    let (gw, mut peer, _) = master.connect(options);
    let answers = std::thread::spawn(move || {
        for _ in 0..5 {
            let q = peer.read();
            let mut rsp = json!({"id": q["id"], "inResponseTo": q["action"]});
            match q["action"].as_str().unwrap() {
                "agentForService" => {
                    assert_eq!(q["service"], "shell-service");
                    rsp["agentID"] = json!("shell");
                }
                "agentsForService" => rsp["agentIDs"] = json!(["a", "b"]),
                "agents" => rsp["agentIDs"] = json!(["a", "b", "c"]),
                "services" => rsp["services"] = json!(["s1"]),
                other => panic!("unexpected action {other}"),
            }
            peer.write(rsp);
        }
        peer
    });
    let shell = gw.agent_for_service("shell-service").unwrap().unwrap();
    assert_eq!(shell.name(), "shell");
    assert_eq!(
        gw.agents_for_service("x").unwrap(),
        [AgentID::new("a"), AgentID::new("b")]
    );
    assert_eq!(gw.agents().unwrap().len(), 3);
    assert_eq!(gw.services().unwrap(), ["s1"]);
    assert!(gw.can_locate_agent(&gw.agent("a")).unwrap());
    let mut peer = answers.join().unwrap();

    let nobody = std::thread::spawn(move || {
        let q = peer.read();
        peer.write(json!({"id": q["id"], "inResponseTo": q["action"]}));
        peer
    });
    assert!(
        gw.agent_for_service("nobody-provides-this")
            .unwrap()
            .is_none()
    );
    let _peer = nobody.join().unwrap();

    let start = Instant::now();
    assert!(matches!(
        gw.agent_for_service("unanswered"),
        Err(FjageError::Timeout)
    ));
    assert!(start.elapsed() >= Duration::from_millis(300));
    gw.set_directory_timeout(Duration::from_millis(50));
    assert!(matches!(gw.agents(), Err(FjageError::Timeout)));
    assert!(matches!(
        gw.can_locate_agent(&gw.agent("a")),
        Err(FjageError::Timeout)
    ));
    assert!(start.elapsed() < Duration::from_secs(2));
}

#[test]
fn keeps_only_messages_addressed_to_it_or_to_a_subscribed_topic() {
    let master = Master::new();
    let (gw, mut peer, name) = master.connect(Options::default());
    assert!(gw.subscribe(&gw.topic("news")));
    peer.read();

    peer.deliver(
        "com.example.Ntf",
        json!({"msgID": "1", "recipient": "gateway-other"}),
    );
    peer.deliver(
        "com.example.Ntf",
        json!({"msgID": "2", "recipient": "#weather"}),
    );
    peer.deliver(
        "com.example.Ntf",
        json!({"msgID": "3", "recipient": "#news"}),
    );
    peer.deliver("com.example.Ntf", json!({"msgID": "4", "recipient": name}));

    assert_eq!(gw.receive(2000).unwrap().unwrap().message_id, "3");
    assert_eq!(gw.receive(2000).unwrap().unwrap().message_id, "4");
    assert!(gw.receive(0).unwrap().is_none());
}

#[test]
fn subscriptions_update_the_watch_list() {
    let master = Master::new();
    let (gw, mut peer, name) = master.connect(Options::default());
    assert!(gw.subscribe(&gw.topic("news")));
    assert_eq!(peer.read()["agentIDs"], json!(["#news", name]));
    assert!(gw.subscribe(&gw.agent("weather")));
    assert_eq!(
        peer.read()["agentIDs"],
        json!(["#news", "#weather__ntf", name])
    );
    assert!(gw.unsubscribe(&gw.topic("news")));
    assert_eq!(peer.read()["agentIDs"], json!(["#weather__ntf", name]));
    assert_eq!(
        gw.topic_for_agent(&gw.agent("weather"), Some("data"))
            .name(),
        "weather__data__ntf"
    );
}

#[test]
fn parameters() {
    let master = Master::new();
    let (gw, mut peer, _) = master.connect(Options::default());
    let agent = std::thread::spawn(move || {
        for _ in 0..9 {
            let q = peer.read();
            let data = &q["message"]["data"];
            assert_eq!(q["message"]["clazz"], "org.arl.fjage.param.ParameterReq");
            let mut rsp = json!({"msgID": "p", "inReplyTo": data["msgID"], "perf": "INFORM", "index": data["index"]});
            let mut class_name = "org.arl.fjage.param.ParameterRsp";
            match (
                data["param"].as_str().unwrap_or(""),
                data["index"].as_i64().unwrap(),
            ) {
                ("", -1) => {
                    rsp["param"] = json!("com.example.Params.interval");
                    rsp["value"] = json!(5);
                    rsp["values"] = json!({"com.example.Params.name": "modem", "com.example.Params.unset": null});
                }
                ("", 3) => {}
                ("unset", -1) => {
                    rsp["param"] = json!("com.example.Params.unset");
                    rsp["value"] = Json::Null;
                }
                ("refused", -1) => {
                    class_name = "org.arl.fjage.Message";
                    rsp["perf"] = json!("NOT_UNDERSTOOD");
                }
                ("interval", -1) => {
                    rsp["param"] = json!("com.example.Params.interval");
                    rsp["value"] = data.get("value").cloned().unwrap_or(json!(5));
                }
                ("gains", 2) => {
                    rsp["param"] = json!("gains");
                    rsp["value"] = json!({"clazz": "[F", "data": "AACAPwAAAEA="});
                }
                ("name", -1) => {
                    rsp["param"] = json!("other");
                    rsp["value"] = json!(1);
                    rsp["values"] = json!({"com.example.Params.name": "modem"});
                }
                _ => {}
            }
            peer.deliver(class_name, rsp);
        }
        peer
    });
    let modem = gw.agent("modem");
    assert_eq!(modem.get::<i32>("interval").unwrap(), 5);
    assert_eq!(modem.set("interval", 7).unwrap(), Value::Int(7));
    assert_eq!(
        modem.get_indexed::<Vec<f32>>("gains", 2).unwrap(),
        [1.0, 2.0]
    );
    assert_eq!(modem.get::<String>("name").unwrap(), "modem");
    assert!(matches!(
        modem.get::<i32>("missing"),
        Err(FjageError::ParameterUnavailable(_))
    ));
    assert_eq!(modem.get::<Option<i32>>("unset").unwrap(), None);
    assert!(matches!(
        modem.get::<i32>("refused"),
        Err(FjageError::Protocol(_))
    ));
    let all = modem.get_all().unwrap();
    assert_eq!(all.len(), 3);
    assert_eq!(all["com.example.Params.interval"], Value::Int(5));
    assert_eq!(
        all["com.example.Params.name"],
        Value::String("modem".into())
    );
    assert_eq!(all["com.example.Params.unset"], Value::Null);
    assert_eq!(all.get_as::<i32>("interval"), Some(5));
    assert_eq!(all.key("name"), Some("com.example.Params.name"));
    assert!(all.get("rate").is_none());
    assert!(modem.get_all_indexed(3).unwrap().is_empty());
    let _peer = agent.join().unwrap();
    assert!(matches!(
        modem.get::<String>("interval"),
        Err(FjageError::Timeout)
    ));
}

#[test]
fn close_signs_off_and_wakes_blocked_calls() {
    let master = Master::new();
    let (gw, mut peer, _) = master.connect(Options::default());
    let gw = Arc::new(gw);
    let waiter = {
        let gw = gw.clone();
        std::thread::spawn(move || gw.receive(Timeout::Blocking))
    };
    std::thread::sleep(Duration::from_millis(100));
    gw.close();
    assert!(matches!(
        waiter.join().unwrap(),
        Err(FjageError::GatewayClosed)
    ));
    assert_eq!(peer.read(), json!({"alive": false}));
    assert!(peer.is_closed());
    assert!(matches!(gw.receive(0), Err(FjageError::GatewayClosed)));
    assert!(!gw.agent("a").send(&GenericMessage::default()));
    assert!(matches!(gw.agents(), Err(FjageError::GatewayClosed)));
    assert!(!gw.subscribe(&gw.topic("t")));
    gw.close();
}

#[test]
fn dropping_the_gateway_closes_it() {
    let master = Master::new();
    let (gw, mut peer, _) = master.connect(Options::default());
    let agent = gw.agent("a");
    drop(gw);
    assert_eq!(peer.read(), json!({"alive": false}));
    assert!(peer.is_closed());
    assert!(!agent.send(&GenericMessage::default()));
}

#[test]
fn reconnects_and_sends_what_was_queued() {
    let master = Master::new();
    let (gw, peer, name) = master.connect(quick());
    assert!(gw.subscribe(&gw.topic("news")));
    let gw = Arc::new(gw);
    let waiter = {
        let gw = gw.clone();
        std::thread::spawn(move || gw.receive(Timeout::Blocking))
    };
    drop(peer);
    std::thread::sleep(Duration::from_millis(20));
    let shell = gw.agent("shell");
    for n in 0..3 {
        let mut msg = GenericMessage::default();
        msg.set("n", n);
        assert!(shell.send(&msg));
    }

    let mut peer = master.accept();
    let auth = peer.read();
    assert_eq!(auth["name"], name);
    assert_eq!(peer.read()["agentIDs"], json!(["#news", name]));
    let mut seen = Vec::new();
    while seen.len() < 3 {
        let line = peer.read();
        if line["action"] == "send" {
            seen.push(line["message"]["data"]["n"].as_i64().unwrap());
        }
    }
    assert_eq!(seen, [0, 1, 2]);
    peer.gateway = name;
    peer.deliver("X", json!({"msgID": "after"}));
    assert_eq!(waiter.join().unwrap().unwrap().unwrap().message_id, "after");
}

#[test]
fn a_full_outgoing_queue_refuses_new_messages() {
    let master = Master::new();
    let options = Options {
        send_queue_size: 2,
        reconnect_delay: Duration::from_millis(500),
        ..Default::default()
    };
    let (gw, peer, _) = master.connect(options);
    drop(peer);
    std::thread::sleep(Duration::from_millis(100));
    let shell = gw.agent("shell");
    let numbered = |n: i32| {
        let mut msg = GenericMessage::default();
        msg.set("n", n);
        msg
    };
    assert!(shell.send(&numbered(0)));
    assert!(shell.send(&numbered(1)));
    assert!(!shell.send(&numbered(2)));
    assert!(matches!(
        shell.request::<GenericMessage>(&numbered(3), Timeout::Blocking),
        Ok(None)
    ));
    assert!(matches!(shell.get::<i32>("x"), Err(FjageError::Timeout)));
    gw.set_directory_timeout(Duration::MAX);
    assert!(matches!(gw.agents(), Err(FjageError::Timeout)));
    assert!(gw.subscribe(&gw.topic("news")));

    let mut peer = master.accept();
    let name = peer.sign_on();
    assert_eq!(peer.read()["message"]["data"]["n"], 0);
    assert_eq!(peer.read()["message"]["data"]["n"], 1);
    assert!(gw.drain(1000));
    assert!(shell.send(&numbered(4)));
    assert_eq!(peer.read()["message"]["data"]["n"], 4);
    assert!(name.starts_with("gateway-"));
}

#[test]
fn drain_waits_for_queued_messages_to_be_written() {
    let master = Master::new();
    let (gw, mut peer, _) = master.connect(Options {
        reconnect_delay: Duration::from_millis(500),
        ..Default::default()
    });
    let gw = Arc::new(gw);
    assert!(gw.drain(0));
    let shell = gw.agent("shell");
    assert!(shell.send(&GenericMessage::default()));
    assert!(gw.drain(Timeout::Default));
    assert_eq!(peer.read()["action"], "send");

    drop(peer);
    std::thread::sleep(Duration::from_millis(100));
    assert!(shell.send(&GenericMessage::default()));
    assert!(!gw.drain(0));
    let started = Instant::now();
    assert!(!gw.drain(100));
    assert!(started.elapsed() >= Duration::from_millis(100));
    let waiter = {
        let gw = gw.clone();
        std::thread::spawn(move || gw.drain(5000))
    };
    let mut peer = master.accept();
    peer.sign_on();
    assert_eq!(peer.read()["action"], "send");
    assert!(waiter.join().unwrap());

    drop(peer);
    std::thread::sleep(Duration::from_millis(100));
    assert!(shell.send(&GenericMessage::default()));
    let waiter = {
        let gw = gw.clone();
        std::thread::spawn(move || gw.drain(Timeout::Blocking))
    };
    std::thread::sleep(Duration::from_millis(50));
    gw.close();
    assert!(!waiter.join().unwrap());
    assert!(!gw.drain(0));
}

#[test]
fn close_writes_queued_messages_before_signing_off() {
    let master = Master::new();
    let (gw, mut peer, _) = master.connect(quick());
    let shell = gw.agent("shell");
    for _ in 0..100 {
        assert!(shell.send(&GenericMessage::default()));
    }
    gw.close();
    for _ in 0..100 {
        assert_eq!(peer.read()["action"], "send");
    }
    assert_eq!(peer.read()["alive"], false);
}

#[test]
fn a_lost_connection_closes_the_gateway_when_reconnect_is_off() {
    let master = Master::new();
    let options = Options {
        reconnect: false,
        ..quick()
    };
    let (gw, peer, _) = master.connect(options);
    let gw = Arc::new(gw);
    let waiter = {
        let gw = gw.clone();
        std::thread::spawn(move || gw.receive(5000))
    };
    std::thread::sleep(Duration::from_millis(100));
    drop(peer);
    assert!(matches!(
        waiter.join().unwrap(),
        Err(FjageError::ConnectionLost)
    ));
    assert!(matches!(gw.receive(0), Err(FjageError::GatewayClosed)));
    assert!(matches!(gw.agents(), Err(FjageError::GatewayClosed)));
    assert!(!gw.agent("a").send(&GenericMessage::default()));
}

#[test]
fn waiting_calls_survive_a_reconnect_unless_asked_to_fail_fast() {
    for fail_fast in [false, true] {
        let master = Master::new();
        let (gw, mut peer, _) = master.connect(Options {
            fail_fast,
            ..quick()
        });
        let gw = Arc::new(gw);
        let request = {
            let gw = gw.clone();
            std::thread::spawn(move || {
                gw.agent("a")
                    .request::<GenericMessage>(&GenericMessage::default(), 5000)
            })
        };
        let query = {
            let gw = gw.clone();
            std::thread::spawn(move || gw.services())
        };
        let receive = {
            let gw = gw.clone();
            std::thread::spawn(move || gw.receive(5000))
        };
        let (mut message_id, mut query_id) = (Json::Null, Json::Null);
        while message_id.is_null() || query_id.is_null() {
            let q = peer.read();
            match q["action"].as_str() {
                Some("services") => query_id = q["id"].clone(),
                Some("send") => message_id = q["message"]["data"]["msgID"].clone(),
                _ => {}
            }
        }
        std::thread::sleep(Duration::from_millis(100));
        drop(peer);
        let mut peer = master.accept();
        peer.sign_on();
        peer.deliver("X", json!({"msgID": "after"}));
        assert_eq!(
            receive.join().unwrap().unwrap().unwrap().message_id,
            "after"
        );
        if fail_fast {
            assert!(matches!(
                request.join().unwrap(),
                Err(FjageError::ConnectionLost)
            ));
            assert!(matches!(
                query.join().unwrap(),
                Err(FjageError::ConnectionLost)
            ));
        } else {
            peer.write(json!({"id": query_id, "inResponseTo": "services", "services": ["s1"]}));
            peer.deliver("X", json!({"msgID": "reply", "inReplyTo": message_id}));
            assert_eq!(
                request.join().unwrap().unwrap().unwrap().message_id,
                "reply"
            );
            assert_eq!(query.join().unwrap().unwrap(), ["s1"]);
        }
    }
}

#[test]
fn shutdown_from_the_master_closes_the_gateway_for_good() {
    let master = Master::new();
    let (gw, mut peer, _) = master.connect(quick());
    let gw = Arc::new(gw);
    let waiter = {
        let gw = gw.clone();
        std::thread::spawn(move || gw.receive(5000))
    };
    std::thread::sleep(Duration::from_millis(100));
    peer.write(json!({"action": "shutdown"}));
    assert!(matches!(
        waiter.join().unwrap(),
        Err(FjageError::ConnectionLost)
    ));
    assert!(matches!(gw.receive(0), Err(FjageError::GatewayClosed)));
    master.listener.set_nonblocking(true).unwrap();
    std::thread::sleep(Duration::from_millis(300));
    assert!(master.listener.accept().is_err());
}

#[test]
fn incoming_queue_drops_the_oldest() {
    let master = Master::new();
    let options = Options {
        queue_size: 3,
        ..Default::default()
    };
    let (gw, mut peer, _) = master.connect(options);
    for n in 0..5 {
        peer.deliver("X", json!({"msgID": n.to_string()}));
    }
    peer.deliver("Last", json!({"msgID": "last"}));
    assert!(
        gw.receive_if(|m: &GenericMessage| m.class_name() == "Last", 2000)
            .unwrap()
            .is_some()
    );
    assert_eq!(gw.receive(0).unwrap().unwrap().message_id, "3");
    assert_eq!(gw.receive(0).unwrap().unwrap().message_id, "4");
    assert!(gw.receive(0).unwrap().is_none());
}

#[test]
fn flush_discards_waiting_messages() {
    let master = Master::new();
    let (gw, mut peer, _) = master.connect(Options::default());
    peer.deliver("X", json!({"msgID": "1"}));
    peer.deliver("Last", json!({"msgID": "2"}));
    while gw
        .receive_if(|m: &GenericMessage| m.class_name() == "Last", 2000)
        .unwrap()
        .is_none()
    {}
    gw.flush();
    assert!(gw.receive(0).unwrap().is_none());
}

#[test]
fn many_threads_share_a_gateway() {
    let master = Master::new();
    let (gw, mut peer, _) = master.connect(Options::default());
    let gw = Arc::new(gw);
    let echo = std::thread::spawn(move || {
        for _ in 0..200 {
            let q = peer.read();
            let data = &q["message"]["data"];
            peer.deliver(
                "Echo",
                json!({"msgID": "e", "inReplyTo": data["msgID"], "n": data["n"]}),
            );
        }
    });
    let workers: Vec<_> = (0..8)
        .map(|w| {
            let gw = gw.clone();
            std::thread::spawn(move || {
                for i in 0..25 {
                    let mut msg = GenericMessage::default();
                    msg.set("n", w * 100 + i);
                    let rsp: GenericMessage =
                        gw.agent("echo").request(&msg, 5000).unwrap().unwrap();
                    assert_eq!(rsp.get_as::<i32>("n"), Some(w * 100 + i));
                }
            })
        })
        .collect();
    for worker in workers {
        worker.join().unwrap();
    }
    echo.join().unwrap();
    assert!(gw.receive(0).unwrap().is_none());
}

fn with_credentials() -> Options {
    Options {
        credentials: Some("secret".into()),
        ..Default::default()
    }
}

#[test]
fn refused_credentials_fail_the_connection() {
    let master = Master::new();
    let port = master.port();
    let opening =
        std::thread::spawn(move || Gateway::with_options("127.0.0.1", port, with_credentials()));
    let mut peer = master.accept();
    let auth = peer.read();
    peer.write(json!({"id": auth["id"], "inResponseTo": "auth", "auth": false}));
    assert!(matches!(
        opening.join().unwrap(),
        Err(FjageError::ConnectionFailed(e)) if e.kind() == std::io::ErrorKind::PermissionDenied
    ));
}

#[test]
fn a_dropped_connection_before_the_verdict_fails_the_connection() {
    let master = Master::new();
    let port = master.port();
    let opening =
        std::thread::spawn(move || Gateway::with_options("127.0.0.1", port, with_credentials()));
    let mut peer = master.accept();
    peer.read();
    drop(peer);
    assert!(matches!(
        opening.join().unwrap(),
        Err(FjageError::ConnectionFailed(e)) if e.kind() == std::io::ErrorKind::ConnectionAborted
    ));
}

/// Connects a gateway that presents credentials, which the master accepts.
fn connect_with_credentials(master: &Master) -> (Gateway, Peer) {
    let port = master.port();
    let options = Options {
        credentials: Some("secret".into()),
        ..quick()
    };
    let opening = std::thread::spawn(move || Gateway::with_options("127.0.0.1", port, options));
    let mut peer = master.accept();
    let auth = peer.read();
    peer.write(json!({"id": auth["id"], "inResponseTo": "auth", "auth": true}));
    peer.read();
    (opening.join().unwrap().unwrap(), peer)
}

#[test]
fn credentials_refused_on_reconnecting_close_the_gateway() {
    let master = Master::new();
    let (gw, peer) = connect_with_credentials(&master);
    let gw = Arc::new(gw);
    let waiting = {
        let gw = gw.clone();
        std::thread::spawn(move || gw.receive(5000))
    };
    std::thread::sleep(Duration::from_millis(100));
    drop(peer);
    let mut peer = master.accept();
    let auth = peer.read();
    assert_eq!(auth["creds"], "secret");
    peer.write(json!({"id": auth["id"], "inResponseTo": "auth", "auth": false}));

    assert!(matches!(
        waiting.join().unwrap(),
        Err(FjageError::AuthFailure(_))
    ));
    assert!(matches!(gw.agents(), Err(FjageError::AuthFailure(_))));
    assert!(matches!(gw.receive(0), Err(FjageError::AuthFailure(_))));
    let shell = gw.agent("shell");
    assert!(matches!(
        shell.request::<GenericMessage>(&GenericMessage::default(), 100),
        Err(FjageError::AuthFailure(_))
    ));
    assert!(matches!(
        shell.get::<i32>("x"),
        Err(FjageError::AuthFailure(_))
    ));
    assert!(!shell.send(&GenericMessage::default()));
    assert!((0..4).any(|_| peer.is_closed()));
}

#[test]
fn a_denied_query_is_an_error() {
    let master = Master::new();
    let (gw, mut peer, _) = master.connect(Options::default());
    let asking = std::thread::spawn(move || (gw.agents(), gw));
    let query = peer.read();
    peer.write(json!({"id": query["id"], "inResponseTo": "agents", "auth": false}));
    let (answer, _gw) = asking.join().unwrap();
    assert!(matches!(answer, Err(FjageError::AuthFailure(_))));
}

#[test]
fn a_denied_request_fails_at_once() {
    let master = Master::new();
    let (gw, mut peer, _) = master.connect(Options::default());
    let asking = std::thread::spawn(move || {
        let start = Instant::now();
        let reply = gw
            .agent("shell")
            .request::<GenericMessage>(&GenericMessage::default(), 5000);
        (reply, start.elapsed(), gw)
    });
    let request = peer.read();
    assert_eq!(request["id"], request["message"]["data"]["msgID"]);
    peer.write(json!({"id": request["id"], "inResponseTo": "send", "auth": false}));
    let (reply, waited, _gw) = asking.join().unwrap();
    assert!(matches!(reply, Err(FjageError::AuthFailure(_))));
    assert!(waited < Duration::from_secs(2));
}

#[test]
fn an_answer_to_another_query_is_an_error() {
    let master = Master::new();
    let (gw, mut peer, _) = master.connect(Options::default());
    let asking = std::thread::spawn(move || (gw.agents(), gw));
    let query = peer.read();
    peer.write(json!({"id": query["id"], "inResponseTo": "services", "services": []}));
    let (answer, _gw) = asking.join().unwrap();
    assert!(matches!(answer, Err(FjageError::Protocol(_))));
}

#[test]
fn a_request_gets_its_reply_ahead_of_a_waiting_receive() {
    let master = Master::new();
    let (gw, mut peer, _) = master.connect(Options::default());
    let gw = Arc::new(gw);
    let receiving = {
        let gw = gw.clone();
        std::thread::spawn(move || gw.receive(2000))
    };
    std::thread::sleep(Duration::from_millis(100));
    let requesting = {
        let gw = gw.clone();
        std::thread::spawn(move || {
            gw.agent("a")
                .request::<GenericMessage>(&GenericMessage::default(), 2000)
        })
    };
    let request = peer.read();
    let id = request["message"]["data"]["msgID"].clone();
    peer.deliver("X", json!({"msgID": "first", "inReplyTo": id}));
    peer.deliver("X", json!({"msgID": "second", "inReplyTo": id}));
    assert_eq!(
        requesting.join().unwrap().unwrap().unwrap().message_id,
        "first"
    );
    assert_eq!(
        receiving.join().unwrap().unwrap().unwrap().message_id,
        "second"
    );
}

#[test]
fn a_reply_that_arrived_before_the_connection_was_lost_is_returned() {
    let master = Master::new();
    for _ in 0..20 {
        let (gw, mut peer, _) = master.connect(Options {
            fail_fast: true,
            reconnect: false,
            ..quick()
        });
        let requesting = std::thread::spawn(move || {
            gw.agent("a")
                .request::<GenericMessage>(&GenericMessage::default(), 5000)
        });
        let request = peer.read();
        peer.deliver(
            "X",
            json!({"msgID": "reply", "inReplyTo": request["message"]["data"]["msgID"]}),
        );
        drop(peer);
        assert_eq!(
            requesting.join().unwrap().unwrap().unwrap().message_id,
            "reply"
        );
    }
}

#[test]
fn a_request_that_was_sent_reports_a_connection_lost_for_good() {
    let master = Master::new();
    let (gw, mut peer, _) = master.connect(Options {
        reconnect: false,
        ..quick()
    });
    let requesting = std::thread::spawn(move || {
        gw.agent("a")
            .request::<GenericMessage>(&GenericMessage::default(), 5000)
    });
    peer.read();
    drop(peer);
    assert!(matches!(
        requesting.join().unwrap(),
        Err(FjageError::ConnectionLost)
    ));
}

#[test]
fn a_filter_sees_each_message_once() {
    let master = Master::new();
    let (gw, mut peer, _) = master.connect(Options::default());
    peer.deliver("X", json!({"msgID": "a"}));
    peer.deliver("X", json!({"msgID": "b"}));
    while gw.receive_by_type::<GetFileRsp>(50).unwrap().is_some() {}
    std::thread::sleep(Duration::from_millis(100));
    let seen = std::sync::Mutex::new(Vec::new());
    let found = std::thread::scope(|scope| {
        let receiving = scope.spawn(|| {
            gw.receive_if(
                |m: &GenericMessage| {
                    seen.lock().unwrap().push(m.message_id.clone());
                    m.message_id == "d"
                },
                5000,
            )
        });
        std::thread::sleep(Duration::from_millis(100));
        peer.deliver("X", json!({"msgID": "c"}));
        std::thread::sleep(Duration::from_millis(100));
        peer.deliver("X", json!({"msgID": "d"}));
        receiving.join().unwrap()
    });
    assert_eq!(found.unwrap().unwrap().message_id, "d");
    assert_eq!(*seen.lock().unwrap(), ["a", "b", "c", "d"]);
    assert_eq!(gw.receive(0).unwrap().unwrap().message_id, "a");
}

#[test]
fn an_agent_id_that_is_not_from_a_gateway_cannot_reach_an_agent() {
    let nobody = AgentID::new("nobody");
    assert!(!nobody.send(&GenericMessage::default()));
    assert!(matches!(
        nobody.request::<GenericMessage>(&GenericMessage::default(), 100),
        Err(FjageError::InvalidArgument(_))
    ));
    assert!(matches!(
        nobody.get::<i32>("x"),
        Err(FjageError::InvalidArgument(_))
    ));
    assert!(matches!(
        nobody.set("x", 1),
        Err(FjageError::InvalidArgument(_))
    ));

    let master = Master::new();
    let (gw, _peer, _) = master.connect(Options::default());
    let agent = gw.agent("a");
    drop(gw);
    assert!(matches!(
        agent.request::<GenericMessage>(&GenericMessage::default(), 100),
        Err(FjageError::GatewayClosed)
    ));
}

#[test]
fn a_parameter_cannot_be_set_to_a_number_that_is_not_finite() {
    let master = Master::new();
    let (gw, _peer, _) = master.connect(Options::default());
    let agent = gw.agent("a");
    for value in [f64::NAN, f64::INFINITY, f64::NEG_INFINITY] {
        assert!(matches!(
            agent.set("gain", value),
            Err(FjageError::InvalidArgument(_))
        ));
    }
    assert!(matches!(
        agent.set("gain", fjage::Value::Null),
        Err(FjageError::InvalidArgument(_))
    ));
}

#[test]
fn unsubscribe_reports_whether_there_was_a_subscription() {
    let master = Master::new();
    let (gw, _peer, _) = master.connect(Options::default());
    let news = gw.topic("news");
    assert!(!gw.unsubscribe(&news));
    assert!(gw.subscribe(&news));
    assert!(gw.unsubscribe(&news));
    assert!(!gw.unsubscribe(&news));
    gw.close();
    assert!(!gw.subscribe(&news));
    assert!(!gw.unsubscribe(&news));
}

#[fjage::message("com.example.RouteNtf", perf = Inform)]
struct RouteNtf {
    #[list]
    hops: Option<Vec<i32>>,
    #[list]
    times: Vec<i64>,
    #[list]
    #[name("gains")]
    gain: Vec<f32>,
    #[list]
    location: Option<Vec<f64>>,
    #[list]
    empty: Vec<f64>,
    packed: Vec<i32>,
}

#[test]
fn a_list_field_is_sent_as_a_plain_array_and_read_in_both_forms() {
    let master = Master::new();
    let (gw, mut peer, _) = master.connect(Options::default());
    let ntf = RouteNtf {
        hops: Some(vec![1, 2, 3]),
        times: vec![i64::MAX],
        gain: vec![0.5, f32::NAN],
        location: Some(vec![1.25, -2.5]),
        packed: vec![1, 2],
        ..Default::default()
    };
    assert!(gw.agent("a").send(&ntf));
    let sent = peer.read()["message"]["data"].clone();
    assert_eq!(sent["hops"], json!([1, 2, 3]));
    assert_eq!(sent["times"], json!([i64::MAX]));
    assert_eq!(sent["gains"], json!([0.5, null]));
    assert_eq!(sent["location"], json!([1.25, -2.5]));
    assert_eq!(sent["empty"], json!([]));
    assert_eq!(sent["packed"]["clazz"], "[I");

    assert!(gw.agent("a").send(&RouteNtf::default()));
    assert!(peer.read()["message"]["data"].get("hops").is_none());

    peer.deliver(
        "com.example.RouteNtf",
        json!({"hops": {"clazz": "[I", "data": "AQAAAAIAAAA="}, "location": [1.5, 2.5]}),
    );
    let back: RouteNtf = gw.receive_by_type(2000).unwrap().unwrap();
    assert_eq!(back.hops, Some(vec![1, 2]));
    assert_eq!(back.location, Some(vec![1.5, 2.5]));
}

#[test]
fn reads_infinite_numbers_as_java_writes_them() {
    let master = Master::new();
    let (gw, mut peer, name) = master.connect(Options::default());
    let line = format!(
        r#"{{"action":"send","message":{{"clazz":"Limits","data":{{"recipient":"{name}","msgID":"m","high":Infinity,"low":-Infinity,"none":NaN,"text":"Infinity and NaN"}}}}}}"#
    );
    peer.stream
        .write_all(format!("{line}\n").as_bytes())
        .unwrap();
    let msg = gw.receive(2000).unwrap().unwrap();
    assert_eq!(msg.get_as::<f64>("high"), Some(f64::INFINITY));
    assert_eq!(msg.get_as::<f64>("low"), Some(f64::NEG_INFINITY));
    assert_eq!(msg.get("none"), None);
    assert_eq!(
        msg.get_as::<String>("text").as_deref(),
        Some("Infinity and NaN")
    );
}

#[test]
fn send_does_not_wait_for_a_master_that_stops_reading() {
    let master = Master::new();
    let options = Options {
        connect_timeout: Duration::from_secs(2),
        reconnect: false,
        ..Default::default()
    };
    let (gw, _peer, _) = master.connect(options);
    let mut msg = GenericMessage::default();
    msg.recipient = Some(gw.agent("bob"));
    msg.set("data", vec![0u8; 200_000]);
    let start = Instant::now();
    for _ in 0..40 {
        gw.send(&msg);
    }
    assert!(start.elapsed() < Duration::from_millis(1000));
    let start = Instant::now();
    assert!(gw.receive(100).unwrap().is_none());
    assert!(start.elapsed() < Duration::from_millis(500));
}

#[test]
fn messages_sent_just_before_closing_still_go_out() {
    let master = Master::new();
    let (gw, mut peer, _) = master.connect(Options::default());
    let mut msg = GenericMessage::default();
    msg.recipient = Some(gw.agent("bob"));
    for n in 0..50 {
        msg.set("n", n);
        assert!(gw.send(&msg));
    }
    gw.close();
    for n in 0..50 {
        assert_eq!(peer.read()["message"]["data"]["n"], n);
    }
    assert_eq!(peer.read(), json!({"alive": false}));
    assert!(peer.is_closed());
}

fn large_message(gw: &Gateway) -> GenericMessage {
    let mut msg = GenericMessage::default();
    msg.recipient = Some(gw.agent("bob"));
    msg.set("data", vec![0u8; 200_000]);
    msg
}

#[test]
fn close_waits_until_the_last_messages_are_written() {
    let master = Master::new();
    let (gw, mut peer, _) = master.connect(Options::default());
    let mut msg = large_message(&gw);
    for n in 0..20 {
        msg.set("n", n);
        assert!(gw.send(&msg));
    }
    let reading = std::thread::spawn(move || {
        std::thread::sleep(Duration::from_millis(300));
        for n in 0..20 {
            assert_eq!(peer.read()["message"]["data"]["n"], n);
        }
        assert_eq!(peer.read(), json!({"alive": false}));
    });
    let start = Instant::now();
    gw.close();
    assert!(start.elapsed() >= Duration::from_millis(250));
    reading.join().unwrap();
}

#[test]
fn close_gives_up_on_a_master_that_stops_reading() {
    let master = Master::new();
    let options = Options {
        connect_timeout: Duration::from_millis(300),
        reconnect: false,
        ..Default::default()
    };
    let (gw, _peer, _) = master.connect(options);
    let msg = large_message(&gw);
    for _ in 0..20 {
        gw.send(&msg);
    }
    let start = Instant::now();
    gw.close();
    assert!(start.elapsed() < Duration::from_secs(2));
    let start = Instant::now();
    gw.close();
    assert!(start.elapsed() < Duration::from_millis(100));
}

#[test]
fn a_timeout_too_long_to_count_means_no_limit() {
    let master = Master::new();
    let options = Options {
        timeout: Duration::MAX,
        directory_timeout: Duration::MAX,
        ..Default::default()
    };
    let (gw, mut peer, _) = master.connect(options);
    let asking = std::thread::spawn(move || (gw.services(), gw));
    let query = peer.read();
    peer.write(json!({"id": query["id"], "inResponseTo": "services", "services": ["a"]}));
    let (answer, gw) = asking.join().unwrap();
    assert_eq!(answer.unwrap(), ["a"]);
    gw.close();
    assert!(matches!(
        gw.agent("a").get::<i32>("x"),
        Err(FjageError::GatewayClosed)
    ));
}

#[test]
fn a_zero_reconnect_delay_is_refused() {
    let master = Master::new();
    let options = Options {
        reconnect_delay: Duration::ZERO,
        ..Default::default()
    };
    assert!(matches!(
        Gateway::with_options("127.0.0.1", master.port(), options),
        Err(FjageError::InvalidArgument(_))
    ));
}
