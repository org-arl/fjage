//! Shows what each kind of failure looks like.

use fjage::{FjageError, Gateway, GenericMessage, Options};
use std::time::Duration;

fn main() -> fjage::Result<()> {
    let port = std::env::args().nth(1).and_then(|p| p.parse().ok()).unwrap_or(5081);

    // The first connection is tried once.
    match Gateway::new("localhost", 1) {
        Err(FjageError::ConnectionFailed(cause)) => println!("port 1: connection failed ({cause})"),
        Err(e) => println!("port 1: {e}"),
        Ok(_) => println!("port 1: connected"),
    }

    let options = Options { timeout: Duration::from_millis(500), ..Default::default() };
    let gw = Gateway::with_options("localhost", port, options)?;
    let nobody = gw.agent("nobody");

    // Running out of time in request() or receive() is not an error.
    let rsp = nobody.request::<GenericMessage>(&GenericMessage::default(), 500)?;
    println!("request to an agent that does not exist: {}", if rsp.is_some() { "reply" } else { "no reply" });
    println!("receive with nothing waiting: {:?}", gw.receive(0)?.map(|m| m.message_id));

    // A lookup that finds nothing is not an error either.
    println!("agent for an unknown service: {:?}", gw.agent_for_service("no.such.Service")?);

    // Parameter access needs an answer, so there a missing answer is an error.
    match nobody.get::<i32>("x") {
        Err(FjageError::Timeout) => println!("parameter of an agent that does not exist: timeout"),
        other => println!("parameter of an agent that does not exist: {other:?}"),
    }

    // send() only says whether the message was accepted.
    println!("send with no recipient: {}", gw.send(&GenericMessage::default()));

    gw.close();
    match gw.receive(100) {
        Err(FjageError::GatewayClosed) => println!("receive after close: gateway closed"),
        other => println!("receive after close: {other:?}"),
    }
    println!("send after close: {}", nobody.send(&GenericMessage::default()));
    Ok(())
}
