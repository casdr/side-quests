//! Thin safe wrappers over the libogc and newlib calls the app needs.

use alloc::boxed::Box;
use alloc::vec::Vec;
use core::cell::UnsafeCell;
use core::ffi::{c_char, c_int, c_void, CStr};
use core::ops::{Deref, DerefMut};

use ogc_rs::ffi;

/// Writes a range of the data cache out to memory and waits for it: an
/// inline in libogc 3, so not in the bindings.
pub fn dc_flush_range(start: *mut c_void, len: u32) {
    unsafe {
        PPCDCacheFlushAsync(start, len);
        core::arch::asm!("sync");
    }
}

extern "C" {
    // Not in ogc-sys' bindings, or bound under a name libogc does not export.
    fn PPCDCacheFlushAsync(start: *mut c_void, len: u32);
    fn usleep(us: u32) -> c_int;
    fn fopen(path: *const c_char, mode: *const c_char) -> *mut c_void;
    fn fread(buf: *mut c_void, size: usize, n: usize, f: *mut c_void) -> usize;
    fn fclose(f: *mut c_void) -> c_int;
    fn fwrite(buf: *const c_void, size: usize, n: usize, f: *mut c_void) -> usize;
    fn rename(from: *const c_char, to: *const c_char) -> c_int;
    fn remove(path: *const c_char) -> c_int;
}

/// Writes data to path, replacing what was there. False on any error.
pub fn write_file(path: &CStr, data: &[u8]) -> bool {
    unsafe {
        let f = fopen(path.as_ptr(), c"wb".as_ptr());
        if f.is_null() {
            return false;
        }
        let n = if data.is_empty() { 0 } else { fwrite(data.as_ptr().cast(), 1, data.len(), f) };
        // fclose flushes: its result counts too.
        (fclose(f) == 0) & (n == data.len())
    }
}

pub fn file_exists(path: &CStr) -> bool {
    unsafe {
        let f = fopen(path.as_ptr(), c"rb".as_ptr());
        if !f.is_null() {
            fclose(f);
        }
        !f.is_null()
    }
}

pub fn rename_file(from: &CStr, to: &CStr) -> bool {
    unsafe { rename(from.as_ptr(), to.as_ptr()) == 0 }
}

pub fn remove_file(path: &CStr) -> bool {
    unsafe { remove(path.as_ptr()) == 0 }
}

pub fn sleep_ms(ms: u32) {
    unsafe { usleep(ms * 1000) };
}

/// The Wii's own clock: its RTC runs on local time, so this is only good
/// for counting seconds.
pub fn wii_time() -> i64 {
    unsafe { ffi::time(core::ptr::null_mut()) }
}

/// A libogc mutex around a value.
pub struct Mutex<T> {
    id: ffi::mutex_t,
    value: UnsafeCell<T>,
}

unsafe impl<T: Send> Send for Mutex<T> {}
unsafe impl<T: Send> Sync for Mutex<T> {}

impl<T> Mutex<T> {
    pub fn new(value: T) -> Mutex<T> {
        let mut id = 0;
        unsafe { ffi::LWP_MutexInit(&mut id, false) };
        Mutex { id, value: UnsafeCell::new(value) }
    }

    pub fn lock(&self) -> Guard<'_, T> {
        unsafe { ffi::LWP_MutexLock(self.id) };
        Guard { m: self }
    }
}

impl<T> Drop for Mutex<T> {
    fn drop(&mut self) {
        unsafe { ffi::LWP_MutexDestroy(self.id) };
    }
}

pub struct Guard<'a, T> {
    m: &'a Mutex<T>,
}

impl<T> Deref for Guard<'_, T> {
    type Target = T;
    fn deref(&self) -> &T {
        unsafe { &*self.m.value.get() }
    }
}

impl<T> DerefMut for Guard<'_, T> {
    fn deref_mut(&mut self) -> &mut T {
        unsafe { &mut *self.m.value.get() }
    }
}

impl<T> Drop for Guard<'_, T> {
    fn drop(&mut self) {
        unsafe { ffi::LWP_MutexUnlock(self.m.id) };
    }
}

/// A thread running a closure; join() waits for it.
pub struct Thread(ffi::lwp_t);

impl Thread {
    pub fn spawn(stack: u32, prio: u8, f: impl FnOnce() + Send + 'static) -> Thread {
        unsafe extern "C" fn trampoline(arg: *mut c_void) -> *mut c_void {
            let f: Box<Box<dyn FnOnce()>> = unsafe { Box::from_raw(arg.cast()) };
            f();
            core::ptr::null_mut()
        }
        let f: Box<Box<dyn FnOnce()>> = Box::new(Box::new(f));
        let mut id = 0;
        unsafe {
            ffi::LWP_CreateThread(
                &mut id,
                Some(trampoline),
                Box::into_raw(f).cast(),
                core::ptr::null_mut(),
                stack,
                prio,
            )
        };
        Thread(id)
    }

    pub fn join(self) {
        unsafe { ffi::LWP_JoinThread(self.0, core::ptr::null_mut()) };
    }
}

extern "C" {
    static __io_wiisd: ffi::DISC_INTERFACE;
    fn fatMountSimple(name: *const c_char, interface: *const ffi::DISC_INTERFACE) -> bool;
    // fatUnmount is an inline around this.
    fn dvmUnmountVolume(name: *const c_char) -> bool;
}

/// Unmounts both drives and shuts their drivers down, so a program started
/// after this one can open them again.
pub fn unmount_storage() {
    unsafe {
        dvmUnmountVolume(c"usb".as_ptr());
        dvmUnmountVolume(c"sd".as_ptr());
        for io in [&raw const ffi::__io_usbstorage, &raw const __io_wiisd] {
            if let Some(shutdown) = (*io).shutdown {
                shutdown();
            }
        }
    }
}

/// Mounts USB as usb: and the SD card as sd:, as the channel's forwarder
/// does; false when neither is there. fatInitDefault asks the USB drive
/// once, before it has spun up after the forwarder's restart.
pub fn mount_storage() -> bool {
    unsafe {
        let mut any = false;
        let drives: [(*const ffi::DISC_INTERFACE, &CStr, u32); 2] =
            [(&raw const ffi::__io_usbstorage, c"usb", 20), (&raw const __io_wiisd, c"sd", 1)];
        for (io, name, tries) in drives {
            let (Some(startup), Some(inserted)) = ((*io).startup, (*io).isInserted) else { continue };
            for _ in 0..tries {
                if startup() && inserted() {
                    break;
                }
                sleep_ms(250);
            }
            any |= fatMountSimple(name.as_ptr(), io);
        }
        any
    }
}

pub fn read_file(path: &CStr) -> Option<Vec<u8>> {
    unsafe {
        let f = fopen(path.as_ptr(), c"rb".as_ptr());
        if f.is_null() {
            return None;
        }
        let mut out = Vec::new();
        let mut buf = [0u8; 4096];
        loop {
            let n = fread(buf.as_mut_ptr().cast(), 1, buf.len(), f);
            if n == 0 {
                break;
            }
            out.extend_from_slice(&buf[..n]);
        }
        fclose(f);
        Some(out)
    }
}
