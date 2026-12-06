//! Software drawing straight into the YUY2 external framebuffer. Colours
//! are 0xRRGGBB. Two horizontal pixels share chroma; edges are anti-aliased
//! on luma, which is what the eye sees.

//!
//! On the Wii it draws into the video interface's framebuffers; elsewhere
//! (the preview tool) into memory.

use alloc::collections::BTreeMap;
use alloc::vec::Vec;

use fontdue::{Font, FontSettings};
#[cfg(target_arch = "powerpc")]
use ogc_rs::ffi;

#[cfg(target_arch = "powerpc")]
use crate::sys::dc_flush_range;

/// Text sizes, in pixels.
pub const TXT_S: u32 = 16;
pub const TXT_M: u32 = 22;
pub const TXT_L: u32 = 30;
pub const TXT_XL: u32 = 60;

const FONT: &[u8] = include_bytes!("../fonts/comfortaa_bold.ttf");

/// Uncached view of a cached address, for the video interface.
#[cfg(target_arch = "powerpc")]
fn k0_to_k1(p: *mut u32) -> *mut core::ffi::c_void {
    (p as usize + 0x4000_0000) as *mut core::ffi::c_void
}

fn yuyv(rgb: u32) -> u32 {
    let (r, g, b) = (((rgb >> 16) & 0xff) as i32, ((rgb >> 8) & 0xff) as i32, (rgb & 0xff) as i32);
    let y = (299 * r + 587 * g + 114 * b) / 1000;
    let cb = (-16874 * r - 33126 * g + 50000 * b) / 100000 + 128;
    let cr = (50000 * r - 41869 * g - 8131 * b) / 100000 + 128;
    let y = 16 + y * 219 / 255;
    ((y as u32) << 24) | ((cb as u32) << 16) | ((y as u32) << 8) | cr as u32
}

pub fn lerp_rgb(a: u32, b: u32, t: i32, n: i32) -> u32 {
    if n <= 0 {
        return a;
    }
    let mut out = 0;
    for shift in [0, 8, 16] {
        let ca = ((a >> shift) & 0xff) as i32;
        let cb = ((b >> shift) & 0xff) as i32;
        out |= ((ca + (cb - ca) * t / n) as u32) << shift;
    }
    out
}

struct Glyph {
    bitmap: Vec<u8>,
    w: i32,
    h: i32,
    left: i32,
    /// Rows above the baseline.
    top: i32,
    advance: i32,
}

pub struct Gfx {
    pub width: i32,
    pub height: i32,
    xfb: [*mut u32; 2],
    back: usize,
    /// u32 words per row: two pixels each.
    stride: i32,
    font: Font,
    glyphs: BTreeMap<(u32, char), Glyph>,
}

impl Gfx {
    fn new(width: i32, height: i32, xfb: [*mut u32; 2]) -> Gfx {
        let font = Font::from_bytes(FONT, FontSettings::default()).expect("font");
        Gfx { width, height, xfb, back: 0, stride: width / 2, font, glyphs: BTreeMap::new() }
    }

    /// Two framebuffers in memory, for rendering off the Wii.
    #[cfg(not(target_arch = "powerpc"))]
    pub fn offscreen(width: i32, height: i32) -> Gfx {
        let n = (width / 2 * height) as usize;
        let buf = || Vec::leak(alloc::vec![0u32; n]).as_mut_ptr();
        Gfx::new(width, height, [buf(), buf()])
    }

