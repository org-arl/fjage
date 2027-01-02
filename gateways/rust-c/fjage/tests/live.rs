//! Tests against a real fjåge master container.
//!
//! They run only when the environment variable `FJAGE_TEST_PORT` gives the
//! port of a container started by the Gradle test `fjagersTest`, which holds
//! the agents these tests talk to.

use fjage::messages::{
    DeleteFileReq, GetFileReq, GetFileRsp, ParameterReq, ParameterRsp, PutFileReq, ShellExecReq,
};
use fjage::{
    AgentID, Complex, DoubleArray, FjageError, FloatArray, FromValue, Gateway, GenericMessage,
    Message, Performative, Timeout, Value,
};
use std::time::Duration;

const TEST_SERVICE: &str = "org.arl.fjage.test.Services.TEST";

#[fjage::message("org.arl.fjage.test.SendMsgReq", perf = Request)]
struct SendMsgReq {
    num: i32,
    r#type: i32,
}

#[fjage::message("org.arl.fjage.test.SendMsgRsp", perf = Inform)]
struct SendMsgRsp {
    id: i32,
    r#type: i32,
}

#[fjage::message("org.arl.fjage.test.TestCompleteNtf", perf = Inform)]
struct TestCompleteNtf {
    status: bool,
    trace: Option<String>,
    r#type: Option<String>,
}

fn gateway() -> Option<Gateway> {
    let port = std::env::var("FJAGE_TEST_PORT")
        .ok()?
        .parse()
        .expect("FJAGE_TEST_PORT must be a port number");
    Some(Gateway::new("localhost", port).expect("could not connect to the test container"))
}

macro_rules! gateway_or_skip {
    () => {
        match gateway() {
            Some(gw) => gw,
            None => {
                eprintln!("skipped: FJAGE_TEST_PORT is not set");
                return;
            }
        }
    };
}

fn names(agents: &[AgentID]) -> Vec<&str> {
    agents.iter().map(AgentID::name).collect()
}

#[test]
fn directory() {
    let gw = gateway_or_skip!();
    let agents = gw.agents().unwrap();
    for name in ["shell", "echo", "S", "pub", "test", gw.agent_id().name()] {
        assert!(
            names(&agents).contains(&name),
            "{name} is not in {agents:?}"
        );
    }
    assert!(gw.can_locate_agent(&gw.agent("shell")).unwrap());
    assert!(!gw.can_locate_agent(&gw.agent("nobody")).unwrap());

    let services = gw.services().unwrap();
    assert!(services.iter().any(|s| s == TEST_SERVICE), "{services:?}");
    assert!(
        services.iter().any(|s| s == fjage::services::SHELL),
        "{services:?}"
    );

    assert_eq!(
        gw.agent_for_service(fjage::services::SHELL)
            .unwrap()
            .unwrap()
            .name(),
        "shell"
    );
    assert!(gw.agent_for_service("no.such.Service").unwrap().is_none());
    let mut providers = gw.agents_for_service(TEST_SERVICE).unwrap();
    providers.sort_by(|a, b| a.name().cmp(b.name()));
    assert_eq!(names(&providers), ["S", "echo"]);
    assert!(gw.agents_for_service("no.such.Service").unwrap().is_empty());
}

#[test]
fn two_gateways_see_each_other() {
    let first = gateway_or_skip!();
    let second = gateway().unwrap();
    assert_ne!(first.agent_id(), second.agent_id());
    // the master answers a connection in order, so this answer means it knows the second gateway
    second.services().unwrap();

    let mut msg = GenericMessage::default();
    msg.set("text", "hello");
    msg.set("samples", vec![1.5f32, -2.5]);
    msg.set("counts", vec![1i64, 2, 3]);
    assert!(first.agent(second.agent_id().name()).send(&msg));
    let got = second
        .receive(5000)
        .unwrap()
        .expect("no message from the other gateway");
    assert_eq!(got.sender.as_ref(), Some(first.agent_id()));
    assert_eq!(got.get_as::<String>("text").as_deref(), Some("hello"));
    assert_eq!(got.get_as::<Vec<f32>>("samples"), Some(vec![1.5, -2.5]));
    assert_eq!(got.get_as::<Vec<i64>>("counts"), Some(vec![1, 2, 3]));
}

