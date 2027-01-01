use crate::aid::CAgentID;
use crate::memory::{Handed, hand_out, handed_agents, handed_strings};
use crate::{checked_text, guarded, text};
use fjage::{AgentID, FjageError, Gateway, Options, Timeout};
use std::ffi::{c_char, c_int};
use std::time::Duration;

/// Mirrors `fjage_Options` in the header.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct COptions {
    size: usize,
    queue_size: usize,
    send_queue_size: usize,
    reconnect: bool,
    reconnect_delay: i32,
    connect_timeout: i32,
    timeout: i32,
    directory_timeout: i32,
    credentials: *const c_char,
    fail_fast: bool,
}

pub struct CGateway {
    pub(crate) gw: Gateway,
    agent_id: CAgentID,
}

impl CGateway {
    pub(crate) fn handed(gw: Gateway) -> *mut CGateway {
        let agent_id = CAgentID::new(gw.agent_id().clone());
        hand_out(
            Box::into_raw(Box::new(CGateway { gw, agent_id })),
            Handed::Gateway,
        )
    }
}

pub(crate) fn code(e: &FjageError) -> c_int {
    match e {
        FjageError::Timeout => -1,
        FjageError::GatewayClosed => -2,
        FjageError::ConnectionFailed(_) => -3,
        FjageError::ConnectionLost => -4,
        FjageError::ParameterUnavailable(_) => -5,
        FjageError::Protocol(_) => -6,
        FjageError::InvalidArgument(_) => -7,
        FjageError::AuthFailure(_) => -8,
    }
}

pub(crate) fn invalid(what: &str) -> FjageError {
    FjageError::InvalidArgument(what.to_string())
}

/// Ends a call that reports an error: stores the error code where the caller
/// asked for it, and gives `default` in place of a result on failure.
pub(crate) unsafe fn finish<R>(
    err: *mut c_int,
    what: &str,
    default: R,
    result: fjage::Result<R>,
) -> R {
    let (status, value) = match result {
        Ok(value) => (0, value),
        Err(e) => {
            log::warn!("{what} failed: {e}");
            (code(&e), default)
        }
    };
    if !err.is_null() {
        unsafe { *err = status };
    }
    value
}

pub(crate) unsafe fn gateway<'a>(gw: *const CGateway) -> fjage::Result<&'a CGateway> {
    unsafe { gw.as_ref() }.ok_or_else(|| invalid("gateway is NULL"))
}

pub(crate) unsafe fn agent<'a>(aid: *const CAgentID) -> fjage::Result<&'a CAgentID> {
    unsafe { aid.as_ref() }.ok_or_else(|| invalid("agent ID is NULL"))
}

pub(crate) unsafe fn argument<'a>(ptr: *const c_char, what: &str) -> fjage::Result<&'a str> {
    unsafe { text(ptr) }.ok_or_else(|| invalid(&format!("{what} is NULL or not UTF-8")))
}

/// A wait from C: milliseconds, or -1 for no limit.
fn wait(ms: i32, what: &str) -> fjage::Result<Duration> {
    match ms {
        -1 => Ok(Duration::MAX),
        ms => u64::try_from(ms)
            .map(Duration::from_millis)
            .map_err(|_| invalid(&format!("{ms} is not a {what}"))),
    }
}

/// A delay from C, which must be more than zero milliseconds.
fn delay(ms: i32, what: &str) -> fjage::Result<Duration> {
    match u64::try_from(ms) {
        Ok(ms) if ms > 0 => Ok(Duration::from_millis(ms)),
        _ => Err(invalid(&format!("{ms} is not a {what}"))),
    }
}

fn as_millis(duration: Duration) -> i32 {
    i32::try_from(duration.as_millis()).unwrap_or(-1)
}

fn defaults() -> COptions {
    let options = Options::default();
    COptions {
        size: size_of::<COptions>(),
        queue_size: options.queue_size,
        send_queue_size: options.send_queue_size,
        reconnect: options.reconnect,
        reconnect_delay: as_millis(options.reconnect_delay),
        connect_timeout: as_millis(options.connect_timeout),
        timeout: as_millis(options.timeout),
        directory_timeout: as_millis(options.directory_timeout),
        credentials: std::ptr::null(),
        fail_fast: options.fail_fast,
    }
}

/// A timeout from C: milliseconds, or 0, -1 or -2 for the named values.
pub(crate) fn timeout(ms: i32) -> fjage::Result<Timeout> {
    match ms {
        0 => Ok(Timeout::NonBlocking),
        -1 => Ok(Timeout::Blocking),
        -2 => Ok(Timeout::Default),
        ms if ms > 0 => Ok(Timeout::Millis(ms as u64)),
        _ => Err(invalid(&format!("{ms} is not a timeout"))),
    }
}