    #[cfg(target_arch = "powerpc")]
    pub fn init() -> Gfx {
        unsafe {
            ffi::VIDEO_Init();
            let rmode = ffi::VIDEO_GetPreferredMode(core::ptr::null_mut());
            if ffi::CONF_GetAspectRatio() == ffi::CONF_ASPECT_16_9 as i32 {
                (*rmode).viWidth = 678;
                (*rmode).viXOrigin = ((ffi::VI_MAX_WIDTH_PAL - 678) / 2) as u16;
            }
            ffi::VIDEO_Configure(rmode);
            let xfb = [
                ffi::SYS_AllocateFramebuffer(rmode) as *mut u32,
                ffi::SYS_AllocateFramebuffer(rmode) as *mut u32,
            ];
            let width = (*rmode).fbWidth as i32;
            let height = (*rmode).xfbHeight as i32;
            for fb in xfb {
                ffi::VIDEO_ClearFrameBuffer(rmode, k0_to_k1(fb), ffi::COLOR_WHITE);
            }
            ffi::VIDEO_SetNextFramebuffer(k0_to_k1(xfb[1]));
            ffi::VIDEO_SetBlack(false);
            ffi::VIDEO_Flush();
            ffi::VIDEO_WaitVSync();
            if (*rmode).viTVMode & ffi::VI_NON_INTERLACE != 0 {
                ffi::VIDEO_WaitVSync();
            }
            Gfx::new(width, height, xfb)
        }
    }

    fn fb(&mut self) -> &mut [u32] {
        let n = (self.stride * self.height) as usize;
        unsafe { core::slice::from_raw_parts_mut(self.xfb[self.back], n) }
    }

    /// What is drawn so far, as a BMP.
    pub fn screenshot(&mut self) -> alloc::vec::Vec<u8> {
        let (w, h) = (self.width as usize, self.height as usize);
        dashboard_core::bmp::from_yuy2(self.fb(), w, h)
    }

    /// Clears the back buffer.
    pub fn begin(&mut self, rgb: u32) {
        let c = yuyv(rgb);
        self.fb().fill(c);
    }

    /// Flips and waits for the vertical blank.
    pub fn end(&mut self) {
        #[cfg(target_arch = "powerpc")]
        unsafe {
            let fb = self.xfb[self.back];
            dc_flush_range(fb.cast(), (self.stride * self.height * 4) as u32);
            ffi::VIDEO_SetNextFramebuffer(k0_to_k1(fb));
            ffi::VIDEO_Flush();
            ffi::VIDEO_WaitVSync();
        }
        self.back ^= 1;
    }

    /// Darkens what is drawn so far to keep percent of its brightness.
    pub fn dim(&mut self, keep: i32) {
        for v in self.fb() {
            let y1 = 16 + (((*v >> 24) as i32 - 16) * keep) / 100;
            let y2 = 16 + ((((*v >> 8) & 0xff) as i32 - 16) * keep) / 100;
            let cb = 128 + ((((*v >> 16) & 0xff) as i32 - 128) * keep) / 100;
            let cr = 128 + (((*v & 0xff) as i32 - 128) * keep) / 100;
            *v = ((y1 as u32) << 24) | ((cb as u32) << 16) | ((y2 as u32) << 8) | cr as u32;
        }
    }

    /// Sets one pixel: its own luma, the colour's chroma for the pair.
    fn put(&mut self, x: i32, y: i32, c: u32) {
        if x < 0 || y < 0 || x >= self.width || y >= self.height {
            return;
        }
        let i = (y * self.stride + x / 2) as usize;
        let fb = self.fb();
        let luma = c >> 24;
        let mut v = c & 0x00ff_00ff;
        v |= if x & 1 != 0 { (fb[i] & 0xff00_0000) | (luma << 8) } else { (luma << 24) | (fb[i] & 0x0000_ff00) };
        fb[i] = v;
    }