#[test]
fn shell_commands_and_files() {
    let gw = gateway_or_skip!();
    let shell = gw
        .agent_for_service(fjage::services::SHELL)
        .unwrap()
        .unwrap();

    let exec = ShellExecReq {
        command: Some("ps".into()),
        ..Default::default()
    };
    let rsp: GenericMessage = shell
        .request(&exec, 5000)
        .unwrap()
        .expect("no reply to ShellExecReq");
    assert_eq!(rsp.perf, Some(Performative::Agree));
    assert_eq!(rsp.in_reply_to.as_deref(), Some(exec.message_id.as_str()));

    let dir = std::env::temp_dir();
    let path = dir.join(format!("fjage-rust-test-{}.bin", std::process::id()));
    let filename = path.to_str().unwrap().to_string();
    let contents: Vec<u8> = (0..=255).collect();

    let put = PutFileReq {
        filename: Some(filename.clone()),
        contents: Some(contents.clone()),
        ..Default::default()
    };
    let rsp: GenericMessage = shell
        .request(&put, 5000)
        .unwrap()
        .expect("no reply to PutFileReq");
    assert_eq!(rsp.perf, Some(Performative::Agree));
    assert_eq!(std::fs::read(&path).unwrap(), contents);

    let get = GetFileReq {
        filename: Some(filename.clone()),
        ..Default::default()
    };
    let rsp: GetFileRsp = shell
        .request(&get, 5000)
        .unwrap()
        .expect("no reply to GetFileReq");
    assert_eq!(rsp.contents.as_deref(), Some(contents.as_slice()));
    assert_eq!(rsp.filename.as_deref(), Some(filename.as_str()));
    assert!(!rsp.directory);
    assert_eq!(rsp.perf, Some(Performative::Inform));

    let part = GetFileReq {
        filename: Some(filename.clone()),
        offset: 5,
        length: 4,
        ..Default::default()
    };
    let rsp: GetFileRsp = shell.request(&part, 5000).unwrap().unwrap();
    assert_eq!(rsp.offset, 5);
    assert_eq!(rsp.contents, Some(vec![5, 6, 7, 8]));

    let listing = GetFileReq {
        filename: Some(dir.to_str().unwrap().to_string()),
        ..Default::default()
    };
    let rsp: GetFileRsp = shell.request(&listing, 5000).unwrap().unwrap();
    assert!(rsp.directory);
    let text = String::from_utf8(rsp.contents.unwrap()).unwrap();
    assert!(text.contains(path.file_name().unwrap().to_str().unwrap()));

    let delete = DeleteFileReq {
        filename: Some(filename.clone()),
        ..Default::default()
    };
    let rsp: GenericMessage = shell.request(&delete, 5000).unwrap().unwrap();
    assert_eq!(rsp.perf, Some(Performative::Agree));
    assert!(!path.exists());

    let missing = shell.request::<GetFileRsp>(&get, 5000);
    assert!(
        matches!(missing, Err(FjageError::Protocol(_))),
        "{missing:?}"
    );
}

#[fjage::enumeration]
enum Priority {
    Normal,
    High,
}

#[fjage::enumeration("org.arl.fjage.test.Mode")]
enum Mode {
    Idle,
    Active,
}

#[fjage::message("org.arl.fjage.test.StatusNtf", perf = Inform)]
struct StatusNtf {
    count: i32,
    priority: Option<Priority>,
    #[default(Some(Mode::Idle))]
    mode: Option<Mode>,
    link: Option<AgentID>,
    armed: Option<bool>,
    #[default(Some(3))]
    retries: Option<i32>,
    timeout: Option<i64>,
}

