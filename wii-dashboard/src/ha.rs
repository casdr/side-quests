//! Home Assistant over plain HTTP/1.0 on libogc's sockets.

use alloc::format;
use alloc::string::String;
use alloc::vec::Vec;
use core::ffi::CStr;
use core::sync::atomic::{AtomicBool, AtomicI32, Ordering};

use dashboard_core::agenda::{self, Event};
use dashboard_core::config::Config;
use dashboard_core::forecast::{self, Forecast};
use dashboard_core::json;
use dashboard_core::state::EntityState;
use dashboard_core::time::{self, Tz};
use ogc_rs::ffi;

use crate::sys;

/// Calendar descriptions can be long; the Wii has the memory.
const RESP_MAX: usize = 256 * 1024;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Error {
    Resolve,
    Socket,
    Connect,
    Send,
    NoResponse,
    BadCalendar,
    BadForecast,
    UnknownZone,
    /// The websocket closed or went quiet.
    Lost,
    Http(i32),
}

impl Error {
    pub fn text(&self) -> String {
        match self {
            Error::Resolve => "cannot resolve host".into(),
            Error::Socket => "no socket".into(),
            Error::Connect => "cannot connect".into(),
            Error::Send => "send failed".into(),
            Error::NoResponse => "no HTTP response".into(),
            Error::BadCalendar => "unreadable calendar response".into(),
            Error::BadForecast => "unreadable forecast".into(),
            Error::UnknownZone => "time zone unknown, set timezone=".into(),
            Error::Lost => "connection lost".into(),
            Error::Http(401) => "token rejected (401)".into(),
            Error::Http(400) => "bad request (400)".into(),
            Error::Http(s) => format!("HTTP {s}"),
        }
    }
}

/// Brings the network up with DHCP; returns the console's address.
pub fn net_init() -> Option<String> {
    let mut addr = [0u8; 16];
    for _ in 0..5 {
        let r = unsafe {
            ffi::if_config(addr.as_mut_ptr().cast(), core::ptr::null_mut(), core::ptr::null_mut(), true, 20)
        };
        if r >= 0 {
            let s = CStr::from_bytes_until_nul(&addr).ok()?;
            return Some(s.to_string_lossy().into());
        }
    }
    None
}

// ---- time ------------------------------------------------------------------
// The clock follows Home Assistant: every answer's Date header gives UTC,
// /api/config the time zone. The Wii's own clock only counts the seconds in
// between. The offset fits 32 bits: the RTC runs on local time.

static CLOCK_DELTA: AtomicI32 = AtomicI32::new(0);
static HAVE_CLOCK: AtomicBool = AtomicBool::new(false);

pub fn now() -> i64 {
    sys::wii_time() + if HAVE_CLOCK.load(Ordering::Relaxed) { CLOCK_DELTA.load(Ordering::Relaxed) as i64 } else { 0 }
}

fn note_server_date(s: &str) {
    if let Some(utc) = time::parse_http_date(s) {
        CLOCK_DELTA.store((utc - sys::wii_time()) as i32, Ordering::Relaxed);
        HAVE_CLOCK.store(true, Ordering::Relaxed);
    }
}

// ---- HTTP ------------------------------------------------------------------

fn resolve(host: &str) -> Option<u32> {
    let mut name = Vec::from(host.as_bytes());
    name.push(0);
    unsafe {
        let mut addr: ffi::in_addr = core::mem::zeroed();
        if ffi::inet_aton(name.as_ptr().cast(), &mut addr) != 0 {
            return Some(addr.s_addr);
        }
        let he = ffi::net_gethostbyname(name.as_ptr().cast());
        if he.is_null() || (*he).h_addrtype as u32 != ffi::AF_INET || (*(*he).h_addr_list).is_null() {
            return None;
        }
        let p = *(*he).h_addr_list as *const u8;
        Some(u32::from_be_bytes([*p, *p.add(1), *p.add(2), *p.add(3)]))
    }
}

pub struct Socket(i32);

impl Drop for Socket {
    fn drop(&mut self) {
        unsafe { ffi::net_close(self.0) };
    }
}

/// libogc's network.h; not in the bindings.
const POLLIN: u32 = 0x0001;

