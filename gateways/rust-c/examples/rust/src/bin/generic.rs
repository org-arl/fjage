//! Sends a message with freely named fields from one gateway to another, and
//! answers it. A GenericMessage needs no class definition on either side.

use fjage::{Gateway, GenericMessage, Performative, Value};
use std::collections::BTreeMap;

fn main() -> fjage::Result<()> {
    let port = port_argument();

    let station = Gateway::new("localhost", port)?;
    let user = Gateway::new("localhost", port)?;

    let mut req = GenericMessage::default();
    req.perf = Some(Performative::Request);
    req.recipient = Some(user.agent(station.agent_id().name()));
    req.set("type", "WeatherForecast");
    req.set("city", "London");
    req.set("days", vec![1, 2, 3]);

    // A field can itself hold named values, as a map.
    let place = BTreeMap::from([
        ("lat".to_string(), Value::from(51.5)),
        ("lon".to_string(), Value::from(-0.13)),
    ]);
    req.set("place", Value::Map(place));

    user.send(&req);

    let Some(msg) = station.receive(1000)? else {
        println!("the request did not arrive");
        return Ok(());
    };
    let city: String = msg.get_as("city").unwrap_or_default();
    let days: Vec<i32> = msg.get_as("days").unwrap_or_default();
    println!("station: forecast asked for {city}, days {days:?}");

    // The fields of a message can be listed.
    for (name, _) in msg.fields() {
        println!("station: the request has a field named {name}");
    }

    let place: BTreeMap<String, Value> = msg.get_as("place").unwrap_or_default();
    if let Some(lat) = place.get("lat") {
        println!("station: latitude {lat:?}");
    }

    let mut rsp =
        GenericMessage::reply_to(&msg, "org.arl.fjage.GenericMessage", Performative::Inform);
    rsp.set("minTemp", 10);
    rsp.set("maxTemp", 25.5);
    station.send(&rsp);

    if let Some(rsp) = user.receive_reply::<GenericMessage>(&req.message_id, 1000)? {
        let low: i32 = rsp.get_as("minTemp").unwrap_or_default();
        let high: f64 = rsp.get_as("maxTemp").unwrap_or_default();
        println!("user: between {low} and {high} degrees");
    }

    Ok(())
}

fn port_argument() -> u16 {
    std::env::args()
        .nth(1)
        .and_then(|port| port.parse().ok())
        .unwrap_or(5081)
}
