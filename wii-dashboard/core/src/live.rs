//! Home Assistant's websocket API: the messages the dashboard sends, and
//! subscribe_entities' compressed updates turned into entity states.
//!
//! subscribe_entities works for any user. It sends each entity once in full
//! ("a": {"s": state, "a": attributes}) and from then on only what changed
//! ("c": {"+": new values, "-": {"a": [attributes gone]}}); "r" lists
//! entities that were removed.

use alloc::format;
use alloc::string::String;
use alloc::vec::Vec;

use crate::json::{escape, Json};
use crate::state::EntityState;

pub fn auth(token: &str) -> String {
    format!("{{\"type\":\"auth\",\"access_token\":\"{}\"}}", escape(token))
}

pub fn subscribe(id: u32, entities: &[String]) -> String {
    let ids: Vec<String> = entities.iter().map(|e| format!("\"{}\"", escape(e))).collect();
    format!("{{\"id\":{id},\"type\":\"subscribe_entities\",\"entity_ids\":[{}]}}", ids.join(","))
}

pub fn ping(id: u32) -> String {
    format!("{{\"id\":{id},\"type\":\"ping\"}}")
}

#[derive(Clone)]
struct Kept {
    state: String,
    attrs: Vec<(String, Json)>,
}

/// The entities' states as the subscription built them up, by index into
/// the dashboard's entity list.
pub struct Live {
    kept: Vec<Option<Kept>>,
}

impl Live {
    pub fn new(entities: usize) -> Live {
        Live { kept: alloc::vec![None; entities] }
    }

    /// Applies one subscription event; returns the entities it changed,
    /// with their new state.
    pub fn apply(&mut self, ids: &[String], event: &Json) -> Vec<(usize, EntityState)> {
        let index = |id: &str| ids.iter().position(|e| e == id);
        let mut changed = Vec::new();

        for (id, v) in event.get("a").map(Json::members).unwrap_or(&[]) {
            if let Some(i) = index(id) {
                let attrs = v.get("a").map(|a| a.members().to_vec()).unwrap_or_default();
                self.kept[i] = Some(Kept { state: v.str_of("s"), attrs });
                changed.push(i);
            }
        }
        for (id, v) in event.get("c").map(Json::members).unwrap_or(&[]) {
            let Some(i) = index(id) else { continue };
            let Some(k) = self.kept[i].as_mut() else { continue };
            if let Some(plus) = v.get("+") {
                if let Some(s) = plus.get("s") {
                    k.state = s.text();
                }
                for (key, val) in plus.get("a").map(Json::members).unwrap_or(&[]) {
                    match k.attrs.iter_mut().find(|(k2, _)| k2 == key) {
                        Some(slot) => slot.1 = val.clone(),
                        None => k.attrs.push((key.clone(), val.clone())),
                    }
                }
            }
            if let Some(gone) = v.get("-").and_then(|m| m.get("a")) {
                for key in gone.as_array() {
                    let key = key.text();
                    k.attrs.retain(|(k2, _)| *k2 != key);
                }
            }
            changed.push(i);
        }
        for id in event.get("r").map(Json::as_array).unwrap_or(&[]) {
            if let Some(i) = index(&id.text()) {
                self.kept[i] = None;
                changed.push(i);
            }
        }

        changed.sort_unstable();
        changed.dedup();
        changed.into_iter().map(|i| (i, self.state(ids, i))).collect()
    }

    fn state(&self, ids: &[String], i: usize) -> EntityState {
        let Some(k) = &self.kept[i] else { return EntityState::default() };
        let j = Json::Obj(alloc::vec![
            ("state".into(), Json::Str(k.state.clone())),
            ("attributes".into(), Json::Obj(k.attrs.clone())),
        ]);
        EntityState::from_json(&ids[i], &j).unwrap_or_default()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::json::parse;

    fn ids() -> Vec<String> {
        alloc::vec!["light.a".into(), "media_player.b".into()]
    }

    #[test]
    fn messages() {
        assert_eq!(auth("t\"k"), "{\"type\":\"auth\",\"access_token\":\"t\\\"k\"}");
        assert_eq!(
            subscribe(1, &ids()),
            "{\"id\":1,\"type\":\"subscribe_entities\",\"entity_ids\":[\"light.a\",\"media_player.b\"]}"
        );
    }

    #[test]
    fn full_then_changes() {
        let ids = ids();
        let mut live = Live::new(ids.len());
        let first = parse(
            r#"{"a":{"light.a":{"s":"on","a":{"friendly_name":"A"},"c":"x","lc":1.0},
                "media_player.b":{"s":"playing","a":{"media_title":"One","volume_level":0.5,"source":"Radio"}},
                "light.other":{"s":"off","a":{}}}}"#,
        )
        .unwrap();
        let got = live.apply(&ids, &first);
        assert_eq!(got.len(), 2);
        assert_eq!((got[0].1.state.as_str(), got[0].1.name.as_str()), ("on", "A"));
        assert_eq!((got[1].1.title.as_str(), got[1].1.volume), ("One", Some(50)));

        // A new title, the source attribute gone, the light untouched.
        let change = parse(r#"{"c":{"media_player.b":{"+":{"a":{"media_title":"Two"}},"-":{"a":["source"]}}}}"#).unwrap();
        let got = live.apply(&ids, &change);
        assert_eq!(got.len(), 1);
        let b = &got[0].1;
        assert_eq!((got[0].0, b.state.as_str(), b.title.as_str(), b.source.as_str()), (1, "playing", "Two", ""));
        assert_eq!(b.volume, Some(50));

        let off = parse(r#"{"c":{"light.a":{"+":{"s":"off","lc":2.0}}}}"#).unwrap();
        let got = live.apply(&ids, &off);
        assert_eq!((got[0].1.state.as_str(), got[0].1.name.as_str()), ("off", "A"));

        let removed = parse(r#"{"r":["light.a"]}"#).unwrap();
        assert!(live.apply(&ids, &removed)[0].1.unavailable());
    }

    #[test]
    fn a_change_before_the_full_state_is_ignored() {
        let ids = ids();
        let mut live = Live::new(ids.len());
        let change = parse(r#"{"c":{"light.a":{"+":{"s":"on"}}}}"#).unwrap();
        assert!(live.apply(&ids, &change).is_empty());
    }
}
