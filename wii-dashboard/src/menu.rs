//! A on a media player opens the music menu: favourites, the speaker's radio
//! stations, play/pause and volume. A on a thermostat opens the climate
//! menu: target temperature, HVAC mode and preset. + and - set the volume or
//! the target, B or HOME close either.

use alloc::format;
use alloc::string::String;
use alloc::vec::Vec;

use dashboard_core::config::{Config, Tile};
use dashboard_core::format::{capitalised, number, DEG};
use dashboard_core::layout::{self, Rect};
use dashboard_core::state::EntityState;

use crate::gfx::{Gfx, TXT_L, TXT_M, TXT_S, TXT_XL};
use crate::ha::{body, quoted};
use crate::ui::*;
use crate::Shared;

const VOLUME_STEP: i32 = 5;
const DIAL_Y: i32 = 160;
const DIAL_R: i32 = 86;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum What {
    Close,
    Play,
    VolDown,
    VolUp,
    Favorite,
    Radio,
    TempDown,
    TempUp,
    Mode,
    Preset,
}

#[derive(Clone, Copy)]
struct Item {
    r: Rect,
    what: What,
    index: usize,
}

#[derive(Default)]
pub struct Menu {
    /// The tile whose menu is open.
    pub tile: Option<usize>,
    items: Vec<Item>,
    sel: usize,
    /// The volume just set, shown until Home Assistant catches up.
    volume_wanted: Option<i32>,
    volume_hold: u32,
}

/// Called with the lock held: moves a thermostat's target one step, within
/// its limits, and shows it at once.
pub fn step_target(cfg: &Config, sh: &mut Shared, tile: usize, dir: i32) {
    let e = cfg.tiles[tile].entities[0];
    let s = &mut sh.states[e];
    let Ok(v) = s.target.trim().parse::<f32>() else { return };
    let step = if s.step > 0.0 { s.step } else { 0.5 };
    let mut v = libm::roundf(v / step + dir as f32) * step;
    if s.max_temp > s.min_temp {
        v = v.clamp(s.min_temp, s.max_temp);
    }
    s.target = format!("{v:.1}");
    sh.enqueue("climate/set_temperature", body(&cfg.entities[e], &format!(",\"temperature\":{v:.1}")));
}

impl Menu {
    pub fn open(&mut self, tile: usize) {
        self.tile = Some(tile);
        self.sel = 0;
        self.items.clear();
    }

    pub fn tick(&mut self) {
        self.volume_hold = self.volume_hold.saturating_sub(1);
    }

    fn is_climate(&self, cfg: &Config) -> bool {
        self.tile.is_some_and(|t| kind(cfg, &cfg.tiles[t]) == Kind::Climate)
    }

    fn shown_volume(&self, s: &EntityState) -> i32 {
        match self.volume_wanted {
            Some(v) if self.volume_hold > 0 => v,
            _ => s.volume.unwrap_or(0).max(0),
        }
    }

    /// Called with the lock held.
    pub fn set_volume(&mut self, cfg: &Config, sh: &mut Shared, tile: usize, v: i32) {
        let e = cfg.tiles[tile].entities[0];
        let v = v.clamp(0, 100);
        sh.enqueue(
            "media_player/volume_set",
            body(&cfg.entities[e], &format!(",\"volume_level\":{}.{:02}", v / 100, v % 100)),
        );
        sh.states[e].volume = Some(v);
        self.volume_wanted = Some(v);
        self.volume_hold = 150; // frames: HA's own answer takes a moment
    }

    /// + or - on a tile, or in its menu. Called with the lock held.
    pub fn adjust(&mut self, cfg: &Config, sh: &mut Shared, tile: usize, dir: i32) {
        let t = &cfg.tiles[tile];
        match kind(cfg, t) {
            Kind::Light => {
                let ids: Vec<String> = same_domain(cfg, t).map(|e| quoted(&cfg.entities[e])).collect();
                sh.enqueue(
                    "light/turn_on",
                    format!("{{\"entity_id\":[{}],\"brightness_step_pct\":{}}}", ids.join(","), dir * 10),
                );
            }
            Kind::Climate => step_target(cfg, sh, tile, dir),
            Kind::Media => {
                let v = self.shown_volume(&sh.states[t.entities[0]]);
                self.set_volume(cfg, sh, tile, v + dir * VOLUME_STEP);
            }
            _ => {}
        }
    }

