//! The pen, straight from the kernel.
//!
//! Pen input that reaches QML through xochitl arrives late at the start of a
//! stroke and is sometimes cut into pieces, so parts of letters went missing,
//! and it doesn't say which end of the pen touches. The evdev device has all
//! of it: every sample, pressure, and BTN_TOOL_RUBBER for the eraser end.

use std::fs::File;
use std::io::Read;
use std::os::fd::AsRawFd;
use std::sync::Arc;

use crate::{Link, MSG_PEN};

const EV_SYN: u16 = 0;
const EV_KEY: u16 = 1;
const EV_ABS: u16 = 3;
const ABS_X: u16 = 0x00;
const ABS_Y: u16 = 0x01;
const ABS_PRESSURE: u16 = 0x18;
const BTN_TOOL_PEN: u16 = 0x140;
const BTN_TOOL_RUBBER: u16 = 0x141;
const BTN_TOUCH: u16 = 0x14a;

#[repr(C)]
#[derive(Default)]
struct AbsInfo {
    value: i32,
    min: i32,
    max: i32,
    fuzz: i32,
    flat: i32,
    res: i32,
}

/// The event device of the pen digitizer ("Elan marker input").
fn find_pen() -> String {
    for entry in std::fs::read_dir("/sys/class/input").into_iter().flatten().flatten() {
        let name = entry.file_name().to_string_lossy().into_owned();
        if !name.starts_with("event") {
            continue;
        }
        let device = std::fs::read_to_string(entry.path().join("device/name")).unwrap_or_default();
        if device.to_lowercase().contains("marker") {
            return format!("/dev/input/{name}");
        }
    }
    "/dev/input/event2".into()
}

fn read_abs(dev: &File, axis: u16) -> AbsInfo {
    let mut info = AbsInfo::default();
    let request = 0x8018_4540 + axis as libc::c_ulong; // EVIOCGABS(axis)
    unsafe { libc::ioctl(dev.as_raw_fd(), request as _, &mut info as *mut AbsInfo) };
    info
}

/// Opens the pen, starts passing its samples on, and returns the ranges message.
pub fn start(link: Arc<Link>) -> std::io::Result<String> {
    let mut dev = File::open(find_pen())?;
    let (ax, ay) = (read_abs(&dev, ABS_X), read_abs(&dev, ABS_Y));
    let info = format!(r#"{{"xmin":{},"xmax":{},"ymin":{},"ymax":{}}}"#, ax.min, ax.max, ay.min, ay.max);

    std::thread::spawn(move || {
        let (mut x, mut y, mut pressure) = (0i32, 0i32, 0i32);
        let (mut touching, mut eraser, mut was_touching) = (false, false, false);
        let mut buf = [0u8; 24 * 64];
        loop {
            let n = match dev.read(&mut buf) {
                Ok(n) => n,
                Err(e) => {
                    eprintln!("pen read: {e}");
                    return;
                }
            };
            for ev in buf[..n].chunks_exact(24) {
                // struct input_event on aarch64: timeval (16), type, code, value
                let typ = u16::from_le_bytes([ev[16], ev[17]]);
                let code = u16::from_le_bytes([ev[18], ev[19]]);
                let val = i32::from_le_bytes([ev[20], ev[21], ev[22], ev[23]]);
                match (typ, code) {
                    (EV_ABS, ABS_X) => x = val,
                    (EV_ABS, ABS_Y) => y = val,
                    (EV_ABS, ABS_PRESSURE) => pressure = val,
                    (EV_KEY, BTN_TOUCH) => touching = val != 0,
                    (EV_KEY, BTN_TOOL_RUBBER) => eraser = val != 0,
                    (EV_KEY, BTN_TOOL_PEN) if val != 0 => eraser = false,
                    (EV_SYN, _) => {
                        let kind = match (touching, was_touching) {
                            (true, false) => "d",
                            (true, true) => "m",
                            (false, true) => "u",
                            (false, false) => "",
                        };
                        if !kind.is_empty() {
                            let tool = eraser as u8;
                            link.send(MSG_PEN, &format!("{kind},{tool},{x},{y},{pressure}"));
                        }
                        was_touching = touching;
                    }
                    _ => {}
                }
            }
        }
    });
    Ok(info)
}
