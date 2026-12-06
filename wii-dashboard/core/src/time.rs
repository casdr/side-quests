//! Civil time without libc: Unix seconds to dates, POSIX TZ rules for
//! daylight saving, and the date formats Home Assistant sends.

use alloc::format;
use alloc::string::String;

/// Days since 1970-01-01 for a civil date (Howard Hinnant's algorithm).
pub fn days_from_civil(y: i32, m: u32, d: u32) -> i64 {
    let y = y as i64 - (m <= 2) as i64;
    let era = if y >= 0 { y } else { y - 399 } / 400;
    let yoe = y - era * 400;
    let mp = (m as i64 + 9) % 12;
    let doy = (153 * mp + 2) / 5 + d as i64 - 1;
    let doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    era * 146097 + doe - 719468
}

pub fn civil_from_days(z: i64) -> (i32, u32, u32) {
    let z = z + 719468;
    let era = if z >= 0 { z } else { z - 146096 } / 146097;
    let doe = z - era * 146097;
    let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = (doy - (153 * mp + 2) / 5 + 1) as u32;
    let m = if mp < 10 { mp + 3 } else { mp - 9 } as u32;
    ((yoe + era * 400 + (m <= 2) as i64) as i32, m, d)
}

/// 0 = Sunday.
pub fn weekday(days: i64) -> u32 {
    (days + 4).rem_euclid(7) as u32
}

