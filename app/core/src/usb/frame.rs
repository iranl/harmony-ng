//! Frames of the stock Hub HID protocol, with no device behind them.
//!
//! Ported from `tools/harmony_hid.py` (the framing helpers, `is_error_response`
//! and the reply parsing of `open_file_read` and `read_file_chunks`), with the
//! cases of `tests/test_hid_error_marker.py`.
//!
//! Every report on the wire is 64 bytes, without a report ID:
//!
//! - **Command** (`FF <cmd> <seq> <count> <params...>`): `seq` is 7 bits,
//!   `count` the number of parameters (6 bits). A parameter is a length byte
//!   and its bytes (`01 xx`, `02 xx xx`, `04 xx xx xx xx`), or a string
//!   (`80 <ascii> 00`).
//! - **Answer** (`FF <cmd> <seq | 0x80> <count> <params...>`), or a refusal
//!   (`FF <cmd> FF 01 01 <code>`, see [`is_refusal`]).
//! - **Data** (`00 <len> <bytes...>`), up to 62 bytes each, both ways: after
//!   a write command (`FF 03 <seq> 02 01 <handle> 02 <hi> <lo>`, the number of
//!   reports including the command itself, or `01 <reports>` for the Wi-Fi and
//!   key files), and as the answer to a read. In an answer the first byte may
//!   also count the reports (Harmony-NG does, `00` to `7F`); `FE` there ends a
//!   read early.

/// The size of one report on the wire.
pub const REPORT_LEN: usize = 64;

/// The most data bytes one data report carries.
pub const DATA_PER_REPORT: usize = 62;

/// One 64-byte report.
pub type Report = [u8; REPORT_LEN];

/// The first byte of a command or an answer.
const MARKER: u8 = 0xFF;

/// The first byte of a data report that ends a read before its size.
pub const END_OF_DATA: u8 = 0xFE;

/// Command ids the client uses.
pub mod cmd {
    /// Open a file: path, then `R` or `W` (and the size for a write).
    pub const OPEN: u8 = 0x01;
    /// Write a burst of data reports to an open file: handle, reports in the
    /// burst counting this command.
    pub const WRITE: u8 = 0x03;
    /// Read data reports from an open file: handle, reports wanted.
    pub const READ: u8 = 0x04;
    /// Verify a firmware image checksum on an open write handle.
    pub const CHECKSUM: u8 = 0x06;
    /// Close an open file: handle.
    pub const CLOSE: u8 = 0x07;
    /// Device control: `0x66` resets the USB file system, `0x00` triggers bootloader flash/reboot.
    pub const CONTROL: u8 = 0xFF;
}

/// A parameter of a command.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Param {
    /// One byte (`01 xx`).
    Byte(u8),
    /// Two bytes, big-endian (`02 xx xx`).
    Word(u16),
    /// Four bytes, big-endian (`04 xx xx xx xx`).
    Dword(u32),
    /// A NUL-terminated ASCII string (`80 <bytes> 00`).
    Str(String),
}

impl Param {
    fn encode(&self, out: &mut Vec<u8>) {
        match self {
            Self::Byte(value) => out.extend_from_slice(&[0x01, *value]),
            Self::Word(value) => {
                out.push(0x02);
                out.extend_from_slice(&value.to_be_bytes());
            }
            Self::Dword(value) => {
                out.push(0x04);
                out.extend_from_slice(&value.to_be_bytes());
            }
            Self::Str(text) => {
                out.push(0x80);
                out.extend_from_slice(text.as_bytes());
                out.push(0x00);
            }
        }
    }
}

/// A string parameter that the protocol cannot carry: not ASCII, or with a NUL
/// in it. Firmware image paths and checksums come from a bundle's
/// `Description.xml`, so this can be a bad file rather than a bug.
#[derive(Debug, Clone, PartialEq, Eq, thiserror::Error)]
#[error("a command string must be ASCII without NUL: {0:?}")]
pub struct InvalidString(pub String);

