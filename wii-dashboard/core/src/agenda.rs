//! Calendar events: calendar.get_events' answer, and which go on which day.

use alloc::format;
use alloc::string::String;
use alloc::vec::Vec;

use crate::config::Config;
use crate::json::Json;
use crate::time;

#[derive(Debug, Clone, Default, PartialEq)]
pub struct Event {
    /// Index into Config::calendars.
    pub calendar: usize,
    /// "2026-12-07" all day, else "2026-12-07T09:00:00+01:00".
    pub start: String,
    pub end: String,
    pub summary: String,
}

impl Event {
    pub fn all_day(&self) -> bool {
        self.start.len() == 10
    }

    /// Whether the event covers day "YYYY-MM-DD".
    pub fn on_day(&self, day: &str) -> bool {
        let start = self.start.get(..10).unwrap_or(&self.start);
        let end = if self.end.is_empty() { start } else { self.end.get(..10).unwrap_or(&self.end) };
        if self.all_day() {
            // the end date is exclusive
            start <= day && (day < end || start == end)
        } else {
            start <= day && day <= end
        }
    }
}

pub const MAX_EVENTS: usize = 64;

/// {"service_response": {"calendar.x": {"events": [{"start": ..}]}}}
pub fn parse(cfg: &Config, j: &Json) -> Option<Vec<Event>> {
    let resp = j.get("service_response")?;
    let mut out = Vec::new();
    for (key, cal) in resp.members() {
        let Some(calendar) = cfg.calendars.iter().position(|c| &c.entity_id == key) else { continue };
        for e in cal.get("events").map(Json::as_array).unwrap_or(&[]) {
            let ev = Event { calendar, start: e.str_of("start"), end: e.str_of("end"), summary: e.str_of("summary") };
            if !ev.start.is_empty() && out.len() < MAX_EVENTS {
                out.push(ev);
            }
        }
    }
    Some(out)
}

/// The events of one day, all-day ones first, without the duplicates two
/// shared calendars give.
pub fn for_day<'a>(events: &'a [Event], day: &str) -> Vec<&'a Event> {
    let mut out: Vec<&Event> = Vec::new();
    for e in events.iter().filter(|e| e.on_day(day)) {
        if !out.iter().any(|o| o.summary == e.summary && o.start == e.start) {
            out.push(e);
        }
    }
    out.sort_by(|a, b| b.all_day().cmp(&a.all_day()).then_with(|| a.start.cmp(&b.start)));
    out
}

/// Made-up events from today on, for showing the screen off without
/// anyone's real calendar.
pub fn demo(cfg: &Config, today: &str) -> Vec<Event> {
    const DEMO: &[(i64, &str, &str, usize)] = &[
        (0, "", "Market day", 0),
        (0, "10:00", "Yoga in the park", 0),
        (0, "13:00", "Lunch with a friend", 0),
        (0, "19:30", "Pizza night", 0),
        (1, "", "Paper bin out", 0),
        (1, "09:00", "Team standup", 1),
        (1, "11:30", "Design review", 1),
        (1, "15:00", "Dentist", 0),
        (1, "20:00", "Football on TV", 0),
        (2, "08:45", "Coffee with a colleague", 1),
        (2, "12:00", "Lunch", 1),
        (2, "17:30", "Gym", 0),
        (2, "21:00", "Movie night", 0),
    ];
    DEMO.iter()
        .filter_map(|&(day, at, summary, cal)| {
            let (date, _) = time::add_days(today, day)?;
            Some(Event {
                calendar: if cal < cfg.calendars.len() { cal } else { 0 },
                start: if at.is_empty() { date } else { format!("{date}T{at}:00") },
                end: String::new(),
                summary: summary.into(),
            })
        })
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::config::Calendar;
    use crate::json;

    fn ev(start: &str, end: &str, summary: &str) -> Event {
        Event { calendar: 0, start: start.into(), end: end.into(), summary: summary.into() }
    }

    #[test]
    fn days_and_order() {
        let events = [
            ev("2026-12-07T09:00:00+01:00", "2026-12-07T10:00:00+01:00", "Standup"),
            ev("2026-12-07", "2026-12-08", "Bin day"),
            ev("2026-12-06", "2026-12-09", "Trip"),
            ev("2026-12-07T09:00:00+01:00", "2026-12-07T10:00:00+01:00", "Standup"),
        ];
        let day = for_day(&events, "2026-12-07");
        let names: Vec<&str> = day.iter().map(|e| e.summary.as_str()).collect();
        assert_eq!(names, ["Trip", "Bin day", "Standup"]); // all-day first, then by start
        assert!(for_day(&events, "2026-12-09").is_empty()); // exclusive end
    }

    #[test]
    fn parses_service_response() {
        let mut cfg = Config::default();
        cfg.calendars.push(Calendar { entity_id: "calendar.a".into(), color: 0 });
        let j = json::parse(
            r#"{"changed_states":[],"service_response":{"calendar.a":{"events":[{"start":"2026-12-07","end":"2026-12-08","summary":"X"}]},"calendar.zz":{"events":[{"start":"2026-12-07"}]}}}"#,
        )
        .unwrap();
        let events = parse(&cfg, &j).unwrap();
        assert_eq!(events.len(), 1);
        assert_eq!(events[0].summary, "X");
    }

    #[test]
    fn demo_starts_today() {
        let events = demo(&Config::default(), "2026-12-31");
        assert_eq!(events[0].start, "2026-12-31");
        assert_eq!(events.last().unwrap().start, "2027-01-02T21:00:00");
    }
}
