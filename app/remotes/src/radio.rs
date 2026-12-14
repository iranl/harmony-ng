//! Validate a fresh snapshot immediately before starting RF pairing.
use serde_json::Value;
#[derive(Debug, PartialEq, Eq)]
pub enum SlotError {
    Busy,
    Full,
    Status,
}

pub fn available_slot(status: &Value) -> Result<u8, SlotError> {
    use SlotError::Status;
    if status["ok"] != true || status["running"] != true {
        return Err(Status);
    }
    if status["pairing_active"].as_bool().ok_or(Status)?
        || status["ota"]["in_progress"].as_bool().ok_or(Status)?
    {
        return Err(SlotError::Busy);
    }
    let slots = status["slots"].as_array().ok_or(Status)?;
    let mut occupied = [None; 6];
    for slot in slots {
        let index = slot["slot"]
            .as_u64()
            .filter(|n| (1..=6).contains(n))
            .ok_or(Status)?;
        let active = slot["active"].as_bool().ok_or(Status)?;
        if occupied[index as usize - 1].replace(active).is_some() {
            return Err(Status);
        }
    }
    if occupied.contains(&None) {
        return Err(Status);
    }
    occupied
        .iter()
        .position(|x| x == &Some(false))
        .map(|i| i as u8 + 1)
        .ok_or(SlotError::Full)
}