/// Builds the reports of one command. Most commands fit one report; a long
/// path continues in the next ones.
///
/// # Errors
///
/// [`InvalidString`] when a string parameter is not ASCII or holds a NUL.
pub fn command(cmd: u8, seq: u8, params: &[Param]) -> Result<Vec<Report>, InvalidString> {
    let mut stream = vec![MARKER, cmd, seq & 0x7F, (params.len() as u8) & 0x3F];
    for param in params {
        if let Param::Str(text) = param {
            if !text.is_ascii() || text.contains('\0') {
                return Err(InvalidString(text.clone()));
            }
        }
        param.encode(&mut stream);
    }

    Ok(stream
        .chunks(REPORT_LEN)
        .map(|chunk| {
            let mut report = [0u8; REPORT_LEN];
            report[..chunk.len()].copy_from_slice(chunk);
            report
        })
        .collect())
}

/// The data reports of a write: up to [`DATA_PER_REPORT`] bytes each. Empty
/// data is one empty report, as the Python client sends.
pub fn data_reports(data: &[u8]) -> Vec<Report> {
    if data.is_empty() {
        return vec![[0u8; REPORT_LEN]];
    }
    data.chunks(DATA_PER_REPORT)
        .map(|chunk| {
            let mut report = [0u8; REPORT_LEN];
            report[1] = chunk.len() as u8;
            report[2..2 + chunk.len()].copy_from_slice(chunk);
            report
        })
        .collect()
}

/// The handle in the answer to an open for writing:
/// `FF 01 <seq> <count> 01 <handle> ...`. `None` for a refusal, whose code is
/// in the same place ([`refusal_code`] gives it), and for any other answer.
pub fn parse_open_write(answer: &[u8]) -> Option<u8> {
    let opened = answer.len() >= 6
        && answer[0] == MARKER
        && answer[1] == cmd::OPEN
        && answer[4] == 0x01
        && !is_refusal(answer);
    opened.then(|| answer[5])
}

/// True only for the exact refusal shapes of the stock hal:
/// `FF <cmd> FF 01 01 <code>` and `FF <cmd> FF 02 01 <code> 01 <handle>`, also
/// with bit 7 of the count set (a checksum follows).
///
/// A success answer carries the request's sequence with bit 7 set in byte 2,
/// so that byte is `FF` only for sequence 127, which [`Sequence`] never hands
/// out; the shape check is a second guard against reading a success as a
/// refusal.
pub fn is_refusal(answer: &[u8]) -> bool {
    if answer.len() < 6 || answer[0] != MARKER || answer[2] != MARKER {
        return false;
    }
    match answer[3] & 0x3F {
        1 => answer[4] == 0x01,
        2 => answer.len() >= 8 && answer[4] == 0x01 && answer[6] == 0x01,
        _ => false,
    }
}

/// The code of a refusal, `None` for any other answer.
pub fn refusal_code(answer: &[u8]) -> Option<u8> {
    is_refusal(answer).then(|| answer[5])
}

/// What a refusal code means, for messages.
pub fn refusal_reason(code: u8) -> &'static str {
    match code {
        0x04 => "unknown handle",
        0x0B => "not offered by this device",
        0x0C => "request not understood",
        0x0D => "too many open files",
        _ => "refused",
    }
}

/// Finds the answer to `cmd` in a report: the bytes from `FF <cmd>` on. As the
/// Python client does, an answer may start anywhere in the report (a stale
/// tail can come before it), and it needs a whole refusal (6 bytes) after its
/// start to count, so a cut `FF <cmd>` at the very end is no answer.
///
/// `FF FF` answers any command, as in the Python client, so that such an answer
/// is reported at once and not as a timeout. Here it counts only in a report
/// without `FF <cmd>`, so an `FF` before the real answer cannot hide it.
pub fn find_answer(report: &[u8], cmd: u8) -> Option<&[u8]> {
    let find = |id: u8| {
        (0..report.len().saturating_sub(5))
            .find(|&at| report[at] == MARKER && report[at + 1] == id)
            .map(|at| &report[at..])
    };
    find(cmd).or_else(|| find(MARKER))
}

/// The reply to an open for reading: `FF 01 <seq> 02 01 <handle> 04 <size, 4
/// bytes big-endian>`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct OpenedForRead {
    /// The handle later commands name.
    pub handle: u8,
    /// The file's size in bytes.
    pub size: u32,
}

