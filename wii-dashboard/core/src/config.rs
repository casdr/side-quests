//! config.ini (the connection) and the dashboard YAML (what the screen
//! shows), into one Config.

use alloc::format;
use alloc::string::{String, ToString};
use alloc::vec::Vec;

use crate::yaml::{self, Node};

pub const MAX_TILES: usize = 16;
pub const MAX_TILE_ENTITIES: usize = 4;
pub const MAX_ENTITIES: usize = 64;
pub const MAX_CALENDARS: usize = 6;
pub const MAX_FAVORITES: usize = 8;

#[derive(Debug, Clone, Default, PartialEq)]
pub struct Tile {
    /// Indexes into Config::entities. The first decides the tile type; the
    /// others with the same domain are switched along with it, and a sensor
    /// after a thermostat is shown as its humidity.
    pub entities: Vec<usize>,
    pub label: String,
    /// Grid columns taken.
    pub span: usize,
    /// The calendar strip instead of an entity.
    pub agenda: bool,
}

#[derive(Debug, Clone, PartialEq)]
pub struct Calendar {
    pub entity_id: String,
    pub color: u32,
}

/// Something the music menu can start with media_player.play_media.
#[derive(Debug, Clone, PartialEq)]
pub struct Favorite {
    pub name: String,
    pub content_id: String,
    pub content_type: String,
}

#[derive(Debug, Clone, PartialEq)]
pub struct Config {
    pub host: String,
    pub port: u16,
    pub token: String,
    pub title: String,
    /// POSIX TZ rule; empty: Home Assistant's own time zone.
    pub timezone: String,
    /// Path of the YAML on Home Assistant, e.g. /local/wii-dashboard.yaml.
    pub dashboard: String,
    /// Where new builds are published on Home Assistant, without the
    /// extension: /local/wii-dashboard gives .version and .dol. Empty: off.
    pub update: String,
    pub refresh: u32,
    pub columns: usize,

    /// Every entity the screen shows, each once.
    pub entities: Vec<String>,
    pub weather: Option<usize>,
    pub weather_max: Option<usize>,
    pub weather_rain: Option<usize>,
    pub tiles: Vec<Tile>,

    pub calendars: Vec<Calendar>,
    pub agenda_days: u32,
    /// Made-up events instead of the real calendars.
    pub agenda_demo: bool,

    pub favorites: Vec<Favorite>,
}

impl Default for Config {
    fn default() -> Self {
        Config {
            host: String::new(),
            port: 8123,
            token: String::new(),
            title: "Home Assistant".into(),
            timezone: String::new(),
            dashboard: String::new(),
            update: String::new(),
            refresh: 5,
            columns: 4,
            entities: Vec::new(),
            weather: None,
            weather_max: None,
            weather_rain: None,
            tiles: Vec::new(),
            calendars: Vec::new(),
            agenda_days: 3,
            agenda_demo: false,
            favorites: Vec::new(),
        }
    }
}

/// Only what Home Assistant allows: these end up in URLs and JSON as they are.
pub fn valid_entity_id(id: &str) -> bool {
    let Some(dot) = id.find('.') else { return false };
    dot > 0
        && dot + 1 < id.len()
        && id.len() < 64
        && id.bytes().all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == b'_' || c == b'.')
}

/// JSON strings take these as they are.
fn json_safe(s: &str) -> bool {
    !s.contains(['"', '\\'])
}

fn parse_color(s: &str) -> u32 {
    u32::from_str_radix(s.trim().trim_start_matches('#'), 16).unwrap_or(0x5aa9ff)
}

impl Config {
    /// The index of id in entities, adding it when new.
    pub fn intern(&mut self, id: &str) -> Option<usize> {
        if !valid_entity_id(id) {
            return None;
        }
        if let Some(i) = self.entities.iter().position(|e| e == id) {
            return Some(i);
        }
        if self.entities.len() >= MAX_ENTITIES {
            return None;
        }
        self.entities.push(id.to_string());
        Some(self.entities.len() - 1)
    }

