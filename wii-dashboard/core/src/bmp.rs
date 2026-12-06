//! Screenshots: the Wii's YUY2 framebuffer as a 24-bit BMP.

use alloc::vec::Vec;

/// One framebuffer word holds two pixels: Y1, Cb, Y2, Cr, from the high
/// byte down.
pub fn from_yuy2(words: &[u32], width: usize, height: usize) -> Vec<u8> {
    let row = width * 3;
    let pad = (4 - row % 4) % 4;
    let size = 54 + (row + pad) * height;
    let mut out = Vec::with_capacity(size);
    let le = |out: &mut Vec<u8>, v: u32| out.extend_from_slice(&v.to_le_bytes());
    out.extend_from_slice(b"BM");
    le(&mut out, size as u32);
    le(&mut out, 0);
    le(&mut out, 54);
    le(&mut out, 40);
    le(&mut out, width as u32);
    le(&mut out, height as u32);
    out.extend_from_slice(&1u16.to_le_bytes());
    out.extend_from_slice(&24u16.to_le_bytes());
    for _ in 0..6 {
        le(&mut out, 0);
    }
    // Bottom row first, each pixel as B, G, R.
    for y in (0..height).rev() {
        for x in 0..width {
            let w = words[y * (width / 2) + x / 2];
            let luma = if x & 1 == 0 { w >> 24 } else { (w >> 8) & 0xff };
            let (r, g, b) = rgb(luma as i32, ((w >> 16) & 0xff) as i32, (w & 0xff) as i32);
            out.extend_from_slice(&[b, g, r]);
        }
        out.extend(core::iter::repeat_n(0, pad));
    }
    out
}

/// The inverse of gfx.rs' yuyv(): luma in video range (16–235), chroma
/// with the full-range BT.601 factors.
fn rgb(y: i32, cb: i32, cr: i32) -> (u8, u8, u8) {
    let (y, cb, cr) = ((y - 16) * 255_000 / 219, cb - 128, cr - 128);
    let clamp = |v: i32| ((v + 500) / 1000).clamp(0, 255) as u8;
    (clamp(y + 1402 * cr), clamp(y - 344 * cb - 714 * cr), clamp(y + 1772 * cb))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn header_and_colours() {
        // White and black, then a pure-ish red pair.
        let white_black = (235 << 24) | (128 << 16) | (16 << 8) | 128;
        let red = (81 << 24) | (85 << 16) | (81 << 8) | 255;
        let bmp = from_yuy2(&[white_black, red], 2, 2);
        assert_eq!(&bmp[..2], b"BM");
        assert_eq!(bmp.len(), 54 + 8 * 2);
        assert_eq!(u32::from_le_bytes(bmp[2..6].try_into().unwrap()), bmp.len() as u32);
        // Bottom row (the red pair) comes first.
        let red_px = &bmp[54..57];
        assert!(red_px[2] > 240 && red_px[1] < 10 && red_px[0] < 10, "{red_px:?}");
        let top = 54 + 8;
        assert_eq!(&bmp[top..top + 6], &[255, 255, 255, 0, 0, 0]);
    }
}
