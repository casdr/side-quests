//! Home Assistant dashboard for the Wii. Tiles on the TV, point with the
//! Wii Remote: A toggles, +/- dims a light, sets the thermostat or the Sonos
//! volume, 1 reloads the dashboard, HOME exits. The network runs in its own
//! threads so the picture never stalls on a slow request: one keeps a
//! websocket open for live states, the other polls when that is down and
//! does the button presses, agenda and clock over HTTP.

#![no_std]
#![no_main]
extern crate alloc;

mod gfx;
mod ha;
mod menu;
mod sys;
mod ui;
mod update;
mod weather;
mod ws;

use alloc::collections::VecDeque;
use alloc::ffi::CString;
use alloc::format;
use alloc::string::String;
use alloc::sync::Arc;
use alloc::vec::Vec;
use core::ffi::{c_char, c_void, CStr};
use core::sync::atomic::{AtomicBool, Ordering};

use dashboard_core::agenda::{self, Event};
use dashboard_core::config::Config;
use dashboard_core::layout::{self, Rect};
use dashboard_core::state::EntityState;
use dashboard_core::time::Tz;
use ogc_rs::ffi;

use gfx::Gfx;
use menu::Menu;
use sys::Mutex;
use ui::*;

static QUIT: AtomicBool = AtomicBool::new(false);
static POWER_OFF: AtomicBool = AtomicBool::new(false);
/// Makes the worker stop and the dashboard load again.
static RELOAD: AtomicBool = AtomicBool::new(false);

fn quit() -> bool {
    QUIT.load(Ordering::Relaxed)
}

/// The network threads end on a quit or a reload.
fn stopping() -> bool {
    quit() || RELOAD.load(Ordering::Relaxed)
}

unsafe extern "C" fn on_power() {
    POWER_OFF.store(true, Ordering::Relaxed);
    QUIT.store(true, Ordering::Relaxed);
}

unsafe extern "C" fn on_wpad_power(_chan: i32) {
    POWER_OFF.store(true, Ordering::Relaxed);
    QUIT.store(true, Ordering::Relaxed);
}

unsafe extern "C" fn on_reset(_irq: u32, _ctx: *mut c_void) {
    QUIT.store(true, Ordering::Relaxed);
}

const AGENDA_REFRESH: i64 = 300;
const MAX_QUEUE: usize = 8;
/// With the websocket up, a full fetch over HTTP only as a safety net.
const LIVE_REFRESH: i64 = 120;
/// Seconds between websocket attempts while it is down.
const LIVE_RETRY: u32 = 10;
/// How long a forecast stays good, and how soon a failed one is retried.
const FORECAST_REFRESH: i64 = 900;
const FORECAST_RETRY: i64 = 30;

/// What the network threads and the screen share, under the lock.
pub struct Shared {
    pub states: Vec<EntityState>,
    queue: VecDeque<(String, String)>,
    /// Bumped by every press and every live change: a fetch that started
    /// before one is stale.
    action_gen: u32,
    status: String,
    ok: bool,
    /// The websocket is up and subscribed.
    live: bool,
    /// Wii time of the last good fetch.
    last_update: i64,
    agenda: Vec<Event>,
    /// The first day the agenda covers, "" before it loaded.
    agenda_start: String,
    tz: Tz,
    /// The forecast screen is open: the worker fetches the forecast.
    want_forecast: bool,
    forecast: weather::Data,
}

impl Shared {
    fn new(cfg: &Config) -> Shared {
        Shared {
            states: alloc::vec![EntityState::default(); cfg.entities.len()],
            queue: VecDeque::new(),
            action_gen: 0,
            status: "Connecting...".into(),
            ok: false,
            live: false,
            last_update: 0,
            agenda: Vec::new(),
            agenda_start: String::new(),
            tz: Tz::default(),
            want_forecast: false,
            forecast: weather::Data::default(),
        }
    }

    pub fn enqueue(&mut self, service: &str, json: String) {
        self.action_gen = self.action_gen.wrapping_add(1);
        if self.queue.len() < MAX_QUEUE {
            self.queue.push_back((service.into(), json));
        }
    }

    fn set_status(&mut self, ok: bool, msg: String) {
        self.ok = ok;
        self.status = msg;
    }
}

// ---- worker ------------------------------------------------------------------

