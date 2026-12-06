//! Over-the-air updates. build.sh and publish.sh put <prefix>.dol and
//! <prefix>.version on Home Assistant (update= in config.ini). At start and
//! on every reload the dashboard compares the published build with its own;
//! a newer one is checked against its size and SHA-256, written next to the
//! running boot.dol, swapped in (the old one kept as boot-prev.dol), and
//! the channel is started again to load it.

use alloc::ffi::CString;
use alloc::format;
use alloc::string::String;

use dashboard_core::config::Config;
use dashboard_core::update::{dol_ok, Release, MAX_DOL};
use ogc_rs::ffi;
use sha2::{Digest, Sha256};

use crate::gfx::Gfx;
use crate::ui::{message_screen, C_ERROR, C_TEXT};
use crate::{ha, sys};

/// This build's id: build.sh's time of build.
pub fn own_build() -> u64 {
    env!("BUILD_ID").parse().unwrap_or(0)
}

/// Where the channel's forwarder looks, in its order.
pub const DIRS: [&str; 2] = ["usb:/apps/ha-dashboard", "sd:/apps/ha-dashboard"];

fn path(dir: &str, name: &str) -> CString {
    CString::new(format!("{dir}/{name}")).unwrap_or_default()
}

/// Checks for a newer build and installs and starts it. Returns when there
/// is none or the update failed; a failure is shown for a few seconds and
/// the current build carries on.
pub fn check(g: &mut Gfx, cfg: &Config) {
    if cfg.update.is_empty() {
        return;
    }
    // Quietly on when Home Assistant has nothing published yet.
    let Ok(text) = ha::fetch_text(cfg, &format!("{}.version", cfg.update)) else { return };
    let Some(rel) = Release::parse(&text) else { return };
    if rel.build <= own_build() {
        return;
    }
    // Only a dashboard started from storage updates itself.
    let Some(dir) = DIRS.iter().find(|d| sys::file_exists(&path(d, "boot.dol"))) else { return };

    if let Err(e) = install(g, cfg, &rel, dir) {
        message_screen(g, &format!("Update failed: {e}"), C_ERROR, Some("Carrying on with this version."));
        sys::sleep_ms(4000);
    }
}

fn install(g: &mut Gfx, cfg: &Config, rel: &Release, dir: &str) -> Result<(), String> {
    message_screen(g, "Downloading an update...", C_TEXT, None);
    let dol = ha::fetch_bytes(cfg, &format!("{}.dol", cfg.update), MAX_DOL).map_err(|e| e.text())?;
    if dol.len() != rel.size {
        return Err(format!("got {} bytes, expected {}", dol.len(), rel.size));
    }
    if Sha256::digest(&dol).as_slice() != rel.sha256 {
        return Err("checksum does not match".into());
    }
    if !dol_ok(&dol) {
        return Err("not a usable boot.dol".into());
    }

    message_screen(g, "Installing the update...", C_TEXT, None);
    let (cur, new, prev) = (path(dir, "boot.dol"), path(dir, "boot-new.dol"), path(dir, "boot-prev.dol"));
    if !sys::write_file(&new, &dol) {
        return Err(format!("cannot write {dir}/boot-new.dol"));
    }
    let back = sys::read_file(&new).unwrap_or_default();
    if Sha256::digest(&back).as_slice() != rel.sha256 {
        sys::remove_file(&new);
        return Err("the written file reads back wrong".into());
    }
    drop(back);
    sys::remove_file(&prev);
    if !sys::rename_file(&cur, &prev) {
        sys::remove_file(&new);
        return Err("cannot set the old boot.dol aside".into());
    }
    if !sys::rename_file(&new, &cur) {
        sys::rename_file(&prev, &cur);
        return Err("cannot put the new boot.dol in place".into());
    }

    message_screen(g, "Updated. Restarting...", C_TEXT, None);
    drop(dol);
    restart()
}

/// The channel's title: 00010001 "HADB" (see wii-dashboard/channel).
const CHANNEL: u64 = 0x0001_0001_4841_4442;

/// Starts the channel again, as the Wii menu would: IOS is loaded afresh,
/// so the USB drive comes back clean, and the forwarder loads the new
/// boot.dol. Returns only when it cannot (no channel installed).
fn restart() -> Result<(), String> {
    unsafe {
        sys::unmount_storage();
        ffi::WPAD_Shutdown();
        if ffi::WII_Initialize() >= 0 {
            ffi::WII_LaunchTitle(CHANNEL);
        }
    }
    Err("installed; start the HA Dashboard channel to use it".into())
}
