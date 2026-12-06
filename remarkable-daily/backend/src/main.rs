//! AppLoad backend for Daily, running on the reMarkable itself.
//!
//! It reads the pen straight from the kernel, and does everything the app
//! needs from the outside world: sleep stats from Home Assistant, the day's
//! question and the transcription from the Claude API, the note in Notion.
//!
//! Protocol (AppLoad): argv[1] is a SOCK_SEQPACKET unix socket. Each message is
//! two packets: a header {type i32, length u32}, then the UTF-8 body (a
//! zero-length packet when the body is empty).
//!
//!   100  → {"xmin","xmax","ymin","ymax"}    pen ranges (also sent on connect)
//!   101  → "d|m|u,tool,x,y,pressure"         pen sample, tool 1 = eraser end
//!   200  ← {"date"?}  → a day: {date, today, sleep, question, tabs, fields,
//!                         pads, mood, moodTime, energy, texts, url}
//!   201  ← {"date"}   → {"question"}        a new question for the day
//!   202  ← {"date", "pads", "mood", "moodTime", "energy"}  → {"texts", "url"}  (to Notion)
//!   203  ← {"date", "pads"?, "mood"?, "moodTime"?, "energy"?}  → {"saved"}  keep the day
//!        a pad: {"w", "h", "strokes": [[erase, x1, y1, x2, y2, ...], ...]}
//!   299  → {"op", "error"}                  a request failed

mod config;
mod daily;
mod pen;
mod render;
mod texts;

use std::ffi::CString;
use std::sync::{Arc, Mutex};

const MSG_TERMINATE: i32 = -1;
const MSG_NEW_COORDINATOR: i32 = -2;
pub const MSG_INFO: i32 = 100;
pub const MSG_PEN: i32 = 101;
const MSG_TODAY: i32 = 200;
const MSG_QUESTION: i32 = 201;
const MSG_SUBMIT: i32 = 202;
const MSG_SAVE: i32 = 203;
const MSG_ERROR: i32 = 299;

/// The socket to the frontend; sending is serialized so header and body of
/// one message stay together.
pub struct Link {
    fd: i32,
    lock: Mutex<()>,
}

impl Link {
    pub fn send(&self, msg_type: i32, body: &str) {
        let _guard = self.lock.lock().unwrap();
        let mut header = [0u8; 8];
        header[..4].copy_from_slice(&msg_type.to_le_bytes());
        header[4..].copy_from_slice(&(body.len() as u32).to_le_bytes());
        if unsafe { libc::write(self.fd, header.as_ptr().cast(), 8) } < 0 {
            std::process::exit(0); // frontend gone
        }
        if !body.is_empty() {
            unsafe { libc::write(self.fd, body.as_ptr().cast(), body.len()) };
        }
    }
}

fn connect(path: &str) -> i32 {
    unsafe {
        let fd = libc::socket(libc::AF_UNIX, libc::SOCK_SEQPACKET, 0);
        assert!(fd >= 0, "socket failed");
        let mut addr: libc::sockaddr_un = std::mem::zeroed();
        addr.sun_family = libc::AF_UNIX as libc::sa_family_t;
        let cpath = CString::new(path).unwrap();
        for (dst, src) in addr.sun_path.iter_mut().zip(cpath.as_bytes_with_nul()) {
            *dst = *src as libc::c_char;
        }
        let len = std::mem::size_of::<libc::sockaddr_un>() as libc::socklen_t;
        if libc::connect(fd, (&addr as *const libc::sockaddr_un).cast(), len) != 0 {
            panic!("connect to {path} failed");
        }
        fd
    }
}

fn read_packet(fd: i32, buf: &mut [u8]) -> usize {
    let n = unsafe { libc::read(fd, buf.as_mut_ptr().cast(), buf.len()) };
    if n < 0 {
        std::process::exit(0); // socket closed
    }
    n as usize
}

