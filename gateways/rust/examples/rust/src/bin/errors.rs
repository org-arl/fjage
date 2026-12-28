//! Shows what each kind of failure looks like.

use fjage::{FjageError, Gateway, GenericMessage, Options};
use std::time::Duration;

fn main() -> fjage::Result<()> {
    let port = port_argument();

    // The first connection is tried once.
    match Gateway::new("localhost", 1) {
        Err(FjageError::ConnectionFailed(cause)) => {
            println!("port 1: connection failed ({cause})");
        }
        Err(e) => println!("port 1: {e}"),
        Ok(_) => println!("port 1: connected"),
    }

    let options = Options {
        timeout: Duration::from_millis(500),
        ..Default::default()
    };
    let gw = Gateway::with_options("localhost", port, options)?;
    let nobody = gw.agent("nobody");

    // Running out of time in request() or receive() is not an error.
    let req = GenericMessage::default();
    match nobody.request::<GenericMessage>(&req, 500)? {
        Some(_) => println!("request to an agent that does not exist: reply"),
        None => println!("request to an agent that does not exist: no reply"),
    }

    match gw.receive(0)? {
        Some(_) => println!("receive with nothing waiting: message"),
        None => println!("receive with nothing waiting: no message"),
    }

    // A lookup that finds nothing is not an error either.
    let found = gw.agent_for_service("no.such.Service")?;
    println!("agent for an unknown service: {found:?}");

    // Parameter access needs an answer, so there a missing answer is an error.
    match nobody.get::<i32>("x") {
        Err(FjageError::Timeout) => {
            println!("parameter of an agent that does not exist: timeout");
        }
        other => println!("parameter of an agent that does not exist: {other:?}"),
    }

    // send() only says whether the message was accepted.
    let accepted = gw.send(&GenericMessage::default());
    println!("send with no recipient: {accepted}");

    // A closed gateway is still safe to call.
    gw.close();

    match gw.receive(100) {
        Err(FjageError::GatewayClosed) => println!("receive after close: gateway closed"),
        other => println!("receive after close: {other:?}"),
    }

    let accepted = nobody.send(&GenericMessage::default());
    println!("send after close: {accepted}");

    Ok(())
}

fn port_argument() -> u16 {
    std::env::args()
        .nth(1)
        .and_then(|port| port.parse().ok())
        .unwrap_or(5081)
}
