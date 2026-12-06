//! The forecast screen: point at the weather in the corner and press A.
//! The coming hours as a strip with rain bars, then a card per day.

use alloc::format;
use alloc::string::String;
use alloc::vec::Vec;

use dashboard_core::config::Config;
use dashboard_core::forecast::Forecast;
use dashboard_core::format::{weather_name, DEG};
use dashboard_core::layout::Rect;
use dashboard_core::state::EntityState;
use dashboard_core::time::{Tz, WEEKDAYS};

use crate::gfx::{Gfx, TXT_L, TXT_M, TXT_S, TXT_XL};
use crate::ui::{round_button, C_DIM, C_ERROR, C_TEXT};

const C_RAIN: u32 = 0x3d8fd6;
const HOURS: usize = 8;
const DAYS: usize = 7;

/// What the worker fetched for the screen.
#[derive(Clone, Default)]
pub struct Data {
    pub hourly: Vec<Forecast>,
    pub daily: Vec<Forecast>,
    /// The last fetch failed with this.
    pub error: String,
    pub loaded: bool,
}

/// Where the weather sits in the bottom panel; pointing there and pressing
/// A opens the screen. Matches ui::draw_bottom.
pub fn area(g: &Gfx) -> Rect {
    let (mx, r, by) = (40, 30, g.height - 58);
    Rect::new(mx - 6, by - r - 6, g.width / 2 - 70 - mx + 6, 2 * r + 12)
}

pub fn draw(g: &mut Gfx, cfg: &Config, st: &[EntityState], data: &Data, tz: &Tz, now: i64) {
    let p = Rect::new(28, 22, g.width - 56, g.height - 44);
    g.dim(55);
    g.rrect(p.x - 2, p.y - 2, p.w + 4, p.h + 4, 20, 0xc5cbd1, 0xb3bac1);
    g.rrect(p.x, p.y, p.w, p.h, 18, 0xffffff, 0xeef1f4);
    let (x0, inner) = (p.x + 24, p.w - 48);

    // Now: icon, temperature, condition, today's high and low.
    let cond = cfg.weather.map(|i| st[i].clone()).unwrap_or_default();
    icon(g, x0 + 30, p.y + 50, 60, &cond.state, 0xffffff);
    let temp = cond.temperature.trim().parse::<f32>().ok();
    let tx = x0 + 74;
    let tw = match temp {
        Some(t) => g.text(tx, p.y + 14, &format!("{}{DEG}", libm::roundf(t) as i32), C_TEXT, TXT_XL, 0),
        None => 0,
    };
    let cx = tx + tw + 20;
    g.text(cx, p.y + 22, weather_name(&cond.state), C_TEXT, TXT_L, p.x + p.w - 70 - cx);
    if let Some(d) = data.daily.first() {
        g.text(cx, p.y + 58, &high_low(d), C_DIM, TXT_S, 0);
    }
    round_button(g, p.x + p.w - 38, p.y + 38, 20);
    g.text_centered(p.x + p.w - 38, p.y + 26, "x", C_DIM, TXT_M);

    if !data.loaded {
        let (msg, colour) =
            if data.error.is_empty() { ("Loading forecast...", C_DIM) } else { (data.error.as_str(), C_ERROR) };
        g.text(x0, p.y + 130, msg, colour, TXT_M, inner);
        return;
    }

    // The coming hours.
    g.text(x0, p.y + 96, "Next hours", C_DIM, TXT_S, 0);
    let hours: Vec<&Forecast> = data.hourly.iter().filter(|h| h.when + 3600 > now).take(HOURS).collect();
    let cw = inner / HOURS as i32;
    let max_rain = hours.iter().map(|h| h.rain).fold(1.0f32, f32::max);
    for (i, h) in hours.iter().enumerate() {
        let c = x0 + i as i32 * cw + cw / 2;
        let label = if i == 0 { String::from("Now") } else { format!("{}:00", tz.local(h.when).hour) };
        g.text_centered(c, p.y + 118, &label, C_DIM, TXT_S);
        icon(g, c, p.y + 160, 40, &h.condition, 0xffffff);
        if let Some(t) = h.temp {
            g.text_centered(c + 3, p.y + 182, &format!("{}{DEG}", libm::roundf(t) as i32), C_TEXT, TXT_M);
        }
        if h.rain > 0.05 {
            let bh = (26.0 * h.rain / max_rain) as i32 + 2;
            g.rrect(c - 10, p.y + 236 - bh, 20, bh, 3, 0x7cc0ff, 0x5aa9ff);
            g.text_centered(c, p.y + 238, &format!("{:.1}", h.rain), C_RAIN, TXT_S);
        }
    }

    // The coming days.
    g.text(x0, p.y + 266, "Next days", C_DIM, TXT_S, 0);
    let today = tz.local(now).date();
    let days: Vec<&Forecast> = data.daily.iter().take(DAYS).collect();
    let gap = 8;
    let dw = (inner - (DAYS as i32 - 1) * gap) / DAYS as i32;
    let (y0, dh) = (p.y + 288, p.h - 288 - 14);
    for (i, d) in days.iter().enumerate() {
        let (x, c) = (x0 + i as i32 * (dw + gap), x0 + i as i32 * (dw + gap) + dw / 2);
        g.rrect(x, y0, dw, dh, 10, 0xf1f4f7, 0xe3e8ed);
        let tm = tz.local(d.when);
        let name = if tm.date() == today { "Today" } else { &WEEKDAYS[tm.wday as usize % 7][..3] };
        g.text_centered(c, y0 + 8, name, C_TEXT, TXT_S);
        icon(g, c, y0 + 54, 42, &d.condition, 0xf1f4f7);
        g.text_centered(c + 2, y0 + 82, &high_low(d), C_TEXT, TXT_S);
        let rain = match d.rain_chance {
            Some(p) => format!("{p}%"),
            None if d.rain > 0.05 => format!("{:.1} mm", d.rain),
            None => String::new(),
        };
        g.text_centered(c, y0 + 104, &rain, C_RAIN, TXT_S);
    }
}