    fn add(&mut self, what: What, index: usize, x: i32, y: i32, w: i32, h: i32) {
        self.items.push(Item { r: Rect::new(x, y, w, h), what, index });
    }

    /// A row of pill buttons for the climate menu, at most 130 wide.
    fn add_row(&mut self, what: What, n: usize, x: i32, y: i32, w: i32) {
        if n == 0 {
            return;
        }
        let bw = ((w - (n as i32 - 1) * 8) / n as i32).min(130);
        for i in 0..n {
            self.add(what, i, x + i as i32 * (bw + 8), y, bw, 40);
        }
    }

    /// Where everything goes; rebuilt each frame as the station list can
    /// change.
    fn layout(&mut self, cfg: &Config, s: &EntityState, g: &Gfx) -> Rect {
        let p = Rect::new(28, 22, g.width - 56, g.height - 44);
        let keep = self.sel;
        self.items.clear();
        self.add(What::Close, 0, p.x + p.w - 54, p.y + 14, 40, 40);

        if self.is_climate(cfg) {
            let (cx, cy) = (p.x + p.w / 2, p.y + DIAL_Y);
            self.add(What::TempDown, 0, cx - DIAL_R - 92, cy - 28, 56, 56);
            self.add(What::TempUp, 0, cx + DIAL_R + 36, cy - 28, 56, 56);
            self.add_row(What::Mode, s.modes.len(), p.x + 24, p.y + 290, p.w - 48);
            self.add_row(What::Preset, s.presets.len(), p.x + 24, p.y + 366, p.w - 48);
        } else {
            let nf = cfg.favorites.len().min(4) as i32;
            if nf > 0 {
                let w = (p.w - 48 - (nf - 1) * 8) / nf;
                for i in 0..nf {
                    self.add(What::Favorite, i as usize, p.x + 24 + i * (w + 8), p.y + 102, w, 42);
                }
            }
            let (cols, th, tg) = (4, 30, 6);
            let gy = if nf > 0 { p.y + 176 } else { p.y + 102 };
            let rows = (p.y + p.h - 64 - gy + tg) / (th + tg);
            let tw = (p.w - 48 - (cols - 1) * tg) / cols;
            for i in 0..s.sources.len().min((rows * cols).max(0) as usize) {
                let (c, r) = (i as i32 % cols, i as i32 / cols);
                self.add(What::Radio, i, p.x + 24 + c * (tw + tg), gy + r * (th + tg), tw, th);
            }
            let by = p.y + p.h - 52;
            self.add(What::Play, 0, p.x + 22, by, 40, 40);
            self.add(What::VolDown, 0, p.x + 80, by + 4, 32, 32);
            self.add(What::VolUp, 0, p.x + p.w - 120, by + 4, 32, 32);
        }
        self.sel = if keep < self.items.len() { keep } else { 0 };
        p
    }

    /// The pointer and the D-pad.
    pub fn point(&mut self, x: i32, y: i32) {
        if let Some(i) = self.items.iter().position(|it| it.r.contains(x, y)) {
            self.sel = i;
        }
    }

    pub fn step(&mut self, dx: i32, dy: i32) {
        if self.items.is_empty() {
            return;
        }
        let rects: Vec<Rect> = self.items.iter().map(|it| it.r).collect();
        self.sel = layout::nearest(&rects, |_| false, self.sel.min(rects.len() - 1), dx, dy);
    }