/// main() has brought the network up before starting this.
fn worker(cfg: Arc<Config>, shared: Arc<Mutex<Shared>>) {
    let (mut last_fetch, mut last_agenda, mut last_tz, mut last_forecast) = (0i64, 0i64, 0i64, 0i64);
    let mut agenda_day = String::new();
    let (mut fetch_soon, mut tz) = (true, None::<Tz>);

    while !stopping() {
        // Home Assistant's time zone, for the clock and the agenda. Its
        // clock itself comes along with every answer.
        if tz.is_none() {
            if sys::wii_time() - last_tz < 30 {
                sys::sleep_ms(100);
                continue;
            }
            last_tz = sys::wii_time();
            match ha::fetch_timezone(&cfg) {
                Ok(z) => tz = Some(z),
                Err((ha::Error::UnknownZone, z)) => {
                    shared.lock().set_status(false, ha::Error::UnknownZone.text());
                    tz = Some(z);
                }
                Err((e, _)) => {
                    shared.lock().set_status(false, e.text());
                    continue;
                }
            }
            shared.lock().tz = tz.clone().unwrap();
        }
        let zone = tz.as_ref().unwrap();

        // The agenda: every few minutes, and right after midnight.
        let now = ha::now();
        let today = zone.local(now).date();
        if (!cfg.calendars.is_empty() || cfg.agenda_demo)
            && (today != agenda_day || now - last_agenda >= AGENDA_REFRESH)
        {
            last_agenda = now;
            let events =
                if cfg.agenda_demo { Ok(agenda::demo(&cfg, &today)) } else { ha::fetch_agenda(&cfg, &today) };
            match events {
                Ok(events) => {
                    agenda_day = today.clone();
                    let mut sh = shared.lock();
                    sh.agenda = events;
                    sh.agenda_start = today;
                }
                Err(e) => shared.lock().set_status(false, e.text()),
            }
        }

        // The forecast, while its screen is open.
        if let Some(w) = cfg.weather.filter(|_| shared.lock().want_forecast) {
            let now = sys::wii_time();
            if last_forecast == 0 || now - last_forecast >= FORECAST_REFRESH {
                let id = &cfg.entities[w];
                let got = ha::fetch_forecast(&cfg, id, "hourly")
                    .and_then(|h| Ok((h, ha::fetch_forecast(&cfg, id, "daily")?)));
                let mut sh = shared.lock();
                match got {
                    Ok((hourly, daily)) => {
                        last_forecast = now;
                        sh.forecast = weather::Data { hourly, daily, error: String::new(), loaded: true };
                    }
                    Err(e) => {
                        last_forecast = now - FORECAST_REFRESH + FORECAST_RETRY;
                        sh.forecast.error = e.text();
                    }
                }
            }
        }

        let todo = shared.lock().queue.pop_front();
        if let Some((service, json)) = todo {
            if let Err(e) = ha::call(&cfg, &service, &json) {
                shared.lock().set_status(false, e.text());
            }
            // Live, the change arrives by itself; else fetch it.
            if !shared.lock().live {
                fetch_soon = true;
                sys::sleep_ms(300); // let the state change land in HA
            }
            continue;
        }

        let every = if shared.lock().live { LIVE_REFRESH } else { cfg.refresh as i64 };
        if fetch_soon || sys::wii_time() - last_fetch >= every {
            let gen = shared.lock().action_gen;
            let fresh = ha::fetch_states(&cfg);
            last_fetch = sys::wii_time();
            fetch_soon = false;

            let mut sh = shared.lock();
            match fresh {
                Ok(states) => {
                    // A press during the fetch made this answer stale.
                    if gen == sh.action_gen {
                        sh.states = states;
                    }
                    sh.set_status(true, format!("Connected to {}", cfg.host));
                    sh.last_update = last_fetch;
                }
                Err(e) => sh.set_status(false, e.text()),
            }
        }
        sys::sleep_ms(100);
    }
}

/// Keeps the websocket open; while it is down, worker() polls.
fn live_worker(cfg: Arc<Config>, shared: Arc<Mutex<Shared>>) {
    while !stopping() {
        let result = ws::run(
            &cfg,
            &stopping,
            &mut |live| shared.lock().live = live,
            &mut |changes| {
                let mut sh = shared.lock();
                for (i, s) in changes {
                    sh.states[i] = s;
                }
                // An HTTP fetch under way is older than this.
                sh.action_gen = sh.action_gen.wrapping_add(1);
                sh.last_update = sys::wii_time();
            },
        );
        shared.lock().live = false;
        // A refused token shows; other failures only turn the dot amber,
        // as polling carries on.
        if let Err(e @ ha::Error::Http(401)) = result {
            shared.lock().set_status(false, e.text());
        }
        for _ in 0..LIVE_RETRY * 10 {
            if stopping() {
                return;
            }
            sys::sleep_ms(100);
        }
    }
}

// ---- input -------------------------------------------------------------------

