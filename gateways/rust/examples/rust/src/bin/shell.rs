//! Asks the shell agent to run a command, and to write, read and delete a
//! file. These use the messages that fjåge itself defines, which are in
//! `fjage::messages`.

use fjage::messages::{DeleteFileReq, GetFileReq, GetFileRsp, PutFileReq, ShellExecReq};
use fjage::{Gateway, GenericMessage, Timeout};

fn main() -> fjage::Result<()> {
    let port = port_argument();

    let gw = Gateway::new("localhost", port)?;
    let Some(shell) = gw.agent_for_service(fjage::services::SHELL)? else {
        println!("no agent provides the shell service");
        return Ok(());
    };

    // A request names the class of reply it wants. GenericMessage accepts any class.
    let exec = ShellExecReq {
        command: Some("ps".into()),
        ..Default::default()
    };
    match shell.request::<GenericMessage>(&exec, 1000)? {
        Some(rsp) => println!("command: {}", outcome(&rsp)),
        None => println!("command: no reply in time"),
    }

    let filename = std::env::temp_dir()
        .join("fjage-example.txt")
        .to_string_lossy()
        .into_owned();

    let put = PutFileReq {
        filename: Some(filename.clone()),
        contents: Some(b"hello from Rust\n".to_vec()),
        ..Default::default()
    };
    if let Some(rsp) = shell.request::<GenericMessage>(&put, Timeout::Default)? {
        println!("write {filename}: {}", outcome(&rsp));
    }

    // Here the reply wanted is a GetFileRsp, so its fields are typed.
    let get = GetFileReq {
        filename: Some(filename.clone()),
        ..Default::default()
    };
    if let Some(rsp) = shell.request::<GetFileRsp>(&get, Timeout::Default)? {
        let contents = rsp.contents.unwrap_or_default();
        let text = String::from_utf8_lossy(&contents);
        println!("read {} bytes: {}", contents.len(), text.trim_end());
    }

    let delete = DeleteFileReq {
        filename: Some(filename),
        ..Default::default()
    };
    if let Some(rsp) = shell.request::<GenericMessage>(&delete, Timeout::Default)? {
        println!("delete: {}", outcome(&rsp));
    }

    Ok(())
}

fn outcome(rsp: &GenericMessage) -> &'static str {
    match rsp.perf {
        Some(perf) => perf.name(),
        None => "no performative",
    }
}

fn port_argument() -> u16 {
    std::env::args()
        .nth(1)
        .and_then(|port| port.parse().ok())
        .unwrap_or(5081)
}
