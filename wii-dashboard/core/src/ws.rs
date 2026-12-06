//! The websocket protocol (RFC 6455) without the socket: the opening
//! request, client frames, and a decoder for what the server sends.

use alloc::format;
use alloc::string::String;
use alloc::vec::Vec;

pub const OP_TEXT: u8 = 1;
pub const OP_CLOSE: u8 = 8;
pub const OP_PING: u8 = 9;
pub const OP_PONG: u8 = 10;

/// The upgrade request for path. key: 16 bytes, base64-encoded here.
pub fn handshake(host: &str, port: u16, path: &str, key: &[u8; 16]) -> String {
    format!(
        "GET {path} HTTP/1.1\r\nHost: {host}:{port}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n\
         Sec-WebSocket-Key: {}\r\nSec-WebSocket-Version: 13\r\nUser-Agent: wii-ha-dashboard\r\n\r\n",
        base64(key)
    )
}

/// The server's answer to handshake(), once its head is complete: the
/// status and how many bytes the head took. What follows is frames.
pub fn handshake_reply(buf: &[u8]) -> Option<(i32, usize)> {
    let end = buf.windows(4).position(|w| w == b"\r\n\r\n")? + 4;
    let head = core::str::from_utf8(&buf[..end]).ok()?;
    let status = head.strip_prefix("HTTP/1.1 ")?.get(..3)?.parse().ok()?;
    Some((status, end))
}

/// One client frame: always final, always masked, as the protocol wants.
pub fn frame(opcode: u8, payload: &[u8], mask: [u8; 4]) -> Vec<u8> {
    let mut out = Vec::with_capacity(payload.len() + 14);
    out.push(0x80 | opcode);
    match payload.len() {
        n if n < 126 => out.push(0x80 | n as u8),
        n if n <= 0xffff => {
            out.push(0x80 | 126);
            out.extend_from_slice(&(n as u16).to_be_bytes());
        }
        n => {
            out.push(0x80 | 127);
            out.extend_from_slice(&(n as u64).to_be_bytes());
        }
    }
    out.extend_from_slice(&mask);
    out.extend(payload.iter().enumerate().map(|(i, b)| b ^ mask[i % 4]));
    out
}

#[derive(Debug, PartialEq)]
pub enum Message {
    Text(String),
    Ping(Vec<u8>),
    Pong,
    Close,
}

/// Collects bytes from the server and hands out whole messages, with
/// fragmented ones joined.
pub struct Decoder {
    buf: Vec<u8>,
    /// The message being joined, and whether it is text.
    part: Vec<u8>,
    part_text: bool,
    max: usize,
}

impl Decoder {
    /// max: the largest message accepted.
    pub fn new(max: usize) -> Decoder {
        Decoder { buf: Vec::new(), part: Vec::new(), part_text: false, max }
    }

    pub fn push(&mut self, data: &[u8]) {
        self.buf.extend_from_slice(data);
    }

    /// The next whole message; Ok(None) until one is in. Err when the
    /// stream cannot be read further.
    pub fn next(&mut self) -> Result<Option<Message>, &'static str> {
        loop {
            let b = &self.buf;
            if b.len() < 2 {
                return Ok(None);
            }
            let (fin, opcode, masked) = (b[0] & 0x80 != 0, b[0] & 0x0f, b[1] & 0x80 != 0);
            let (len, mut at) = match b[1] & 0x7f {
                126 if b.len() >= 4 => (u16::from_be_bytes([b[2], b[3]]) as u64, 4),
                127 if b.len() >= 10 => (u64::from_be_bytes(b[2..10].try_into().unwrap()), 10),
                126 | 127 => return Ok(None),
                n => (n as u64, 2),
            };
            if len > self.max as u64 || self.part.len() as u64 + len > self.max as u64 {
                return Err("message too large");
            }
            let mask = if masked {
                if b.len() < at + 4 {
                    return Ok(None);
                }
                at += 4;
                Some([b[at - 4], b[at - 3], b[at - 2], b[at - 1]])
            } else {
                None
            };
            let end = at + len as usize;
            if b.len() < end {
                return Ok(None);
            }
            let mut payload: Vec<u8> = self.buf.drain(..end).skip(at).collect();
            if let Some(m) = mask {
                payload.iter_mut().enumerate().for_each(|(i, v)| *v ^= m[i % 4]);
            }

            match opcode {
                0 | 1 | 2 => {
                    if opcode != 0 {
                        self.part = payload;
                        self.part_text = opcode == OP_TEXT;
                    } else {
                        self.part.extend_from_slice(&payload);
                    }
                    if fin {
                        let whole = core::mem::take(&mut self.part);
                        if self.part_text {
                            return Ok(Some(Message::Text(String::from_utf8_lossy(&whole).into_owned())));
                        }
                        // Binary: not used by Home Assistant, skipped.
                    }
                }
                OP_CLOSE => return Ok(Some(Message::Close)),
                OP_PING => return Ok(Some(Message::Ping(payload))),
                OP_PONG => return Ok(Some(Message::Pong)),
                _ => return Err("unknown frame"),
            }
        }
    }
}

