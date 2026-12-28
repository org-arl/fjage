//! Connects to a fjåge container and lists what is in it.

use fjage::Gateway;

fn main() -> fjage::Result<()> {
    let port = port_argument();

    let gw = Gateway::new("localhost", port)?;
    println!("connected as {}", gw.agent_id());

    for agent in gw.agents()? {
        println!("agent: {agent}");
    }

    for service in gw.services()? {
        println!("service: {service}");
    }

    match gw.agent_for_service(fjage::services::SHELL)? {
        Some(shell) => println!("the shell service is provided by {shell}"),
        None => println!("no agent provides the shell service"),
    }

    gw.close();
    Ok(())
}

fn port_argument() -> u16 {
    std::env::args()
        .nth(1)
        .and_then(|port| port.parse().ok())
        .unwrap_or(5081)
}
