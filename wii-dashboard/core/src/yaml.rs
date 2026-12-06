//! Just enough YAML for the dashboard file: block mappings and sequences,
//! "- key: value" items, plain and quoted scalars, [a, b] lists and #
//! comments. No anchors, tags or multi-line strings.

use alloc::format;
use alloc::string::String;
use alloc::vec::Vec;

#[derive(Debug, Clone, PartialEq)]
pub enum Kind {
    Null,
    Scalar(String),
    Map(Vec<(String, Node)>),
    Seq(Vec<Node>),
}

#[derive(Debug, Clone, PartialEq)]
pub struct Node {
    pub kind: Kind,
    pub line: usize,
}

impl Node {
    pub fn get(&self, key: &str) -> Option<&Node> {
        match &self.kind {
            Kind::Map(m) => m.iter().find(|(k, _)| k == key).map(|(_, v)| v),
            _ => None,
        }
    }

    pub fn as_str(&self) -> Option<&str> {
        match &self.kind {
            Kind::Scalar(s) => Some(s),
            _ => None,
        }
    }

    pub fn items(&self) -> &[Node] {
        match &self.kind {
            Kind::Seq(s) => s,
            _ => &[],
        }
    }

    pub fn as_int(&self) -> Option<i32> {
        self.as_str()?.trim().parse().ok()
    }

    pub fn as_bool(&self) -> Option<bool> {
        match self.as_str()? {
            "true" | "yes" | "on" | "1" => Some(true),
            "false" | "no" | "off" | "0" => Some(false),
            _ => None,
        }
    }

    pub fn is_map(&self) -> bool {
        matches!(self.kind, Kind::Map(_))
    }
}

/// A parse error, already worded for the screen.
pub type Error = String;

struct Line {
    indent: usize,
    no: usize,
    text: String,
}

struct Parser {
    lines: Vec<Line>,
    cur: usize,
}

fn err(line: usize, msg: &str) -> Error {
    format!("dashboard line {line}: {msg}")
}

fn is_item(t: &str) -> bool {
    t == "-" || t.starts_with("- ")
}

/// End of a quoted string starting at byte i of s (on the quote).
fn skip_quoted(s: &[u8], mut i: usize) -> usize {
    let q = s[i];
    i += 1;
    while i < s.len() {
        if q == b'"' && s[i] == b'\\' && i + 1 < s.len() {
            i += 2;
            continue;
        }
        if s[i] == q {
            if q == b'\'' && s.get(i + 1) == Some(&b'\'') {
                i += 2;
                continue;
            }
            return i + 1;
        }
        i += 1;
    }
    i
}

/// The ':' that ends a key: outside quotes, before a space or the end.
fn find_colon(t: &str) -> Option<usize> {
    let s = t.as_bytes();
    if matches!(s.first(), Some(b'[' | b'{')) {
        return None;
    }
    let mut i = 0;
    while i < s.len() {
        if (s[i] == b'"' || s[i] == b'\'') && i == 0 {
            i = skip_quoted(s, i);
            continue;
        }
        if s[i] == b':' && (i + 1 == s.len() || s[i + 1] == b' ') {
            return Some(i);
        }
        i += 1;
    }
    None
}

fn unquote(s: &str) -> String {
    let b = s.as_bytes();
    let Some(&q) = b.first().filter(|&&c| c == b'"' || c == b'\'') else {
        return String::from(s);
    };
    let mut out = String::new();
    let mut chars = s[1..].chars().peekable();
    while let Some(c) = chars.next() {
        if q == b'"' && c == '\\' {
            match chars.next() {
                Some('n') => out.push('\n'),
                Some('t') => out.push('\t'),
                Some(o) => out.push(o),
                None => break,
            }
        } else if c as u32 == q as u32 {
            if q == b'\'' && chars.peek() == Some(&'\'') {
                chars.next();
                out.push('\'');
            } else {
                break;
            }
        } else {
            out.push(c);
        }
    }
    out
}

/// Cuts off a # comment: at the start, or after a space, outside quotes.
fn strip_comment(t: &str) -> &str {
    let s = t.as_bytes();
    let mut i = 0;
    while i < s.len() {
        let after_gap = i == 0 || matches!(s[i - 1], b' ' | b'[' | b',' | b'-');
        if (s[i] == b'"' || s[i] == b'\'') && after_gap {
            i = skip_quoted(s, i);
            continue;
        }
        if s[i] == b'#' && (i == 0 || s[i - 1] == b' ') {
            return &t[..i];
        }
        i += 1;
    }
    t
}

impl Parser {
    fn line(&self) -> Option<&Line> {
        self.lines.get(self.cur)
    }

    fn scalar(s: &str, line: usize) -> Node {
        Node { kind: Kind::Scalar(unquote(s)), line }
    }

    /// [a, b, "c"]: a sequence of scalars.
    fn flow_list(s: &str, line: usize) -> Result<Node, Error> {
        let inner = s
            .strip_prefix('[')
            .and_then(|r| r.strip_suffix(']'))
            .ok_or_else(|| err(line, "unclosed ["))?;
        let b = inner.as_bytes();
        let mut items = Vec::new();
        let mut i = 0;
        while i < b.len() {
            while i < b.len() && b[i] == b' ' {
                i += 1;
            }
            if i >= b.len() {
                break;
            }
            let start = i;
            if b[i] == b'"' || b[i] == b'\'' {
                i = skip_quoted(b, i);
            }
            while i < b.len() && b[i] != b',' {
                i += 1;
            }
            items.push(Self::scalar(inner[start..i].trim(), line));
            i += 1;
        }
        Ok(Node { kind: Kind::Seq(items), line })
    }