    /// Blends colour c over one pixel with coverage a (0..255). Chroma is
    /// shared with the neighbour, so it moves half as far.
    fn blend(&mut self, x: i32, y: i32, c: u32, a: i32) {
        if x < 0 || y < 0 || x >= self.width || y >= self.height || a <= 0 {
            return;
        }
        if a >= 255 {
            self.put(x, y, c);
            return;
        }
        let i = (y * self.stride + x / 2) as usize;
        let fb = self.fb();
        let mut v = fb[i];
        let shift = if x & 1 != 0 { 8 } else { 24 };
        let yo = ((v >> shift) & 0xff) as i32;
        let yn = yo + (((c >> 24) as i32 - yo) * a) / 255;
        let mut cb = ((v >> 16) & 0xff) as i32;
        let mut cr = (v & 0xff) as i32;
        cb += ((((c >> 16) & 0xff) as i32 - cb) * a) / 510;
        cr += (((c & 0xff) as i32 - cr) * a) / 510;
        v = (v & !(0xff << shift)) | ((yn as u32) << shift);
        v = (v & 0xff00_ff00) | ((cb as u32) << 16) | cr as u32;
        fb[i] = v;
    }

    /// Whole pixels x0..x1-1 of one row.
    fn fill_px(&mut self, y: i32, mut x0: i32, mut x1: i32, c: u32) {
        if y < 0 || y >= self.height {
            return;
        }
        x0 = x0.max(0);
        x1 = x1.min(self.width);
        if x0 >= x1 {
            return;
        }
        if x0 & 1 != 0 {
            self.put(x0, y, c);
            x0 += 1;
        }
        if x1 & 1 != 0 {
            x1 -= 1;
            self.put(x1, y, c);
        }
        let row = (y * self.stride) as usize;
        self.fb()[row + (x0 / 2) as usize..row + (x1 / 2) as usize].fill(c);
    }

    fn span_yuv(&mut self, y: i32, x0: f32, x1: f32, c: u32) {
        if x1 <= x0 {
            return;
        }
        let (i0, i1) = (libm::ceilf(x0) as i32, libm::floorf(x1) as i32);
        if i0 > i1 {
            // inside one pixel
            self.blend(libm::floorf(x0) as i32, y, c, ((x1 - x0) * 255.0) as i32);
            return;
        }
        if i0 as f32 > x0 {
            self.blend(i0 - 1, y, c, ((i0 as f32 - x0) * 255.0) as i32);
        }
        self.fill_px(y, i0, i1, c);
        if x1 > i1 as f32 {
            self.blend(i1, y, c, ((x1 - i1 as f32) * 255.0) as i32);
        }
    }

    /// One row's span from x0 to x1, fractional ends blended.
    pub fn span(&mut self, y: i32, x0: f32, x1: f32, rgb: u32) {
        self.span_yuv(y, x0, x1, yuyv(rgb));
    }

    pub fn rect(&mut self, x: i32, y: i32, w: i32, h: i32, rgb: u32) {
        let c = yuyv(rgb);
        for row in y..y + h {
            self.fill_px(row, x, x + w, c);
        }
    }

    /// Rounded rectangle, filled with a vertical gradient from top to bottom.
    pub fn rrect(&mut self, x: i32, y: i32, w: i32, h: i32, r: i32, top: u32, bottom: u32) {
        let r = r.min(h / 2).min(w / 2);
        for j in 0..h {
            let dy = if j < r {
                r as f32 - (j as f32 + 0.5)
            } else if j >= h - r {
                (j as f32 + 0.5) - (h - r) as f32
            } else {
                -1.0
            };
            let inset = if dy >= 0.0 { r as f32 - libm::sqrtf(((r * r) as f32 - dy * dy).max(0.0)) } else { 0.0 };
            let c = yuyv(lerp_rgb(top, bottom, j, h - 1));
            self.span_yuv(y + j, x as f32 + inset, (x + w) as f32 - inset, c);
        }
    }

    pub fn circle(&mut self, cx: i32, cy: i32, r: i32, top: u32, bottom: u32) {
        self.rrect(cx - r, cy - r, 2 * r, 2 * r, r, top, bottom);
    }

    /// The cache key for ch: characters the font lacks show as '?'.
    fn key(&self, size: u32, ch: char) -> (u32, char) {
        (size, if self.font.lookup_glyph_index(ch) == 0 && ch != ' ' { '?' } else { ch })
    }