#[test]
fn enums_and_optional_fields() {
    let first = gateway_or_skip!();
    let second = gateway().unwrap();
    second.services().unwrap();
    let to_second = first.agent(second.agent_id().name());

    let sent = StatusNtf {
        count: 1,
        priority: Some(Priority::High),
        mode: Some(Mode::Active),
        link: Some(first.agent_id().clone()),
        armed: Some(false),
        retries: Some(7),
        timeout: Some(1234567890123),
        ..Default::default()
    };
    assert!(to_second.send(&sent));
    let got: StatusNtf = second.receive_by_type(5000).unwrap().unwrap();
    assert_eq!(got.priority, Some(Priority::High));
    assert_eq!(got.mode, Some(Mode::Active));
    assert_eq!(got.armed, Some(false));
    assert_eq!(got.retries, Some(7));
    assert_eq!(got.timeout, Some(1234567890123));
    assert!(got.link.unwrap().send(&StatusNtf::default()));
    let back: StatusNtf = first.receive_by_type(5000).unwrap().unwrap();
    assert_eq!((back.mode, back.retries), (Some(Mode::Idle), Some(3)));

    let bare = StatusNtf {
        count: 2,
        mode: None,
        retries: None,
        ..Default::default()
    };
    assert!(to_second.send(&bare));
    let got: StatusNtf = second.receive_by_type(5000).unwrap().unwrap();
    assert_eq!(got.count, 2);
    assert_eq!((got.priority, got.mode, got.link), (None, None, None));
    assert_eq!((got.armed, got.retries, got.timeout), (None, None, None));
}

#[fjage::message("org.arl.fjage.test.SignalNtf", perf = Inform)]
struct SignalNtf {
    signal: Option<FloatArray>,
    wide: Option<DoubleArray>,
}

#[fjage::message("org.arl.fjage.test.SignalNtf", perf = Inform)]
struct RealSignalNtf {
    signal: Option<Vec<f32>>,
}

#[test]
fn complex_arrays() {
    let first = gateway_or_skip!();
    let second = gateway().unwrap();
    second.services().unwrap();
    let to_second = first.agent(second.agent_id().name());

    let complex = vec![Complex::new(1.0, 2.0), Complex::new(3.0, 4.0)];
    let sent = SignalNtf {
        signal: Some(FloatArray::Complex(complex.clone())),
        wide: Some(DoubleArray::Real(vec![5.0, 6.0])),
        ..Default::default()
    };
    assert!(to_second.send(&sent));
    let got: SignalNtf = second.receive_by_type(5000).unwrap().unwrap();
    assert_eq!(got.signal, Some(FloatArray::Complex(complex)));
    assert_eq!(got.wide, Some(DoubleArray::Real(vec![5.0, 6.0])));

    assert!(to_second.send(&sent));
    let got: RealSignalNtf = second.receive_by_type(5000).unwrap().unwrap();
    assert_eq!(got.signal, None);

    let real = SignalNtf {
        signal: Some(FloatArray::Real(vec![7.0, 8.0])),
        ..Default::default()
    };
    assert!(to_second.send(&real));
    let got: RealSignalNtf = second.receive_by_type(5000).unwrap().unwrap();
    assert_eq!(got.signal, Some(vec![7.0, 8.0]));
}

#[fjage::message("org.arl.fjage.test.ListsMsg", perf = Request)]
struct ListsMsg {
    #[list]
    hops: Option<Vec<i32>>,
    #[list]
    times: Option<Vec<i64>>,
    #[list]
    gains: Option<Vec<f32>>,
    #[list]
    location: Option<Vec<f64>>,
    summary: Option<String>,
}

