//! The dashboard's look: tiles, the agenda strip and the bottom bar.

use alloc::format;
use alloc::string::String;

use dashboard_core::agenda::{self, Event};
use dashboard_core::config::{Config, Tile};
use dashboard_core::format::{capitalised, number, weather_name, DEG};
use dashboard_core::layout::Rect;
use dashboard_core::state::EntityState;
use dashboard_core::time::{self, Tz};

use crate::gfx::{lerp_rgb, Gfx, TXT_L, TXT_M, TXT_S, TXT_XL};

// A light console-menu look: white channel-style tiles on a pale striped
// background, sky-blue accents, soft grey text.
pub const C_BG: u32 = 0xf4f5f6;
pub const C_STRIPE: u32 = 0xe9ecee;
pub const C_TEXT: u32 = 0x50565c;
pub const C_DIM: u32 = 0x8c939a;
pub const C_ACCENT: u32 = 0x2aa5d8;
pub const C_SELECT: u32 = 0x34beed;
pub const C_ERROR: u32 = 0xd04a4a;
const C_PANEL_TOP: u32 = 0xe6e9ec;
const C_PANEL_BOT: u32 = 0xc9cfd5;
const C_PANEL_EDGE: u32 = 0x9fd8ee;

/// A tile's gradient top and bottom, border and main text.
#[derive(PartialEq)]
pub struct Look {
    pub top: u32,
    pub bottom: u32,
    pub border: u32,
    pub text: u32,
}

pub const L_OFF: Look = Look { top: 0xffffff, bottom: 0xeef1f4, border: 0xc5cbd1, text: C_TEXT };
pub const L_LIGHT: Look = Look { top: 0xfff8dc, bottom: 0xffe596, border: 0xeac25a, text: 0x6b5a1e };
pub const L_COVER: Look = Look { top: 0xeef9fe, bottom: 0xbfe8f8, border: 0x7fcdeb, text: 0x2f6f8c };
pub const L_HEATING: Look = Look { top: 0xfff3ea, bottom: 0xffd4b5, border: 0xf0a070, text: 0x8a4a22 };
pub const L_PLAYING: Look = Look { top: 0xeffbf2, bottom: 0xc6efd1, border: 0x7ccb95, text: 0x2f6b43 };
const L_OFFLINE: Look = Look { top: 0xf6f6f6, bottom: 0xe3e3e3, border: 0xd8b4b4, text: 0xb05050 };
const L_FLASH: Look = Look { top: 0xe4f7fe, bottom: 0xc8eefc, border: 0x34beed, text: C_TEXT };

const TILE_RADIUS: i32 = 12;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Kind {
    Toggle,
    Light,
    Cover,
    Climate,
    Media,
    Action,
    Sensor,
    Agenda,
}

pub fn kind(cfg: &Config, t: &Tile) -> Kind {
    if t.agenda {
        return Kind::Agenda;
    }
    match cfg.domain(t.entities[0]) {
        "light" => Kind::Light,
        "switch" | "fan" | "input_boolean" | "automation" | "lock" | "siren" => Kind::Toggle,
        "cover" => Kind::Cover,
        "climate" => Kind::Climate,
        "media_player" => Kind::Media,
        "scene" | "script" | "button" | "input_button" => Kind::Action,
        _ => Kind::Sensor,
    }
}

/// The tile's entities that share the first one's domain.
pub fn same_domain<'a>(cfg: &'a Config, t: &'a Tile) -> impl Iterator<Item = usize> + 'a {
    let d0 = cfg.domain(t.entities[0]);
    t.entities.iter().copied().filter(move |&e| cfg.domain(e) == d0)
}

pub fn any_state(cfg: &Config, t: &Tile, st: &[EntityState], states: &[&str]) -> bool {
    same_domain(cfg, t).any(|e| states.contains(&st[e].state.as_str()))
}

/// What a thermostat is doing: hvac_action, else its mode.
pub fn doing(s: &EntityState) -> &str {
    if s.action.is_empty() || s.action == "None" { &s.state } else { &s.action }
}

