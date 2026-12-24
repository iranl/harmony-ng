//! Local conversion for a standard-flow Harmony bridge. No network or logging.
//! The 88-bit Matter onboarding payload and manual code layout are described in
//! https://github.com/project-chip/connectedhomeip/tree/master/src/setup_payload
use super::{manual_code, qr, Qr};

fn valid_pin(pin: u32) -> bool {
    (1..=99_999_998).contains(&pin)
        && !pin.is_multiple_of(11_111_111)
        && !matches!(pin, 12_345_678 | 87_654_321)
}

// Verhoeff's decimal check digit. Represent D5 as rotations 0..4 and
// reflections 5..9 and compose them directly instead of using a product table.
fn check_digit(digits: &str) -> u8 {
    const PERMUTE: [u8; 10] = [1, 5, 7, 6, 2, 8, 3, 0, 9, 4];
    let mut state = 0;
    for (position, digit) in digits.bytes().rev().enumerate() {
        let mut value = digit - b'0';
        for _ in 0..((position + 1) % 8) {
            value = PERMUTE[value as usize];
        }
        let angle = if state < 5 {
            state + value
        } else {
            state + 10 - value
        };
        state = (angle % 5) + if (state >= 5) != (value >= 5) { 5 } else { 0 };
    }
    if (1..5).contains(&state) {
        5 - state
    } else {
        state
    }
}

/// Validate the check digit and the actual setup PIN before displaying a code.
pub fn checked_manual(text: &str) -> Option<String> {
    let formatted = manual_code(text)?;
    let digits = formatted.replace('-', "");
    let low = digits[1..6].parse::<u16>().ok()?;
    let high = digits[6..10].parse::<u32>().ok()?;
    let pin = (high << 14) | u32::from(low & 0x3fff);
    (digits.as_bytes()[0] <= b'3'
        && check_digit(&digits[..10]) == digits.as_bytes()[10] - b'0'
        && valid_pin(pin))
    .then_some(formatted)
}

/// Decode the fixed-length QR data the Hub emits. Other commissioning flows,
/// concatenated payloads and vendor extensions must not yield a guessed code.
pub fn decode_bridge(text: &str) -> Option<(String, Qr)> {
    let data = text.strip_prefix("MT:")?.as_bytes();
    if data.len() != 19 {
        return None;
    }
    let mut fields = 0_u128;
    for (offset, group) in data.chunks(5).enumerate() {
        let mut part = 0_u32;
        for ch in group.iter().rev() {
            let digit = b"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ-."
                .iter()
                .position(|b| b == ch)?;
            part = part * 38 + digit as u32;
        }
        let width = if group.len() == 5 { 24 } else { 16 };
        if part >= (1 << width) {
            return None;
        }
        fields |= u128::from(part) << (24 * offset);
    }
    let version = fields & 7;
    let flow = (fields >> 35) & 3;
    let short = ((fields >> 53) & 15) as u32;
    let pin = ((fields >> 57) & 0x7ff_ffff) as u32;
    if version != 0 || flow != 0 || fields >> 84 != 0 || !valid_pin(pin) {
        return None;
    }
    let middle = ((short & 3) << 14) | (pin & 0x3fff);
    let body = format!("{}{middle:05}{:04}", short >> 2, pin >> 14);
    let code = checked_manual(&format!("{}{}", body, check_digit(&body)))?;
    Some((code, qr(text)?))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn public_matter_example_converts_in_memory() {
        let text = "MT:Y.K9042C00KA0648G00";
        let (manual, image) = decode_bridge(text).unwrap();
        assert_eq!(manual, "3497-011-2332");
        assert_eq!(image, qr(text).unwrap());
        assert_eq!(checked_manual("34970112332").unwrap(), manual);
        for bad in ["34970112333", "39999912332", "3497-011-23a2", "00000000000"] {
            assert_eq!(checked_manual(bad), None);
        }
    }

    #[test]
    fn malformed_qr_text_never_reveals_a_partial_result() {
        for text in [
            "MT:",
            "MT:TEST",
            "MT:...................",
            "MT:0000000000000000000",
            "MT:Y.K9042C00KA0648G0!",
            "MT:Y.K9042C00KA0648G00*",
            "mt:Y.K9042C00KA0648G00",
        ] {
            assert!(decode_bridge(text).is_none());
        }
        for pin in [
            0,
            11111111,
            33333333,
            12345678,
            87654321,
            99999999,
            u32::MAX,
        ] {
            assert!(!valid_pin(pin));
        }
    }
}