struct Pad {
    down: u32,
    /// Where the remote points, if at the screen.
    ir: Option<(i32, i32)>,
}

fn scan() -> Pad {
    unsafe {
        ffi::WPAD_ScanPads();
        let down = ffi::WPAD_ButtonsDown(0);
        let wd = ffi::WPAD_Data(0);
        let ir = if !wd.is_null() && (*wd).ir.valid != 0 {
            Some(((*wd).ir.x as i32, (*wd).ir.y as i32))
        } else {
            None
        };
        Pad { down, ir }
    }
}

const B_A: u32 = ffi::WPAD_BUTTON_A;
const B_B: u32 = ffi::WPAD_BUTTON_B;
const B_1: u32 = ffi::WPAD_BUTTON_1;
const B_2: u32 = ffi::WPAD_BUTTON_2;
const B_HOME: u32 = ffi::WPAD_BUTTON_HOME;
const B_PLUS: u32 = ffi::WPAD_BUTTON_PLUS;
const B_MINUS: u32 = ffi::WPAD_BUTTON_MINUS;

/// The D-pad as a direction.
fn dpad(down: u32) -> Option<(i32, i32)> {
    if down & ffi::WPAD_BUTTON_LEFT != 0 {
        Some((-1, 0))
    } else if down & ffi::WPAD_BUTTON_RIGHT != 0 {
        Some((1, 0))
    } else if down & ffi::WPAD_BUTTON_UP != 0 {
        Some((0, -1))
    } else if down & ffi::WPAD_BUTTON_DOWN != 0 {
        Some((0, 1))
    } else {
        None
    }
}

/// Shows msg until A (true) or HOME (false) is pressed.
fn error_screen(g: &mut Gfx, msg: &str, hint: &str) -> bool {
    while !quit() {
        let pad = scan();
        if pad.down & B_HOME != 0 {
            return false;
        }
        if pad.down & B_A != 0 {
            return true;
        }
        message_screen(g, msg, C_ERROR, Some(hint));
    }
    false
}

// ---- config ------------------------------------------------------------------

/// config.ini from SD or USB: next to boot.dol, then apps/ha-dashboard. It
/// is never built in: the token would then travel with every published
/// update.
fn load_config(argv0: Option<&CStr>) -> Result<Config, String> {
    if !sys::mount_storage() {
        return Err("No SD card or USB drive with apps/ha-dashboard/config.ini".into());
    }
    let mut paths: Vec<CString> = Vec::new();
    if let Some(dir) = argv0.and_then(|a| a.to_str().ok()).and_then(|a| a.rsplit_once('/')) {
        paths.push(CString::new(format!("{}/config.ini", dir.0)).unwrap_or_default());
    }
    paths.push(c"usb:/apps/ha-dashboard/config.ini".into());
    paths.push(c"sd:/apps/ha-dashboard/config.ini".into());
    let text = paths
        .iter()
        .find_map(|p| sys::read_file(p))
        .ok_or_else(|| String::from("apps/ha-dashboard/config.ini not found"))?;
    Config::from_ini(&String::from_utf8_lossy(&text))
}

/// Brings up the network and reads the dashboard YAML from Home Assistant.
/// None: exit.
fn load_dashboard(g: &mut Gfx, base: &Config, net_up: &mut bool) -> Option<Config> {
    while !quit() {
        if !*net_up {
            message_screen(g, "Connecting to the network...", C_TEXT, None);
            *net_up = ha::net_init().is_some();
            if !*net_up {
                if !error_screen(g, "No network.", "Press A to try again, HOME to exit.") {
                    return None;
                }
                continue;
            }
        }
        // A newer published build replaces this one and never comes back.
        update::check(g, base);
        if base.dashboard.is_empty() {
            return Some(base.clone()); // the tiles come from config.ini
        }

        message_screen(g, &format!("Loading {}...", base.dashboard), C_TEXT, None);
        let msg = match ha::fetch_text(base, &base.dashboard) {
            Ok(text) => {
                let mut cfg = base.clone();
                match cfg.apply_yaml(&text) {
                    Ok(()) => return Some(cfg),
                    Err(e) => e,
                }
            }
            Err(ha::Error::Http(404)) => format!("Cannot load {}: not found (404)", base.dashboard),
            Err(e) => format!("Cannot load {}: {}", base.dashboard, e.text()),
        };
        if !error_screen(g, &msg, "Fix the file on Home Assistant, then press A to try again. HOME exits.") {
            return None;
        }
    }
    None
}

// ---- tiles -------------------------------------------------------------------