fn days_in_month(y: i32, m: u32) -> u32 {
    match m {
        4 | 6 | 9 | 11 => 30,
        2 if (y % 4 == 0 && y % 100 != 0) || y % 400 == 0 => 29,
        2 => 28,
        _ => 31,
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Tm {
    pub year: i32,
    pub month: u32,
    pub day: u32,
    pub hour: u32,
    pub min: u32,
    pub sec: u32,
    pub wday: u32,
}

impl Tm {
    pub fn from_unix(t: i64) -> Tm {
        let days = t.div_euclid(86400);
        let secs = t.rem_euclid(86400) as u32;
        let (year, month, day) = civil_from_days(days);
        Tm { year, month, day, hour: secs / 3600, min: secs / 60 % 60, sec: secs % 60, wday: weekday(days) }
    }

    /// "2026-12-06"
    pub fn date(&self) -> String {
        format!("{:04}-{:02}-{:02}", self.year, self.month, self.day)
    }
}

/// "2026-12-06" plus n days.
pub fn add_days(date: &str, n: i64) -> Option<(String, u32)> {
    let (y, m, d) = parse_date(date)?;
    let days = days_from_civil(y, m, d) + n;
    let (y, m, d) = civil_from_days(days);
    Some((format!("{y:04}-{m:02}-{d:02}"), weekday(days)))
}

fn parse_date(s: &str) -> Option<(i32, u32, u32)> {
    let mut it = s.get(..10)?.split('-');
    let y = it.next()?.parse().ok()?;
    let m = it.next()?.parse().ok()?;
    let d = it.next()?.parse().ok()?;
    ((1..=12).contains(&m) && (1..=31).contains(&d)).then_some((y, m, d))
}

pub const WEEKDAYS: [&str; 7] = ["Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"];

/// "Sat, 05 Dec 2026 23:01:47 GMT", from an HTTP Date header.
pub fn parse_http_date(s: &str) -> Option<i64> {
    const MONTHS: [&str; 12] = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"];
    let mut it = s.split_whitespace().skip(1);
    let d: u32 = it.next()?.parse().ok()?;
    let mon = it.next()?;
    let m = MONTHS.iter().position(|&n| n == mon)? as u32 + 1;
    let y: i32 = it.next()?.parse().ok()?;
    let (hh, mm, ss) = parse_hms(it.next()?)?;
    Some(days_from_civil(y, m, d) * 86400 + (hh * 3600 + mm * 60 + ss) as i64)
}

fn parse_hms(s: &str) -> Option<(u32, u32, u32)> {
    let mut it = s.split(':');
    let h = it.next()?.parse().ok()?;
    let m = it.next()?.parse().ok()?;
    let sec = it.next().map_or(Some(0), |x| x.get(..2).unwrap_or(x).parse().ok())?;
    Some((h, m, sec))
}

/// "2026-12-06T14:05:00+01:00" (or Z, or without an offset: UTC) to Unix
/// seconds.
pub fn parse_iso(s: &str) -> Option<i64> {
    let (y, m, d) = parse_date(s)?;
    let rest = s.get(11..)?;
    let (hh, mm, ss) = parse_hms(rest.get(..8).unwrap_or(rest))?;
    let tz = rest.get(8..).unwrap_or("").trim_start_matches(|c: char| c == '.' || c.is_ascii_digit());
    let off = match tz.as_bytes().first() {
        Some(&sign @ (b'+' | b'-')) => {
            let (oh, om, _) = parse_hms(&tz[1..])?;
            let o = (oh * 3600 + om * 60) as i64;
            if sign == b'+' { o } else { -o }
        }
        _ => 0,
    };
    Some(days_from_civil(y, m, d) * 86400 + (hh * 3600 + mm * 60 + ss) as i64 - off)
}

/// When daylight saving starts or ends: month, week (5: last), weekday,
/// seconds after local midnight.
#[derive(Debug, Clone, Copy, PartialEq)]
struct Rule {
    month: u32,
    week: u32,
    wday: u32,
    secs: i64,
}

impl Rule {
    /// The rule's local time in year y, as seconds since the epoch.
    fn local(&self, y: i32) -> i64 {
        let first = days_from_civil(y, self.month, 1);
        let mut day = 1 + (self.wday + 7 - weekday(first)) % 7 + (self.week - 1) * 7;
        while day > days_in_month(y, self.month) {
            day -= 7;
        }
        (first + day as i64 - 1) * 86400 + self.secs
    }
}

/// A POSIX TZ rule such as "CET-1CEST,M3.5.0,M10.5.0/3".
#[derive(Debug, Clone, PartialEq)]
pub struct Tz {
    /// Seconds east of UTC.
    std: i64,
    dst: Option<(i64, Rule, Rule)>,
}

impl Default for Tz {
    fn default() -> Self {
        Tz { std: 0, dst: None }
    }
}

/// The POSIX rules for the zones Home Assistant names.
const ZONES: &[(&str, &str)] = &[
    ("Europe/Amsterdam", "CET-1CEST,M3.5.0,M10.5.0/3"),
    ("Europe/Brussels", "CET-1CEST,M3.5.0,M10.5.0/3"),
    ("Europe/Luxembourg", "CET-1CEST,M3.5.0,M10.5.0/3"),
    ("Europe/Berlin", "CET-1CEST,M3.5.0,M10.5.0/3"),
    ("Europe/Paris", "CET-1CEST,M3.5.0,M10.5.0/3"),
    ("Europe/Madrid", "CET-1CEST,M3.5.0,M10.5.0/3"),
    ("Europe/Rome", "CET-1CEST,M3.5.0,M10.5.0/3"),
    ("Europe/Vienna", "CET-1CEST,M3.5.0,M10.5.0/3"),
    ("Europe/Zurich", "CET-1CEST,M3.5.0,M10.5.0/3"),
    ("Europe/Copenhagen", "CET-1CEST,M3.5.0,M10.5.0/3"),
    ("Europe/Oslo", "CET-1CEST,M3.5.0,M10.5.0/3"),
    ("Europe/Stockholm", "CET-1CEST,M3.5.0,M10.5.0/3"),
    ("Europe/Prague", "CET-1CEST,M3.5.0,M10.5.0/3"),
    ("Europe/Warsaw", "CET-1CEST,M3.5.0,M10.5.0/3"),
    ("Europe/London", "GMT0BST,M3.5.0/1,M10.5.0"),
    ("Europe/Dublin", "GMT0IST,M3.5.0/1,M10.5.0"),
    ("Europe/Lisbon", "WET0WEST,M3.5.0/1,M10.5.0"),
    ("Europe/Helsinki", "EET-2EEST,M3.5.0/3,M10.5.0/4"),
    ("Europe/Athens", "EET-2EEST,M3.5.0/3,M10.5.0/4"),
    ("UTC", "UTC0"),
    ("Etc/UTC", "UTC0"),
];

impl Tz {
    pub fn for_zone(name: &str) -> Option<Tz> {
        ZONES.iter().find(|(z, _)| *z == name).and_then(|(_, r)| Tz::parse(r))
    }

    /// A fixed offset, in seconds east of UTC.
    pub fn fixed(east: i64) -> Tz {
        Tz { std: east, dst: None }
    }

    pub fn parse(text: &str) -> Option<Tz> {
        let mut p = text.as_bytes();
        fn name(p: &mut &[u8]) -> Option<()> {
            if p.first() == Some(&b'<') {
                let end = p.iter().position(|&c| c == b'>')?;
                *p = &p[end + 1..];
            } else {
                let n = p.iter().take_while(|c| c.is_ascii_alphabetic()).count();
                if n < 3 {
                    return None;
                }
                *p = &p[n..];
            }
            Some(())
        }
        /// [+-]hh[:mm[:ss]] as seconds.
        fn offset(p: &mut &[u8]) -> Option<i64> {
            let sign = match p.first() {
                Some(b'-') => {
                    *p = &p[1..];
                    -1
                }
                Some(b'+') => {
                    *p = &p[1..];
                    1
                }
                _ => 1,
            };
            let mut secs = 0i64;
            for (i, mult) in [3600, 60, 1].into_iter().enumerate() {
                if i > 0 {
                    if p.first() != Some(&b':') {
                        break;
                    }
                    *p = &p[1..];
                }
                let n = p.iter().take_while(|c| c.is_ascii_digit()).count();
                if n == 0 {
                    return None;
                }
                let v: i64 = core::str::from_utf8(&p[..n]).ok()?.parse().ok()?;
                secs += v * mult;
                *p = &p[n..];
            }
            Some(sign * secs)
        }
        fn rule(p: &mut &[u8]) -> Option<Rule> {
            if p.first() != Some(&b'M') {
                return None;
            }
            let end = p.iter().position(|&c| c == b',').unwrap_or(p.len());
            let s = core::str::from_utf8(&p[1..end]).ok()?;
            *p = &p[end..];
            let (date, time) = s.split_once('/').unwrap_or((s, "2"));
            let mut it = date.split('.');
            let month = it.next()?.parse().ok()?;
            let week = it.next()?.parse().ok()?;
            let wday = it.next()?.parse().ok()?;
            let mut t = time.as_bytes();
            let secs = offset(&mut t)?;
            ((1..=12).contains(&month) && (1..=5).contains(&week) && wday <= 6)
                .then_some(Rule { month, week, wday, secs })
        }

        name(&mut p)?;
        let std = -offset(&mut p)?; // POSIX counts west of UTC
        if p.is_empty() {
            return Some(Tz { std, dst: None });
        }
        name(&mut p)?;
        let dst = if p.first().is_some_and(|c| *c != b',') { -offset(&mut p)? } else { std + 3600 };
        if p.first() != Some(&b',') {
            return None;
        }
        p = &p[1..];
        let start = rule(&mut p)?;
        if p.first() != Some(&b',') {
            return None;
        }
        p = &p[1..];
        let end = rule(&mut p)?;
        p.is_empty().then_some(Tz { std, dst: Some((dst, start, end)) })
    }

    /// Seconds east of UTC at the instant t.
    pub fn offset_at(&self, t: i64) -> i64 {
        let Some((dst, start, end)) = self.dst else { return self.std };
        let y = Tm::from_unix(t + self.std).year;
        let on = start.local(y) - self.std; // start: written in standard time
        let off = end.local(y) - dst; // end: written in daylight time
        let in_dst = if on < off { t >= on && t < off } else { t >= on || t < off };
        if in_dst { dst } else { self.std }
    }

    pub fn local(&self, t: i64) -> Tm {
        Tm::from_unix(t + self.offset_at(t))
    }

    /// "15:05" for an ISO time from Home Assistant.
    pub fn local_hhmm(&self, iso: &str) -> Option<String> {
        let tm = self.local(parse_iso(iso)?);
        Some(format!("{:02}:{:02}", tm.hour, tm.min))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn civil_round_trip() {
        for days in [-1000, 0, 19000, 20428, 50000] {
            let (y, m, d) = civil_from_days(days);
            assert_eq!(days_from_civil(y, m, d), days);
        }
        assert_eq!(civil_from_days(20428), (2025, 12, 6));
        assert_eq!(weekday(days_from_civil(2026, 12, 6)), 0); // a Sunday
    }

    #[test]
    fn http_and_iso() {
        let t = parse_http_date("Sat, 05 Dec 2026 23:01:47 GMT").unwrap();
        assert_eq!(Tm::from_unix(t).date(), "2026-12-05");
        assert_eq!(parse_iso("2026-12-05T23:01:47Z"), Some(t));
        assert_eq!(parse_iso("2026-12-06T00:01:47.123+01:00"), Some(t));
        assert_eq!(parse_iso("2026-12-05T23:01:47"), Some(t));
    }

    #[test]
    fn amsterdam_summer_and_winter() {
        let tz = Tz::for_zone("Europe/Amsterdam").unwrap();
        assert_eq!(tz.local_hhmm("2026-12-06T14:05:00+00:00").unwrap(), "15:05");
        assert_eq!(tz.local_hhmm("2026-07-01T14:05:00Z").unwrap(), "16:05");
        // 2026-03-29 01:00 UTC: clocks go 02:00 -> 03:00
        let edge = parse_iso("2026-03-29T01:00:00Z").unwrap();
        assert_eq!(tz.offset_at(edge - 1), 3600);
        assert_eq!(tz.offset_at(edge), 7200);
        // 2026-10-25 01:00 UTC: back from 03:00 to 02:00
        let back = parse_iso("2026-10-25T01:00:00Z").unwrap();
        assert_eq!(tz.offset_at(back - 1), 7200);
        assert_eq!(tz.offset_at(back), 3600);
    }

    #[test]
    fn london_and_fixed() {
        let tz = Tz::for_zone("Europe/London").unwrap();
        assert_eq!(tz.local_hhmm("2026-07-01T12:00:00Z").unwrap(), "13:00");
        assert_eq!(Tz::parse("UTC0").unwrap().offset_at(0), 0);
        assert_eq!(Tz::parse("<+0530>-5:30").unwrap().offset_at(0), 19800);
        assert!(Tz::parse("nonsense").is_none());
    }

    #[test]
    fn date_arithmetic() {
        assert_eq!(add_days("2026-12-31", 1).unwrap(), ("2027-01-01".into(), 5));
    }
}