impl Socket {
    /// A TCP connection to Home Assistant.
    pub fn connect(cfg: &Config) -> Result<Socket, Error> {
        let addr = resolve(&cfg.host).ok_or(Error::Resolve)?;
        let sock = unsafe { ffi::net_socket(ffi::AF_INET, ffi::SOCK_STREAM, ffi::IPPROTO_IP) };
        if sock < 0 {
            return Err(Error::Socket);
        }
        let sock = Socket(sock);

        let mut sa: ffi::sockaddr_in = unsafe { core::mem::zeroed() };
        sa.sin_len = core::mem::size_of::<ffi::sockaddr_in>() as u8;
        sa.sin_family = ffi::AF_INET as _;
        sa.sin_port = cfg.port; // big endian already
        sa.sin_addr.s_addr = addr;
        let r = unsafe {
            ffi::net_connect(sock.0, (&mut sa as *mut ffi::sockaddr_in).cast(), core::mem::size_of_val(&sa) as u32)
        };
        if r < 0 {
            return Err(Error::Connect);
        }
        Ok(sock)
    }

    pub fn send_all(&self, mut buf: &[u8]) -> bool {
        while !buf.is_empty() {
            let n = unsafe { ffi::net_send(self.0, buf.as_ptr().cast(), buf.len() as i32, 0) };
            if n <= 0 {
                return false;
            }
            buf = &buf[n as usize..];
        }
        true
    }

    /// Bytes into buf: their count, 0 when the other side closed, negative
    /// on an error.
    pub fn recv(&self, buf: &mut [u8]) -> i32 {
        unsafe { ffi::net_recv(self.0, buf.as_mut_ptr().cast(), buf.len() as i32, 0) }
    }

    /// Waits up to ms for something to read: true when there is, false on
    /// a timeout, Err when the socket broke.
    pub fn readable(&self, ms: i32) -> Result<bool, Error> {
        let mut p = ffi::pollsd { socket: self.0, events: POLLIN, revents: 0 };
        match unsafe { ffi::net_poll(&mut p, 1, ms) } {
            r if r < 0 => Err(Error::Lost),
            0 => Ok(false),
            _ => Ok(true),
        }
    }
}

/// Plain HTTP/1.0 so the server closes the connection and never chunks.
/// Returns the status and the body as text.
fn http(cfg: &Config, method: &str, path: &str, body: Option<&str>) -> Result<(i32, String), Error> {
    let (status, body) = http_bytes(cfg, method, path, body, RESP_MAX)?;
    Ok((status, String::from_utf8_lossy(&body).into_owned()))
}

/// The same, with the body as bytes and at most max of them.
fn http_bytes(cfg: &Config, method: &str, path: &str, body: Option<&str>, max: usize) -> Result<(i32, Vec<u8>), Error> {
    let sock = Socket::connect(cfg)?;
    let json = body.unwrap_or("");
    let req = format!(
        "{method} {path} HTTP/1.0\r\nHost: {}:{}\r\nAuthorization: Bearer {}\r\n\
         Content-Type: application/json\r\nContent-Length: {}\r\nUser-Agent: wii-ha-dashboard\r\n\r\n",
        cfg.host,
        cfg.port,
        cfg.token,
        json.len()
    );
    if !sock.send_all(req.as_bytes()) || !sock.send_all(json.as_bytes()) {
        return Err(Error::Send);
    }

    let mut resp: Vec<u8> = Vec::with_capacity(16 * 1024);
    let mut buf = [0u8; 8192];
    loop {
        let n = unsafe { ffi::net_recv(sock.0, buf.as_mut_ptr().cast(), buf.len() as i32, 0) };
        if n <= 0 {
            break;
        }
        resp.extend_from_slice(&buf[..n as usize]);
        if resp.len() >= max + 4096 {
            break;
        }
    }
    drop(sock);

    let split = resp.windows(4).position(|w| w == b"\r\n\r\n");
    let head_len = split.unwrap_or(resp.len());
    let head = String::from_utf8_lossy(&resp[..head_len]);
    let body = resp.get(head_len + 4..).unwrap_or(&[]);
    let status = head
        .strip_prefix("HTTP/")
        .and_then(|r| r.split(' ').nth(1))
        .and_then(|s| s.parse().ok())
        .ok_or(Error::NoResponse)?;
    // The server's clock gives the console's offset from UTC.
    if let Some(date) = head.split("\r\n").find_map(|l| l.strip_prefix("Date: ")) {
        note_server_date(date);
    }
    Ok((status, body[..body.len().min(max)].to_vec()))
}