// The caller's struct may come from an older or newer header, so only the part
// that both sides know is copied.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Options_init_(options: *mut COptions, size: usize) {
    guarded!((), {
        if options.is_null() || size < size_of::<usize>() {
            return;
        }
        let mut values = defaults();
        values.size = size;
        let known = size.min(size_of::<COptions>());
        unsafe {
            std::ptr::copy_nonoverlapping(&raw const values as *const u8, options as *mut u8, known)
        };
    })
}

// The size of `fjage_Options` in the first version of the header. It stays as
// it is when the struct grows.
const SMALLEST_OPTIONS: usize = size_of::<COptions>();

pub(crate) unsafe fn read_options(options: *const COptions) -> fjage::Result<Options> {
    let mut values = defaults();
    if !options.is_null() {
        let size = unsafe { std::ptr::read_unaligned(options as *const usize) };
        if size < SMALLEST_OPTIONS {
            return Err(invalid(
                "the options were not set up with fjage_Options_init()",
            ));
        }
        let known = size.min(size_of::<COptions>());
        unsafe {
            std::ptr::copy_nonoverlapping(options as *const u8, &raw mut values as *mut u8, known)
        };
    }
    Ok(Options {
        queue_size: values.queue_size,
        send_queue_size: values.send_queue_size,
        reconnect: values.reconnect,
        reconnect_delay: delay(values.reconnect_delay, "reconnect delay")?,
        connect_timeout: delay(values.connect_timeout, "connect timeout")?,
        timeout: wait(values.timeout, "timeout")?,
        directory_timeout: wait(values.directory_timeout, "directory timeout")?,
        credentials: unsafe { checked_text(values.credentials) }
            .map_err(|_| invalid("the credentials are not UTF-8"))?
            .map(str::to_string),
        fail_fast: values.fail_fast,
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_new_Gateway(
    hostname: *const c_char,
    port: i32,
    options: *const COptions,
    err: *mut c_int,
) -> *mut CGateway {
    guarded!(std::ptr::null_mut(), {
        let opened = (|| unsafe {
            let hostname = argument(hostname, "hostname")?;
            let port =
                u16::try_from(port).map_err(|_| invalid(&format!("{port} is not a port")))?;
            let gw = Gateway::with_options(hostname, port, read_options(options)?)?;
            Ok(CGateway::handed(gw))
        })();
        unsafe { finish(err, "opening a gateway", std::ptr::null_mut(), opened) }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Gateway_close(gw: *mut CGateway) {
    guarded!((), {
        if let Some(gateway) = unsafe { gw.as_ref() } {
            gateway.gw.close();
        }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Gateway_setTimeout(gw: *mut CGateway, ms: i32) {
    guarded!((), {
        if let Some(g) = unsafe { gw.as_ref() } {
            match wait(ms, "timeout") {
                Ok(timeout) => g.gw.set_timeout(timeout),
                Err(e) => log::warn!("timeout not set: {e}"),
            }
        }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Gateway_setDirectoryTimeout(gw: *mut CGateway, ms: i32) {
    guarded!((), {
        if let Some(g) = unsafe { gw.as_ref() } {
            match wait(ms, "directory timeout") {
                Ok(timeout) => g.gw.set_directory_timeout(timeout),
                Err(e) => log::warn!("directory timeout not set: {e}"),
            }
        }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Gateway_getAgentID(gw: *const CGateway) -> *const CAgentID {
    guarded!(std::ptr::null(), {
        unsafe { gw.as_ref() }.map_or(std::ptr::null(), |g| &raw const g.agent_id)
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Gateway_agent(
    gw: *mut CGateway,
    name: *const c_char,
) -> *mut CAgentID {
    guarded!(std::ptr::null_mut(), {
        match (unsafe { gw.as_ref() }, unsafe { text(name) }) {
            (Some(g), Some(name)) => CAgentID::handed(g.gw.agent(name)),
            _ => std::ptr::null_mut(),
        }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Gateway_topic(
    gw: *mut CGateway,
    name: *const c_char,
) -> *mut CAgentID {
    guarded!(std::ptr::null_mut(), {
        match (unsafe { gw.as_ref() }, unsafe { text(name) }) {
            (Some(g), Some(name)) => CAgentID::handed(g.gw.topic(name)),
            _ => std::ptr::null_mut(),
        }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Gateway_topicForAgent(
    gw: *mut CGateway,
    agent: *const CAgentID,
    name: *const c_char,
) -> *mut CAgentID {
    guarded!(std::ptr::null_mut(), {
        match (unsafe { gw.as_ref() }, unsafe { agent.as_ref() }, unsafe {
            checked_text(name)
        }) {
            (Some(g), Some(agent), Ok(name)) => {
                CAgentID::handed(g.gw.topic_for_agent(&agent.aid, name))
            }
            (_, _, Err(_)) => {
                log::error!("the name of the topic is not UTF-8");
                std::ptr::null_mut()
            }
            _ => std::ptr::null_mut(),
        }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Gateway_subscribe(
    gw: *mut CGateway,
    topic: *const CAgentID,
) -> bool {
    guarded!(false, {
        match (unsafe { gw.as_ref() }, unsafe { topic.as_ref() }) {
            (Some(g), Some(topic)) => g.gw.subscribe(&topic.aid),
            _ => false,
        }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Gateway_unsubscribe(
    gw: *mut CGateway,
    topic: *const CAgentID,
) -> bool {
    guarded!(false, {
        match (unsafe { gw.as_ref() }, unsafe { topic.as_ref() }) {
            (Some(g), Some(topic)) => g.gw.unsubscribe(&topic.aid),
            _ => false,
        }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Gateway_agentForService(
    gw: *mut CGateway,
    service: *const c_char,
    err: *mut c_int,
) -> *mut CAgentID {
    guarded!(std::ptr::null_mut(), {
        let found = (|| unsafe {
            let agent = gateway(gw)?
                .gw
                .agent_for_service(argument(service, "service")?)?;
            Ok(agent.map_or(std::ptr::null_mut(), CAgentID::handed))
        })();
        unsafe { finish(err, "agentForService", std::ptr::null_mut(), found) }
    })
}

unsafe fn agent_list(
    err: *mut c_int,
    what: &str,
    agents: fjage::Result<Vec<AgentID>>,
    count: *mut usize,
) -> *mut *mut CAgentID {
    if !count.is_null() {
        unsafe { *count = 0 };
    }
    let Some(agents) = (unsafe { finish(err, what, None, agents.map(Some)) }) else {
        return std::ptr::null_mut();
    };
    if !count.is_null() {
        unsafe { *count = agents.len() };
    }
    handed_agents(agents)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Gateway_agentsForService(
    gw: *mut CGateway,
    service: *const c_char,
    count: *mut usize,
    err: *mut c_int,
) -> *mut *mut CAgentID {
    guarded!(std::ptr::null_mut(), {
        let agents = (|| unsafe {
            gateway(gw)?
                .gw
                .agents_for_service(argument(service, "service")?)
        })();
        unsafe { agent_list(err, "agentsForService", agents, count) }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Gateway_agents(
    gw: *mut CGateway,
    count: *mut usize,
    err: *mut c_int,
) -> *mut *mut CAgentID {
    guarded!(std::ptr::null_mut(), {
        let agents = (|| unsafe { gateway(gw)?.gw.agents() })();
        unsafe { agent_list(err, "agents", agents, count) }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Gateway_services(
    gw: *mut CGateway,
    count: *mut usize,
    err: *mut c_int,
) -> *mut *mut c_char {
    guarded!(std::ptr::null_mut(), {
        if !count.is_null() {
            unsafe { *count = 0 };
        }
        let services = (|| unsafe { gateway(gw)?.gw.services() })();
        let Some(services) = (unsafe { finish(err, "services", None, services.map(Some)) }) else {
            return std::ptr::null_mut();
        };
        if !count.is_null() {
            unsafe { *count = services.len() };
        }
        handed_strings(&services)
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Gateway_canLocateAgent(
    gw: *mut CGateway,
    aid: *const CAgentID,
    err: *mut c_int,
) -> bool {
    guarded!(false, {
        let found = (|| unsafe { gateway(gw)?.gw.can_locate_agent(&agent(aid)?.aid) })();
        unsafe { finish(err, "canLocateAgent", false, found) }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Gateway_drain(gw: *mut CGateway, timeout_ms: i32) -> bool {
    guarded!(false, {
        match (unsafe { gw.as_ref() }, timeout(timeout_ms)) {
            (Some(g), Ok(timeout)) => g.gw.drain(timeout),
            (_, Err(e)) => {
                log::warn!("drain: {e}");
                false
            }
            _ => false,
        }
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_Gateway_flush(gw: *mut CGateway) {
    guarded!((), {
        if let Some(g) = unsafe { gw.as_ref() } {
            g.gw.flush();
        }
    })
}