/// Parses the answer to an open for reading. `None` for a refusal
/// ([`refusal_code`] gives its code) and for an answer without a handle or a
/// size: with a size of 0 the file would look empty.
pub fn parse_open_read(answer: &[u8]) -> Option<OpenedForRead> {
    let handle = parse_open_write(answer)?;
    match answer.get(6..11) {
        Some([0x04, a, b, c, d]) => Some(OpenedForRead {
            handle,
            size: u32::from_be_bytes([*a, *b, *c, *d]),
        }),
        _ => None,
    }
}

/// What a report means while a file is being read.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum ReadReport<'a> {
    /// Data bytes (at most [`DATA_PER_REPORT`]).
    Data(&'a [u8]),
    /// The device ends this read early.
    End,
    /// The device refuses the read, with this code: no data follows.
    Refused(u8),
    /// Any other answer frame (`FF ...`), not data: skipped.
    Answer,
}

/// Classifies a report received after a read command. `wanted` caps a report
/// whose length byte is 0, which the Python client reads as a full report.
pub fn read_report(report: &Report, wanted: usize) -> ReadReport<'_> {
    match report[0] {
        MARKER if report[1] == cmd::READ => {
            refusal_code(report).map_or(ReadReport::Answer, ReadReport::Refused)
        }
        MARKER => ReadReport::Answer,
        END_OF_DATA => ReadReport::End,
        _ => {
            let mut len = usize::from(report[1] & 0x3F);
            if len == 0 {
                len = DATA_PER_REPORT;
            }
            let len = len.min(DATA_PER_REPORT).min(wanted);
            ReadReport::Data(&report[2..2 + len])
        }
    }
}

/// Sequence numbers 1 to 126, then 1 again. 0 is never used and 127 never: its
/// answer would carry `FF` in byte 2, the refusal marker.
#[derive(Debug, Clone)]
pub struct Sequence(u8);

impl Default for Sequence {
    fn default() -> Self {
        Self(1)
    }
}

