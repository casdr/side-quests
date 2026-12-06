//! Live states over Home Assistant's websocket: one subscribe_entities on
//! the dashboard's entities, so a change shows the moment it happens.
//! The protocol lives in dashboard_core::{ws, live}; this is the socket.

use alloc::vec::Vec;

use dashboard_core::config::Config;
use dashboard_core::json;
use dashboard_core::live::{self, Live};
use dashboard_core::state::EntityState;
use dashboard_core::ws::{self as proto, Decoder, Message, OP_PONG, OP_TEXT};

use crate::ha::{Error, Socket};
use crate::sys;

/// subscribe_entities' first answer holds every entity in full.
const MESSAGE_MAX: usize = 512 * 1024;
const PING_EVERY: i64 = 30;
/// No answer to the pings for this long: the connection is gone.
const SILENT_MAX: i64 = 75;
const SUBSCRIPTION: u32 = 1;

struct Conn {
    sock: Socket,
    mask: u32,
}

impl Conn {
    fn send(&mut self, opcode: u8, payload: &[u8]) -> Result<(), Error> {
        // Masks only hide data from proxies in between; they need not be
        // secret, only different.
        self.mask = self.mask.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
        let frame = proto::frame(opcode, payload, self.mask.to_be_bytes());
        if self.sock.send_all(&frame) { Ok(()) } else { Err(Error::Send) }
    }
}

/// Connects, logs in and subscribes, then hands every change to on_states
/// until stop() says so (Ok) or the connection fails (Err). on_live(true)
/// once subscribed.
pub fn run(
    cfg: &Config,
    stop: &dyn Fn() -> bool,
    on_live: &mut dyn FnMut(bool),
    on_states: &mut dyn FnMut(Vec<(usize, EntityState)>),
) -> Result<(), Error> {
    let sock = Socket::connect(cfg)?;
    let seed = sys::wii_time() as u32;
    let mut conn = Conn { sock, mask: seed };

    let mut key = [0u8; 16];
    for (i, k) in key.iter_mut().enumerate() {
        *k = (seed.rotate_left(i as u32 * 5) >> 3) as u8 ^ i as u8;
    }
    let req = proto::handshake(&cfg.host, cfg.port, "/api/websocket", &key);
    if !conn.sock.send_all(req.as_bytes()) {
        return Err(Error::Send);
    }

    // The reply's head; frames may follow in the same read.
    let mut buf = [0u8; 4096];
    let mut head: Vec<u8> = Vec::new();
    let started = sys::wii_time();
    let (status, len) = loop {
        if let Some(r) = proto::handshake_reply(&head) {
            break r;
        }
        if stop() {
            return Ok(());
        }
        if sys::wii_time() - started > 10 || head.len() > 8192 {
            return Err(Error::NoResponse);
        }
        if conn.sock.readable(250)? {
            let n = conn.sock.recv(&mut buf);
            if n <= 0 {
                return Err(Error::NoResponse);
            }
            head.extend_from_slice(&buf[..n as usize]);
        }
    };
    if status != 101 {
        return Err(Error::Http(status));
    }
    let mut dec = Decoder::new(MESSAGE_MAX);
    dec.push(&head[len..]);
    drop(head);

    let mut live = Live::new(cfg.entities.len());
    let mut subscribed = false;
    let (mut last_rx, mut last_ping, mut ping_id) = (sys::wii_time(), sys::wii_time(), 100u32);

    loop {
        while let Some(msg) = dec.next().map_err(|_| Error::Lost)? {
            match msg {
                Message::Text(text) => handle(cfg, &mut conn, &mut live, &text, &mut subscribed, on_live, on_states)?,
                Message::Ping(p) => conn.send(OP_PONG, &p)?,
                Message::Pong => {}
                Message::Close => return Err(Error::Lost),
            }
        }
        if stop() {
            return Ok(());
        }

        let now = sys::wii_time();
        if subscribed && now - last_ping >= PING_EVERY {
            conn.send(OP_TEXT, live::ping(ping_id).as_bytes())?;
            ping_id = ping_id.wrapping_add(1);
            last_ping = now;
        }
        if now - last_rx > SILENT_MAX {
            return Err(Error::Lost);
        }
        if conn.sock.readable(250)? {
            let n = conn.sock.recv(&mut buf);
            if n <= 0 {
                return Err(Error::Lost);
            }
            last_rx = sys::wii_time();
            dec.push(&buf[..n as usize]);
        }
    }
}

/// One text message from Home Assistant; others (pongs) need nothing.
fn handle(
    cfg: &Config,
    conn: &mut Conn,
    live: &mut Live,
    text: &str,
    subscribed: &mut bool,
    on_live: &mut dyn FnMut(bool),
    on_states: &mut dyn FnMut(Vec<(usize, EntityState)>),
) -> Result<(), Error> {
    let Some(j) = json::parse(text) else { return Ok(()) };
    let id = j.get("id").and_then(json::Json::as_f32).map(|v| v as u32);
    match j.str_of("type").as_str() {
        "auth_required" => conn.send(OP_TEXT, live::auth(&cfg.token).as_bytes())?,
        "auth_ok" => conn.send(OP_TEXT, live::subscribe(SUBSCRIPTION, &cfg.entities).as_bytes())?,
        "auth_invalid" => return Err(Error::Http(401)),
        "result" if id == Some(SUBSCRIPTION) => {
            if j.get("success") != Some(&json::Json::Bool(true)) {
                return Err(Error::Http(400));
            }
            *subscribed = true;
            on_live(true);
        }
        "event" if id == Some(SUBSCRIPTION) => {
            if let Some(ev) = j.get("event") {
                let changes = live.apply(&cfg.entities, ev);
                if !changes.is_empty() {
                    on_states(changes);
                }
            }
        }
        _ => {}
    }
    Ok(())
}