    /// The value after "key:" or "- ". Empty: a nested block, if any.
    fn value(&mut self, s: &str, line: usize, indent: usize, seq_may_align: bool) -> Result<Node, Error> {
        if s.starts_with('[') {
            return Self::flow_list(s, line);
        }
        if s.starts_with('{') {
            return Err(err(line, "{ } maps are not supported, use indented lines"));
        }
        if !s.is_empty() {
            return Ok(Self::scalar(s, line));
        }
        if let Some(next) = self.line() {
            if next.indent > indent {
                return self.block(next.indent);
            }
            // key:\n- item at the key's own indent is valid YAML too
            if seq_may_align && next.indent == indent && is_item(&next.text) {
                return self.seq(indent);
            }
        }
        Ok(Node { kind: Kind::Null, line })
    }

    fn block(&mut self, indent: usize) -> Result<Node, Error> {
        if is_item(&self.lines[self.cur].text) {
            self.seq(indent)
        } else {
            self.map(indent)
        }
    }

    fn map(&mut self, indent: usize) -> Result<Node, Error> {
        let first = self.lines[self.cur].no;
        let mut members = Vec::new();
        while let Some(l) = self.line() {
            if l.indent != indent || is_item(&l.text) {
                break;
            }
            let no = l.no;
            let text = l.text.clone();
            let colon = find_colon(&text).ok_or_else(|| err(no, "expected key: value"))?;
            let key = unquote(text[..colon].trim());
            self.cur += 1;
            let v = self.value(text[colon + 1..].trim(), no, indent, true)?;
            members.push((key, v));
        }
        if let Some(l) = self.line() {
            if l.indent > indent {
                return Err(err(l.no, "unexpected indent"));
            }
        }
        Ok(Node { kind: Kind::Map(members), line: first })
    }

    fn seq(&mut self, indent: usize) -> Result<Node, Error> {
        let first = self.lines[self.cur].no;
        let mut items = Vec::new();
        while let Some(l) = self.line() {
            if l.indent != indent || !is_item(&l.text) {
                break;
            }
            let no = l.no;
            let rest = l.text[1..].trim_start();
            let offset = l.text.len() - rest.len();
            let rest = String::from(rest);
            let v = if !rest.is_empty() && find_colon(&rest).is_some() {
                // "- key: value": a map whose keys line up with this one
                let l = &mut self.lines[self.cur];
                l.indent += offset;
                l.text = rest;
                let ind = l.indent;
                self.map(ind)?
            } else {
                self.cur += 1;
                self.value(&rest, no, indent, false)?
            };
            items.push(v);
        }
        if let Some(l) = self.line() {
            if l.indent > indent {
                return Err(err(l.no, "unexpected indent"));
            }
        }
        Ok(Node { kind: Kind::Seq(items), line: first })
    }
}

pub fn parse(text: &str) -> Result<Node, Error> {
    let mut lines = Vec::new();
    for (i, raw) in text.split('\n').enumerate() {
        let no = i + 1;
        let indent = raw.bytes().take_while(|&c| c == b' ').count();
        if raw.as_bytes().get(indent) == Some(&b'\t') {
            return Err(err(no, "tabs are not allowed for indenting"));
        }
        let t = strip_comment(&raw[indent..]).trim_end_matches([' ', '\r']);
        if !t.is_empty() && t != "---" {
            lines.push(Line { indent, no, text: String::from(t) });
        }
    }
    if lines.is_empty() {
        return Ok(Node { kind: Kind::Map(Vec::new()), line: 0 });
    }
    let mut p = Parser { lines, cur: 0 };
    let indent = p.lines[0].indent;
    let root = p.block(indent)?;
    if let Some(l) = p.line() {
        return Err(err(l.no, "unexpected line"));
    }
    Ok(root)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn nested_items() {
        let y = parse(
            "title: Living room  # comment\ntiles:\n- light.a\n- entity: [a.b, 'c.d']\n  name: \"A # B\"\n  span: 2\n-\n  entity: x.y\n",
        )
        .unwrap();
        assert_eq!(y.get("title").unwrap().as_str(), Some("Living room"));
        let tiles = y.get("tiles").unwrap().items();
        assert_eq!(tiles.len(), 3);
        assert_eq!(tiles[0].as_str(), Some("light.a"));
        assert_eq!(tiles[1].get("entity").unwrap().items()[1].as_str(), Some("c.d"));
        assert_eq!(tiles[1].get("name").unwrap().as_str(), Some("A # B"));
        assert_eq!(tiles[1].get("span").unwrap().as_int(), Some(2));
        assert_eq!(tiles[2].get("entity").unwrap().as_str(), Some("x.y"));
    }

    #[test]
    fn errors_name_the_line() {
        assert_eq!(parse("a:\n  b: 1\n    c: 2\n").unwrap_err(), "dashboard line 3: unexpected indent");
        assert_eq!(parse("a:\n\t- b\n").unwrap_err(), "dashboard line 2: tabs are not allowed for indenting");
        assert_eq!(parse("just words\n").unwrap_err(), "dashboard line 1: expected key: value");
        assert!(parse("a: {b: 1}\n").unwrap_err().contains("not supported"));
    }

    #[test]
    fn quotes() {
        let y = parse("a: 'it''s'\nb: \"x\\\"y\"\nc: http://x:1/y\n").unwrap();
        assert_eq!(y.get("a").unwrap().as_str(), Some("it's"));
        assert_eq!(y.get("b").unwrap().as_str(), Some("x\"y"));
        assert_eq!(y.get("c").unwrap().as_str(), Some("http://x:1/y"));
    }
}
