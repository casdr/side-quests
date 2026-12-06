//! daily.json, next to the binary: the keys, the language, what to fill in,
//! and how the note looks in Notion. See daily.example.json for every option.
//! It holds tokens: keep it private (deploy.sh makes it readable by root only).

use serde::Deserialize;

#[derive(Deserialize, Clone)]
#[serde(default)]
pub struct Config {
    /// Claude API key, from console.anthropic.com.
    pub anthropic_api_key: String,
    /// For sleep: Home Assistant's URL and a long-lived access token.
    pub home_assistant: Option<HomeAssistant>,
    /// "en" or "nl": the app, the note and the prompts.
    pub language: String,
    /// The tabs of the app; they are the sections of the note too.
    pub tabs: Vec<String>,
    /// The fields to write in, in order.
    pub fields: Vec<Field>,
    /// Questions for the field without a label, one picked at random per day.
    /// Empty: Claude thinks one up from the earlier notes.
    pub questions: Vec<String>,
    /// Five faces to tap how I feel, on the first tab.
    pub mood: bool,
    /// Buttons 1-10 for energy, on the first tab.
    pub energy: bool,
    pub sleep: Option<Sleep>,
    pub notion: Notion,
    pub models: Models,
}

#[derive(Deserialize, Clone)]
pub struct Field {
    /// Stable id: saved handwriting is kept under it.
    pub id: String,
    pub tab: String,
    /// None (null): this field answers the day's question.
    #[serde(default)]
    pub label: Option<String>,
    /// Share of the tab's height.
    #[serde(default = "one")]
    pub size: u32,
    /// Write the answer to Notion as a bulleted list, one item per line.
    #[serde(default)]
    pub list: bool,
}

/// Sleep from Home Assistant's Withings integration: the sensors are
/// `<sensor_prefix>sleep_score`, `<sensor_prefix>deep_sleep`, and so on.
#[derive(Deserialize, Clone)]
pub struct Sleep {
    pub sensor_prefix: String,
}

#[derive(Deserialize, Clone)]
pub struct HomeAssistant {
    pub url: String,
    pub token: String,
}

#[derive(Deserialize, Clone)]
#[serde(default)]
pub struct Notion {
    /// An internal integration's secret; share the database with it.
    pub token: String,
    /// The data source (database) the daily notes are in.
    pub data_source_id: String,
    /// Notes are titled "<title> " + the date as a date mention, the way a
    /// "<title> @Today" template makes them.
    pub title: String,
    pub title_property: String,
    /// A relation property and the name of the page it should point to, like
    /// a "Daily Note" tag. Either None: no tag.
    pub tags_property: Option<String>,
    pub tag: Option<String>,
}

#[derive(Deserialize, Clone)]
#[serde(default)]
pub struct Models {
    pub transcribe: String,
    pub question: String,
}

fn one() -> u32 {
    1
}

impl Default for Config {
    fn default() -> Self {
        let field = |id: &str, tab: &str, label: Option<&str>, size: u32, list: bool| Field {
            id: id.into(), tab: tab.into(), label: label.map(Into::into), size, list,
        };
        Config {
            anthropic_api_key: String::new(),
            home_assistant: None,
            language: "en".into(),
            tabs: vec!["Today".into(), "Check-in".into(), "Reflection".into()],
            fields: vec![
                field("done", "Today", Some("What did I do today?"), 6, true),
                field("win", "Check-in", Some("Smallest win of the day"), 1, false),
                field("intention", "Check-in", Some("Intention for tomorrow"), 1, false),
                field("question", "Reflection", None, 1, false),
                field("remember", "Reflection", Some("What do I want to remember?"), 1, false),
            ],
            questions: vec![],
            mood: true,
            energy: true,
            sleep: None,
            notion: Notion::default(),
            models: Models::default(),
        }
    }
}

impl Default for Notion {
    fn default() -> Self {
        Notion {
            token: String::new(), data_source_id: String::new(),
            title: "Daily note".into(), title_property: "Title".into(), tags_property: None, tag: None,
        }
    }
}

impl Default for Models {
    fn default() -> Self {
        // Reading handwriting is the hard part, and mistakes end up in the
        // note: the strongest model. One question works fine with a lighter one.
        Models { transcribe: "claude-opus-5-5".into(), question: "claude-sonnet-5-5".into() }
    }
}

impl Config {
    pub fn load(path: &std::path::Path) -> Result<Config, String> {
        match std::fs::read_to_string(path) {
            Ok(text) => serde_json::from_str(&text).map_err(|e| format!("{}: {e}", path.display())),
            Err(_) => Ok(Config::default()),
        }
    }

    pub fn dutch(&self) -> bool {
        self.language == "nl"
    }

    pub fn field(&self, id: &str) -> Option<&Field> {
        self.fields.iter().find(|f| f.id == id)
    }

    /// The field that answers the day's question, if there is one.
    pub fn question_field(&self) -> Option<&Field> {
        self.fields.iter().find(|f| f.label.is_none())
    }
}
