pub fn capacity_mb(kib: Option<u64>) -> Option<u8> {
    match kib {
        Some(24576..=32768) => Some(32),
        Some(57344..=65536) => Some(64),
        _ => None,
    }
}

pub fn label(mb: Option<u8>) -> &'static str {
    match mb {
        Some(32) => "32 MB RAM",
        Some(64) => "64 MB RAM",
        _ => "RAM unknown",
    }
}