    pub fn domain(&self, entity: usize) -> &str {
        let id = &self.entities[entity];
        &id[..id.find('.').unwrap_or(id.len())]
    }

    fn clamp(&mut self) {
        self.refresh = self.refresh.max(2);
        if !(2..=5).contains(&self.columns) {
            self.columns = 4;
        }
        if !(1..=7).contains(&self.agenda_days) {
            self.agenda_days = 3;
        }
    }

    /// config.ini: key=value lines, # and ; comments.
    pub fn from_ini(text: &str) -> Result<Config, String> {
        let mut cfg = Config::default();
        for line in text.lines() {
            let l = line.trim();
            if l.is_empty() || l.starts_with('#') || l.starts_with(';') {
                continue;
            }
            let Some((key, val)) = l.split_once('=') else { continue };
            let (key, val) = (key.trim(), val.trim());
            match key {
                "host" => cfg.host = val.into(),
                "port" => cfg.port = val.parse().unwrap_or(8123),
                "token" => cfg.token = val.into(),
                "title" => cfg.title = val.into(),
                "timezone" => cfg.timezone = val.into(),
                "dashboard" => cfg.dashboard = val.into(),
                "update" => cfg.update = val.into(),
                "refresh" => cfg.refresh = val.parse().unwrap_or(5),
                "columns" => cfg.columns = val.parse().unwrap_or(4),
                "weather" => cfg.weather = cfg.intern(val),
                "weather_max" => cfg.weather_max = cfg.intern(val),
                "weather_rain" => cfg.weather_rain = cfg.intern(val),
                "agenda_days" => cfg.agenda_days = val.parse().unwrap_or(3),
                "agenda_demo" => cfg.agenda_demo = val.parse::<i32>().unwrap_or(0) != 0,
                "tile" => cfg.ini_tile(val),
                "calendar" if cfg.calendars.len() < MAX_CALENDARS => {
                    // calendar=<entity>|<RRGGBB>
                    let (id, color) = val.split_once('|').unwrap_or((val, "5aa9ff"));
                    if valid_entity_id(id.trim()) {
                        cfg.calendars.push(Calendar { entity_id: id.trim().into(), color: parse_color(color) });
                    }
                }
                "favorite" if cfg.favorites.len() < MAX_FAVORITES => {
                    // favorite=<name>|<media_content_id>[|<media_content_type>]
                    let mut parts = val.split('|').map(str::trim);
                    let (Some(name), Some(id)) = (parts.next(), parts.next()) else { continue };
                    let fav = Favorite {
                        name: name.into(),
                        content_id: id.into(),
                        content_type: parts.next().unwrap_or("playlist").into(),
                    };
                    if !id.is_empty() && json_safe(name) && json_safe(id) && json_safe(&fav.content_type) {
                        cfg.favorites.push(fav);
                    }
                }
                _ => {}
            }
        }
        cfg.clamp();
        if cfg.host.is_empty() || cfg.token.is_empty() {
            return Err("host and token are required in config.ini".into());
        }
        if cfg.tiles.is_empty() && cfg.dashboard.is_empty() {
            return Err("No dashboard= or tile= lines in config.ini".into());
        }
        Ok(cfg)
    }

    /// tile=<entity>[+<entity>...]|<label>[|<span>]
    fn ini_tile(&mut self, val: &str) {
        if self.tiles.len() >= MAX_TILES {
            return;
        }
        let mut parts = val.split('|');
        let ids = parts.next().unwrap_or("").trim();
        let mut tile = Tile {
            label: parts.next().unwrap_or("").trim().into(),
            span: parts.next().and_then(|s| s.trim().parse().ok()).filter(|&s| s > 1).unwrap_or(1),
            ..Tile::default()
        };
        if ids == "agenda" {
            tile.agenda = true;
            self.tiles.push(tile);
            return;
        }
        for id in ids.split('+') {
            if let Some(i) = self.intern(id.trim()) {
                if tile.entities.len() < MAX_TILE_ENTITIES {
                    tile.entities.push(i);
                }
            }
        }
        if !tile.entities.is_empty() {
            self.tiles.push(tile);
        }
    }