#[test]
fn lists_reach_java_fields_that_are_not_primitive_arrays() {
    let gw = gateway_or_skip!();
    let req = ListsMsg {
        hops: Some(vec![1, 2, 3]),
        times: Some(vec![5_000_000_000]),
        gains: Some(vec![0.5, 1.5]),
        location: Some(vec![1.25, -2.5]),
        ..Default::default()
    };
    let rsp: ListsMsg = gw.agent("lists").request(&req, 5000).unwrap().unwrap();
    assert_eq!(
        rsp.summary.as_deref(),
        Some("[1, 2, 3] [5000000000] [0.5, 1.5] [1.25, -2.5]")
    );
    assert_eq!(rsp.hops, req.hops);
    assert_eq!(rsp.times, req.times);
    assert_eq!(rsp.gains, req.gains);
    assert_eq!(rsp.location, req.location);

    let unknown = ListsMsg {
        gains: Some(vec![f32::NAN, 1.5]),
        location: Some(vec![1.25, f64::NAN, -2.5]),
        ..Default::default()
    };
    let rsp: ListsMsg = gw.agent("lists").request(&unknown, 5000).unwrap().unwrap();
    assert_eq!(
        rsp.summary.as_deref(),
        Some("null null [null, 1.5] [1.25, null, -2.5]")
    );
    let gains = rsp.gains.unwrap();
    assert!(gains.len() == 2 && gains[0].is_nan() && gains[1] == 1.5);
    let location = rsp.location.unwrap();
    assert!(location.len() == 3 && location[1].is_nan());
    assert_eq!((location[0], location[2]), (1.25, -2.5));

    let empty = ListsMsg {
        hops: Some(Vec::new()),
        ..Default::default()
    };
    let rsp: ListsMsg = gw.agent("lists").request(&empty, 5000).unwrap().unwrap();
    assert_eq!(rsp.summary.as_deref(), Some("[] null null null"));
}

#[test]
fn enum_parameters() {
    let gw = gateway_or_skip!();
    let agent = gw.agent("mode");
    assert_eq!(agent.get::<String>("priority").unwrap(), "NORMAL");
    assert_eq!(agent.get::<Priority>("priority").unwrap(), Priority::Normal);
    assert_eq!(
        agent.get::<String>("mode").unwrap(),
        "org.arl.fjage.test.Mode.IDLE"
    );
    assert_eq!(agent.get::<Mode>("mode").unwrap(), Mode::Idle);

    let untyped = agent.get::<Value>("priority").unwrap();
    let Value::Map(pair) = &untyped else {
        panic!("an enum value arrives with its class name, but this is {untyped:?}");
    };
    assert_eq!(
        pair.get("clazz"),
        Some(&Value::from("org.arl.fjage.test.Priority"))
    );
    assert_eq!(pair.get("data"), Some(&Value::from("NORMAL")));
    let reported = agent.set("priority", untyped).unwrap();
    assert_eq!(String::from_value(&reported), Some("NORMAL".to_string()));
}

#[test]
fn parameters() {
    let gw = gateway_or_skip!();
    let server = gw.agent("S");

    assert_eq!(server.get::<i32>("y").unwrap(), 2);
    assert_eq!(server.get::<f64>("y").unwrap(), 2.0);
    assert_eq!(server.get::<String>("s").unwrap(), "xxx");
    assert!(matches!(
        server.get::<i32>("s"),
        Err(FjageError::Protocol(_))
    ));
    assert!(matches!(
        server.get::<i32>("k"),
        Err(FjageError::ParameterUnavailable(_))
    ));

    assert_eq!(server.get_indexed::<i32>("z", 1).unwrap(), 4);
    assert_eq!(server.get_indexed::<f32>("y", 1).unwrap(), 3.0);
    assert_eq!(server.get_indexed::<String>("s", 1).unwrap(), "yyy");
    assert_eq!(server.set_indexed("z", 1, 42).unwrap(), Value::Int(42));
    assert_eq!(server.get_indexed::<i32>("z", 1).unwrap(), 42);
    assert_eq!(server.set_indexed("z", 1, 4).unwrap(), Value::Int(4));
    assert!(matches!(
        server.get_indexed::<i32>("k", 1),
        Err(FjageError::ParameterUnavailable(_))
    ));

    assert_eq!(server.get::<f32>("b").unwrap(), 42.0);
    assert_eq!(server.set("b", -32.876).unwrap(), Value::Float(-32.876));
    assert_eq!(server.set("b", 42.0).unwrap(), Value::Float(42.0));
    assert!(matches!(
        server.set("k", 1),
        Err(FjageError::ParameterUnavailable(_))
    ));

    let all = ParameterReq::default();
    let rsp: ParameterRsp = server
        .request(&all, Timeout::Default)
        .unwrap()
        .expect("no reply to ParameterReq");
    let mut values = rsp.values.unwrap_or_default();
    if let Some(param) = rsp.param {
        values.insert(param, rsp.value);
    }
    let short: Vec<&str> = values
        .keys()
        .map(|k| k.rsplit('.').next().unwrap())
        .collect();
    for name in ["a", "b", "s", "y", "z"] {
        assert!(short.contains(&name), "{name} is not in {short:?}");
    }
}

