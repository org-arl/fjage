//! Reads and changes parameters of an agent. The shell agent has one
//! parameter, `language`, which cannot be changed.

use fjage::{FjageError, Gateway};

fn main() -> fjage::Result<()> {
    let port = port_argument();

    let gw = Gateway::new("localhost", port)?;
    let shell = gw.agent("shell");

    // The type asked for is the type of the variable.
    let language: String = shell.get("language")?;
    println!("language: {language}");

    // get_all() reads every parameter at once. The names are the ones the agent
    // reports. Most are qualified, such as `org.arl.fjage.shell.ShellParam.language`.
    let all = shell.get_all()?;
    for (name, value) in &all {
        println!("{name} = {value:?}");
    }

    // get() on the result also accepts the short name.
    if let Some(found) = all.get("language") {
        println!("language, from all the parameters: {found:?}");
    }

    // set() returns the value the agent reports afterwards. An agent leaves a
    // parameter it will not change out of its answer, or reports it unchanged.
    match shell.set("language", "Python") {
        Ok(value) => println!("language is now {value:?}"),
        Err(FjageError::ParameterUnavailable(what)) => {
            println!("not changed: {what} is not available");
        }
        Err(e) => return Err(e),
    }

    match shell.get::<i32>("volume") {
        Err(FjageError::ParameterUnavailable(_)) => {
            println!("the shell agent has no parameter named volume");
        }
        other => println!("volume: {other:?}"),
    }

    // An indexed parameter, such as `agent[1].gain`, has its own calls.
    match shell.get_indexed::<f64>("gain", 1) {
        Ok(gain) => println!("gain 1: {gain}"),
        Err(e) => println!("gain 1: {e}"),
    }

    Ok(())
}

fn port_argument() -> u16 {
    std::env::args()
        .nth(1)
        .and_then(|port| port.parse().ok())
        .unwrap_or(5081)
}
