use log::{Level, LevelFilter, Log, Metadata, Record};
use std::io::Write;
use std::sync::Once;

struct StderrLogger;

impl Log for StderrLogger {
    fn enabled(&self, metadata: &Metadata) -> bool {
        metadata.level() <= log::max_level()
    }

    fn log(&self, record: &Record) {
        if self.enabled(record.metadata()) {
            let level = match record.level() {
                Level::Error => "ERROR",
                Level::Warn => "WARN",
                Level::Info => "INFO",
                Level::Debug | Level::Trace => "DEBUG",
            };
            let _ = writeln!(std::io::stderr(), "fjage: {level}: {}", record.args());
        }
    }

    fn flush(&self) {}
}

static LOGGER: StderrLogger = StderrLogger;
static INIT: Once = Once::new();

pub(crate) fn init() {
    INIT.call_once(|| {
        // fails only if the program has installed a logger of its own, which then stays in charge
        if log::set_logger(&LOGGER).is_ok() {
            log::set_max_level(LevelFilter::Warn);
        }
    });
}

/// Logs a warning from the C++ header, which has no log of its own.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fjage_warn_(text: *const std::ffi::c_char) {
    init();
    if let Some(text) = unsafe { crate::text(text) } {
        log::warn!("{text}");
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn fjage_setLogLevel(level: u32) {
    init();
    log::set_max_level(match level {
        0 => LevelFilter::Off,
        1 => LevelFilter::Error,
        2 => LevelFilter::Warn,
        3 => LevelFilter::Info,
        _ => LevelFilter::Debug,
    });
}
