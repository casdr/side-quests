//! The daily note: sleep from Home Assistant, the day's question and the
//! transcription from the Claude API, the note in Notion.
//!
//! Next to this binary: daily.json with the keys and settings (see config.rs)
//! and state/ with the days.

use std::collections::HashMap;
use std::path::PathBuf;
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Duration;

use base64::Engine;
use serde_json::{json, Value};

use crate::config::Config;
use crate::render;
use crate::texts::{self, t, MOOD_EMOJI};

pub type Res<T> = Result<T, Box<dyn std::error::Error + Send + Sync>>;

#[derive(Clone)]
pub struct Daily {
    cfg: Arc<Config>,
    state: PathBuf,
    agent: ureq::Agent,
    lock: Arc<Mutex<()>>,
    note_lock: Arc<Mutex<()>>, // one find-or-create of a note at a time
}

fn here() -> PathBuf {
    std::env::current_exe().ok().and_then(|p| p.parent().map(Into::into)).unwrap_or_else(|| ".".into())
}

fn plain(rich_text: &Value) -> String {
    rich_text.as_array().into_iter().flatten().filter_map(|t| t["plain_text"].as_str()).collect()
}

fn rich(text: &str) -> Value {
    let text: String = text.chars().take(2000).collect();
    json!([{"type": "text", "text": {"content": text}}])
}

fn rich_parts(parts: &[(String, bool)]) -> Value {
    Value::Array(parts.iter().map(|(text, bold)| json!({
        "type": "text", "text": {"content": text}, "annotations": {"bold": bold},
    })).collect())
}

fn block(kind: &str, text: &str) -> Value {
    json!({"object": "block", "type": kind, kind: {"rich_text": rich(text)}})
}

/// A small, stable hash, to pick a day's question from the list.
fn fnv(text: &str) -> u64 {
    text.bytes().fold(0xcbf2_9ce4_8422_2325, |h, b| (h ^ b as u64).wrapping_mul(0x100_0000_01b3))
}

impl Daily {
    pub fn new() -> Self {
        let cfg = Config::load(&here().join("daily.json")).unwrap_or_else(|e| {
            eprintln!("config: {e}; using the defaults");
            Config::default()
        });
        let agent = ureq::AgentBuilder::new()
            .timeout_connect(Duration::from_secs(15))
            .timeout(Duration::from_secs(240))
            .build();
        Daily {
            cfg: Arc::new(cfg), state: here().join("state"), agent,
            lock: Arc::default(), note_lock: Arc::default(),
        }
    }

    fn dutch(&self) -> bool {
        self.cfg.dutch()
    }