    /// A on the selected item. Called with the lock held.
    pub fn activate(&mut self, cfg: &Config, sh: &mut Shared) {
        let (Some(tile), Some(&it)) = (self.tile, self.items.get(self.sel)) else { return };
        let e = cfg.tiles[tile].entities[0];
        let id = cfg.entities[e].as_str();
        match it.what {
            What::Close => self.tile = None,
            What::Play => {
                sh.enqueue("media_player/media_play_pause", body(id, ""));
                let s = &mut sh.states[e];
                s.state = (if s.state == "playing" { "paused" } else { "playing" }).into();
            }
            What::VolDown | What::VolUp => {
                let dir = if it.what == What::VolUp { 1 } else { -1 };
                let v = self.shown_volume(&sh.states[e]);
                self.set_volume(cfg, sh, tile, v + dir * VOLUME_STEP);
            }
            What::Favorite => {
                let Some(f) = cfg.favorites.get(it.index) else { return };
                sh.enqueue(
                    "media_player/play_media",
                    body(
                        id,
                        &format!(
                            ",\"media_content_id\":{},\"media_content_type\":{},\"enqueue\":\"replace\"",
                            quoted(&f.content_id),
                            quoted(&f.content_type)
                        ),
                    ),
                );
                let s = &mut sh.states[e];
                s.state = "playing".into();
                s.title = f.name.clone();
                s.artist.clear();
                s.source.clear();
            }
            What::Radio => {
                let Some(name) = sh.states[e].sources.get(it.index).cloned() else { return };
                sh.enqueue("media_player/select_source", body(id, &format!(",\"source\":{}", quoted(&name))));
                let s = &mut sh.states[e];
                s.state = "playing".into();
                s.source = name;
            }
            What::TempDown | What::TempUp => step_target(cfg, sh, tile, if it.what == What::TempUp { 1 } else { -1 }),
            What::Mode => {
                let Some(m) = sh.states[e].modes.get(it.index).cloned() else { return };
                sh.enqueue("climate/set_hvac_mode", body(id, &format!(",\"hvac_mode\":{}", quoted(&m))));
                sh.states[e].state = m;
            }
            What::Preset => {
                let Some(m) = sh.states[e].presets.get(it.index).cloned() else { return };
                sh.enqueue("climate/set_preset_mode", body(id, &format!(",\"preset_mode\":{}", quoted(&m))));
                sh.states[e].preset = m;
            }
        }
    }

    pub fn draw(&mut self, g: &mut Gfx, cfg: &Config, st: &[EntityState]) {
        let Some(tile) = self.tile else { return };
        let t = &cfg.tiles[tile];
        let s = &st[t.entities[0]];
        let p = self.layout(cfg, s, g);

        g.dim(55);
        g.rrect(p.x - 2, p.y - 2, p.w + 4, p.h + 4, 20, 0xc5cbd1, 0xb3bac1);
        g.rrect(p.x, p.y, p.w, p.h, 18, 0xffffff, 0xeef1f4);
        let label = if t.label.is_empty() { &s.name } else { &t.label };
        g.text(p.x + 24, p.y + 16, label, C_TEXT, TXT_L, p.w - 100);

        if self.is_climate(cfg) {
            self.draw_climate(g, cfg, t, st, s, p);
        } else {
            self.draw_music(g, cfg, s, p);
        }
    }

    fn round_item(g: &mut Gfx, it: &Item, selected: bool) {
        let r = it.r.w / 2;
        let (cx, cy) = (it.r.x + r, it.r.y + r);
        if selected {
            g.circle(cx, cy, r + 4, C_SELECT, C_SELECT);
        }
        round_button(g, cx, cy, r);
    }

    fn close_button(g: &mut Gfx, it: &Item, selected: bool) {
        Self::round_item(g, it, selected);
        g.text_centered(it.r.x + it.r.w / 2, it.r.y + 6, "x", C_DIM, TXT_M);
    }

