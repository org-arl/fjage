//! Defines message classes of its own and uses them in a request.
//!
//! This one needs more than a plain container: the container must have the
//! Java or Groovy classes `org.example.WeatherForecastReq` and
//! `org.example.WeatherForecastRsp`, and an agent named `weather` that
//! answers the request. Without them the request simply gets no reply.

use fjage::{Gateway, Timeout};

// The attribute gives the fully qualified class name and the performative
// that a new message starts with. A field that may be absent is an Option.
#[fjage::message("org.example.WeatherForecastReq", perf = Request)]
struct WeatherForecastReq {
    city: Option<String>,
    country: Option<String>,
    days: i32,
}

#[fjage::message("org.example.WeatherForecastRsp", perf = Inform)]
struct WeatherForecastRsp {
    min_temp: f64,
    max_temp: f64,
    outlook: Option<Vec<String>>,
}

fn main() -> fjage::Result<()> {
    let port = port_argument();

    let gw = Gateway::new("localhost", port)?;
    let weather = gw.agent("weather");

    // Fields that are not named keep their defaults. Field names are sent in
    // camelCase, so `min_temp` is `minTemp` to the agent.
    let req = WeatherForecastReq {
        city: Some("London".into()),
        days: 3,
        ..Default::default()
    };

    match weather.request::<WeatherForecastRsp>(&req, Timeout::Default)? {
        Some(rsp) => {
            println!("between {} and {} degrees", rsp.min_temp, rsp.max_temp);
            println!("outlook: {:?}", rsp.outlook);
        }
        None => println!("no reply: is there a weather agent in the container?"),
    }

    Ok(())
}

fn port_argument() -> u16 {
    std::env::args()
        .nth(1)
        .and_then(|port| port.parse().ok())
        .unwrap_or(5081)
}