/// A file from Home Assistant as bytes, at most max of them.
pub fn fetch_bytes(cfg: &Config, path: &str, max: usize) -> Result<Vec<u8>, Error> {
    match http_bytes(cfg, "GET", path, None, max)? {
        (200, body) => Ok(body),
        (s, _) => Err(Error::Http(s)),
    }
}

fn ok(r: (i32, String)) -> Result<String, Error> {
    if r.0 == 200 { Ok(r.1) } else { Err(Error::Http(r.0)) }
}

pub fn fetch_text(cfg: &Config, path: &str) -> Result<String, Error> {
    ok(http(cfg, "GET", path, None)?)
}

/// POST /api/services/<domain>/<service>.
pub fn call(cfg: &Config, service: &str, json: &str) -> Result<(), Error> {
    let (status, _) = http(cfg, "POST", &format!("/api/services/{service}"), Some(json))?;
    if (200..300).contains(&status) { Ok(()) } else { Err(Error::Http(status)) }
}

/// The events of agenda_days days from start_date ("YYYY-MM-DD").
pub fn fetch_agenda(cfg: &Config, start_date: &str) -> Result<Vec<Event>, Error> {
    if cfg.calendars.is_empty() {
        return Ok(Vec::new());
    }
    let ids: Vec<String> = cfg.calendars.iter().map(|c| format!("\"{}\"", json::escape(&c.entity_id))).collect();
    let req = format!(
        "{{\"entity_id\":[{}],\"start_date_time\":\"{start_date} 00:00:00\",\"duration\":{{\"days\":{}}}}}",
        ids.join(","),
        cfg.agenda_days
    );
    let body = ok(http(cfg, "POST", "/api/services/calendar/get_events?return_response", Some(&req))?)?;
    let j = json::parse(&body).ok_or(Error::BadCalendar)?;
    agenda::parse(cfg, &j).ok_or(Error::BadCalendar)
}

/// weather.get_forecasts for entity; kind is "hourly" or "daily".
pub fn fetch_forecast(cfg: &Config, entity: &str, kind: &str) -> Result<Vec<Forecast>, Error> {
    let req = forecast::request(entity, kind);
    let body = ok(http(cfg, "POST", "/api/services/weather/get_forecasts?return_response", Some(&req))?)?;
    let j = json::parse(&body).ok_or(Error::BadForecast)?;
    forecast::parse(entity, &j).ok_or(Error::BadForecast)
}

/// The time zone: timezone= from the config, else Home Assistant's. A zone
/// not in the table gets today's offset from the Wii's own clock, which runs
/// on local time; Err(UnknownZone) says so, with that Tz alongside.
pub fn fetch_timezone(cfg: &Config) -> Result<Tz, (Error, Tz)> {
    let body = match fetch_text(cfg, "/api/config") {
        Ok(b) => b,
        Err(e) => return Err((e, Tz::default())),
    };
    if !cfg.timezone.is_empty() {
        if let Some(tz) = Tz::parse(&cfg.timezone) {
            return Ok(tz);
        }
    }
    let zone = json::parse(&body).map(|j| j.str_of("time_zone")).unwrap_or_default();
    if let Some(tz) = Tz::for_zone(&zone) {
        return Ok(tz);
    }
    let off = -(CLOCK_DELTA.load(Ordering::Relaxed) as i64);
    let hours = (off + if off >= 0 { 1800 } else { -1800 }) / 3600;
    Err((Error::UnknownZone, Tz::fixed(hours * 3600)))
}

/// Every configured entity, one GET each. Missing ones (404) stay unknown.
pub fn fetch_states(cfg: &Config) -> Result<Vec<EntityState>, Error> {
    let mut out = Vec::with_capacity(cfg.entities.len());
    for id in &cfg.entities {
        let (status, body) = http(cfg, "GET", &format!("/api/states/{id}"), None)?;
        match status {
            404 => out.push(EntityState::default()),
            200 => out.push(json::parse(&body).and_then(|j| EntityState::from_json(id, &j)).unwrap_or_default()),
            s => return Err(Error::Http(s)),
        }
    }
    Ok(out)
}

/// A service call body: {"entity_id": "<id>", ...extra}. extra is either
/// empty or starts with a comma.
pub fn body(entity: &str, extra: &str) -> String {
    format!("{{\"entity_id\":\"{}\"{extra}}}", json::escape(entity))
}

pub fn quoted(s: &str) -> String {
    format!("\"{}\"", json::escape(s))
}
