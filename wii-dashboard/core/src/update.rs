//! Over-the-air updates: what build.sh publishes next to the DOL, and
//! whether a downloaded DOL is fit to start.

/// <prefix>.version: "build=1765000000\nsize=865472\nsha256=<64 hex>\n".
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Release {
    /// Seconds since 1970 at build time: newer builds are larger.
    pub build: u64,
    pub size: usize,
    pub sha256: [u8; 32],
}

fn hex32(s: &str) -> Option<[u8; 32]> {
    let s = s.as_bytes();
    if s.len() != 64 {
        return None;
    }
    let digit = |c: u8| (c as char).to_digit(16).map(|d| d as u8);
    let mut out = [0u8; 32];
    for (i, o) in out.iter_mut().enumerate() {
        *o = digit(s[2 * i])? << 4 | digit(s[2 * i + 1])?;
    }
    Some(out)
}

impl Release {
    pub fn parse(text: &str) -> Option<Release> {
        let (mut build, mut size, mut sha256) = (None, None, None);
        for line in text.lines() {
            match line.trim().split_once('=') {
                Some(("build", v)) => build = v.trim().parse().ok(),
                Some(("size", v)) => size = v.trim().parse().ok(),
                Some(("sha256", v)) => sha256 = hex32(&v.trim().to_ascii_lowercase()),
                _ => {}
            }
        }
        Some(Release { build: build?, size: size?, sha256: sha256? })
    }
}

/// Largest DOL accepted: MEM2 has room, a real build is a few MB at most.
pub const MAX_DOL: usize = 16 * 1024 * 1024;

/// Whether bytes look like a DOL the loader can place: a full header,
/// every section inside the file, loaded between 0x80003000 and the end of
/// MEM1, and an entry point in a text section.
pub fn dol_ok(dol: &[u8]) -> bool {
    if dol.len() < 0x100 || dol.len() > MAX_DOL {
        return false;
    }
    let word = |i: usize| u32::from_be_bytes([dol[4 * i], dol[4 * i + 1], dol[4 * i + 2], dol[4 * i + 3]]);
    let mut entry_in_text = false;
    let entry = word(0xe0 / 4);
    for i in 0..18 {
        let (off, addr, size) = (word(i), word(18 + i), word(36 + i));
        if size == 0 {
            continue;
        }
        let in_file = (off as u64 + size as u64) <= dol.len() as u64;
        let in_mem = addr >= 0x8000_3000 && (addr as u64 + size as u64) <= 0x8170_0000;
        if !in_file || !in_mem || size % 4 != 0 {
            return false;
        }
        if i < 7 && entry >= addr && entry < addr + size {
            entry_in_text = true;
        }
    }
    entry_in_text
}

#[cfg(test)]
mod tests {
    use super::*;
    use alloc::vec;

    #[test]
    fn parses_version_file() {
        let r = Release::parse(&alloc::format!("build=1765000000\nsize=865472\nsha256={}\n", "ab".repeat(32))).unwrap();
        assert_eq!(r.build, 1765000000);
        assert_eq!(r.size, 865472);
        assert_eq!(r.sha256, [0xab; 32]);
        assert!(Release::parse("build=1\nsize=2\nsha256=zz").is_none());
        assert!(Release::parse("size=2").is_none());
    }

    fn dol(text_addr: u32, size: u32, entry: u32) -> alloc::vec::Vec<u8> {
        let mut d = vec![0u8; 0x100 + size as usize];
        d[0..4].copy_from_slice(&0x100u32.to_be_bytes()); // text0 offset
        d[0x48..0x4c].copy_from_slice(&text_addr.to_be_bytes());
        d[0x90..0x94].copy_from_slice(&size.to_be_bytes());
        d[0xe0..0xe4].copy_from_slice(&entry.to_be_bytes());
        d
    }

    #[test]
    fn checks_dol_layout() {
        assert!(dol_ok(&dol(0x8000_4000, 0x100, 0x8000_4000)));
        assert!(!dol_ok(&dol(0x8000_1000, 0x100, 0x8000_1000))); // over the loader
        assert!(!dol_ok(&dol(0x8000_4000, 0x100, 0x8000_9000))); // entry outside text
        let mut short = dol(0x8000_4000, 0x100, 0x8000_4000);
        short.truncate(0x180);
        assert!(!dol_ok(&short));
        assert!(!dol_ok(b"<html>not found</html>"));
    }
}
