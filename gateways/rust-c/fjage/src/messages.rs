//! The messages that fjåge itself defines.

use crate::Value;
use std::collections::BTreeMap;

/// Asks a shell agent to run a command or a script.
#[fjage::message("org.arl.fjage.shell.ShellExecReq", perf = Request)]
pub struct ShellExecReq {
    pub command: Option<String>,
    pub script: Option<String>,
    pub script_args: Option<Vec<String>>,
    pub ans: bool,
}

/// Asks a shell agent for the contents of a file or a directory listing.
#[fjage::message("org.arl.fjage.shell.GetFileReq", perf = Request)]
pub struct GetFileReq {
    pub filename: Option<String>,
    pub offset: i64,
    pub length: i64,
}

/// The reply to a [`GetFileReq`].
#[fjage::message("org.arl.fjage.shell.GetFileRsp", perf = Inform)]
pub struct GetFileRsp {
    pub filename: Option<String>,
    pub offset: i64,
    pub contents: Option<Vec<u8>>,
    pub directory: bool,
}

/// Asks a shell agent to write a file.
#[fjage::message("org.arl.fjage.shell.PutFileReq", perf = Request)]
pub struct PutFileReq {
    pub filename: Option<String>,
    pub contents: Option<Vec<u8>>,
    pub offset: i64,
}

/// Asks a shell agent to delete a file.
#[fjage::message("org.arl.fjage.shell.DeleteFileReq", perf = Request)]
pub struct DeleteFileReq {
    pub filename: Option<String>,
}

/// Asks an agent to report or change parameters.
///
/// [`AgentID::get`](crate::AgentID::get) and [`AgentID::set`](crate::AgentID::set)
/// are the usual way to do this.
#[fjage::message("org.arl.fjage.param.ParameterReq", perf = Request)]
pub struct ParameterReq {
    #[default(-1)]
    pub index: i32,
    pub param: Option<String>,
    pub value: Value,
    pub requests: Option<Vec<Value>>,
}

/// The reply to a [`ParameterReq`].
#[fjage::message("org.arl.fjage.param.ParameterRsp", perf = Inform)]
pub struct ParameterRsp {
    #[default(-1)]
    pub index: i32,
    pub param: Option<String>,
    pub value: Value,
    pub values: Option<BTreeMap<String, Value>>,
    pub readonly: Option<Vec<String>>,
}
