//! Everything of the dashboard that does not touch the hardware, so it
//! builds and tests on any machine: `cargo test -p dashboard-core`.
#![cfg_attr(not(test), no_std)]

extern crate alloc;

pub mod agenda;
pub mod bmp;
pub mod config;
pub mod forecast;
pub mod format;
pub mod json;
pub mod layout;
pub mod live;
pub mod state;
pub mod time;
pub mod update;
pub mod ws;
pub mod yaml;
