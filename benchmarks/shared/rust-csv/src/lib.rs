use std::ffi::{c_char, c_void, CStr};
use std::path::Path;
use std::ptr;

use csv::{ByteRecord, Reader};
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

fn checksum_all(path: &Path) -> Option<(u64, u64)> {
    const FNV_OFFSET: u64 = 14_695_981_039_346_656_037;
    const FNV_PRIME: u64 = 1_099_511_628_211;

    let mut reader = Reader::from_path(path).ok()?;
    if reader.byte_headers().ok()?.len() != 8 {
        return None;
    }

    let mut row = ByteRecord::new();
    let mut rows = 0;
    let mut checksum = FNV_OFFSET;
    while reader.read_byte_record(&mut row).ok()? {
        for field in &row {
            for byte in (field.len() as u64)
                .to_le_bytes()
                .into_iter()
                .chain(field.iter().copied())
            {
                checksum = (checksum ^ u64::from(byte)).wrapping_mul(FNV_PRIME);
            }
        }
        rows += 1;
    }
    Some((rows, checksum))
}

/// Hashes the decoded fields of an eight-column CSV file in row and field order.
/// On failure, returns false and leaves the outputs untouched.
///
/// # Safety
/// Non-null `utf8_path` must point to a readable NUL-terminated string.
/// Non-null output pointers must point to writable, non-overlapping `u64` values
/// that do not alias the string.
#[no_mangle]
pub unsafe extern "C" fn rust_csv_checksum_all(
    utf8_path: *const c_char,
    rows: *mut u64,
    checksum: *mut u64,
) -> bool {
    if utf8_path.is_null() || rows.is_null() || checksum.is_null() {
        return false;
    }

    let result = std::panic::catch_unwind(|| {
        let path = unsafe { CStr::from_ptr(utf8_path) }.to_str().ok()?;
        checksum_all(Path::new(path))
    });
    let Ok(Some((row_count, hash))) = result else {
        return false;
    };
    unsafe {
        rows.write(row_count);
        checksum.write(hash);
    }
    true
}