/// The humidity of a thermostat tile: from a sensor next to it, else its own.
fn tile_humidity(cfg: &Config, t: &Tile, st: &[EntityState]) -> Option<String> {
    let sensor = t.entities[1..]
        .iter()
        .rev()
        .find(|&&e| cfg.entities[e].starts_with("sensor.") && !st[e].unavailable())
        .map(|&e| number(&st[e].state, &st[e].unit));
    sensor.or_else(|| st[t.entities[0]].humidity.map(|h| format!("{h}%")))
}

pub fn draw_background(g: &mut Gfx) {
    g.begin(C_BG);
    let mut y = 1;
    while y < g.height {
        g.rect(0, y, g.width, 1, C_STRIPE);
        y += 3;
    }
}

pub fn message_screen(g: &mut Gfx, msg: &str, colour: u32, hint: Option<&str>) {
    draw_background(g);
    let w = g.width - 96;
    g.text(48, 60, "HA Dashboard", C_TEXT, TXT_L, 0);
    g.text(48, 120, msg, colour, TXT_M, w);
    if let Some(hint) = hint {
        g.text(48, 190, hint, C_DIM, TXT_S, w);
    }
    g.end();
}

/// A channel-style tile: border, gradient face, blue ring when hovered.
pub fn draw_channel(g: &mut Gfx, r: Rect, look: &Look, selected: bool) {
    if selected {
        g.rrect(r.x - 5, r.y - 5, r.w + 10, r.h + 10, TILE_RADIUS + 5, C_SELECT, C_SELECT);
    }
    let border = if selected { 0xffffff } else { look.border };
    g.rrect(r.x, r.y, r.w, r.h, TILE_RADIUS, border, border);
    g.rrect(r.x + 2, r.y + 2, r.w - 4, r.h - 4, TILE_RADIUS - 2, look.top, look.bottom);
}

fn draw_agenda(g: &mut Gfx, cfg: &Config, r: Rect, events: &[Event], start: &str) {
    const LINE_H: i32 = 19;
    let days = cfg.agenda_days.max(1) as i32;
    let cw = r.w / days;
    let lines = (r.h - 34) / LINE_H;

    draw_channel(g, r, &L_OFF, false);
    if start.is_empty() {
        g.text(r.x + 14, r.y + 10, "Loading agenda...", C_DIM, TXT_S, 0);
        return;
    }

    for d in 0..days {
        let x = r.x + d * cw;
        if d > 0 {
            g.rect(x, r.y + 10, 1, r.h - 20, 0xd5dadf);
        }
        let Some((day, wday)) = time::add_days(start, d as i64) else { continue };
        let label = match d {
            0 => "Today",
            1 => "Tomorrow",
            _ => time::WEEKDAYS[wday as usize % 7],
        };
        g.text(x + 12, r.y + 9, label, C_ACCENT, TXT_S, cw - 20);

        let list = agenda::for_day(events, &day);
        let mut y = r.y + 32;
        if list.is_empty() {
            g.text(x + 12, y, "Nothing planned", C_DIM, TXT_S, cw - 20);
        }
        let n = list.len() as i32;
        let shown = if n > lines { lines - 1 } else { n }.max(0);
        for e in list.iter().take(shown as usize) {
            let text = if e.start.len() > 10 && e.start.starts_with(day.as_str()) {
                format!("{} {}", e.start.get(11..16).unwrap_or(""), e.summary)
            } else {
                e.summary.clone()
            };
            let color = cfg.calendars.get(e.calendar).map_or(C_ACCENT, |c| c.color);
            g.circle(x + 16, y + 8, 4, color, color);
            g.text(x + 26, y, &text, C_TEXT, TXT_S, cw - 34);
            y += LINE_H;
        }
        if shown < n {
            g.text(x + 26, y, &format!("+{} more", n - shown), C_DIM, TXT_S, cw - 34);
        }
    }
}

pub struct TileView<'a> {
    pub st: &'a [EntityState],
    pub events: &'a [Event],
    pub agenda_start: &'a str,
}