impl Sequence {
    /// The next sequence number.
    pub fn next_seq(&mut self) -> u8 {
        let seq = self.0;
        self.0 = if seq >= 126 { 1 } else { seq + 1 };
        seq
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_short_command_is_one_padded_report() {
        let reports = command(cmd::CLOSE, 5, &[Param::Byte(9)]).unwrap();
        assert_eq!(reports.len(), 1);
        assert_eq!(&reports[0][..6], &[0xFF, 0x07, 5, 1, 0x01, 9]);
        assert!(reports[0][6..].iter().all(|&byte| byte == 0));
    }

    #[test]
    fn strings_are_marked_and_terminated() {
        let reports = command(
            cmd::OPEN,
            1,
            &[Param::Str("/sys/sysinfo".into()), Param::Str("R".into())],
        )
        .unwrap();
        let mut expected = vec![0xFF, 0x01, 1, 2, 0x80];
        expected.extend_from_slice(b"/sys/sysinfo");
        expected.extend_from_slice(&[0x00, 0x80, b'R', 0x00]);
        assert_eq!(&reports[0][..expected.len()], expected.as_slice());
    }

    #[test]
    fn a_long_command_continues_in_the_next_report() {
        let path = format!("/{}", "a".repeat(80));
        let reports = command(cmd::OPEN, 1, &[Param::Str(path)]).unwrap();
        assert_eq!(reports.len(), 2);
        assert_eq!(reports[1][0], b'a');
    }

    #[test]
    fn a_string_the_protocol_cannot_carry_is_an_error() {
        for bad in ["/sys/f\u{fc}r", "/sys/a\0b"] {
            let params = [Param::Byte(1), Param::Str(bad.into())];
            assert_eq!(
                command(cmd::OPEN, 1, &params),
                Err(InvalidString(bad.into()))
            );
        }
    }

    #[test]
    fn an_open_for_writing_carries_the_size_big_endian() {
        let reports = command(
            cmd::OPEN,
            2,
            &[
                Param::Str("/sys/wifi/connect".into()),
                Param::Str("W".into()),
                Param::Dword(0x0102_0304),
            ],
        )
        .unwrap();
        let mut expected = vec![0xFF, 0x01, 2, 3, 0x80];
        expected.extend_from_slice(b"/sys/wifi/connect");
        expected.extend_from_slice(&[0x00, 0x80, b'W', 0x00, 0x04, 1, 2, 3, 4]);
        assert_eq!(&reports[0][..expected.len()], expected.as_slice());
        assert_eq!(
            parse_open_write(&[0xFF, 0x01, 0x82, 0x01, 0x01, 0x07]),
            Some(7)
        );
        assert_eq!(
            parse_open_write(&[0xFF, 0x01, 0x82, 0x00, 0x00, 0x00]),
            None
        );
    }

    #[test]
    fn data_is_cut_into_62_byte_reports() {
        let data: Vec<u8> = (0..130).collect();
        let reports = data_reports(&data);
        assert_eq!(reports.len(), 3);
        assert_eq!((reports[0][0], reports[0][1]), (0, 62));
        assert_eq!(&reports[0][2..64], &data[..62]);
        assert_eq!(reports[2][1], 6);
        assert_eq!(&reports[2][2..8], &data[124..]);
        assert_eq!(data_reports(b""), vec![[0u8; REPORT_LEN]]);
    }

    #[test]
    fn the_sequence_skips_0_and_127() {
        let mut sequence = Sequence::default();
        let seen: Vec<u8> = (0..300).map(|_| sequence.next_seq()).collect();
        assert!(!seen.contains(&0));
        assert!(!seen.contains(&127));
        assert_eq!(seen.iter().max(), Some(&126));
        assert_eq!(seen[126], 1);
    }

    #[test]
    fn stock_success_answers_are_never_refusals() {
        for seq in 1..=126u8 {
            let s = seq | 0x80;
            let open = [0xFF, 0x01, s, 0x02, 0x01, 0x05, 0x04, 0, 0, 0, 0];
            let close = [0xFF, 0x07, s, 0x01, 0x01, 0x05];
            let read = [0xFF, 0x04, s, 0x00, 0x00, 0x00];
            for answer in [&open[..], &close[..], &read[..]] {
                assert!(!is_refusal(answer), "{answer:02X?}");
            }
        }
        // 0xFF in byte 2 with another layout: a success to sequence 127
        assert!(!is_refusal(&[0xFF, 0x07, 0xFF, 0x00, 0x00, 0x00]));
        assert!(!is_refusal(&[0xFF, 0x01, 0xFF, 0x02, 0x01, 0x05, 0x04, 0]));
    }

    #[test]
    fn the_stock_refusal_shapes_are_refusals() {
        assert_eq!(
            refusal_code(&[0xFF, 0x01, 0xFF, 0x01, 0x01, 0x0B]),
            Some(0x0B)
        );
        assert_eq!(
            refusal_code(&[0xFF, 0x07, 0xFF, 0x02, 0x01, 0x04, 0x01, 0x05]),
            Some(0x04)
        );
        // the checksum bit in the count
        assert_eq!(
            refusal_code(&[0xFF, 0x01, 0xFF, 0x81, 0x01, 0x0C]),
            Some(0x0C)
        );
        // too short for its count
        assert_eq!(refusal_code(&[0xFF, 0x07, 0xFF, 0x02, 0x01, 0x04]), None);
        assert_eq!(refusal_reason(0x0B), "not offered by this device");
    }

    #[test]
    fn an_answer_is_found_after_a_stale_tail() {
        let mut report = [0u8; REPORT_LEN];
        report[3..9].copy_from_slice(&[0xFF, 0x07, 0x85, 0x01, 0x01, 0x05]);
        assert_eq!(find_answer(&report, cmd::CLOSE).map(|a| a[2]), Some(0x85));
        assert_eq!(find_answer(&report, cmd::OPEN), None);
    }

    #[test]
    fn ff_ff_answers_any_command_after_the_real_answer() {
        let mut report = [0u8; REPORT_LEN];
        report[..6].copy_from_slice(&[0xFF, 0xFF, 0x85, 0x01, 0x01, 0x05]);
        assert_eq!(find_answer(&report, cmd::CLOSE), Some(&report[..]));
        assert_eq!(parse_open_write(&report), None);
        report[1..7].copy_from_slice(&[0xFF, 0x07, 0x85, 0x01, 0x01, 0x05]);
        assert_eq!(find_answer(&report, cmd::CLOSE), Some(&report[1..]));
    }

    #[test]
    fn a_refused_open_gives_no_handle() {
        for refusal in [
            &[0xFF, 0x01, 0xFF, 0x01, 0x01, 0x0B][..],
            &[0xFF, 0x01, 0xFF, 0x81, 0x01, 0x0B],
            &[0xFF, 0x01, 0xFF, 0x02, 0x01, 0x04, 0x01, 0x05],
            // a size behind the code must not turn it into an open file
            &[0xFF, 0x01, 0xFF, 0x01, 0x01, 0x0B, 0x04, 0, 0, 0, 9],
        ] {
            assert_eq!(parse_open_write(refusal), None, "{refusal:02X?}");
            assert_eq!(parse_open_read(refusal), None, "{refusal:02X?}");
            assert!(refusal_code(refusal).is_some());
        }
    }

    #[test]
    fn a_cut_answer_at_the_report_end_is_none() {
        let mut report = [0u8; REPORT_LEN];
        report[60..62].copy_from_slice(&[0xFF, 0x07]);
        assert_eq!(find_answer(&report, cmd::CLOSE), None);
    }

    #[test]
    fn the_open_read_answer_gives_handle_and_size() {
        let answer = [0xFF, 0x01, 0x81, 0x02, 0x01, 0x05, 0x04, 0, 0, 0x01, 0x2C];
        assert_eq!(
            parse_open_read(&answer),
            Some(OpenedForRead {
                handle: 5,
                size: 300
            })
        );
        assert_eq!(parse_open_read(&[0xFF, 0x01, 0x81, 0x00, 0x00, 0x00]), None);
        // no size, and a size that is not four bytes
        assert_eq!(parse_open_read(&answer[..6]), None);
        let word = [0xFF, 0x01, 0x81, 0x02, 0x01, 0x05, 0x02, 0x01, 0x2C, 0, 0];
        assert_eq!(parse_open_read(&word), None);
    }

    #[test]
    fn read_reports_are_data_end_or_answers() {
        let mut data = [0u8; REPORT_LEN];
        data[1] = 3;
        data[2..5].copy_from_slice(b"abc");
        assert_eq!(read_report(&data, 100), ReadReport::Data(b"abc"));
        assert_eq!(read_report(&data, 2), ReadReport::Data(b"ab"));

        // a length of 0 is a full report, capped by what is still wanted
        let mut full = [b'x'; REPORT_LEN];
        full[0] = 0;
        full[1] = 0;
        assert_eq!(read_report(&full, 100), ReadReport::Data(&[b'x'; 62][..]));
        assert_eq!(read_report(&full, 10), ReadReport::Data(&[b'x'; 10][..]));

        let mut end = [0u8; REPORT_LEN];
        end[0] = END_OF_DATA;
        assert_eq!(read_report(&end, 100), ReadReport::End);
        let mut answer = [0u8; REPORT_LEN];
        answer[0] = 0xFF;
        assert_eq!(read_report(&answer, 100), ReadReport::Answer);
        // the counter of a later data report
        data[0] = 0x7F;
        assert_eq!(read_report(&data, 100), ReadReport::Data(b"abc"));
        // a refused read, an accepted one, and a refusal of another command
        answer[..6].copy_from_slice(&[0xFF, 0x04, 0xFF, 0x01, 0x01, 0x04]);
        assert_eq!(read_report(&answer, 100), ReadReport::Refused(0x04));
        answer[2] = 0x85;
        assert_eq!(read_report(&answer, 100), ReadReport::Answer);
        answer[..6].copy_from_slice(&[0xFF, 0x07, 0xFF, 0x01, 0x01, 0x04]);
        assert_eq!(read_report(&answer, 100), ReadReport::Answer);
    }
}