#[test]
fn custom_messages_and_replies() {
    let gw = gateway_or_skip!();
    let echo = gw.agent("echo");
    let req = SendMsgReq {
        num: 3,
        r#type: 7,
        ..Default::default()
    };
    let agree: GenericMessage = echo
        .request(&req, 5000)
        .unwrap()
        .expect("no reply to SendMsgReq");
    assert_eq!(agree.perf, Some(Performative::Agree));
    assert_eq!(agree.class_name(), "org.arl.fjage.Message");

    let mut ids = Vec::new();
    for _ in 0..3 {
        let rsp: SendMsgRsp = gw
            .receive_by_type(5000)
            .unwrap()
            .expect("missing SendMsgRsp");
        assert_eq!(rsp.r#type, 7);
        assert_eq!(rsp.in_reply_to.as_deref(), Some(req.message_id.as_str()));
        assert_eq!(rsp.sender.as_ref().map(AgentID::name), Some("echo"));
        ids.push(rsp.id);
    }
    assert_eq!(ids, [1, 2, 3]);
    assert!(gw.receive(200).unwrap().is_none());

    let req = SendMsgReq {
        num: 2,
        ..Default::default()
    };
    assert!(echo.send(&req));
    let second: SendMsgRsp = gw
        .receive_if(|m: &SendMsgRsp| m.id == 2, 5000)
        .unwrap()
        .expect("missing second reply");
    assert_eq!(second.id, 2);
    let first: SendMsgRsp = gw
        .receive_reply(&req.message_id, 5000)
        .unwrap()
        .unwrap_or_else(|| panic!("missing first reply"));
    assert_eq!(first.id, 1);
}

#[test]
fn topics() {
    let gw = gateway_or_skip!();
    let publisher = gw.agent("pub");
    let topic = gw.topic("test-topic");
    assert!(topic.is_topic());

    assert_eq!(publisher.set("tick", true).unwrap(), Value::Bool(true));
    if let Some(msg) = gw.receive(1200).unwrap() {
        panic!("received a message without subscribing: {msg:?}");
    }

    assert!(gw.subscribe(&topic));
    let ntf = gw
        .receive(3000)
        .unwrap()
        .expect("nothing published on the topic");
    assert_eq!(ntf.class_name(), "org.arl.fjage.GenericMessage");
    assert_eq!(ntf.recipient.as_ref(), Some(&topic));
    assert_eq!(ntf.perf, Some(Performative::Inform));
    let temperature: f64 = ntf
        .get_as("temperature")
        .expect("no temperature in the notification");
    assert!((0.0..=100.0).contains(&temperature));

    assert!(gw.unsubscribe(&topic));
    std::thread::sleep(Duration::from_millis(700));
    gw.flush();
    if let Some(msg) = gw.receive(1200).unwrap() {
        panic!("received a message after unsubscribing: {msg:?}");
    }
    assert_eq!(publisher.set("tick", false).unwrap(), Value::Bool(false));
}

#[test]
fn reports_completion() {
    let gw = gateway_or_skip!();
    let ntf = TestCompleteNtf {
        status: true,
        r#type: Some("rust".into()),
        ..Default::default()
    };
    assert!(gw.agent("test").send(&ntf));
    assert!(gw.agent("test").send(&ntf.encode()));
}