    fn glyph(&mut self, size: u32, ch: char) -> &Glyph {
        let key = self.key(size, ch);
        let font = &self.font;
        self.glyphs.entry(key).or_insert_with(|| {
            let ch = key.1;
            let (m, bitmap) = font.rasterize(ch, size as f32);
            Glyph {
                bitmap,
                w: m.width as i32,
                h: m.height as i32,
                left: m.xmin,
                top: m.ymin + m.height as i32,
                advance: libm::roundf(m.advance_width) as i32,
            }
        })
    }

    fn ascender(&self, size: u32) -> i32 {
        self.font.horizontal_line_metrics(size as f32).map_or(size as i32, |m| libm::roundf(m.ascent) as i32)
    }

    pub fn text_width(&mut self, s: &str, size: u32) -> i32 {
        s.chars().map(|c| self.glyph(size, c).advance).sum()
    }

    fn draw_glyph(&mut self, x: i32, baseline: i32, size: u32, ch: char, c: u32) -> i32 {
        self.glyph(size, ch);
        // Out of the cache while drawing, as blend() borrows self.
        let key = self.key(size, ch);
        let g = self.glyphs.remove(&key).unwrap();
        let (gx, gy) = (x + g.left, baseline - g.top);
        for row in 0..g.h {
            for col in 0..g.w {
                let a = g.bitmap[(row * g.w + col) as usize] as i32;
                if a > 0 {
                    self.blend(gx + col, gy + row, c, a);
                }
            }
        }
        let adv = g.advance;
        self.glyphs.insert(key, g);
        adv
    }

    /// UTF-8 text in Comfortaa; y is the top of the line. Text wider than
    /// maxw (0: no limit) is cut with an ellipsis. Returns the width drawn.
    pub fn text(&mut self, x: i32, y: i32, s: &str, rgb: u32, size: u32, maxw: i32) -> i32 {
        let c = yuyv(rgb);
        let baseline = y + self.ascender(size);
        let limit = if maxw > 0 { x + maxw } else { i32::MAX };
        let dots = 3 * self.glyph(size, '.').advance;
        let fits = maxw <= 0 || self.text_width(s, size) <= maxw;
        let mut cx = x;
        for ch in s.chars() {
            let adv = self.glyph(size, ch).advance;
            if !fits && cx + adv + dots > limit {
                for _ in 0..3 {
                    cx += self.draw_glyph(cx, baseline, size, '.', c);
                }
                break;
            }
            cx += self.draw_glyph(cx, baseline, size, ch, c);
        }
        cx - x
    }

    pub fn text_centered(&mut self, cx: i32, y: i32, s: &str, rgb: u32, size: u32) {
        let w = self.text_width(s, size);
        self.text(cx - w / 2, y, s, rgb, size, 0);
    }

    /// The pointer: an arrow, 2x2 pixels per cell, '#' outline, '.' fill.
    pub fn cursor(&mut self, x: i32, y: i32) {
        const ARROW: [&str; 16] = [
            "#", "##", "#.#", "#..#", "#...#", "#....#", "#.....#", "#......#", "#.......#", "#........#",
            "#.....####", "#..#..#", "#.# #..#", "##  #..#", "#    #..#", "     ####",
        ];
        let (outline, fill, shadow) = (yuyv(0x2aa5d8), yuyv(0xffffff), yuyv(0x7a8590));
        for pass in 0..2 {
            for (row, line) in ARROW.iter().enumerate() {
                for (col, ch) in line.bytes().enumerate() {
                    if ch != b'#' && ch != b'.' {
                        continue;
                    }
                    for d in 0..4 {
                        let px = x + col as i32 * 2 + (d & 1);
                        let py = y + row as i32 * 2 + (d >> 1);
                        if pass == 0 {
                            self.blend(px + 4, py + 5, shadow, 90);
                        } else {
                            self.put(px, py, if ch == b'#' { outline } else { fill });
                        }
                    }
                }
            }
        }
    }
}
