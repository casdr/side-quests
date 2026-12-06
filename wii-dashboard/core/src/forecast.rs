//! The weather forecast, from weather.get_forecasts.

use alloc::format;
use alloc::string::String;
use alloc::vec::Vec;

use crate::json::{escape, Json};
use crate::time;

/// More than the screen shows; HA gives 24–48 hours and 7–10 days.
pub const MAX: usize = 48;

#[derive(Debug, Clone, Default, PartialEq)]
pub struct Forecast {
    /// Unix seconds.
    pub when: i64,
    pub condition: String,
    pub temp: Option<f32>,
    /// The day's low; daily forecasts only.
    pub low: Option<f32>,
    /// Precipitation in mm.
    pub rain: f32,
    /// Chance of precipitation in percent, when the source gives one.
    pub rain_chance: Option<i32>,
}

/// The body for POST /api/services/weather/get_forecasts?return_response;
/// kind is "hourly" or "daily".
pub fn request(entity: &str, kind: &str) -> String {
    format!("{{\"entity_id\":\"{}\",\"type\":\"{kind}\"}}", escape(entity))
}

/// The forecast for entity out of the service's answer.
pub fn parse(entity: &str, j: &Json) -> Option<Vec<Forecast>> {
    let list = j.get("service_response")?.get(entity)?.get("forecast")?;
    let num = |f: &Json, k: &str| f.get(k).and_then(Json::as_f32);
    Some(
        list.as_array()
            .iter()
            .filter_map(|f| {
                Some(Forecast {
                    when: time::parse_iso(f.get("datetime")?.as_str()?)?,
                    condition: f.str_of("condition"),
                    temp: num(f, "temperature"),
                    low: num(f, "templow"),
                    rain: num(f, "precipitation").unwrap_or(0.0),
                    rain_chance: num(f, "precipitation_probability").map(|p| libm::roundf(p) as i32),
                })
            })
            .take(MAX)
            .collect(),
    )
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::json::parse as json;

    #[test]
    fn request_body() {
        assert_eq!(request("weather.home", "daily"), "{\"entity_id\":\"weather.home\",\"type\":\"daily\"}");
    }

    #[test]
    fn parses_the_service_response() {
        let j = json(
            r#"{"changed_states":[],"service_response":{"weather.home":{"forecast":[
                {"condition":"rainy","datetime":"2026-12-06T13:00:00+00:00","temperature":7.4,
                 "precipitation":1.2,"precipitation_probability":80},
                {"condition":"sunny","datetime":"2026-12-07T11:00:00Z","temperature":9,"templow":2.5},
                {"condition":"bad","temperature":1}]}}}"#,
        )
        .unwrap();
        let f = parse("weather.home", &j).unwrap();
        assert_eq!(f.len(), 2, "one without a datetime is left out");
        assert_eq!(f[0].when, time::parse_iso("2026-12-06T13:00:00Z").unwrap());
        assert_eq!((f[0].condition.as_str(), f[0].temp, f[0].rain, f[0].rain_chance), ("rainy", Some(7.4), 1.2, Some(80)));
        assert_eq!((f[1].low, f[1].rain, f[1].rain_chance), (Some(2.5), 0.0, None));
        assert!(parse("weather.other", &j).is_none());
    }
}