/// Plays AppLoad: starts this binary as a backend and asks it for today.
fn selftest() -> daily::Res<String> {
    use std::io::Write as _;
    let path = "/tmp/daily-selftest.sock";
    let _ = std::fs::remove_file(path);
    let fd = unsafe {
        let fd = libc::socket(libc::AF_UNIX, libc::SOCK_SEQPACKET, 0);
        let mut addr: libc::sockaddr_un = std::mem::zeroed();
        addr.sun_family = libc::AF_UNIX as libc::sa_family_t;
        for (dst, src) in addr.sun_path.iter_mut().zip(path.bytes()) {
            *dst = src as libc::c_char;
        }
        let len = std::mem::size_of::<libc::sockaddr_un>() as libc::socklen_t;
        libc::bind(fd, (&addr as *const libc::sockaddr_un).cast(), len);
        libc::listen(fd, 1);
        fd
    };
    let mut child = std::process::Command::new(std::env::current_exe()?).arg(path).spawn()?;
    let conn = unsafe { libc::accept(fd, std::ptr::null_mut(), std::ptr::null_mut()) };
    let link = Link { fd: conn, lock: Mutex::new(()) };
    link.send(MSG_NEW_COORDINATOR, "x");
    link.send(MSG_TODAY, "{}");
    link.send(MSG_INFO, "");
    let start = std::time::Instant::now();
    let (mut header, mut body) = ([0u8; 8], vec![0u8; 1 << 20]);
    let result = loop {
        if read_packet(conn, &mut header) != 8 {
            break Err("closed".into());
        }
        let t = i32::from_le_bytes(header[..4].try_into().unwrap());
        let n = u32::from_le_bytes(header[4..].try_into().unwrap());
        let len = if n > 0 { read_packet(conn, &mut body) } else { 0 };
        println!("{:.1}s got {t} ({len} bytes)", start.elapsed().as_secs_f32());
        std::io::stdout().flush().ok();
        if t == MSG_TODAY || t == MSG_ERROR {
            break Ok(String::from_utf8_lossy(&body[..len.min(200)]).into_owned());
        }
    };
    let _ = child.kill();
    result
}

fn main() {
    let Some(socket) = std::env::args().nth(1) else {
        eprintln!("usage: entry <socket>");
        std::process::exit(2);
    };
    // Check the settings and connections from a shell: entry --today (HA),
    // entry --question (Notion and Claude; prints a question, saves nothing).
    if socket.starts_with("--") {
        let d = daily::Daily::new();
        let today = chrono::Local::now().date_naive().to_string();
        let result = match socket.as_str() {
            "--today" => d.today(&serde_json::Value::Null),
            "--question" => d.generate_question(&today, true).map(serde_json::Value::from),
            "--selftest" => selftest().map(serde_json::Value::from),
            _ => Err("unknown option".into()),
        };
        match result {
            Ok(v) => println!("{v:#}"),
            Err(e) => println!("error: {e}"),
        }
        return;
    }
    let link = Arc::new(Link { fd: connect(&socket), lock: Mutex::new(()) });

    let pen_info = match pen::start(link.clone()) {
        Ok(info) => info,
        Err(e) => {
            eprintln!("pen: {e}");
            String::new()
        }
    };
    if !pen_info.is_empty() {
        link.send(MSG_INFO, &pen_info);
    }

    let daily = Arc::new(daily::Daily::new());

    // Messages from the frontend. A header packet is always followed by a body
    // packet, also an empty one, which must not be mistaken for a closed socket.
    let mut header = [0u8; 8];
    let mut body = vec![0u8; 1 << 20];
    loop {
        let n = read_packet(link.fd, &mut header);
        if n == 0 {
            std::process::exit(0);
        }
        if n != 8 {
            continue; // not a header; skip so we stay in step
        }
        let msg_type = i32::from_le_bytes(header[..4].try_into().unwrap());
        let len = read_packet(link.fd, &mut body);
        let text = String::from_utf8_lossy(&body[..len]).into_owned();
        eprintln!("message {msg_type} ({len} bytes)");

        match msg_type {
            MSG_TERMINATE => std::process::exit(0),
            MSG_NEW_COORDINATOR | MSG_INFO => {
                if !pen_info.is_empty() {
                    link.send(MSG_INFO, &pen_info);
                }
            }
            MSG_TODAY | MSG_QUESTION | MSG_SUBMIT | MSG_SAVE => {
                // Network and Claude take seconds; keep the pen flowing meanwhile.
                let (link, daily) = (link.clone(), daily.clone());
                std::thread::spawn(move || {
                    let request: serde_json::Value = serde_json::from_str(&text).unwrap_or_default();
                    let result = match msg_type {
                        MSG_TODAY => daily.today(&request),
                        MSG_QUESTION => daily.new_question(&request),
                        MSG_SAVE => daily.save(&request),
                        _ => daily.submit(&request),
                    };
                    match result {
                        Ok(reply) => {
                            let reply = reply.to_string();
                            eprintln!("reply {msg_type} ({} bytes)", reply.len());
                            link.send(msg_type, &reply);
                        }
                        Err(e) => {
                            eprintln!("error {msg_type}: {e}");
                            let reply = serde_json::json!({"op": msg_type, "error": e.to_string()});
                            link.send(MSG_ERROR, &reply.to_string());
                        }
                    }
                });
            }
            _ => {}
        }
    }
}