/// A on a tile: queues the call and shows the result at once. Called with
/// the lock held.
fn activate(cfg: &Config, sh: &mut Shared, menu: &mut Menu, i: usize) {
    let t = &cfg.tiles[i];
    if t.agenda {
        return;
    }
    let ids: Vec<String> = same_domain(cfg, t).map(|e| ha::quoted(&cfg.entities[e])).collect();
    let json = format!("{{\"entity_id\":[{}]}}", ids.join(","));
    match kind(cfg, t) {
        Kind::Light | Kind::Toggle => {
            let on = any_state(cfg, t, &sh.states, &["on"]);
            sh.enqueue(if on { "homeassistant/turn_off" } else { "homeassistant/turn_on" }, json);
            let (from, to) = if on { ("on", "off") } else { ("off", "on") };
            for &e in &t.entities {
                if sh.states[e].state == from {
                    sh.states[e].state = to.into();
                }
            }
        }
        Kind::Cover => {
            let service = if any_state(cfg, t, &sh.states, &["opening", "closing"]) {
                "cover/stop_cover"
            } else if any_state(cfg, t, &sh.states, &["open"]) {
                "cover/close_cover"
            } else {
                "cover/open_cover"
            };
            sh.enqueue(service, json);
        }
        Kind::Media | Kind::Climate => menu.open(i),
        Kind::Action => {
            let d = cfg.domain(t.entities[0]);
            let service = format!("{d}/{}", if d.contains("button") { "press" } else { "turn_on" });
            sh.enqueue(&service, json);
        }
        Kind::Sensor | Kind::Agenda => {}
    }
}

/// Writes the screen as screenshot-<n>.bmp next to boot.dol and shows the
/// result for a second.
fn save_screenshot(g: &mut Gfx) {
    let bmp = g.screenshot();
    let path = |dir: &str, name: &str| CString::new(format!("{dir}/{name}")).unwrap_or_default();
    let saved = update::DIRS.iter().find(|d| sys::file_exists(&path(d, "boot.dol"))).and_then(|dir| {
        let name = format!("screenshot-{}.bmp", sys::wii_time());
        sys::write_file(&path(dir, &name), &bmp).then(|| format!("{dir}/{name}"))
    });
    match saved {
        Some(p) => message_screen(g, &format!("Saved {p}"), C_TEXT, None),
        None => message_screen(g, "Cannot save a screenshot: no drive with apps/ha-dashboard", C_ERROR, None),
    }
    sys::sleep_ms(1000);
}