pub fn draw_tile(g: &mut Gfx, cfg: &Config, i: usize, r: Rect, v: &TileView, selected: bool, flash: bool) {
    let t = &cfg.tiles[i];
    if t.agenda {
        draw_agenda(g, cfg, r, v.events, v.agenda_start);
        return;
    }
    let st = v.st;
    let s = &st[t.entities[0]];
    let mut look = &L_OFF;
    let mut big = String::new();
    let mut small = String::new();

    if s.unavailable() {
        look = &L_OFFLINE;
        big = (if s.known { "Offline" } else { "..." }).into();
    } else {
        match kind(cfg, t) {
            Kind::Light | Kind::Toggle => {
                if any_state(cfg, t, st, &["on", "unlocked"]) {
                    look = &L_LIGHT;
                    big = "On".into();
                } else {
                    big = "Off".into();
                }
            }
            Kind::Cover => {
                let moving = any_state(cfg, t, st, &["opening", "closing"]);
                if any_state(cfg, t, st, &["open", "opening"]) {
                    look = &L_COVER;
                }
                big = capitalised(&s.state);
                if let Some(pos) = s.position.filter(|&p| !moving && p > 0 && p < 100) {
                    small = format!("{pos}% open");
                }
            }
            Kind::Climate => {
                big = number(&s.current, DEG);
                let hum = tile_humidity(cfg, t, st).map(|h| format!("  {h}")).unwrap_or_default();
                small = format!("set {}  {}{hum}", number(&s.target, DEG), doing(s));
                if s.action == "heating" {
                    look = &L_HEATING;
                }
            }
            Kind::Media => {
                big = capitalised(&s.state);
                if s.state == "playing" {
                    look = &L_PLAYING;
                }
                small = match (s.title.is_empty(), s.artist.is_empty()) {
                    (false, false) => format!("{} / {}", s.title, s.artist),
                    (false, true) => s.title.clone(),
                    (true, false) => s.artist.clone(),
                    (true, true) => String::new(),
                };
            }
            Kind::Action => big = "Run".into(),
            Kind::Sensor => big = number(&s.state, &s.unit),
            Kind::Agenda => {}
        }
    }

    if flash {
        look = &L_FLASH;
    }
    draw_channel(g, r, look, selected);

    let label = if t.label.is_empty() { &s.name } else { &t.label };
    let (pad, w) = (14, r.w - 28);
    let soft = if *look == L_OFF { C_DIM } else { look.text };
    g.text(r.x + pad, r.y + 9, label, soft, TXT_S, w);
    g.text(r.x + pad, r.y + 25, &big, look.text, TXT_L, w);
    if !small.is_empty() && r.h >= 80 {
        g.text(r.x + pad, r.y + r.h - 21, &small, soft, TXT_S, w);
    }
}

/// Half-width of the gap in the bar at row y: the top edge is flat in the
/// middle and sweeps up at both ends, around the round buttons.
fn bar_gap(g: &Gfx, panel_y: i32, y: i32) -> f32 {
    const LIFT: i32 = 30;
    if y >= panel_y {
        return -1.0;
    }
    let t = (panel_y - y) as f32 / LIFT as f32;
    if t >= 1.0 {
        return g.width as f32; // above the bar
    }
    g.width as f32 / 2.0 * libm::powf(t, 0.3)
}

fn draw_bar(g: &mut Gfx, panel_y: i32) {
    let cx = g.width as f32 / 2.0;
    let top = panel_y - 30 - 3;
    let (w, h) = (g.width as f32, g.height);
    for y in top..h {
        // A light blue rim: the same shape, three rows higher.
        for pass in 0..2 {
            let d = bar_gap(g, panel_y, if pass == 1 { y } else { y + 3 });
            let c = if pass == 1 { lerp_rgb(C_PANEL_TOP, C_PANEL_BOT, y - top, h - top) } else { C_PANEL_EDGE };
            if d < 0.0 {
                g.span(y, 0.0, w, c);
            } else if d < cx {
                g.span(y, 0.0, cx - d, c);
                g.span(y, cx + d, w, c);
            }
        }
    }
}

pub fn round_button(g: &mut Gfx, cx: i32, cy: i32, r: i32) {
    g.circle(cx, cy, r + 2, 0xb9c1c9, 0xa9b2bb);
    g.circle(cx, cy, r, 0xffffff, 0xe6eaee);
}