    fn t(&self, key: &'static str) -> &'static str {
        t(self.dutch(), key)
    }

    /// A setting that must be filled in, or an error naming it.
    fn need<'a>(value: &'a str, name: &str) -> Res<&'a str> {
        Some(value).filter(|v| !v.trim().is_empty())
            .ok_or_else(|| format!("{name} is missing from daily.json").into())
    }

    fn notion_token(&self) -> Res<&str> {
        Self::need(&self.cfg.notion.token, "notion.token")
    }

    fn data_source(&self) -> Res<&str> {
        Self::need(&self.cfg.notion.data_source_id, "notion.data_source_id")
    }

    // --- HTTP ------------------------------------------------------------------

    fn http(&self, method: &str, url: &str, headers: &[(&str, &str)], body: Option<&Value>) -> Res<Value> {
        for attempt in 0..4 {
            let mut req = self.agent.request(method, url);
            for (k, v) in headers {
                req = req.set(k, v);
            }
            let result = match body {
                Some(b) => req.send_json(b),
                None => req.call(),
            };
            match result {
                Ok(resp) => return Ok(resp.into_json()?),
                // Notion allows ~3 requests/s, Claude can be overloaded for a moment.
                Err(ureq::Error::Status(code @ (429 | 529), resp)) if attempt < 3 => {
                    let wait = resp.header("Retry-After").and_then(|v| v.parse::<f64>().ok()).unwrap_or(1.0);
                    eprintln!("{code}, retrying in {wait}s");
                    std::thread::sleep(Duration::from_secs_f64(wait.clamp(0.5, 10.0)));
                }
                Err(ureq::Error::Status(code, resp)) => {
                    let text: String = resp.into_string().unwrap_or_default().chars().take(300).collect();
                    let host = url.split('/').nth(2).unwrap_or(url);
                    return Err(format!("{method} {host} → {code}: {text}").into());
                }
                Err(e) => return Err(format!("no connection: {e}").into()),
            }
        }
        unreachable!()
    }

    fn notion(&self, method: &str, path: &str, body: Option<&Value>) -> Res<Value> {
        let auth = format!("Bearer {}", self.notion_token()?);
        let headers = [("Authorization", auth.as_str()), ("Notion-Version", "2025-09-03")];
        self.http(method, &format!("https://api.notion.com/v1{path}"), &headers, body)
    }

    // --- Sleep -----------------------------------------------------------------

    fn duration(&self, seconds: &str) -> String {
        let minutes = (seconds.parse::<f64>().unwrap_or(0.0) / 60.0).round() as i64;
        if minutes >= 60 {
            format!("{}{}{:02}", minutes / 60, self.t("hours"), minutes % 60)
        } else {
            format!("{minutes}m")
        }
    }

    /// Last night's sleep from the Withings sensors in HA, as display lines.
    fn sleep_stats(&self) -> Res<Vec<String>> {
        let Some(sleep) = &self.cfg.sleep else { return Ok(vec![]) };
        let ha = self.cfg.home_assistant.as_ref().ok_or("home_assistant is missing from daily.json")?;
        let auth = format!("Bearer {}", Self::need(&ha.token, "home_assistant.token")?);
        let url = format!("{}/api/states", Self::need(&ha.url, "home_assistant.url")?.trim_end_matches('/'));
        let states = self.http("GET", &url, &[("Authorization", &auth)], None)?;
        let s: HashMap<&str, &str> = states.as_array().into_iter().flatten()
            .filter_map(|e| Some((e["entity_id"].as_str()?, e["state"].as_str()?)))
            .collect();
        let v = |name: &str| -> Option<String> {
            s.get(format!("{}{name}", sleep.sensor_prefix).as_str())
                .filter(|v| !matches!(**v, "unknown" | "unavailable"))
                .map(|v| v.to_string())
        };
        let d = |x: &str| self.duration(x);

        let mut lines = vec![];
        if let (Some(deep), Some(light), Some(rem)) = (v("deep_sleep"), v("light_sleep"), v("rem_sleep")) {
            let total: f64 = [&deep, &light, &rem].iter().map(|p| p.parse::<f64>().unwrap_or(0.0)).sum();
            let mut line = format!("{} {} ({} {}, REM {}, {} {})", d(&total.to_string()), self.t("slept"),
                self.t("deep"), d(&deep), d(&rem), self.t("light"), d(&light));
            if let Some(score) = v("sleep_score") {
                line = format!("{} {score} · {line}", self.t("sleepScore"));
            }
            lines.push(line);
        }
        let mut parts = vec![];
        if let Some(x) = v("time_to_sleep") {
            parts.push(format!("{} {}", self.t("asleepAfter"), d(&x)));
        }
        if let Some(count) = v("wakeup_count") {
            let awake = v("wakeup_time").map(|x| format!(" ({})", d(&x))).unwrap_or_default();
            parts.push(format!("{count}× {}{awake}", self.t("awake")));
        }
        if let Some(hr) = v("average_heart_rate") {
            parts.push(format!("{} {hr} ({}–{})", self.t("heartRate"),
                v("minimum_heart_rate").unwrap_or_default(), v("maximum_heart_rate").unwrap_or_default()));
        }
        if let Some(rr) = v("average_respiratory_rate") {
            parts.push(format!("{} {rr}/min", self.t("breathing")));
        }
        if let Some(snore) = v("snoring").filter(|x| x.parse::<f64>().unwrap_or(0.0) > 0.0) {
            parts.push(format!("{} {}", d(&snore), self.t("snored")));
        }
        if !parts.is_empty() {
            let joined = parts.join(" · ");
            let mut chars = joined.chars();
            let first = chars.next().map(|c| c.to_uppercase().collect::<String>()).unwrap_or_default();
            lines.push(first + chars.as_str());
        }
        Ok(lines)
    }

    // --- Notion ----------------------------------------------------------------

    fn title_of(&self, page: &Value) -> String {
        plain(&page["properties"][&self.cfg.notion.title_property]["title"]).trim().to_string()
    }

    fn daily_notes(&self, page_size: u32) -> Res<Vec<Value>> {
        let path = format!("/data_sources/{}/query", self.data_source()?);
        let n = &self.cfg.notion;
        let res = self.notion("POST", &path, Some(&json!({
            "filter": {"property": n.title_property, "title": {"starts_with": n.title}},
            "sorts": [{"timestamp": "created_time", "direction": "descending"}],
            "page_size": page_size,
        })))?;
        Ok(res["results"].as_array().cloned().unwrap_or_default())
    }

    /// The note of a day. Notes made from a "<title> @Today" template have the
    /// date as a date mention in their title (oldest first: an existing note
    /// wins over a later copy).
    fn find_note(&self, date: &str) -> Res<Option<Value>> {
        let title = format!("{} {date}", self.cfg.notion.title);
        Ok(self.daily_notes(60)?.into_iter().rev().find(|p| {
            let mention = p["properties"][&self.cfg.notion.title_property]["title"].as_array().into_iter().flatten()
                .any(|t| t["mention"]["date"]["start"].as_str() == Some(date));
            mention || self.title_of(p) == title
        }))
    }

    /// A note made like the template makes them: "<title> @date", with the
    /// date as a date mention, and the calendar icon.
    fn create_note(&self, date: &str) -> Res<Value> {
        let n = &self.cfg.notion;
        let mut properties = serde_json::Map::new();
        properties.insert(n.title_property.clone(), json!({"title": [
            {"type": "text", "text": {"content": format!("{} ", n.title)}},
            {"type": "mention", "mention": {"type": "date", "date": {"start": date}}},
            {"type": "text", "text": {"content": " "}},
        ]}));
        self.notion("POST", "/pages", Some(&json!({
            "parent": {"type": "data_source_id", "data_source_id": self.data_source()?},
            "icon": {"type": "icon", "icon": {"name": "calendar-day", "color": "gray"}},
            "properties": properties,
        })))
    }

    /// The page the tag relation should point to, found by its title.
    fn tag_id(&self, property: &str, tag: &str) -> Res<String> {
        let ds = self.notion("GET", &format!("/data_sources/{}", self.data_source()?), None)?;
        let tags_ds = ds["properties"][property]["relation"]["data_source_id"].as_str()
            .ok_or_else(|| format!("no access to the database of the {property} relation"))?.to_string();
        let res = self.notion("POST", &format!("/data_sources/{tags_ds}/query"), Some(&json!({"page_size": 100})))?;
        res["results"].as_array().into_iter().flatten()
            .find(|p| p["properties"].as_object().into_iter().flatten()
                .any(|(_, v)| v["type"] == "title" && plain(&v["title"]).trim().eq_ignore_ascii_case(tag)))
            .and_then(|p| p["id"].as_str().map(String::from))
            .ok_or_else(|| format!("tag \"{tag}\" not found").into())
    }

    /// Adds the configured tag to a note that doesn't have it, keeping its other tags.
    fn ensure_tag(&self, page: &Value) -> Res<()> {
        let (Some(property), Some(tag)) = (&self.cfg.notion.tags_property, &self.cfg.notion.tag) else {
            return Ok(());
        };
        let tag = self.tag_id(property, tag)?;
        let mut tags: Vec<Value> = page["properties"][property]["relation"].as_array().cloned().unwrap_or_default();
        if tags.iter().any(|t| t["id"].as_str().map(|id| id.replace('-', "")) == Some(tag.replace('-', ""))) {
            return Ok(());
        }
        tags.push(json!({"id": tag}));
        let id = page["id"].as_str().unwrap_or_default();
        self.notion("PATCH", &format!("/pages/{id}"), Some(&json!({"properties": {property: {"relation": tags}}})))?;
        Ok(())
    }

    /// The day's note, made (like the template would) if there is none, and
    /// with the tag.
    fn ensure_note(&self, date: &str) -> Res<Value> {
        let _guard = self.note_lock.lock().unwrap();
        let page = match self.find_note(date)? {
            Some(page) => page,
            None => {
                eprintln!("creating the note of {date}");
                self.create_note(date)?
            }
        };
        if let Err(e) = self.ensure_tag(&page) {
            eprintln!("tag: {e}"); // not worth failing the note for
        }
        Ok(page)
    }

    /// Uploads a PNG to Notion; returns the file upload id for an image block.
    fn upload_png(&self, name: &str, png: &[u8]) -> Res<String> {
        let upload = self.notion("POST", "/file_uploads", Some(&json!({
            "filename": name, "content_type": "image/png",
        })))?;
        let id = upload["id"].as_str().ok_or("no upload id from Notion")?.to_string();
        let boundary = "daily-boundary-7c1f";
        let mut body = format!(
            "--{boundary}\r\nContent-Disposition: form-data; name=\"file\"; filename=\"{name}\"\r\n\
             Content-Type: image/png\r\n\r\n").into_bytes();
        body.extend_from_slice(png);
        body.extend_from_slice(format!("\r\n--{boundary}--\r\n").as_bytes());
        let auth = format!("Bearer {}", self.notion_token()?);
        let result = self.agent.post(&format!("https://api.notion.com/v1/file_uploads/{id}/send"))
            .set("Authorization", &auth)
            .set("Notion-Version", "2025-09-03")
            .set("Content-Type", &format!("multipart/form-data; boundary={boundary}"))
            .send_bytes(&body);
        match result {
            Ok(_) => Ok(id),
            Err(ureq::Error::Status(code, resp)) => {
                let text: String = resp.into_string().unwrap_or_default().chars().take(300).collect();
                Err(format!("upload {name} → {code}: {text}").into())
            }
            Err(e) => Err(format!("upload {name}: {e}").into()),
        }
    }

    fn note_text(&self, page_id: &str) -> Res<String> {
        let res = self.notion("GET", &format!("/blocks/{page_id}/children?page_size=100"), None)?;
        let mut lines = vec![];
        for b in res["results"].as_array().into_iter().flatten() {
            let kind = b["type"].as_str().unwrap_or_default();
            let text = plain(&b[kind]["rich_text"]);
            if !text.is_empty() {
                lines.push(if kind.starts_with("heading") { format!("## {text}") } else { text });
            }
        }
        Ok(lines.join("\n"))
    }

    /// The latest daily notes that have content, newest first: (title, text).
    /// Texts are cached by page and last edit, so only changed notes are fetched.
    fn recent_notes(&self, limit: usize) -> Res<Vec<(String, String)>> {
        let pages = self.daily_notes(100)?;
        let cache_file = self.state.join("notes-cache.json");
        let cached: HashMap<String, String> = std::fs::read_to_string(&cache_file).ok()
            .and_then(|s| serde_json::from_str(&s).ok()).unwrap_or_default();
        let keys: Vec<String> = pages.iter()
            .map(|p| format!("{}@{}", p["id"].as_str().unwrap_or(""), p["last_edited_time"].as_str().unwrap_or("")))
            .collect();

        let cache = Mutex::new(cached);
        let next = AtomicUsize::new(0);
        std::thread::scope(|scope| {
            for _ in 0..3 {
                scope.spawn(|| loop {
                    let i = next.fetch_add(1, Ordering::SeqCst);
                    let Some(key) = keys.get(i) else { break };
                    if cache.lock().unwrap().contains_key(key) {
                        continue;
                    }
                    match self.note_text(pages[i]["id"].as_str().unwrap_or("")) {
                        Ok(text) => { cache.lock().unwrap().insert(key.clone(), text); }
                        Err(e) => eprintln!("note {key}: {e}"),
                    }
                });
            }
        });
        let mut cache = cache.into_inner().unwrap();
        cache.retain(|k, _| keys.contains(k));
        std::fs::create_dir_all(&self.state)?;
        std::fs::write(&cache_file, serde_json::to_string(&cache)?)?;

        Ok(pages.iter().zip(&keys)
            .filter_map(|(p, k)| cache.get(k).filter(|t| !t.is_empty()).map(|t| (self.title_of(p), t.clone())))
            .take(limit)
            .collect())
    }

    /// Writes the day into its note: a section per tab, a heading per field.
    /// What an earlier submit of the same day wrote (old_blocks) is replaced;
    /// anything else on the page stays. Returns the page URL and the ids of
    /// the blocks written now.
    fn write_note(&self, date: &str, day: &Value, sleep: &[String], question: &str, texts: &Value,
                  images: &[(String, Vec<u8>)], old_blocks: &[String]) -> Res<(Value, Vec<String>)> {
        let cfg = &self.cfg;
        let answer = |id: &str| texts[id].as_str().unwrap_or("").trim().to_string();
        let label = |f: &crate::config::Field| f.label.clone().unwrap_or_else(|| question.to_string());

        let mut blocks = vec![];
        if cfg.sleep.is_some() {
            blocks.push(json!({"object": "block", "type": "callout", "callout": {
                "rich_text": rich(&if sleep.is_empty() { self.t("noSleep").to_string() } else { sleep.join("\n") }),
                "icon": {"type": "emoji", "emoji": "😴"}, "color": "gray_background"}}));
        }

        for (i, tab) in cfg.tabs.iter().enumerate() {
            blocks.push(block("heading_2", tab));
            if i == 0 {
                // Mood and energy on one line, under the first tab.
                let mut summary: Vec<(String, bool)> = vec![];
                if let Some(m) = day["mood"].as_u64().filter(|m| cfg.mood && (1..=5).contains(m)) {
                    let at = day["moodTime"].as_str().map(|x| format!(" ({} {x})", self.t("at"))).unwrap_or_default();
                    summary.push((format!("{}: ", self.t("mood")), true));
                    summary.push((format!("{} {}{at}", MOOD_EMOJI[m as usize - 1], texts::mood_label(self.dutch(), m)), false));
                }
                if let Some(e) = day["energy"].as_u64().filter(|e| cfg.energy && (1..=10).contains(e)) {
                    if !summary.is_empty() {
                        summary.push(("   ·   ".into(), false));
                    }
                    summary.push((format!("{}: ", self.t("energy")), true));
                    summary.push((format!("{e}/10"), false));
                }
                if !summary.is_empty() {
                    blocks.push(json!({"object": "block", "type": "paragraph", "paragraph": {"rich_text": rich_parts(&summary)}}));
                }
            }
            for f in cfg.fields.iter().filter(|f| &f.tab == tab) {
                blocks.push(block("heading_3", &label(f)));
                let text = answer(&f.id);
                let items: Vec<&str> = text.lines()
                    .map(|l| l.trim().trim_start_matches(['-', '•', '*']).trim())
                    .filter(|l| !l.is_empty()).collect();
                if items.is_empty() {
                    blocks.push(block("paragraph", "—"));
                } else if f.list {
                    blocks.extend(items.iter().map(|l| block("bulleted_list_item", l)));
                } else {
                    blocks.push(block("paragraph", &text));
                }
            }
        }

        // The handwriting itself, folded away under a toggle.
        if !images.is_empty() {
            let mut children = vec![];
            for (id, png) in images {
                let file = self.upload_png(&format!("{date}-{id}.png"), png)?;
                let caption = cfg.field(id).map(label).unwrap_or_default();
                children.push(json!({"object": "block", "type": "image", "image": {
                    "type": "file_upload", "file_upload": {"id": file}, "caption": rich(&caption)}}));
            }
            blocks.push(json!({"object": "block", "type": "toggle", "toggle": {
                "rich_text": rich(self.t("handwriting")), "children": children}}));
        }

        let page = self.ensure_note(date)?;
        let page_id = page["id"].as_str().unwrap_or_default();
        for id in old_blocks {
            if let Err(e) = self.notion("DELETE", &format!("/blocks/{id}"), None) {
                eprintln!("delete {id}: {e}"); // already gone, e.g. removed by hand
            }
        }
        let res = self.notion("PATCH", &format!("/blocks/{page_id}/children"), Some(&json!({"children": blocks})))?;
        let ids = res["results"].as_array().into_iter().flatten()
            .filter_map(|b| b["id"].as_str().map(String::from)).collect();
        Ok((page["url"].clone(), ids))
    }

    // --- Claude ----------------------------------------------------------------

    /// One Claude API call whose answer is JSON matching the schema.
    fn claude(&self, model: &str, system: &str, content: Value, schema: Value) -> Res<Value> {
        let key = Self::need(&self.cfg.anthropic_api_key, "anthropic_api_key")?.to_string();
        let res = self.http("POST", "https://api.anthropic.com/v1/messages",
            &[("x-api-key", &key), ("anthropic-version", "2026-10-21")],
            Some(&json!({
                "model": model,
                "max_tokens": 16000,
                "system": system,
                "messages": [{"role": "user", "content": content}],
                "output_config": {"format": {"type": "json_schema", "schema": schema}},
            })))?;
        let stop = res["stop_reason"].as_str().unwrap_or_default();
        if stop == "refusal" || stop == "max_tokens" {
            return Err(format!("Claude stopped: {stop}").into());
        }
        let text: String = res["content"].as_array().into_iter().flatten()
            .filter(|b| b["type"] == "text").filter_map(|b| b["text"].as_str()).collect();
        Ok(serde_json::from_str(&text)?)
    }

    /// A question for the day: from the configured list if there is one,
    /// otherwise thought up by Claude from the earlier notes.
    pub fn generate_question(&self, date: &str, fresh: bool) -> Res<String> {
        let list = &self.cfg.questions;
        if !list.is_empty() {
            let mut i = (fnv(date) % list.len() as u64) as usize;
            if fresh && list.len() > 1 {
                // Another one than now: a random step from the current one.
                let current = self.questions().get(date).and_then(Value::as_str).map(String::from);
                let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH)?.subsec_nanos() as usize;
                let from = current.and_then(|q| list.iter().position(|x| *x == q)).unwrap_or(i);
                i = (from + 1 + now % (list.len() - 1)) % list.len();
            }
            return Ok(list[i].clone());
        }
        let notes = self.recent_notes(10)?;
        let context = if notes.is_empty() {
            self.t("noNotes").to_string()
        } else {
            notes.iter().map(|(t, x)| format!("# {t}\n{x}")).collect::<Vec<_>>().join("\n\n")
        };
        let prompt = format!("{}\n\n{context}", self.t("questionPrompt").replace("{date}", date));
        let schema = json!({"type": "object", "properties": {"question": {"type": "string"}},
                            "required": ["question"], "additionalProperties": false});
        let answer = self.claude(&self.cfg.models.question, self.t("questionSystem"), json!(prompt), schema)?;
        Ok(answer["question"].as_str().unwrap_or_default().trim().to_string())
    }

    fn transcribe(&self, images: &[(String, Vec<u8>)], question: &str) -> Res<Value> {
        let mut content = vec![];
        for (id, png) in images {
            let label = self.cfg.field(id).and_then(|f| f.label.clone()).unwrap_or_else(|| question.to_string());
            content.push(json!({"type": "text", "text": format!("{} {id} ({label}):", self.t("field"))}));
            content.push(json!({"type": "image", "source": {"type": "base64", "media_type": "image/png",
                "data": base64::engine::general_purpose::STANDARD.encode(png)}}));
        }
        content.push(json!({"type": "text", "text": self.t("transcribePrompt")}));
        let ids: Vec<&str> = images.iter().map(|(id, _)| id.as_str()).collect();
        let props: serde_json::Map<String, Value> = ids.iter().map(|id| (id.to_string(), json!({"type": "string"}))).collect();
        let schema = json!({"type": "object", "properties": props, "required": ids, "additionalProperties": false});
        self.claude(&self.cfg.models.transcribe, self.t("transcribeSystem"), Value::Array(content), schema)
    }

    // --- Questions per day -------------------------------------------------------

    fn questions(&self) -> serde_json::Map<String, Value> {
        std::fs::read_to_string(self.state.join("questions.json")).ok()
            .and_then(|s| serde_json::from_str(&s).ok()).unwrap_or_default()
    }

    /// The day's question ("" when no field asks one), kept per day.
    fn question_for(&self, date: &str, fresh: bool) -> Res<String> {
        if self.cfg.question_field().is_none() {
            return Ok(String::new());
        }
        if !fresh {
            if let Some(q) = self.questions().get(date).and_then(Value::as_str) {
                return Ok(q.to_string());
            }
        }
        let q = self.generate_question(date, fresh)?;
        let _guard = self.lock.lock().unwrap();
        let mut all = self.questions();
        all.insert(date.to_string(), json!(q));
        std::fs::create_dir_all(&self.state)?;
        std::fs::write(self.state.join("questions.json"), serde_json::to_string_pretty(&all)?)?;
        Ok(q)
    }

    // --- Days ----------------------------------------------------------------------
    // Everything of a day is kept in state/days/<date>.json: the handwriting
    // (strokes per pad), mood, energy, sleep, what Claude read, and which
    // Notion blocks the last submit wrote. So a day can be opened and changed later.

    fn day_file(&self, date: &str) -> PathBuf {
        self.state.join("days").join(format!("{date}.json"))
    }

    fn day(&self, date: &str) -> Value {
        std::fs::read_to_string(self.day_file(date)).ok()
            .and_then(|s| serde_json::from_str(&s).ok())
            .filter(Value::is_object)
            .unwrap_or_else(|| json!({}))
    }

    /// Merges the given keys into the day's file.
    fn update_day(&self, date: &str, changes: &[(&str, Value)]) -> Res<Value> {
        let _guard = self.lock.lock().unwrap();
        let mut day = self.day(date);
        for (key, value) in changes {
            day[*key] = value.clone();
        }
        let file = self.day_file(date);
        std::fs::create_dir_all(file.parent().unwrap())?;
        let tmp = file.with_extension("tmp");
        std::fs::write(&tmp, serde_json::to_string(&day)?)?;
        std::fs::rename(tmp, file)?;
        Ok(day)
    }

    /// What the app sends to keep: pads, mood, moodTime, energy.
    fn save_from(&self, date: &str, request: &Value) -> Res<Value> {
        let mut changes = vec![];
        for key in ["pads", "mood", "moodTime", "energy"] {
            if !request[key].is_null() {
                changes.push((key, request[key].clone()));
            }
        }
        self.update_day(date, &changes)
    }

    // --- Requests from the app -----------------------------------------------------

    fn date(request: &Value) -> String {
        request["date"].as_str().map(String::from).unwrap_or_else(Self::current_date)
    }

    fn current_date() -> String {
        chrono::Local::now().date_naive().to_string()
    }

    /// A day as the app shows it, with the form and the texts to show it in.
    /// Sleep is fetched live for today and kept, so earlier days show the
    /// sleep of their own night.
    pub fn today(&self, request: &Value) -> Res<Value> {
        let cfg = &self.cfg;
        let date = Self::date(request);
        let today = Self::current_date();
        let question = self.question_for(&date, false)?;
        let mut day = self.day(&date);
        if date == today {
            // Make sure today's note exists already, like the template makes it
            // at midnight. Made only at submit, it would be filled in the same
            // minute it was created, and an "Edited" formula (last edited ≠
            // created) wouldn't see it as filled in.
            let me = self.clone();
            let d = date.clone();
            std::thread::spawn(move || {
                if let Err(e) = me.ensure_note(&d) {
                    eprintln!("note of {d}: {e}");
                }
            });
            match self.sleep_stats() {
                Ok(sleep) if !sleep.is_empty() => day = self.update_day(&date, &[("sleep", json!(sleep))])?,
                Ok(_) => {}
                Err(e) => eprintln!("sleep: {e}"),
            }
        }
        let fields: Vec<Value> = cfg.fields.iter().map(|f| json!({
            "id": f.id, "tab": f.tab, "size": f.size,
            "label": f.label.clone().unwrap_or_else(|| question.clone()),
            "question": f.label.is_none(),
        })).collect();
        Ok(json!({
            "date": date, "today": today, "question": question, "tabs": cfg.tabs, "fields": fields,
            "showSleep": cfg.sleep.is_some(), "showMood": cfg.mood, "showEnergy": cfg.energy,
            "strings": texts::all(self.dutch()),
            "sleep": day.get("sleep").cloned().unwrap_or(json!([])),
            "pads": day.get("pads").cloned().unwrap_or(json!({})),
            "mood": day.get("mood").cloned().unwrap_or(json!(0)),
            "moodTime": day.get("moodTime").cloned().unwrap_or(Value::Null),
            "energy": day.get("energy").cloned().unwrap_or(json!(0)),
            "texts": day.get("texts").cloned().unwrap_or(Value::Null),
            "url": day.get("url").cloned().unwrap_or(Value::Null),
        }))
    }

    pub fn save(&self, request: &Value) -> Res<Value> {
        self.save_from(&Self::date(request), request)?;
        Ok(json!({"saved": true}))
    }

    pub fn new_question(&self, request: &Value) -> Res<Value> {
        Ok(json!({"question": self.question_for(&Self::date(request), true)?}))
    }

    /// Keeps the day, reads the handwriting, and writes (or rewrites) the note.
    pub fn submit(&self, request: &Value) -> Res<Value> {
        let date = Self::date(request);
        let day = self.save_from(&date, request)?;
        let question = self.question_for(&date, false)?;
        let mut images = vec![];
        for f in &self.cfg.fields {
            let pad = &day["pads"][&f.id];
            if render::has_ink(pad) {
                images.push((f.id.clone(), render::png(pad)?));
            }
        }
        let texts = if images.is_empty() { json!({}) } else { self.transcribe(&images, &question)? };
        let sleep: Vec<String> = day["sleep"].as_array().into_iter().flatten()
            .filter_map(|l| l.as_str().map(String::from)).collect();
        let old: Vec<String> = day["blocks"].as_array().into_iter().flatten()
            .filter_map(|b| b.as_str().map(String::from)).collect();
        let (url, blocks) = self.write_note(&date, &day, &sleep, &question, &texts, &images, &old)?;
        self.update_day(&date, &[("texts", texts.clone()), ("blocks", json!(blocks)), ("url", url.clone())])?;
        Ok(json!({"texts": texts, "url": url}))
    }
}