    /// A pill button; active ones take the given look.
    fn pill(g: &mut Gfx, it: &Item, selected: bool, l: &Look, text: &str) {
        let r = it.r;
        if selected {
            g.rrect(r.x - 4, r.y - 4, r.w + 8, r.h + 8, 24, C_SELECT, C_SELECT);
        }
        let border = if selected { 0xffffff } else { l.border };
        g.rrect(r.x, r.y, r.w, r.h, 20, border, border);
        g.rrect(r.x + 2, r.y + 2, r.w - 4, r.h - 4, 18, l.top, l.bottom);
        g.text_centered(r.x + r.w / 2, r.y + 10, text, l.text, TXT_S);
    }

    fn draw_climate(&self, g: &mut Gfx, cfg: &Config, t: &Tile, st: &[EntityState], s: &EntityState, p: Rect) {
        let heating = s.action == "heating";
        let off = s.state == "off";

        // What it is doing now.
        let mut line = capitalised(doing(s));
        if !s.preset.is_empty() && s.preset != "none" {
            line.push_str(&format!("  -  {}", capitalised(&s.preset)));
        }
        g.text(p.x + 24, p.y + 54, &line, if heating { 0xc0682e } else { C_DIM }, TXT_S, p.w - 100);

        // The dial: target large, current and humidity below.
        let (cx, cy) = (p.x + p.w / 2, p.y + DIAL_Y);
        let ring = if off { 0xc5cbd1 } else if heating { 0xf0a070 } else { 0x7fcdeb };
        g.circle(cx, cy, DIAL_R + 3, 0xb9c1c9, 0xa9b2bb);
        g.circle(cx, cy, DIAL_R, ring, ring);
        g.circle(cx, cy, DIAL_R - 9, 0xffffff, if heating { 0xfff3ea } else { 0xeef1f4 });
        g.text_centered(cx, cy - 56, "Target", C_DIM, TXT_S);
        let target = if off { String::from("Off") } else { number(&s.target, DEG) };
        g.text_centered(cx, cy - 36, &target, if off { C_DIM } else { C_TEXT }, TXT_XL);
        let hum = s.humidity.or_else(|| {
            t.entities[1..]
                .iter()
                .find(|&&e| cfg.entities[e].starts_with("sensor.") && !st[e].unavailable())
                .and_then(|&e| st[e].state.trim().parse::<f32>().ok())
                .map(|h| libm::roundf(h) as i32)
        });
        let now = number(&s.current, DEG);
        let now = match hum {
            Some(h) => format!("Now {now}  {h}%"),
            None => format!("Now {now}"),
        };
        g.text_centered(cx, cy + 32, &now, C_DIM, TXT_S);

        if !s.modes.is_empty() {
            g.text(p.x + 24, p.y + 268, "Mode", C_ACCENT, TXT_S, 0);
        }
        if !s.presets.is_empty() {
            g.text(p.x + 24, p.y + 344, "Preset", C_ACCENT, TXT_S, 0);
        }

        for (i, it) in self.items.iter().enumerate() {
            let sel = i == self.sel;
            match it.what {
                What::Close => Self::close_button(g, it, sel),
                What::TempDown | What::TempUp => {
                    Self::round_item(g, it, sel);
                    let (cx, cy) = (it.r.x + it.r.w / 2, it.r.y + it.r.h / 2);
                    g.rrect(cx - 10, cy - 3, 20, 6, 3, C_ACCENT, C_ACCENT);
                    if it.what == What::TempUp {
                        g.rrect(cx - 3, cy - 10, 6, 20, 3, C_ACCENT, C_ACCENT);
                    }
                }
                What::Mode => {
                    let m = &s.modes[it.index];
                    let l = if *m != s.state {
                        &L_OFF
                    } else if m == "heat" {
                        &L_HEATING
                    } else {
                        &L_COVER
                    };
                    Self::pill(g, it, sel, l, &capitalised(m));
                }
                What::Preset => {
                    let m = &s.presets[it.index];
                    let active = *m == s.preset || (s.preset.is_empty() && m == "none");
                    Self::pill(g, it, sel, if active { &L_COVER } else { &L_OFF }, &capitalised(m));
                }
                _ => {}
            }
        }
    }

