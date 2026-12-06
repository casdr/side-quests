//! Every fixed text, in English and Dutch: in the app (sent along with each
//! day), in the note, and the prompts for Claude.

use serde_json::{Map, Value};

const EN: &[(&str, &str)] = &[
    // App
    ("loading", "Loading…"),
    ("close", "Close"),
    ("send", "Done → Notion"),
    ("update", "Update in Notion"),
    ("reload", "Load again"),
    ("result", "Result"),
    ("otherQuestion", "Other question"),
    ("newQuestion", "Thinking of a new question…"),
    ("nothingWritten", "Nothing written yet."),
    ("sending", "Reading the handwriting and sending it to Notion…"),
    ("saved", "Saved in Notion ✓"),
    ("inNotion", "In Notion. Change what you like and send again."),
    ("error", "Error"),
    ("empty", "(empty)"),
    ("howFeel", "How do I feel?"),
    ("sleep", "Sleep"),
    ("noSleep", "No sleep data."),
    ("energy", "Energy"),
    ("mood", "Mood"),
    ("moods", "Bad,Not great,Okay,Good,Great"),
    ("days", "Sunday,Monday,Tuesday,Wednesday,Thursday,Friday,Saturday"),
    ("months", "January,February,March,April,May,June,July,August,September,October,November,December"),
    // Note
    ("at", "at"),
    ("handwriting", "✍️ Handwriting"),
    ("dayQuestion", "Today's question"),
    ("hours", "h"),
    ("sleepScore", "Sleep score"),
    ("slept", "slept"),
    ("deep", "deep"),
    ("light", "light"),
    ("asleepAfter", "asleep after"),
    ("awake", "awake"),
    ("heartRate", "heart rate"),
    ("breathing", "breathing"),
    ("snored", "snored"),
    // Claude
    ("questionSystem", "You help someone with a daily reflection in their journal.
Think of one self-reflection question for today, in English, in the first person
(like \"When did I feel ... today\"). The question:
- builds on what is going on in the earlier notes, without repeating them literally;
- is open, kind and curious, not clinical or preachy;
- can be answered by hand in a few sentences;
- is not the same as a question in the earlier notes.
Give only the question."),
    ("questionPrompt", "Today is {date}. Earlier daily notes, newest first:"),
    ("noNotes", "(no earlier notes yet)"),
    ("transcribeSystem", "You turn handwritten English text into typed text.
Copy exactly what is written: don't improve content or style, but do fix
obvious misspellings caused by the handwriting. Keep line breaks only for a
list. An empty or unreadable field becomes an empty string; don't guess at
unreadable words but write [?]."),
    ("field", "Field"),
    ("transcribePrompt", "Give the handwritten text of each field."),
];

const NL: &[(&str, &str)] = &[
    ("loading", "Laden…"),
    ("close", "Sluit"),
    ("send", "Klaar → Notion"),
    ("update", "Bijwerken in Notion"),
    ("reload", "Opnieuw laden"),
    ("result", "Resultaat"),
    ("otherQuestion", "Andere vraag"),
    ("newQuestion", "Nieuwe vraag bedenken…"),
    ("nothingWritten", "Er is nog niets geschreven."),
    ("sending", "Handschrift lezen en naar Notion sturen…"),
    ("saved", "Opgeslagen in Notion ✓"),
    ("inNotion", "Staat in Notion. Pas gerust aan en stuur opnieuw."),
    ("error", "Fout"),
    ("empty", "(leeg)"),
    ("howFeel", "Hoe voel ik me?"),
    ("sleep", "Slaap"),
    ("noSleep", "Geen slaapdata."),
    ("energy", "Energie"),
    ("mood", "Stemming"),
    ("moods", "Slecht,Niet zo,Neutraal,Goed,Top"),
    ("days", "zondag,maandag,dinsdag,woensdag,donderdag,vrijdag,zaterdag"),
    ("months", "januari,februari,maart,april,mei,juni,juli,augustus,september,oktober,november,december"),
    ("at", "om"),
    ("handwriting", "✍️ Handschrift"),
    ("dayQuestion", "Vraag van vandaag"),
    ("hours", "u"),
    ("sleepScore", "Slaapscore"),
    ("slept", "geslapen"),
    ("deep", "diep"),
    ("light", "licht"),
    ("asleepAfter", "in slaap na"),
    ("awake", "wakker"),
    ("heartRate", "hartslag"),
    ("breathing", "ademhaling"),
    ("snored", "gesnurkt"),
    ("questionSystem", "Je helpt iemand met een dagelijkse reflectie in een dagboek.
Bedenk één zelfreflectievraag voor vandaag, in het Nederlands, in de ik-vorm
(zoals \"Wanneer voelde ik me vandaag ...\"). De vraag:
- bouwt voort op wat er in de eerdere notes speelt, zonder letterlijk te herhalen;
- is open, vriendelijk en nieuwsgierig, niet klinisch of belerend;
- is in een paar zinnen met de hand te beantwoorden;
- is niet dezelfde als een vraag uit de eerdere notes.
Geef alleen de vraag."),
    ("questionPrompt", "Vandaag is {date}. Eerdere daily notes, nieuwste eerst:"),
    ("noNotes", "(nog geen eerdere notes)"),
    ("transcribeSystem", "Je zet handgeschreven Nederlandse tekst om naar getypte tekst.
Neem exact over wat er staat: verbeter geen inhoud of stijl, wel duidelijke
schrijffouten die door het handschrift ontstaan. Behoud regelovergangen alleen
als het om een opsomming gaat. Een leeg of onleesbaar vak wordt een lege string;
gok niet bij onleesbare woorden maar schrijf [?]."),
    ("field", "Vak"),
    ("transcribePrompt", "Geef per vak de handgeschreven tekst."),
];

fn table(dutch: bool) -> &'static [(&'static str, &'static str)] {
    if dutch { NL } else { EN }
}

/// One text; falls back to English, then to the key itself.
pub fn t(dutch: bool, key: &'static str) -> &'static str {
    let find = |tab: &'static [(&'static str, &'static str)]| tab.iter().find(|(k, _)| *k == key).map(|(_, v)| *v);
    find(table(dutch)).or_else(|| find(EN)).unwrap_or(key)
}

/// All texts, for the app.
pub fn all(dutch: bool) -> Value {
    let mut map = Map::new();
    for (k, _) in EN {
        map.insert(k.to_string(), Value::from(t(dutch, k)));
    }
    Value::Object(map)
}

pub const MOOD_EMOJI: [&str; 5] = ["😞", "😕", "😐", "🙂", "😄"];

/// The label of a mood, 1..5.
pub fn mood_label(dutch: bool, mood: u64) -> &'static str {
    t(dutch, "moods").split(',').nth(mood as usize - 1).unwrap_or("")
}