    /// The screen's contents (tiles, agenda, weather, favourites) from the
    /// dashboard YAML. On an error nothing changes.
    pub fn apply_yaml(&mut self, text: &str) -> Result<(), String> {
        let root = yaml::parse(text)?;
        if !root.is_map() {
            return Err("dashboard: expected keys such as tiles:".into());
        }
        let mut cfg = Config {
            entities: Vec::new(),
            tiles: Vec::new(),
            calendars: Vec::new(),
            favorites: Vec::new(),
            weather: None,
            weather_max: None,
            weather_rain: None,
            ..self.clone()
        };

        let s = |key: &str| root.get(key).and_then(Node::as_str);
        let int = |n: Option<&Node>| n.and_then(Node::as_int).filter(|&v| v >= 0);
        if let Some(t) = s("title") {
            cfg.title = t.into();
        }
        if let Some(t) = s("timezone") {
            cfg.timezone = t.into();
        }
        if let Some(v) = int(root.get("columns")) {
            cfg.columns = v as usize;
        }
        if let Some(v) = int(root.get("refresh")) {
            cfg.refresh = v as u32;
        }

        if let Some(w) = root.get("weather") {
            let id = |k: &str| w.get(k).and_then(Node::as_str).unwrap_or("");
            match w.as_str() {
                Some(e) => cfg.weather = cfg.intern(e),
                None => {
                    cfg.weather = cfg.intern(id("entity"));
                    cfg.weather_max = cfg.intern(id("max"));
                    cfg.weather_rain = cfg.intern(id("rain"));
                }
            }
        }

        let tiles = root.get("tiles").filter(|t| matches!(t.kind, yaml::Kind::Seq(_)));
        let tiles = tiles.ok_or_else(|| String::from("dashboard: tiles: must be a list"))?;
        for t in tiles.items() {
            cfg.yaml_tile(t)?;
        }

        if let Some(a) = root.get("agenda") {
            if let Some(v) = int(a.get("days")) {
                cfg.agenda_days = v as u32;
            }
            if let Some(v) = a.get("demo").and_then(Node::as_bool) {
                cfg.agenda_demo = v;
            }
            for c in a.get("calendars").map(Node::items).unwrap_or(&[]) {
                if cfg.calendars.len() >= MAX_CALENDARS {
                    break;
                }
                let id = if c.is_map() { c.get("entity").and_then(Node::as_str) } else { c.as_str() };
                let id = id.unwrap_or("");
                if !valid_entity_id(id) {
                    return Err(format!("dashboard line {}: bad calendar '{id}'", c.line));
                }
                let color = c.get("color").and_then(Node::as_str).map_or(0x5aa9ff, parse_color);
                cfg.calendars.push(Calendar { entity_id: id.into(), color });
            }
        }

        for f in root.get("favorites").map(Node::items).unwrap_or(&[]) {
            if cfg.favorites.len() >= MAX_FAVORITES {
                break;
            }
            let get = |k: &str| f.get(k).and_then(Node::as_str);
            let fav = Favorite {
                name: get("name").unwrap_or("").into(),
                content_id: get("uri").unwrap_or("").into(),
                content_type: get("type").unwrap_or("playlist").into(),
            };
            if fav.content_id.is_empty()
                || !json_safe(&fav.name)
                || !json_safe(&fav.content_id)
                || !json_safe(&fav.content_type)
            {
                return Err(format!("dashboard line {}: favourite needs a uri, without \" or \\", f.line));
            }
            cfg.favorites.push(fav);
        }

        cfg.clamp();
        if cfg.tiles.is_empty() {
            return Err("dashboard: no tiles".into());
        }
        *self = cfg;
        Ok(())
    }

