//! Where the tiles go, and which one the D-pad moves to.

use alloc::vec;
use alloc::vec::Vec;

use crate::config::Config;

#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct Rect {
    pub x: i32,
    pub y: i32,
    pub w: i32,
    pub h: i32,
}

impl Rect {
    pub const fn new(x: i32, y: i32, w: i32, h: i32) -> Rect {
        Rect { x, y, w, h }
    }

    pub fn contains(&self, x: i32, y: i32) -> bool {
        x >= self.x && x < self.x + self.w && y >= self.y && y < self.y + self.h
    }

    fn centre(&self) -> (i32, i32) {
        (self.x + self.w / 2, self.y + self.h / 2)
    }
}

/// The lowest point of the bottom bar's top edge.
pub fn panel_y(height: i32) -> i32 {
    height - 80
}

/// The grid on top, the clock and the curved bar below it. Rows with the
/// agenda get what the plain rows leave over: a plain tile needs about 84
/// pixels, the agenda every line it can get.
pub fn tiles(cfg: &Config, width: i32, height: i32) -> Vec<Rect> {
    const MX: i32 = 40;
    const GAP: i32 = 10;
    let top = 28;
    let bottom = panel_y(height) - 68;
    let cols = cfg.columns as i32;
    let cw = (width - 2 * MX - (cols - 1) * GAP) / cols;

    let span = |i: usize| (cfg.tiles[i].span as i32).min(cols);
    let mut cells = Vec::with_capacity(cfg.tiles.len());
    let (mut col, mut row) = (0, 0);
    for i in 0..cfg.tiles.len() {
        if col + span(i) > cols {
            col = 0;
            row += 1;
        }
        cells.push((col, row));
        col += span(i);
    }
    let rows = row + 1;

    let mut agenda_row = vec![false; rows as usize];
    for (i, t) in cfg.tiles.iter().enumerate() {
        if t.agenda {
            agenda_row[cells[i].1 as usize] = true;
        }
    }
    let agenda_rows = agenda_row.iter().filter(|&&a| a).count() as i32;
    let avail = bottom - top - (rows - 1) * GAP;
    let (mut ch, mut ach) = (avail / rows, avail / rows);
    if agenda_rows > 0 && agenda_rows < rows {
        ch = 84;
        ach = (avail - (rows - agenda_rows) * ch) / agenda_rows;
        if ach < ch {
            ch = avail / rows;
            ach = ch;
        }
    }
    ch = ch.min(140);

    let mut row_y = Vec::with_capacity(rows as usize);
    let mut y = top;
    for &a in &agenda_row {
        row_y.push(y);
        y += if a { ach } else { ch } + GAP;
    }

    (0..cfg.tiles.len())
        .map(|i| {
            let (c, r) = cells[i];
            let h = if agenda_row[r as usize] { ach } else { ch };
            Rect::new(MX + c * (cw + GAP), row_y[r as usize], span(i) * cw + (span(i) - 1) * GAP, h)
        })
        .collect()
}

/// The nearest rect from rects[from] in direction (dx, dy), passing over
/// those skip says. Stays put when there is none.
pub fn nearest(rects: &[Rect], skip: impl Fn(usize) -> bool, from: usize, dx: i32, dy: i32) -> usize {
    let (cx, cy) = rects[from].centre();
    let mut best = (from, i32::MAX);
    for (i, r) in rects.iter().enumerate() {
        if i == from || skip(i) {
            continue;
        }
        let (ox, oy) = (r.centre().0 - cx, r.centre().1 - cy);
        let along = ox * dx + oy * dy;
        if along <= 0 {
            continue;
        }
        let across = if dx != 0 { oy } else { ox };
        let d = along + 3 * across.abs();
        if d < best.1 {
            best = (i, d);
        }
    }
    best.0
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::config::Tile;

    fn cfg(spans: &[(usize, bool)]) -> Config {
        let mut c = Config::default();
        for &(span, agenda) in spans {
            c.tiles.push(Tile { entities: vec![0], label: "x".into(), span, agenda });
        }
        c
    }

    #[test]
    fn living_room_grid() {
        let c = cfg(&[(1, false); 8].iter().copied().chain([(4, true)]).collect::<Vec<_>>());
        let r = tiles(&c, 640, 480);
        assert_eq!(r[0], Rect::new(40, 28, 132, 84));
        assert_eq!(r[4].y, 28 + 84 + 10);
        assert_eq!(r[8].w, 4 * 132 + 3 * 10);
        assert!(r[8].h > 84);
        assert_eq!(r[8].y + r[8].h, panel_y(480) - 68);
    }

    #[test]
    fn moving_around() {
        let c = cfg(&[(1, false); 8]);
        let r = tiles(&c, 640, 480);
        assert_eq!(nearest(&r, |_| false, 0, 1, 0), 1);
        assert_eq!(nearest(&r, |_| false, 0, 0, 1), 4);
        assert_eq!(nearest(&r, |_| false, 0, -1, 0), 0);
        assert_eq!(nearest(&r, |i| i == 1, 0, 1, 0), 2);
    }
}