/// One dashboard, until HOME (false) or 1 (true: load it again).
fn run(g: &mut Gfx, cfg: Arc<Config>) -> bool {
    let shared = Arc::new(Mutex::new(Shared::new(&cfg)));
    RELOAD.store(false, Ordering::Relaxed);
    let thread = {
        let (cfg, shared) = (cfg.clone(), shared.clone());
        sys::Thread::spawn(256 * 1024, 40, move || worker(cfg, shared))
    };
    let live_thread = {
        let (cfg, shared) = (cfg.clone(), shared.clone());
        sys::Thread::spawn(256 * 1024, 40, move || live_worker(cfg, shared))
    };

    let rects: Vec<Rect> = layout::tiles(&cfg, g.width, g.height);
    let panel_y = layout::panel_y(g.height);
    let is_agenda = |i: usize| cfg.tiles[i].agenda;
    let mut selected = (0..cfg.tiles.len()).find(|&i| !is_agenda(i)).unwrap_or(0);
    let mut menu = Menu::default();
    let mut weather_open = false;
    let (mut flash_tile, mut flash_frames) = (None, 0u32);
    let mut reload = false;

    while !quit() {
        let pad = scan();
        let down = pad.down;

        let weather_hover = !weather_open
            && menu.tile.is_none()
            && cfg.weather.is_some()
            && pad.ir.is_some_and(|(x, y)| weather::area(g).contains(x, y));

        let (view, events, agenda_start, tz, status, ok, live, updated, forecast) = {
            let mut sh = shared.lock();
            if weather_open {
                // The forecast has the remote; any of these closes it.
                if down & (B_A | B_B | B_HOME) != 0 {
                    weather_open = false;
                    sh.want_forecast = false;
                }
            } else if weather_hover && down & B_A != 0 {
                weather_open = true;
                sh.want_forecast = true;
            } else if menu.tile.is_some() {
                // The menu has the remote.
                if let Some((x, y)) = pad.ir {
                    menu.point(x, y);
                }
                if let Some((dx, dy)) = dpad(down) {
                    menu.step(dx, dy);
                }
                if down & B_A != 0 {
                    menu.activate(&cfg, &mut sh);
                }
                // + and -: the volume, or the thermostat's target.
                if let Some(tile) = menu.tile {
                    if down & B_PLUS != 0 {
                        menu.adjust(&cfg, &mut sh, tile, 1);
                    }
                    if down & B_MINUS != 0 {
                        menu.adjust(&cfg, &mut sh, tile, -1);
                    }
                }
                if down & (B_B | B_HOME) != 0 {
                    menu.tile = None;
                }
            } else {
                if down & B_HOME != 0 {
                    break;
                }
                if down & B_1 != 0 {
                    reload = true;
                    break;
                }
                if let Some(hit) = pad.ir.and_then(|(x, y)| (0..rects.len()).find(|&i| !is_agenda(i) && rects[i].contains(x, y))) {
                    selected = hit;
                }
                if let Some((dx, dy)) = dpad(down) {
                    if !rects.is_empty() {
                        selected = layout::nearest(&rects, is_agenda, selected, dx, dy);
                    }
                }
                if !cfg.tiles.is_empty() {
                    if down & B_A != 0 {
                        activate(&cfg, &mut sh, &mut menu, selected);
                        flash_tile = Some(selected);
                        flash_frames = 4;
                    }
                    if down & B_PLUS != 0 {
                        menu.adjust(&cfg, &mut sh, selected, 1);
                    }
                    if down & B_MINUS != 0 {
                        menu.adjust(&cfg, &mut sh, selected, -1);
                    }
                }
            }
            menu.tick();
            (
                sh.states.clone(),
                sh.agenda.clone(),
                sh.agenda_start.clone(),
                sh.tz.clone(),
                sh.status.clone(),
                sh.ok,
                sh.live,
                sh.last_update,
                if weather_open { Some(sh.forecast.clone()) } else { None },
            )
        };

        draw_background(g);
        let v = TileView { st: &view, events: &events, agenda_start: &agenda_start };
        for (i, &r) in rects.iter().enumerate() {
            draw_tile(g, &cfg, i, r, &v, i == selected, flash_tile == Some(i) && flash_frames > 0);
        }
        let status = ui::Status { text: &status, ok, live, updated, weather_hover };
        draw_bottom(g, &cfg, &view, &tz, ha::now(), sys::wii_time(), panel_y, &status);
        menu.draw(g, &cfg, &view);
        if let Some(data) = &forecast {
            weather::draw(g, &cfg, &view, data, &tz, ha::now());
        }
        // 2: a screenshot, taken before the pointer is drawn.
        if down & B_2 != 0 {
            save_screenshot(g);
        }
        if let Some((x, y)) = pad.ir {
            g.cursor(x, y);
        }
        g.end();
        flash_frames = flash_frames.saturating_sub(1);
    }

    if reload && !quit() {
        message_screen(g, "Reloading...", C_TEXT, None);
    }
    RELOAD.store(true, Ordering::Relaxed);
    thread.join();
    live_thread.join();
    reload && !quit()
}

#[no_mangle]
extern "C" fn main(argc: i32, argv: *const *const c_char) -> i32 {
    // The channel's forwarder leaves the USB drive open in IOS and starts us
    // without reloading it, so the drive would not open again. Reload IOS
    // first, as the Homebrew Channel does before it starts an app.
    unsafe {
        let ios = ffi::IOS_GetVersion();
        if ios > 0 {
            ffi::IOS_ReloadIOS(ios);
        }
    }
    let mut g = Gfx::init();
    unsafe {
        ffi::WPAD_Init();
        ffi::WPAD_SetDataFormat(-1, ffi::WPAD_FMT_BTNS_ACC_IR as i32);
        ffi::WPAD_SetVRes(-1, g.width as u32, g.height as u32);
        ffi::SYS_SetPowerCallback(Some(on_power));
        ffi::SYS_SetResetCallback(Some(on_reset));
        ffi::WPAD_SetPowerButtonCallback(Some(on_wpad_power));
    }

    let argv0 = if argc > 0 && !argv.is_null() {
        unsafe { (!(*argv).is_null()).then(|| CStr::from_ptr(*argv)) }
    } else {
        None
    };
    match load_config(argv0) {
        Err(e) => {
            error_screen(&mut g, &e, "See config.example.ini. Press HOME to exit.");
        }
        Ok(base) => {
            let mut net_up = false;
            while let Some(cfg) = load_dashboard(&mut g, &base, &mut net_up) {
                if !run(&mut g, Arc::new(cfg)) {
                    break;
                }
            }
        }
    }

    if POWER_OFF.load(Ordering::Relaxed) {
        unsafe { ffi::SYS_ResetSystem(ffi::SYS_POWEROFF as i32, 0, 0) };
    }
    0
}
