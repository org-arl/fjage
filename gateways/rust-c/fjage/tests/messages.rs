use fjage::messages::{GetFileReq, GetFileRsp, ParameterReq, ShellExecReq};
use fjage::{AgentID, Gateway, GenericMessage, Message, Performative, Value};

#[fjage::message("com.example.StatusNtf", perf = Inform)]
struct StatusNtf {
    count: i32,
    label: Option<String>,
    #[default(f32::NAN)]
    rssi: f32,
    samples: Option<Vec<f32>>,
    #[name("type")]
    kind: i32,
    r#loop: bool,
}

#[fjage::message("com.example.DetailedStatusNtf", perf = Inform, parent = StatusNtf)]
struct DetailedStatusNtf {
    count: i32,
    detail_level: i32,
}

#[test]
fn defaults() {
    let req = ParameterReq::default();
    assert_eq!(req.index, -1);
    assert_eq!(req.perf, Some(Performative::Request));
    assert_eq!(req.message_id.len(), 36);
    assert_ne!(req.message_id, ParameterReq::default().message_id);
    assert!(StatusNtf::default().rssi.is_nan());
}

#[test]
fn encodes_fields_with_json_names() {
    let req = ShellExecReq {
        command: Some("ps".into()),
        script_args: Some(vec!["a".into()]),
        ..Default::default()
    };
    let msg = req.encode();
    assert_eq!(msg.class_name(), "org.arl.fjage.shell.ShellExecReq");
    assert_eq!(msg.get("command"), Some(&Value::String("ps".into())));
    assert!(msg.get("scriptArgs").is_some());
    assert!(msg.get("script_args").is_none());
    assert_eq!(msg.message_id, req.message_id);

    let ntf = StatusNtf {
        kind: 3,
        r#loop: true,
        ..Default::default()
    }
    .encode();
    assert_eq!(ntf.get("type"), Some(&Value::Int(3)));
    assert_eq!(ntf.get("loop"), Some(&Value::Bool(true)));
}

#[test]
fn round_trips_through_a_generic_message() {
    let mut rsp = GetFileRsp {
        filename: Some("log.txt".into()),
        offset: 5,
        contents: Some(vec![1, 2, 255]),
        ..Default::default()
    };
    rsp.recipient = Some(AgentID::new("shell"));
    rsp.in_reply_to = Some("abc".into());
    let back: GetFileRsp = rsp.encode().to().unwrap();
    assert_eq!(back.filename.as_deref(), Some("log.txt"));
    assert_eq!(back.offset, 5);
    assert_eq!(back.contents, Some(vec![1, 2, 255]));
    assert_eq!(back.recipient, Some(AgentID::new("shell")));
    assert_eq!(back.in_reply_to.as_deref(), Some("abc"));
    assert_eq!(back.message_id, rsp.message_id);
}

#[test]
fn does_not_decode_another_class() {
    let req = GetFileReq::default().encode();
    assert!(req.to::<GetFileRsp>().is_none());
    assert!(req.to::<GetFileReq>().is_some());
    assert!(req.to::<GenericMessage>().is_some());
}

#[test]
fn keeps_default_when_a_field_has_the_wrong_type() {
    let mut msg = GenericMessage::new("org.arl.fjage.shell.GetFileReq", Performative::Request);
    msg.set("offset", "not a number");
    msg.set("length", 7);
    let req: GetFileReq = msg.to().unwrap();
    assert_eq!(req.offset, 0);
    assert_eq!(req.length, 7);
}

