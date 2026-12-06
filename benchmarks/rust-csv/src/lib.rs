use std::ffi::{c_char, c_void, CStr};
use std::path::Path;
use std::ptr;

use csv::Reader;
use serde::Deserialize;

#[derive(Deserialize)]
pub struct Trade {
    pub note: String,
    pub quantity: i32,
    pub amount: f64,
}

#[inline]
pub fn collect_trades(path: &Path) -> csv::Result<Vec<Trade>> {
    let mut reader = Reader::from_path(path)?;
    reader.deserialize().collect()
}

/// Collects trades from a UTF-8 path. On failure, returns null and writes zero rows.
/// Release a non-null handle by calling `rust_csv_free_trades`.
///
/// # Safety
/// Non-null `utf8_path` must point to a readable NUL-terminated string, and non-null
/// `row_count` must point to a writable `usize` that does not alias the string.
#[no_mangle]
pub unsafe extern "C" fn rust_csv_collect_trades(
    utf8_path: *const c_char,
    row_count: *mut usize,
) -> *mut c_void {
    if row_count.is_null() {
        return ptr::null_mut();
    }
    unsafe { row_count.write(0) };
    if utf8_path.is_null() {
        return ptr::null_mut();
    }

    let result = std::panic::catch_unwind(|| {
        let path = unsafe { CStr::from_ptr(utf8_path) }.to_str().ok()?;
        collect_trades(Path::new(path)).ok()
    });
    let Ok(Some(trades)) = result else {
        return ptr::null_mut();
    };
    unsafe { row_count.write(trades.len()) };
    Box::into_raw(Box::new(trades)).cast()
}

/// # Safety
/// `handle` must be null or a live handle returned by `rust_csv_collect_trades`.
#[no_mangle]
pub unsafe extern "C" fn rust_csv_free_trades(handle: *mut c_void) {
    if !handle.is_null() {
        drop(unsafe { Box::from_raw(handle.cast::<Vec<Trade>>()) });
    }
}
