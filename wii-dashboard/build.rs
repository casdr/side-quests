//! Links what ogc-sys leaves out: libfat for the SD card, and libgcc's
//! register save/restore helpers that -Os code calls.
use std::{env, path::PathBuf, process::Command};

fn main() {
    let dkp = env::var("DEVKITPRO").expect("set DEVKITPRO (build.sh runs in Docker)");
    println!("cargo:rustc-link-search=native={dkp}/libogc/lib/wii");
    // libogc ahead of libfat: libfat's chdir and friends need __getreent,
    // and it must come from libogc's thread.o (one per thread), not from
    // libsysbase's single global one bundled in ogc-sys.
    println!("cargo:rustc-link-lib=static=ogc");
    println!("cargo:rustc-link-lib=static=fat");

    let out = PathBuf::from(env::var("OUT_DIR").unwrap());
    let libgcc = Command::new("powerpc-eabi-gcc")
        .arg("-print-libgcc-file-name")
        .output()
        .expect("powerpc-eabi-gcc not on PATH");
    let libgcc = String::from_utf8(libgcc.stdout).unwrap().trim().to_string();
    let status = Command::new("powerpc-eabi-ar")
        .current_dir(&out)
        .args(["x", &libgcc, "crtresxfpr.o", "crtresxgpr.o"])
        .status()
        .expect("powerpc-eabi-ar not on PATH");
    assert!(status.success(), "could not extract crtres*.o from libgcc");
    for obj in ["crtresxgpr.o", "crtresxfpr.o"] {
        println!("cargo:rustc-link-arg={}", out.join(obj).display());
    }

    // The build's id, for over-the-air updates: build.sh sets it to the
    // time of the build, so a newer build has a larger one.
    let id = env::var("BUILD_ID").unwrap_or_else(|_| "0".into());
    println!("cargo:rustc-env=BUILD_ID={id}");
    println!("cargo:rerun-if-env-changed=BUILD_ID");
    println!("cargo:rerun-if-changed=build.rs");
}