fn high_low(d: &Forecast) -> String {
    let deg = |v: f32| format!("{}{DEG}", libm::roundf(v) as i32);
    match (d.temp, d.low) {
        (Some(hi), Some(lo)) => format!("{} / {}", deg(hi), deg(lo)),
        (Some(hi), None) => deg(hi),
        _ => String::new(),
    }
}

/// A weather symbol of about s pixels across, from circles and rounded
/// bars. bg is what it is drawn on (for the moon's bite).
pub fn icon(g: &mut Gfx, cx: i32, cy: i32, s: i32, condition: &str, bg: u32) {
    let sun = |g: &mut Gfx, x: i32, y: i32, r: i32| g.circle(x, y, r, 0xffd54f, 0xf6b40e);
    let drops = |g: &mut Gfx, n: i32| {
        for i in 0..n {
            let x = cx - s * 30 / 100 + i * (s * 60 / 100) / (n - 1).max(1);
            g.rrect(x - 2, cy + s / 5, 4, s / 5, 2, 0x6db6ff, 0x3d8fd6);
        }
    };
    let flakes = |g: &mut Gfx| {
        for i in 0..3 {
            g.circle(cx - s / 4 + i * s / 4, cy + s / 4 + (i % 2) * 4, 3, 0xffffff, 0xc8d0d8);
        }
    };
    let bolt = |g: &mut Gfx| {
        g.rect(cx, cy + s / 6, 4, s / 7, 0xf6b40e);
        g.rect(cx - 3, cy + s / 6 + s / 8, 4, s / 7, 0xf6b40e);
    };
    let bars = |g: &mut Gfx, widths: &[i32]| {
        for (i, w) in widths.iter().enumerate() {
            let w = s * w / 100;
            g.rrect(cx - s / 2, cy - s / 4 + i as i32 * s / 4, w, 5, 2, 0xc9d1d9, 0xaeb8c2);
        }
    };

    match condition {
        "sunny" => sun(g, cx, cy, s * 32 / 100),
        "clear-night" => {
            g.circle(cx, cy, s * 30 / 100, 0xfff1b8, 0xf2d675);
            g.circle(cx + s / 7, cy - s / 9, s * 26 / 100, bg, bg);
        }
        "partlycloudy" => {
            sun(g, cx - s / 7, cy - s / 7, s * 24 / 100);
            cloud(g, cx + s / 10, cy + s / 10, s * 80 / 100, false);
        }
        "cloudy" => {
            cloud(g, cx + s / 8, cy - s / 8, s * 70 / 100, true);
            cloud(g, cx - s / 12, cy + s / 12, s * 80 / 100, false);
        }
        "rainy" | "pouring" => {
            cloud(g, cx, cy - s / 8, s * 90 / 100, true);
            drops(g, if condition == "pouring" { 4 } else { 3 });
        }
        "snowy" | "hail" => {
            cloud(g, cx, cy - s / 8, s * 90 / 100, false);
            flakes(g);
        }
        "snowy-rainy" => {
            cloud(g, cx, cy - s / 8, s * 90 / 100, false);
            flakes(g);
            drops(g, 2);
        }
        "lightning" | "lightning-rainy" => {
            cloud(g, cx, cy - s / 8, s * 90 / 100, true);
            bolt(g);
            if condition == "lightning-rainy" {
                drops(g, 2);
            }
        }
        "fog" => bars(g, &[100, 80, 100]),
        "windy" | "windy-variant" => bars(g, &[70, 100, 55]),
        "exceptional" => g.text_centered(cx, cy - 16, "!", C_ERROR, TXT_L),
        _ => cloud(g, cx, cy, s * 80 / 100, false),
    }
}

/// A cloud w wide, centred on (x, y): two puffs on a rounded base.
fn cloud(g: &mut Gfx, x: i32, y: i32, w: i32, dark: bool) {
    let (top, bottom) = if dark { (0xc3cbd3, 0xa5afb9) } else { (0xeef1f4, 0xcfd6dd) };
    let h = w * 36 / 100;
    g.circle(x - w / 6, y - h / 6, w * 22 / 100, top, bottom);
    g.circle(x + w / 8, y - h / 3, w * 28 / 100, top, bottom);
    g.rrect(x - w / 2, y - h / 6, w, h, h / 2, top, bottom);
}