fn base64(data: &[u8]) -> String {
    const T: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut out = String::new();
    for c in data.chunks(3) {
        let n = (c[0] as u32) << 16 | (*c.get(1).unwrap_or(&0) as u32) << 8 | *c.get(2).unwrap_or(&0) as u32;
        for i in 0..4 {
            out.push(if i <= c.len() { T[(n >> (18 - 6 * i) & 63) as usize] as char } else { '=' });
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    fn server(fin: bool, opcode: u8, payload: &[u8]) -> Vec<u8> {
        let mut f = alloc::vec![(if fin { 0x80 } else { 0 }) | opcode];
        if payload.len() < 126 {
            f.push(payload.len() as u8);
        } else {
            f.push(126);
            f.extend_from_slice(&(payload.len() as u16).to_be_bytes());
        }
        f.extend_from_slice(payload);
        f
    }

    #[test]
    fn handshake_key_and_reply() {
        // RFC 6455's own example key.
        let req = handshake("10.0.0.2", 8123, "/api/websocket", b"the sample nonce");
        assert!(req.contains("Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"));
        assert!(req.starts_with("GET /api/websocket HTTP/1.1\r\nHost: 10.0.0.2:8123\r\n"));
        let reply = b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n\r\n\x81\x02hi";
        let (status, len) = handshake_reply(reply).unwrap();
        assert_eq!((status, &reply[len..]), (101, &b"\x81\x02hi"[..]));
        assert_eq!(handshake_reply(b"HTTP/1.1 101 Switching"), None);
    }

    #[test]
    fn client_frames_are_masked() {
        let f = frame(OP_TEXT, b"Hello", [0x37, 0xfa, 0x21, 0x3d]);
        // RFC 6455 5.7: a masked "Hello".
        assert_eq!(f, [0x81, 0x85, 0x37, 0xfa, 0x21, 0x3d, 0x7f, 0x9f, 0x4d, 0x51, 0x58]);
        let long = frame(OP_TEXT, &[0u8; 300], [0; 4]);
        assert_eq!(&long[..4], &[0x81, 0xfe, 0x01, 0x2c]);
        assert_eq!(long.len(), 4 + 4 + 300);
    }

    #[test]
    fn decodes_split_and_fragmented_messages() {
        let mut d = Decoder::new(1024);
        let mut bytes = server(false, OP_TEXT, b"{\"type\":");
        bytes.extend(server(true, OP_PING, b"p"));
        bytes.extend(server(true, 0, b"\"pong\"}"));
        bytes.extend(server(true, OP_TEXT, &[b'x'; 200]));
        // A byte at a time, as a slow network might.
        let mut got = Vec::new();
        for b in &bytes {
            d.push(&[*b]);
            while let Some(m) = d.next().unwrap() {
                got.push(m);
            }
        }
        assert_eq!(got.len(), 3);
        assert_eq!(got[0], Message::Ping(alloc::vec![b'p']));
        assert_eq!(got[1], Message::Text("{\"type\":\"pong\"}".into()));
        assert!(matches!(&got[2], Message::Text(s) if s.len() == 200));
    }

    #[test]
    fn refuses_huge_messages() {
        let mut d = Decoder::new(100);
        d.push(&server(true, OP_TEXT, &[b'x'; 200]));
        assert!(d.next().is_err());
    }
}
