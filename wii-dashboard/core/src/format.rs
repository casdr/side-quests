//! How values read on screen.

use alloc::format;
use alloc::string::String;

pub const DEG: &str = "°";

/// "17.3" + "°C" -> "17.3°C"; "1234" + "W" -> "1234 W"; text as it is.
pub fn number(val: &str, unit: &str) -> String {
    let Ok(v) = val.trim().parse::<f64>() else {
        return if unit.is_empty() { val.into() } else { format!("{val} {unit}") };
    };
    let sep = if unit.is_empty() || unit.starts_with(DEG) || unit == "%" { "" } else { " " };
    if v == libm::trunc(v) && v.abs() < 1e9 {
        format!("{}{sep}{unit}", v as i64)
    } else {
        format!("{v:.1}{sep}{unit}")
    }
}

/// "partly_cloudy" -> "Partly cloudy"
pub fn capitalised(s: &str) -> String {
    let s = s.replace('_', " ");
    let mut c = s.chars();
    match c.next() {
        Some(f) => f.to_uppercase().chain(c).collect(),
        None => String::new(),
    }
}

pub fn weather_name(condition: &str) -> &str {
    match condition {
        "clear-night" => "Clear",
        "cloudy" => "Cloudy",
        "exceptional" => "Warning",
        "fog" => "Fog",
        "hail" => "Hail",
        "lightning" => "Thunder",
        "lightning-rainy" => "Thunderstorm",
        "partlycloudy" => "Partly cloudy",
        "pouring" => "Pouring",
        "rainy" => "Rain",
        "snowy" => "Snow",
        "snowy-rainy" => "Sleet",
        "sunny" => "Sunny",
        "windy" | "windy-variant" => "Windy",
        other => other,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn numbers() {
        assert_eq!(number("17.3", "°C"), "17.3°C");
        assert_eq!(number("13.0", DEG), "13°");
        assert_eq!(number("1234", "W"), "1234 W");
        assert_eq!(number("70", "%"), "70%");
        assert_eq!(number("on", ""), "on");
        assert_eq!(number("12.345", ""), "12.3");
    }

    #[test]
    fn words() {
        assert_eq!(capitalised("partly_cloudy"), "Partly cloudy");
        assert_eq!(capitalised(""), "");
        assert_eq!(weather_name("partlycloudy"), "Partly cloudy");
    }
}
