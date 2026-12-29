//! Publishes messages on a topic from one gateway and receives them on
//! another that has subscribed to it.

use fjage::{Gateway, GenericMessage};

fn main() -> fjage::Result<()> {
    let port = port_argument();

    let listener = Gateway::new("localhost", port)?;
    let news = listener.topic("news");
    listener.subscribe(&news);

    let publisher = Gateway::new("localhost", port)?;
    for n in 1..=3 {
        let mut msg = GenericMessage::default();
        msg.set("headline", format!("story {n}"));
        publisher.topic("news").send(&msg);
    }

    while let Some(msg) = listener.receive(1000)? {
        let headline: String = msg.get_as("headline").unwrap_or_default();
        println!("received: {headline}");
    }

    listener.unsubscribe(&news);

    // Agents publish their notifications on a topic of their own.
    let shell = listener.agent("shell");
    let shell_topic = listener.topic_for_agent(&shell, None);
    println!("the shell agent publishes on {shell_topic}");

    Ok(())
}

fn port_argument() -> u16 {
    std::env::args()
        .nth(1)
        .and_then(|port| port.parse().ok())
        .unwrap_or(5081)
}