    fn draw_music(&self, g: &mut Gfx, cfg: &Config, s: &EntityState, p: Rect) {
        // What is playing.
        let mut now = capitalised(&s.state);
        if !s.title.is_empty() {
            now.push_str(&format!("  {}", s.title));
        }
        if !s.artist.is_empty() {
            now.push_str(&format!(" - {}", s.artist));
        }
        if !s.source.is_empty() && s.source != s.title {
            now.push_str(&format!("  ({})", s.source));
        }
        g.text(p.x + 24, p.y + 54, &now, C_DIM, TXT_S, p.w - 100);

        if !cfg.favorites.is_empty() {
            g.text(p.x + 24, p.y + 80, "Favourites", C_ACCENT, TXT_S, 0);
        }
        if let Some(it) = self.items.iter().find(|it| it.what == What::Radio) {
            g.text(p.x + 24, it.r.y - 22, "Radio", C_ACCENT, TXT_S, 0);
        }

        let vol = self.shown_volume(s);
        for (i, it) in self.items.iter().enumerate() {
            let sel = i == self.sel;
            let r = it.r;
            match it.what {
                What::Close => Self::close_button(g, it, sel),
                What::Favorite => {
                    draw_channel(g, r, &L_OFF, sel);
                    g.text(r.x + 12, r.y + 13, &cfg.favorites[it.index].name, C_TEXT, TXT_S, r.w - 20);
                }
                What::Radio => {
                    let name = &s.sources[it.index];
                    let l = if *name == s.source { &L_PLAYING } else { &L_OFF };
                    if sel {
                        g.rrect(r.x - 4, r.y - 4, r.w + 8, r.h + 8, 13, C_SELECT, C_SELECT);
                    }
                    let border = if sel { 0xffffff } else { l.border };
                    g.rrect(r.x, r.y, r.w, r.h, 9, border, border);
                    g.rrect(r.x + 2, r.y + 2, r.w - 4, r.h - 4, 7, l.top, l.bottom);
                    g.text(r.x + 10, r.y + 7, name, l.text, TXT_S, r.w - 18);
                }
                What::Play => {
                    Self::round_item(g, it, sel);
                    let (cx, cy) = (r.x + r.w / 2, r.y + r.h / 2);
                    if s.state == "playing" {
                        g.rrect(cx - 7, cy - 8, 5, 16, 2, C_ACCENT, C_ACCENT);
                        g.rrect(cx + 2, cy - 8, 5, 16, 2, C_ACCENT, C_ACCENT);
                    } else {
                        for y in -9..=9i32 {
                            let half = (9 - y.abs()) as f32 * 14.0 / 9.0;
                            g.span(cy + y, (cx - 5) as f32, (cx - 5) as f32 + half, C_ACCENT);
                        }
                    }
                }
                What::VolDown | What::VolUp => {
                    Self::round_item(g, it, sel);
                    let (cx, cy) = (r.x + r.w / 2, r.y + r.h / 2);
                    g.rrect(cx - 7, cy - 2, 14, 4, 2, C_ACCENT, C_ACCENT);
                    if it.what == What::VolUp {
                        g.rrect(cx - 2, cy - 7, 4, 14, 2, C_ACCENT, C_ACCENT);
                    }
                }
                _ => {}
            }
        }

        // The volume bar between - and +.
        let down = self.items.iter().find(|it| it.what == What::VolDown);
        let up = self.items.iter().find(|it| it.what == What::VolUp);
        if let (Some(down), Some(up)) = (down, up) {
            let (x0, x1) = (down.r.x + down.r.w + 14, up.r.x - 14);
            let cy = down.r.y + down.r.h / 2;
            g.rrect(x0, cy - 6, x1 - x0, 12, 6, 0xd5dadf, 0xe3e7ea);
            let fill = (x1 - x0) * vol / 100;
            if fill >= 12 {
                g.rrect(x0, cy - 6, fill, 12, 6, 0x5fd0f5, C_ACCENT);
            }
            g.text(up.r.x + up.r.w + 14, cy - 12, &format!("{vol}%"), C_TEXT, TXT_M, 0);
        }
    }
}