    /// - light.x
    /// - entity: light.x | [cover.a, cover.b]
    ///   name: Label
    ///   span: 2
    /// - agenda: true
    fn yaml_tile(&mut self, node: &Node) -> Result<(), String> {
        if self.tiles.len() >= MAX_TILES {
            return Ok(());
        }
        let mut tile = Tile { span: 1, ..Tile::default() };
        let mut ent = Some(node);
        if node.is_map() {
            ent = node.get("entity");
            tile.label = node.get("name").and_then(Node::as_str).unwrap_or("").into();
            tile.span = node.get("span").and_then(Node::as_int).filter(|&s| s > 1).unwrap_or(1) as usize;
            if node.get("agenda").and_then(Node::as_bool) == Some(true) {
                tile.agenda = true;
                self.tiles.push(tile);
                return Ok(());
            }
        }
        let ent = ent.ok_or_else(|| format!("dashboard line {}: tile without entity", node.line))?;
        let ids: Vec<&Node> = match &ent.kind {
            yaml::Kind::Seq(items) => items.iter().collect(),
            _ => alloc::vec![ent],
        };
        for e in ids {
            let id = e.as_str().unwrap_or("");
            let i = self
                .intern(id)
                .ok_or_else(|| format!("dashboard line {}: bad entity id '{id}'", e.line))?;
            if tile.entities.len() < MAX_TILE_ENTITIES {
                tile.entities.push(i);
            }
        }
        if !tile.entities.is_empty() {
            self.tiles.push(tile);
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const INI: &str = "host=10.0.0.2\nport=8123\ntoken=abc\ndashboard=/local/x.yaml\n";

    #[test]
    fn ini_needs_host_token_and_tiles() {
        assert!(Config::from_ini("host=a\n").is_err());
        assert!(Config::from_ini("host=a\ntoken=b\n").is_err());
        let c = Config::from_ini(INI).unwrap();
        assert_eq!(c.dashboard, "/local/x.yaml");
    }

    #[test]
    fn legacy_ini_tiles() {
        let c = Config::from_ini(
            "host=a\ntoken=b\ntile=cover.a+cover.b|Curtains\ntile=agenda||4\ncalendar=calendar.x|#ff9f43\nfavorite=A|spotify:x\n",
        )
        .unwrap();
        assert_eq!(c.tiles.len(), 2);
        assert_eq!(c.tiles[0].entities, [0, 1]);
        assert!(c.tiles[1].agenda && c.tiles[1].span == 4);
        assert_eq!(c.calendars[0].color, 0xff9f43);
        assert_eq!(c.favorites[0].content_type, "playlist");
    }

    #[test]
    fn the_real_dashboard() {
        let mut c = Config::from_ini(INI).unwrap();
        c.apply_yaml(include_str!("../../dashboard.yaml")).unwrap();
        assert_eq!(c.title, "Living room");
        assert_eq!(c.tiles.len(), 9);
        assert_eq!(c.tiles[3].entities.len(), 2);
        assert!(c.tiles[8].agenda && c.tiles[8].span == 4);
        assert_eq!(c.entities[c.weather.unwrap()], "weather.knmi");
        assert!(c.weather_max.is_some() && c.weather_rain.is_some());
        assert_eq!(c.calendars.len(), 2);
        assert_eq!(c.favorites.len(), 4);
        assert!(!c.agenda_demo);
    }

    #[test]
    fn a_bad_dashboard_changes_nothing() {
        let mut c = Config::from_ini(INI).unwrap();
        c.apply_yaml("tiles:\n  - light.a\n").unwrap();
        let before = c.clone();
        assert_eq!(c.apply_yaml("tiles:\n  - entity: Light A\n").unwrap_err(), "dashboard line 2: bad entity id 'Light A'");
        assert_eq!(c, before);
        assert!(c.apply_yaml("title: x\n").is_err());
    }
}
