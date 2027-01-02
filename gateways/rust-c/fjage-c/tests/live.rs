//! Tests of `fjage_c::handles` against a fjåge container on port `FJAGE_TEST_PORT`.

use fjage::Gateway;
use fjage_c::handles::{self, CAgentID, CGateway, fjage_free};
use std::ffi::{CStr, c_char, c_void};

#[allow(improper_ctypes)]
unsafe extern "C" {
    fn fjage_Gateway_getAgentID(gw: *const CGateway) -> *const CAgentID;
    fn fjage_Gateway_agents(
        gw: *mut CGateway,
        count: *mut usize,
        err: *mut i32,
    ) -> *mut *mut CAgentID;
    fn fjage_Gateway_close(gw: *mut CGateway);
    fn fjage_AgentID_getName(aid: *const CAgentID) -> *const c_char;
}

fn gateway() -> Option<Gateway> {
    let port = std::env::var("FJAGE_TEST_PORT")
        .ok()?
        .parse()
        .expect("FJAGE_TEST_PORT must be a port number");
    Some(Gateway::new("localhost", port).expect("could not connect to the test container"))
}

fn agent_count(handle: *mut CGateway) -> (usize, i32) {
    let mut count = 0;
    let mut err = 0;
    let agents = unsafe { fjage_Gateway_agents(handle, &mut count, &mut err) };
    unsafe { fjage_free(agents as *mut c_void) };
    (count, err)
}

#[test]
fn a_borrowed_gateway_shares_the_connection() {
    let Some(gw) = gateway() else {
        eprintln!("skipped: FJAGE_TEST_PORT is not set");
        return;
    };
    let handle = handles::borrowed_gateway(&gw);

    let name = unsafe { CStr::from_ptr(fjage_AgentID_getName(fjage_Gateway_getAgentID(handle))) };
    assert_eq!(name.to_str().unwrap(), gw.agent_id().name());
    let (count, err) = agent_count(handle);
    assert_eq!(err, 0);
    assert!(count > 0);

    unsafe { fjage_free(handle as *mut c_void) };
    assert!(!gw.agents().unwrap().is_empty());

    let handle = handles::borrowed_gateway(&gw);
    unsafe { fjage_Gateway_close(handle) };
    assert!(gw.agents().is_err());
    unsafe { fjage_free(handle as *mut c_void) };
}

#[test]
fn a_borrowed_gateway_outlives_its_owner_safely() {
    let Some(gw) = gateway() else {
        eprintln!("skipped: FJAGE_TEST_PORT is not set");
        return;
    };
    let handle = handles::borrowed_gateway(&gw);
    drop(gw);

    let (_, err) = agent_count(handle);
    assert_eq!(err, handles::error_code(&fjage::FjageError::GatewayClosed));
    unsafe { fjage_free(handle as *mut c_void) };
}
