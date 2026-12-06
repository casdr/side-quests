//! Renders the dashboard on this machine with the Wii's own drawing code
//! and made-up states, for screenshots and quick layout checks:
//!
//!   cargo run -p preview -- [dashboard.yaml] [out.bmp]
//!
//! Every entity gets a plausible state for its domain; the agenda uses the
//! demo events. Nothing talks to Home Assistant.

extern crate alloc;

#[path = "../../src/gfx.rs"]
#[allow(dead_code)]
mod gfx;
#[path = "../../src/ui.rs"]
#[allow(dead_code)]
mod ui;

use dashboard_core::config::Config;
use dashboard_core::state::EntityState;
use dashboard_core::time::{self, Tz};
use dashboard_core::{agenda, json, layout};

use gfx::Gfx;

/// Saturday 5 December 2026, 18:42 UTC.
const NOW: i64 = 1_796_496_120;

fn main() {
    let args: Vec<String> = std::env::args().collect();
    let yaml_path = args.get(1).map_or("dashboard.yaml", String::as_str);
    let out = args.get(2).map_or("preview.bmp", String::as_str);

    let mut cfg = Config::from_ini("host=demo\ntoken=demo\ndashboard=/local/demo.yaml\n").expect("config");
    let yaml = std::fs::read_to_string(yaml_path).unwrap_or_else(|e| panic!("{yaml_path}: {e}"));
    cfg.apply_yaml(&yaml).unwrap_or_else(|e| panic!("{yaml_path}: {e}"));

    let tz = Tz::for_zone("Europe/Amsterdam").expect("zone");
    let today = tz.local(NOW).date();
    let states: Vec<EntityState> = cfg.entities.iter().enumerate().map(|(i, id)| state(id, i)).collect();
    let events = agenda::demo(&cfg, &today);

    let mut g = Gfx::offscreen(640, 480);
    let rects = layout::tiles(&cfg, g.width, g.height);
    let selected = (0..cfg.tiles.len()).find(|&i| !cfg.tiles[i].agenda).unwrap_or(0);
    ui::draw_background(&mut g);
    let v = ui::TileView { st: &states, events: &events, agenda_start: &today };
    for (i, &r) in rects.iter().enumerate() {
        ui::draw_tile(&mut g, &cfg, i, r, &v, i == selected, false);
    }
    let status = ui::Status { text: "Connected to Home Assistant", ok: true, live: true, updated: NOW };
    let panel_y = layout::panel_y(g.height);
    ui::draw_bottom(&mut g, &cfg, &states, &tz, NOW, NOW, panel_y, &status);

    std::fs::write(out, g.screenshot()).unwrap_or_else(|e| panic!("{out}: {e}"));
    println!("{out}: {}x{}", g.width, g.height);
}

/// A believable state for an entity, by its domain. i varies the choice.
fn state(id: &str, i: usize) -> EntityState {
    let iso = |t: i64| {
        let tm = time::Tm::from_unix(t);
        format!("{}T{:02}:{:02}:00+00:00", tm.date(), tm.hour, tm.min)
    };
    let (state, attrs) = match id.split('.').next().unwrap_or("") {
        "light" => (if i % 2 == 0 { "on" } else { "off" }, r#""brightness":180"#.to_string()),
        "fan" | "switch" | "input_boolean" => ("off", String::new()),
        "cover" => ("open", r#""current_position":100"#.to_string()),
        "climate" => (
            "heat",
            r#""current_temperature":20.5,"temperature":21,"hvac_action":"heating","current_humidity":48,
               "hvac_modes":["off","heat"],"preset_modes":["home","away","sleep"],"preset_mode":"home""#
                .to_string(),
        ),
        "media_player" => (
            "playing",
            r#""media_title":"Blue in Green","media_artist":"Miles Davis","volume_level":0.25,
               "source_list":["Radio 1","Jazz FM"]"#
                .to_string(),
        ),
        "weather" => ("partlycloudy", r#""temperature":7.4"#.to_string()),
        "sensor" if id.contains("rain") => {
            return parse(id, &iso(NOW + 2 * 3600), r#""device_class":"timestamp""#)
        }
        "sensor" => ("9.1", r#""unit_of_measurement":"°C""#.to_string()),
        _ => ("on", String::new()),
    };
    parse(id, state, &attrs)
}

fn parse(id: &str, state: &str, attrs: &str) -> EntityState {
    let text = format!(r#"{{"state":"{state}","attributes":{{{attrs}}}}}"#);
    let j = json::parse(&text).unwrap_or_else(|| panic!("bad mock json for {id}"));
    EntityState::from_json(id, &j).expect("state")
}