pub struct Status<'a> {
    pub text: &'a str,
    pub ok: bool,
    /// States arrive over the websocket; false: by polling.
    pub live: bool,
    /// Wii time of the last good fetch, 0: none yet.
    pub updated: i64,
    /// The pointer is on the weather: A opens the forecast.
    pub weather_hover: bool,
}

pub fn draw_bottom(g: &mut Gfx, cfg: &Config, st: &[EntityState], tz: &Tz, now: i64, wii_now: i64, panel_y: i32, status: &Status) {
    const MX: i32 = 40;
    const R: i32 = 30;
    let cx = g.width / 2;
    let tm = tz.local(now);

    // The clock, colon blinking with the seconds.
    let hh = format!("{}", tm.hour);
    let mm = format!("{:02}", tm.min);
    let (wh, wc, wm) = (g.text_width(&hh, TXT_XL), g.text_width(":", TXT_XL), g.text_width(&mm, TXT_XL));
    let (x, y) = (cx - (wh + wc + wm) / 2, panel_y - 68);
    g.text(x, y, &hh, C_DIM, TXT_XL, 0);
    if tm.sec & 1 == 0 {
        g.text(x + wh, y, ":", C_DIM, TXT_XL, 0);
    }
    g.text(x + wh + wc, y, &mm, C_DIM, TXT_XL, 0);

    draw_bar(g, panel_y);

    let day = &time::WEEKDAYS[tm.wday as usize % 7][..3];
    g.text_centered(cx, panel_y + 12, &format!("{day} {}/{}", tm.day, tm.month), C_DIM, TXT_M);

    // Left: the weather.
    let by = g.height - 58;
    if status.weather_hover {
        g.circle(MX + R, by, R + 6, C_SELECT, C_SELECT);
    }
    round_button(g, MX + R, by, R);
    let avail = |i: Option<usize>| i.map(|i| &st[i]).filter(|s| !s.unavailable());
    if let Some(w) = avail(cfg.weather) {
        let temp = w.temperature.trim().parse::<f32>().unwrap_or(0.0);
        g.text_centered(MX + R + 2, by - 12, &format!("{}{DEG}", libm::roundf(temp) as i32), C_ACCENT, TXT_M);
        let tx = MX + 2 * R + 12;
        g.text(tx, by - 22, weather_name(&w.state), C_TEXT, TXT_S, cx - 70 - tx);
        let mut detail = String::new();
        if let Some(m) = avail(cfg.weather_max) {
            let v = m.state.trim().parse::<f32>().unwrap_or(0.0);
            detail = format!("max {}{DEG}", libm::roundf(v) as i32);
        }
        if let Some(ts) = avail(cfg.weather_rain).and_then(|s| s.timestamp) {
            let t = tz.local(ts);
            if !detail.is_empty() {
                detail.push_str("  ");
            }
            detail.push_str(&format!("rain {:02}:{:02}", t.hour, t.min));
        }
        g.text(tx, by, &detail, C_DIM, TXT_S, cx - 70 - tx);
    }

    // Right: the connection to Home Assistant.
    let rx = g.width - MX - R;
    round_button(g, rx, by, R);
    // The dot: blue when live, amber when polling.
    if status.ok && status.live {
        g.circle(rx, by, 9, 0x5fd0f5, C_ACCENT);
    } else if status.ok {
        g.circle(rx, by, 9, 0xffc861, 0xe8a33d);
    } else {
        g.text_centered(rx, by - 13, "!", C_ERROR, TXT_M);
    }
    let right = rx - R - 12;
    let maxw = right - (cx + 70);
    let line1 = if status.ok { cfg.title.as_str() } else { status.text };
    let w1 = g.text_width(line1, TXT_S).min(maxw);
    g.text(right - w1, by - 22, line1, if status.ok { C_TEXT } else { C_ERROR }, TXT_S, maxw);
    let line2 = if status.ok && status.live {
        String::from("Home Assistant")
    } else if status.ok {
        format!("polling every {}s", cfg.refresh)
    } else if status.updated != 0 {
        format!("updated {}s ago", wii_now - status.updated)
    } else {
        String::new()
    };
    let w2 = g.text_width(&line2, TXT_S).min(maxw);
    g.text(right - w2, by, &line2, C_DIM, TXT_S, maxw);
}