#[test]
fn parent_filter_matches_a_registered_child() {
    assert!(!StatusNtf::accepts("com.example.DetailedStatusNtf"));
    Gateway::register_message::<DetailedStatusNtf>();
    assert!(StatusNtf::accepts("com.example.DetailedStatusNtf"));
    assert!(!DetailedStatusNtf::accepts("com.example.StatusNtf"));

    let child = DetailedStatusNtf {
        count: 4,
        detail_level: 2,
        ..Default::default()
    };
    let mut as_parent: StatusNtf = child.encode().to().unwrap();
    assert_eq!(as_parent.count, 4);
    assert_eq!(as_parent.class_name(), "com.example.DetailedStatusNtf");
    assert_eq!(StatusNtf::default().class_name(), "com.example.StatusNtf");

    let again: StatusNtf = child.encode().to().unwrap();
    assert_eq!(format!("{as_parent:?}"), format!("{again:?}"));

    as_parent.count = 5;
    let sent_on = as_parent.encode();
    assert_eq!(sent_on.class_name(), "com.example.DetailedStatusNtf");
    let child: DetailedStatusNtf = sent_on.to().unwrap();
    assert_eq!((child.count, child.detail_level), (5, 2));
}

#[test]
fn generic_message_fields() {
    let mut msg = GenericMessage::default();
    assert_eq!(msg.class_name(), "org.arl.fjage.GenericMessage");
    msg.set("text", "hello");
    msg.set("data", vec![1, 2, 3]);
    msg.set("ratio", 0.5);
    assert_eq!(msg.get_as::<String>("text").as_deref(), Some("hello"));
    assert_eq!(msg.get_as::<Vec<i32>>("data"), Some(vec![1, 2, 3]));
    assert_eq!(msg.get_as::<f64>("ratio"), Some(0.5));
    assert_eq!(msg.get_as::<i32>("text"), None);
    assert_eq!(msg.get_as::<i32>("missing"), None);
    assert_eq!(msg.fields().count(), 3);
}

#[fjage::enumeration]
enum Priority {
    Normal,
    VeryHigh,
    #[name("urgent")]
    Urgent,
}

#[fjage::enumeration("com.example.Mode")]
enum Mode {
    Idle,
    HTTPServer,
    Qam16,
}

#[fjage::message("com.example.ModeNtf", perf = Inform)]
struct ModeNtf {
    priority: Option<Priority>,
    #[default(Some(Mode::Idle))]
    mode: Option<Mode>,
    #[default(1.5)]
    level: f64,
    #[default(4)]
    count: i32,
}

#[test]
fn enumerations_travel_as_java_names() {
    assert_eq!(Value::from(Priority::VeryHigh), Value::from("VERY_HIGH"));
    assert_eq!(Value::from(Priority::Urgent), Value::from("urgent"));
    assert_eq!(
        Value::from(Mode::Idle),
        Value::from("com.example.Mode.IDLE")
    );
    assert_eq!(
        Value::from(Mode::HTTPServer),
        Value::from("com.example.Mode.HTTP_SERVER")
    );
    assert_eq!(
        Value::from(Mode::Qam16),
        Value::from("com.example.Mode.QAM16")
    );

    let mut msg = GenericMessage::new("com.example.ModeNtf", Performative::Inform);
    msg.set("priority", Priority::VeryHigh);
    msg.set("mode", Mode::Qam16);
    let ntf = ModeNtf::decode(&msg).unwrap();
    assert_eq!(ntf.priority, Some(Priority::VeryHigh));
    assert_eq!(ntf.mode, Some(Mode::Qam16));
    assert_eq!(msg.get_as::<Mode>("priority"), None);
    assert_eq!(msg.get_as::<Priority>("mode"), None);
}

#[test]
fn a_field_that_did_not_arrive_is_unset() {
    let new = ModeNtf::default();
    assert_eq!((new.mode, new.level, new.count), (Some(Mode::Idle), 1.5, 4));

    let mut msg = GenericMessage::new("com.example.ModeNtf", Performative::Inform);
    msg.set("priority", "NO_SUCH_VALUE");
    let ntf = ModeNtf::decode(&msg).unwrap();
    assert_eq!((ntf.priority, ntf.mode), (None, None));
    assert!(ntf.level.is_nan());
    assert_eq!(ntf.count, 4);
}
