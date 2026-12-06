use std::env;
use std::error::Error;
use std::ffi::OsStr;
use std::path::Path;
use std::time::Instant;

use csv::{ByteRecord, Reader};
use serde::Deserialize;

#[derive(Deserialize)]
struct Trade {
    note: String,
    quantity: i32,
    amount: f64,
}

fn scan_id(path: &Path) -> Result<(), Box<dyn Error>> {
    let start = Instant::now();
    let mut reader = Reader::from_path(path)?;
    let id_index = reader
        .byte_headers()?
        .iter()
        .position(|name| name == b"id")
        .ok_or("missing id header")?;

    let mut record = ByteRecord::new();
    let mut rows = 0_u64;
    let mut min = u64::MAX;
    let mut max = 0_u64;
    let mut sum = 0_u64;
    while reader.read_byte_record(&mut record)? {
        let id = std::str::from_utf8(&record[id_index])?.parse::<u64>()?;
        rows += 1;
        min = min.min(id);
        max = max.max(id);
        sum = sum.checked_add(id).ok_or("id sum exceeds u64 range")?;
    }
    drop(record);
    drop(reader);
    let seconds = start.elapsed().as_secs_f64();
    if rows == 0 {
        min = 0;
        max = 0;
    }
    println!("{{\"seconds\":{seconds},\"rows\":{rows},\"min\":{min},\"max\":{max},\"sum\":{sum}}}");
    Ok(())
}

fn hash_bytes(mut hash: u64, bytes: &[u8]) -> u64 {
    for &byte in bytes {
        hash = (hash ^ u64::from(byte)).wrapping_mul(1_099_511_628_211);
    }
    hash
}

fn collect_trades(path: &Path) -> Result<(), Box<dyn Error>> {
    let start = Instant::now();
    let mut reader = Reader::from_path(path)?;
    let trades = reader.deserialize().collect::<Result<Vec<Trade>, _>>()?;
    drop(reader);
    let seconds = start.elapsed().as_secs_f64();

    let mut checksum = 14_695_981_039_346_656_037_u64;
    for trade in &trades {
        checksum = hash_bytes(checksum, &(trade.note.len() as u64).to_le_bytes());
        checksum = hash_bytes(checksum, trade.note.as_bytes());
        checksum = hash_bytes(checksum, &(trade.quantity as u64).to_le_bytes());
        checksum = hash_bytes(checksum, &trade.amount.to_bits().to_le_bytes());
    }
    let rows = trades.len();
    println!("{{\"seconds\":{seconds},\"rows\":{rows},\"checksum\":{checksum}}}");
    Ok(())
}

fn main() -> Result<(), Box<dyn Error>> {
    let args: Vec<_> = env::args_os().skip(1).collect();
    let [mode, path, workers] = args.as_slice() else {
        return Err("usage: rust-csv-bench id|collect PATH WORKERS".into());
    };
    if workers.to_str().and_then(|value| value.parse::<u32>().ok()) != Some(1) {
        return Err("Rust CSV benchmark requires WORKERS=1".into());
    }
    let path = Path::new(path);
    match mode.as_os_str() {
        mode if mode == OsStr::new("id") => scan_id(path),
        mode if mode == OsStr::new("collect") => collect_trades(path),
        _ => Err("mode must be id or collect".into()),
    }
}
