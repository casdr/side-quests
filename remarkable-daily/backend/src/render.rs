//! Handwriting as PNG, drawn from the saved strokes the way the app's canvas
//! draws them: black ink, white eraser, round caps, a dot for a tap.
//!
//! A pad is {"w", "h", "strokes": [[erase, x1, y1, x2, y2, ...], ...]}.

use serde_json::Value;
use tiny_skia::{Color, FillRule, LineCap, LineJoin, Paint, PathBuilder, Pixmap, Stroke, Transform};

const INK: f32 = 3.0;
const ERASER: f32 = 28.0;

/// Whether the pad has any ink (eraser strokes alone don't count).
pub fn has_ink(pad: &Value) -> bool {
    pad["strokes"].as_array().into_iter().flatten().any(|s| s[0].as_f64() == Some(0.0))
}

pub fn png(pad: &Value) -> Result<Vec<u8>, String> {
    let w = pad["w"].as_f64().unwrap_or(0.0).round() as u32;
    let h = pad["h"].as_f64().unwrap_or(0.0).round() as u32;
    let mut pixmap = Pixmap::new(w.max(1), h.max(1)).ok_or("bad pad size")?;
    pixmap.fill(Color::WHITE);

    for s in pad["strokes"].as_array().into_iter().flatten() {
        let Some(s) = s.as_array() else { continue };
        let nums: Vec<f32> = s.iter().filter_map(|v| v.as_f64()).map(|v| v as f32).collect();
        if nums.len() < 3 {
            continue;
        }
        let erase = nums[0] != 0.0;
        let width = if erase { ERASER } else { INK };
        let mut paint = Paint::default();
        paint.set_color(if erase { Color::WHITE } else { Color::BLACK });
        paint.anti_alias = true;

        let points: Vec<(f32, f32)> = nums[1..].chunks_exact(2).map(|p| (p[0], p[1])).collect();
        if points.len() == 1 {
            if let Some(dot) = PathBuilder::from_circle(points[0].0, points[0].1, width / 2.0 + 1.0) {
                pixmap.fill_path(&dot, &paint, FillRule::Winding, Transform::identity(), None);
            }
            continue;
        }
        let mut pb = PathBuilder::new();
        pb.move_to(points[0].0, points[0].1);
        for p in &points[1..] {
            pb.line_to(p.0, p.1);
        }
        if let Some(path) = pb.finish() {
            let stroke = Stroke { width, line_cap: LineCap::Round, line_join: LineJoin::Round, ..Stroke::default() };
            pixmap.stroke_path(&path, &paint, &stroke, Transform::identity(), None);
        }
    }
    pixmap.encode_png().map_err(|e| e.to_string())
}
