//! One entity's state, from GET /api/states/<id>.

use alloc::string::String;
use alloc::vec::Vec;

use crate::json::Json;
use crate::time;

#[derive(Debug, Clone, Default, PartialEq)]
pub struct EntityState {
    /// Filled by the last fetch.
    pub known: bool,
    pub state: String,
    pub name: String,
    pub unit: String,

    // climate
    pub current: String,
    pub target: String,
    /// hvac_action, "" when the thermostat does not say.
    pub action: String,
    pub step: f32,
    pub min_temp: f32,
    pub max_temp: f32,
    pub humidity: Option<i32>,
    /// hvac_modes; the state is the current one.
    pub modes: Vec<String>,
    pub presets: Vec<String>,
    pub preset: String,

    // media_player
    pub title: String,
    pub artist: String,
    pub volume: Option<i32>,
    /// The source or radio channel playing.
    pub source: String,
    pub sources: Vec<String>,

    // weather
    pub temperature: String,
    // cover
    pub position: Option<i32>,
    /// Timestamp sensors: the state as Unix seconds.
    pub timestamp: Option<i64>,
}

pub const MAX_SOURCES: usize = 24;
pub const MAX_MODES: usize = 8;

fn strings(v: Option<&Json>, max: usize) -> Vec<String> {
    v.map(Json::as_array)
        .unwrap_or(&[])
        .iter()
        .map(Json::text)
        .filter(|s| !s.is_empty())
        .take(max)
        .collect()
}

fn domain_is(id: &str, domain: &str) -> bool {
    id.strip_prefix(domain).is_some_and(|r| r.starts_with('.'))
}

impl EntityState {
    pub fn from_json(id: &str, j: &Json) -> Option<EntityState> {
        j.get("state")?;
        let empty = Json::Obj(Vec::new());
        let a = j.get("attributes").unwrap_or(&empty);
        let mut s = EntityState {
            known: true,
            state: j.str_of("state"),
            name: a.str_of("friendly_name"),
            unit: a.str_of("unit_of_measurement"),
            ..Default::default()
        };

        if domain_is(id, "climate") {
            s.current = a.str_of("current_temperature");
            s.target = a.str_of("temperature");
            s.action = a.str_of("hvac_action");
            s.step = a.get("target_temp_step").and_then(Json::as_f32).filter(|&v| v > 0.0).unwrap_or(0.5);
            s.min_temp = a.get("min_temp").and_then(Json::as_f32).unwrap_or(5.0);
            s.max_temp = a.get("max_temp").and_then(Json::as_f32).unwrap_or(30.0);
            s.humidity = a.get("current_humidity").and_then(Json::as_f32).map(|h| libm::roundf(h) as i32);
            s.modes = strings(a.get("hvac_modes"), MAX_MODES);
            s.presets = strings(a.get("preset_modes"), MAX_MODES);
            s.preset = a.str_of("preset_mode");
        } else if domain_is(id, "media_player") {
            s.title = a.str_of("media_title");
            s.artist = a.str_of("media_artist");
            s.volume = a.get("volume_level").and_then(Json::as_f32).map(|v| libm::roundf(v * 100.0) as i32);
            s.source = a.str_of("source");
            // Radio from the favourites shows as a channel, not a source.
            if s.source.is_empty() {
                s.source = a.str_of("media_channel");
            }
            s.sources = strings(a.get("source_list"), MAX_SOURCES);
        } else if domain_is(id, "weather") {
            s.temperature = a.str_of("temperature");
        } else if domain_is(id, "cover") {
            s.position = a.get("current_position").and_then(Json::as_f32).map(|p| p as i32);
        } else if a.str_of("device_class") == "timestamp" {
            s.timestamp = time::parse_iso(&s.state);
        }
        Some(s)
    }

    pub fn unavailable(&self) -> bool {
        !self.known || self.state == "unavailable" || self.state == "unknown"
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::json;

    #[test]
    fn climate() {
        let j = json::parse(
            r#"{"state":"heat","attributes":{"hvac_modes":["off","heat"],"min_temp":5.0,"max_temp":35.0,
            "target_temp_step":0.5,"preset_modes":["none","comfort"],"current_temperature":17.3,
            "temperature":13.0,"current_humidity":70.0,"hvac_action":"idle","preset_mode":"none",
            "friendly_name":"Living Room"}}"#,
        )
        .unwrap();
        let s = EntityState::from_json("climate.living", &j).unwrap();
        assert_eq!((s.current.as_str(), s.target.as_str(), s.action.as_str()), ("17.3", "13.0", "idle"));
        assert_eq!(s.humidity, Some(70));
        assert_eq!(s.modes, ["off", "heat"]);
        assert_eq!(s.max_temp, 35.0);
        assert_eq!(s.name, "Living Room");
    }

    #[test]
    fn media_falls_back_to_channel() {
        let j = json::parse(
            r#"{"state":"playing","attributes":{"volume_level":0.25,"source":null,"media_channel":"Radio 2","source_list":["A",""]}}"#,
        )
        .unwrap();
        let s = EntityState::from_json("media_player.x", &j).unwrap();
        assert_eq!(s.volume, Some(25));
        assert_eq!(s.source, "Radio 2");
        assert_eq!(s.sources, ["A"]);
    }

    #[test]
    fn rejects_non_state() {
        assert!(EntityState::from_json("light.x", &json::parse(r#"{"message":"x"}"#).unwrap()).is_none());
    }
}
