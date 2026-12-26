//! Commands, file reads and file writes over a report transport.
//!
//! Ported from `HarmonyHid.command`, `open_file_read`, `read_file_chunks`,
//! `open_file_write`, `write_file_chunks`, `close_file` and `read_file` in
//! `tools/harmony_hid.py`. The transport is a
//! trait, so the same client runs over the operating system's HID device and
//! over the fake Hub of the tests.

use std::time::{Duration, Instant};

use super::frame::{self, cmd, Param, ReadReport, Report, Sequence};
use super::UsbError;

/// Sends and receives 64-byte reports. Implemented per operating system in
/// [`super::device`], and by the fake Hub of the tests.
pub trait Transport {
    /// Writes one report.
    fn write_report(&mut self, report: &Report) -> Result<(), UsbError>;

    /// Waits up to `timeout` for one report; `None` when none came.
    fn read_report(&mut self, timeout: Duration) -> Result<Option<Report>, UsbError>;
}

/// A boxed transport is a transport: [`super::device::open_hub`] returns one
/// whose type depends on the operating system.
impl<T: Transport + ?Sized> Transport for Box<T> {
    fn write_report(&mut self, report: &Report) -> Result<(), UsbError> {
        (**self).write_report(report)
    }

    fn read_report(&mut self, timeout: Duration) -> Result<Option<Report>, UsbError> {
        (**self).read_report(timeout)
    }
}

/// How long the client waits for the device.
#[derive(Debug, Clone, Copy)]
pub struct Timeouts {
    /// For the answer to an open, and for each burst of a read.
    pub open_and_read: Duration,
    /// For the answer to a close.
    pub close: Duration,
    /// For each stale report discarded before a command.
    pub drain: Duration,
}

impl Default for Timeouts {
    /// The values of the Python client: 15 s, 10 s, 10 ms.
    fn default() -> Self {
        Self {
            open_and_read: Duration::from_secs(15),
            close: Duration::from_secs(10),
            drain: Duration::from_millis(10),
        }
    }
}

/// How the report count of a write burst is sent.
///
/// The Python client sends a two-byte word by default and one byte for the
/// files of Harmony-NG's USB service (`/sys/wifi/connect`,
/// `/sys/ssh/authorized_keys`); each write here does the same as the Python
/// tool it replaces, so the stock firmware sees the requests it was proven
/// with.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum CountWidth {
    /// `01 xx`.
    Byte,
    /// `02 xx xx`, big-endian.
    Word,
}

/// How a file is written: the waits, the data reports per burst and how
/// their count is sent.
///
/// The Hub answers some writes only when the action behind them has ended:
/// `/sys/wifi/connect` is answered when the Wi-Fi attempt is over, so its waits
/// are long ([`WriteOptions::wifi`]).
#[derive(Debug, Clone, Copy)]
pub struct WriteOptions {
    /// For the answer to the open.
    pub open: Duration,
    /// For the acknowledgement of each burst.
    pub ack: Duration,
    /// For the answer to the close.
    pub close: Duration,
    /// Data reports per burst; at most 254, as the count is one byte with
    /// the command itself in it.
    pub reports_per_burst: u8,
    /// How the count is sent.
    pub count: CountWidth,
}

impl Default for WriteOptions {
    /// The Python client's `write_full_file`: 15 s waits, bursts of 5, the
    /// count as a word.
    fn default() -> Self {
        Self {
            open: Duration::from_secs(15),
            ack: Duration::from_secs(15),
            close: Duration::from_secs(10),
            reports_per_burst: 5,
            count: CountWidth::Word,
        }
    }
}

impl WriteOptions {
    /// The Python client's `provision_wifi`: 60 s for the open, 100 s for the
    /// answer (the Hub tests the network first), 30 s for the close, one burst
    /// of up to 50 reports.
    pub fn wifi() -> Self {
        Self {
            open: Duration::from_secs(60),
            ack: Duration::from_secs(100),
            close: Duration::from_secs(30),
            reports_per_burst: 50,
            count: CountWidth::Byte,
        }
    }
}

/// The data reports asked for per read command, as the Python client does.
const REPORTS_PER_READ: u8 = 50;

/// At most this many stale reports are discarded before a command, so a
/// device that never stops sending cannot hold the client.
const MAX_DRAIN: usize = 64;

/// A client of the stock HID protocol over a [`Transport`].
pub struct Client<T> {
    transport: T,
    sequence: Sequence,
    timeouts: Timeouts,
}

impl<T: Transport> Client<T> {
    /// A client with the default timeouts.
    pub fn new(transport: T) -> Self {
        Self::with_timeouts(transport, Timeouts::default())
    }

    /// A client with the given timeouts (shorter ones in tests).
    pub fn with_timeouts(transport: T, timeouts: Timeouts) -> Self {
        Self {
            transport,
            sequence: Sequence::default(),
            timeouts,
        }
    }

    /// The transport, for tests that look at what the device saw.
    #[cfg(test)]
    pub(crate) fn transport_ref(&self) -> &T {
        &self.transport
    }

    /// Reads a whole file of the device, such as `/sys/sysinfo`.
    ///
    /// Accepts any 32-bit length reported by the device (growing the buffer as
    /// reports arrive rather than preallocating an unbounded header size). For
    /// status and configuration files, prefer [`Self::read_file_limited`] so an
    /// oversized length is rejected immediately after `OPEN`.
    ///
    /// The file is closed again whatever happens; a failed close after a
    /// complete read does not fail the read.
    pub fn read_file(&mut self, path: &str) -> Result<Vec<u8>, UsbError> {
        self.read_file_limited(path, usize::MAX)
    }

    /// Reads a whole file of at most `limit` bytes, rejecting a larger
    /// four-byte length from the device before issuing any `READ` command or
    /// allocating for it.
    ///
    /// The file is closed again whatever happens; a failed close after a
    /// complete read does not fail the read.
    pub fn read_file_limited(&mut self, path: &str, limit: usize) -> Result<Vec<u8>, UsbError> {
        let opened = self.open_for_read(path)?;
        let data = if u64::from(opened.size) > limit as u64 {
            Err(UsbError::Unexpected {
                what: format!("read {path} (too large: {} bytes)", opened.size),
            })
        } else {
            self.read_data(path, opened)
        };
        let _ = self.close(opened.handle);
        data
    }

    /// Writes a whole file to the device: open, bursts of data reports each
    /// acknowledged, close. A refusal at any step is an error; a failed close
    /// after every burst was acknowledged is not, as in the Python client
    /// (the data is on the device by then).
    pub fn write_file(
        &mut self,
        path: &str,
        data: &[u8],
        options: WriteOptions,
    ) -> Result<(), UsbError> {
        self.write_file_with_progress(path, data, options, &mut |_, _| {})
    }

    /// [`Self::write_file`], calling `progress` with the bytes sent and the
    /// total after each acknowledged burst.
    pub fn write_file_with_progress(
        &mut self,
        path: &str,
        data: &[u8],
        options: WriteOptions,
        progress: &mut dyn FnMut(usize, usize),
    ) -> Result<(), UsbError> {
        let handle = self.open_for_write(path, data.len(), options.open)?;
        let written = self.write_bursts(path, handle, data, options, progress);
        let _ = self.close_within(handle, options.close);
        written
    }

    fn open_for_write(
        &mut self,
        path: &str,
        len: usize,
        timeout: Duration,
    ) -> Result<u8, UsbError> {
        let size = u32::try_from(len).map_err(|_| UsbError::Os {
            detail: format!("{path}: {len} bytes is too large for one file"),
        })?;
        let what = format!("open {path} for writing");
        let answer = self.command(
            cmd::OPEN,
            &[
                Param::Str(path.to_owned()),
                Param::Str("W".to_owned()),
                Param::Dword(size),
            ],
            timeout,
            &what,
        )?;
        frame::parse_open_write(&answer).ok_or(UsbError::Unexpected { what })
    }

    fn write_bursts(
        &mut self,
        path: &str,
        handle: u8,
        data: &[u8],
        options: WriteOptions,
        progress: &mut dyn FnMut(usize, usize),
    ) -> Result<(), UsbError> {
        let per_burst = usize::from(options.reports_per_burst.clamp(1, 254));
        let reports = frame::data_reports(data);
        for (index, burst) in reports.chunks(per_burst).enumerate() {
            let offset = index * per_burst * frame::DATA_PER_REPORT;
            let what = format!("write {path} at {offset} of {}", data.len());
            let seq = self.sequence.next_seq();
            let count = match options.count {
                CountWidth::Byte => Param::Byte((burst.len() + 1) as u8),
                CountWidth::Word => Param::Word((burst.len() + 1) as u16),
            };
            let request = frame::command(cmd::WRITE, seq, &[Param::Byte(handle), count])?;
            self.transport.write_report(&request[0])?;
            for report in burst {
                self.transport.write_report(report)?;
            }
            self.wait_answer(cmd::WRITE, options.ack, &what)?;
            progress(
                (offset + burst.len() * frame::DATA_PER_REPORT).min(data.len()),
                data.len(),
            );
        }
        Ok(())
    }

    fn open_for_read(&mut self, path: &str) -> Result<frame::OpenedForRead, UsbError> {
        let what = format!("open {path} for reading");
        let answer = self.command(
            cmd::OPEN,
            &[Param::Str(path.to_owned()), Param::Str("R".to_owned())],
            self.timeouts.open_and_read,
            &what,
        )?;
        frame::parse_open_read(&answer).ok_or(UsbError::Unexpected { what })
    }

    fn read_data(&mut self, path: &str, opened: frame::OpenedForRead) -> Result<Vec<u8>, UsbError> {
        let size = opened.size as usize;
        // Cap the initial allocation so an unbounded `read_file` never reserves
        // gigabytes upfront from an untrusted 4-byte length header.
        let mut data = Vec::with_capacity(size.min(64 * 1024));
        while data.len() < size {
            let wanted =
                (size - data.len()).min(usize::from(REPORTS_PER_READ) * frame::DATA_PER_REPORT);
            let seq = self.sequence.next_seq();
            let request = frame::command(
                cmd::READ,
                seq,
                &[Param::Byte(opened.handle), Param::Byte(REPORTS_PER_READ)],
            )?;
            self.transport.write_report(&request[0])?;

            let got = self.receive_data(path, wanted, &mut data)?;
            if got == 0 {
                return Err(UsbError::Incomplete {
                    what: format!("read {path}"),
                    got: data.len(),
                    size,
                });
            }
        }
        Ok(data)
    }

    /// Collects the data reports of one read command; returns how many bytes
    /// came.
    fn receive_data(
        &mut self,
        path: &str,
        wanted: usize,
        data: &mut Vec<u8>,
    ) -> Result<usize, UsbError> {
        let deadline = Instant::now() + self.timeouts.open_and_read;
        let mut got = 0;
        while got < wanted {
            let Some(left) = deadline.checked_duration_since(Instant::now()) else {
                break;
            };
            let Some(report) = self.transport.read_report(left)? else {
                continue;
            };
            match frame::read_report(&report, wanted - got) {
                ReadReport::Data(bytes) => {
                    data.extend_from_slice(bytes);
                    got += bytes.len();
                }
                ReadReport::End => break,
                ReadReport::Refused(code) => {
                    return Err(UsbError::Refused {
                        what: format!("read {path}"),
                        command: cmd::READ,
                        code,
                    })
                }
                ReadReport::Answer => {}
            }
        }
        Ok(got)
    }

    fn close(&mut self, handle: u8) -> Result<(), UsbError> {
        self.close_within(handle, self.timeouts.close)
    }

    fn close_within(&mut self, handle: u8, timeout: Duration) -> Result<(), UsbError> {
        let what = format!("close handle {handle}");
        self.command(cmd::CLOSE, &[Param::Byte(handle)], timeout, &what)
            .map(|_| ())
    }

    /// Sends one command and waits for its answer. A refusal is an error.
    fn command(
        &mut self,
        id: u8,
        params: &[Param],
        timeout: Duration,
        what: &str,
    ) -> Result<Vec<u8>, UsbError> {
        self.drain()?;
        let seq = self.sequence.next_seq();
        for report in frame::command(id, seq, params)? {
            self.transport.write_report(&report)?;
        }
        self.wait_answer(id, timeout, what)
    }

    /// Waits for the answer to command `id`. A refusal is an error.
    fn wait_answer(&mut self, id: u8, timeout: Duration, what: &str) -> Result<Vec<u8>, UsbError> {
        let deadline = Instant::now() + timeout;
        while let Some(left) = deadline.checked_duration_since(Instant::now()) {
            let Some(report) = self.transport.read_report(left)? else {
                continue;
            };
            if let Some(answer) = frame::find_answer(&report, id) {
                if let Some(code) = frame::refusal_code(answer) {
                    return Err(UsbError::Refused {
                        what: what.to_owned(),
                        command: id,
                        code,
                    });
                }
                return Ok(answer.to_vec());
            }
        }
        Err(UsbError::NoAnswer {
            what: what.to_owned(),
        })
    }

    /// Discards reports left from an earlier exchange.
    fn drain(&mut self) -> Result<(), UsbError> {
        for _ in 0..MAX_DRAIN {
            if self.transport.read_report(self.timeouts.drain)?.is_none() {
                break;
            }
        }
        Ok(())
    }
}

#[cfg(test)]
pub(crate) mod fake {
    //! A fake Hub that answers like the stock hal (the `FakeDevice` of
    //! `tests/test_hid_error_marker.py`, with files to read).

    use std::collections::{BTreeMap, VecDeque};
    use std::time::Duration;

    use super::super::frame::{Report, REPORT_LEN};
    use super::super::UsbError;
    use super::Transport;

    #[derive(Default)]
    pub struct FakeHub {
        /// Readable files.
        pub files: BTreeMap<String, Vec<u8>>,
        /// Overrides the 4-byte length reported on `OPEN` for a path, to test
        /// bogus device sizes without allocating a multi-gigabyte buffer.
        pub reported_sizes: BTreeMap<String, u32>,
        /// Commands refused with this code.
        pub refuse: BTreeMap<u8, u8>,
        /// Data reports per read command before the fake stops answering.
        pub stall_after: Option<usize>,
        /// Every sequence number seen.
        pub seqs: Vec<u8>,
        /// `READ` commands received.
        pub reads: usize,
        /// Handles closed.
        pub closed: Vec<u8>,
        /// Files written, by path, complete at their close.
        pub written: BTreeMap<String, Vec<u8>>,
        /// Called when a written file is closed: path, data, the readable
        /// files (to change what a later read sees).
        #[allow(clippy::type_complexity)]
        pub on_written: Option<Box<dyn FnMut(&str, &[u8], &mut BTreeMap<String, Vec<u8>>)>>,
        /// Called when a file is opened for reading: path, the readable files
        /// (to let successive reads return different contents).
        #[allow(clippy::type_complexity)]
        pub on_read: Option<Box<dyn FnMut(&str, &mut BTreeMap<String, Vec<u8>>)>>,
        /// Bursts acknowledged before the fake stops acknowledging.
        pub ack_bursts: Option<usize>,
        open: Option<(u8, Vec<u8>, usize)>,
        /// The file open for writing: path, data so far.
        writing: Option<(String, Vec<u8>)>,
        /// Data reports still due in the current burst.
        burst_left: usize,
        /// The answer sequence of the current burst.
        burst_seq: u8,
        /// Bursts received.
        pub bursts: usize,
        /// The parameter type of each burst's count: 0x01 a byte, 0x02 a word.
        pub count_types: Vec<u8>,
        replies: VecDeque<Report>,
    }

    impl FakeHub {
        pub fn with_file(path: &str, content: &[u8]) -> Self {
            let mut hub = Self::default();
            hub.files.insert(path.to_owned(), content.to_vec());
            hub
        }

        fn reply(&mut self, bytes: &[u8]) {
            let mut report = [0u8; REPORT_LEN];
            report[..bytes.len()].copy_from_slice(bytes);
            self.replies.push_back(report);
        }

        fn strings(params: &[u8]) -> Vec<String> {
            params
                .split(|&b| b == 0)
                .filter_map(|s| s.strip_prefix(&[0x80]))
                .map(|s| String::from_utf8_lossy(s).into_owned())
                .collect()
        }

        fn handle(&mut self, request: Vec<u8>) {
            let (id, seq) = (request[1], request[2]);
            self.seqs.push(seq);
            if let Some(&code) = self.refuse.get(&id) {
                return self.reply(&[0xFF, id, 0xFF, 0x01, 0x01, code]);
            }
            let s = seq | 0x80;
            match id {
                0x01 if Self::strings(&request[4..]).get(1).map(String::as_str) == Some("W") => {
                    let path = Self::strings(&request[4..]).remove(0);
                    self.writing = Some((path, Vec::new()));
                    self.reply(&[0xFF, 0x01, s, 0x01, 0x01, 0x06]);
                }
                0x03 => {
                    // the count includes this command; a byte or a word
                    self.count_types.push(request[6]);
                    let count = match request[6] {
                        0x02 => usize::from(u16::from_be_bytes([request[7], request[8]])),
                        _ => usize::from(request[7]),
                    };
                    self.burst_left = count.saturating_sub(1);
                    self.burst_seq = s;
                }
                0x01 => {
                    let strings = Self::strings(&request[4..]);
                    if let Some(mut hook) = self.on_read.take() {
                        hook(&strings[0], &mut self.files);
                        self.on_read = Some(hook);
                    }
                    let Some(content) = self.files.get(&strings[0]).cloned() else {
                        return self.reply(&[0xFF, id, 0xFF, 0x01, 0x01, 0x0B]);
                    };
                    let reported = self
                        .reported_sizes
                        .get(&strings[0])
                        .copied()
                        .unwrap_or(content.len() as u32);
                    let size = reported.to_be_bytes();
                    self.open = Some((5, content, 0));
                    self.reply(&[
                        0xFF, 0x01, s, 0x02, 0x01, 0x05, 0x04, size[0], size[1], size[2], size[3],
                    ]);
                }
                0x04 => {
                    self.reads += 1;
                    let reports = usize::from(request[7]);
                    let limit = self.stall_after.unwrap_or(reports).min(reports);
                    if let Some((_, content, at)) = self.open.as_mut() {
                        let mut chunks = Vec::new();
                        for _ in 0..limit {
                            if *at >= content.len() {
                                break;
                            }
                            let end = (*at + 62).min(content.len());
                            chunks.push(content[*at..end].to_vec());
                            *at = end;
                        }
                        for chunk in chunks {
                            let mut bytes = vec![0x00, chunk.len() as u8];
                            bytes.extend_from_slice(&chunk);
                            self.reply(&bytes);
                        }
                    }
                }
                0x07 => {
                    self.closed.push(request[5]);
                    self.open = None;
                    if let Some((path, data)) = self.writing.take() {
                        if let Some(mut hook) = self.on_written.take() {
                            hook(&path, &data, &mut self.files);
                            self.on_written = Some(hook);
                        }
                        self.written.insert(path, data);
                    }
                    self.reply(&[0xFF, 0x07, s, 0x01, 0x01, 0x05]);
                }
                _ => self.reply(&[0xFF, id, s, 0x00]),
            }
        }
    }

    impl Transport for FakeHub {
        /// Every command of the tests fits one report; other reports are
        /// the data of a write burst.
        fn write_report(&mut self, report: &Report) -> Result<(), UsbError> {
            if self.burst_left > 0 {
                let len = usize::from(report[1]).min(62);
                if let Some((_, data)) = self.writing.as_mut() {
                    data.extend_from_slice(&report[2..2 + len]);
                }
                self.burst_left -= 1;
                if self.burst_left == 0 {
                    self.bursts += 1;
                    if self.ack_bursts.is_none_or(|limit| self.bursts <= limit) {
                        let s = self.burst_seq;
                        self.reply(&[0xFF, 0x03, s, 0x01, 0x01, 0x06]);
                    }
                }
            } else if report[0] == 0xFF {
                self.handle(report.to_vec());
            }
            Ok(())
        }

        fn read_report(&mut self, _timeout: Duration) -> Result<Option<Report>, UsbError> {
            Ok(self.replies.pop_front())
        }
    }
}

#[cfg(test)]
mod tests {
    use super::fake::FakeHub;
    use super::*;

    fn quick() -> Timeouts {
        Timeouts {
            open_and_read: Duration::from_millis(20),
            close: Duration::from_millis(20),
            drain: Duration::from_millis(1),
        }
    }

    #[test]
    fn a_file_is_read_whole_and_closed() {
        let content: Vec<u8> = (0..5000u32).map(|i| (i % 251) as u8).collect();
        let mut client =
            Client::with_timeouts(FakeHub::with_file("/sys/sysinfo", &content), quick());
        assert_eq!(client.read_file("/sys/sysinfo").unwrap(), content);
        assert_eq!(client.transport.closed, vec![5]);
    }

    #[test]
    fn an_empty_file_reads_as_empty() {
        let mut client = Client::with_timeouts(FakeHub::with_file("/sys/sysinfo", b""), quick());
        assert_eq!(client.read_file("/sys/sysinfo").unwrap(), b"");
    }

    #[test]
    fn a_read_over_the_limit_is_rejected_before_reading_and_closed() {
        let cap = 64 * 1024;
        let exact = vec![b'x'; cap];
        let mut client = Client::with_timeouts(FakeHub::with_file("/sys/sysinfo", &exact), quick());
        assert_eq!(
            client.read_file_limited("/sys/sysinfo", cap).unwrap().len(),
            cap
        );
        assert_eq!(client.transport.closed, vec![5]);

        for bogus in [(cap as u32) + 1, u32::MAX] {
            let mut hub = FakeHub::with_file("/sys/sysinfo", b"tiny");
            hub.reported_sizes.insert("/sys/sysinfo".to_owned(), bogus);
            let mut client = Client::with_timeouts(hub, quick());
            match client.read_file_limited("/sys/sysinfo", cap) {
                Err(UsbError::Unexpected { what }) => {
                    assert!(what.contains("too large"), "{what}");
                }
                other => panic!("expected an oversized read error for {bogus}, got {other:?}"),
            }
            assert_eq!(client.transport.reads, 0, "no READ should run for {bogus}");
            assert_eq!(client.transport.closed, vec![5]);
        }
    }

    #[test]
    fn a_refused_open_is_an_error_with_its_code() {
        let mut hub = FakeHub::with_file("/sys/sysinfo", b"x");
        hub.refuse.insert(0x01, 0x0B);
        let mut client = Client::with_timeouts(hub, quick());
        match client.read_file("/sys/sysinfo") {
            Err(UsbError::Refused { code, .. }) => assert_eq!(code, 0x0B),
            other => panic!("expected a refusal, got {other:?}"),
        }
    }

    #[test]
    fn a_missing_file_is_refused() {
        let mut client = Client::with_timeouts(FakeHub::default(), quick());
        assert!(matches!(
            client.read_file("/sys/nothing"),
            Err(UsbError::Refused { code: 0x0B, .. })
        ));
    }

    #[test]
    fn a_read_that_stops_short_is_incomplete_and_still_closes() {
        let mut hub = FakeHub::with_file("/sys/sysinfo", &[b'a'; 200]);
        hub.stall_after = Some(1);
        let mut client = Client::with_timeouts(hub, quick());
        // one report per read command: 200 bytes still arrive, in 4 commands
        assert_eq!(client.read_file("/sys/sysinfo").unwrap().len(), 200);

        let mut hub = FakeHub::with_file("/sys/sysinfo", &[b'a'; 200]);
        hub.stall_after = Some(0);
        let mut client = Client::with_timeouts(hub, quick());
        match client.read_file("/sys/sysinfo") {
            Err(UsbError::Incomplete { got, size, .. }) => assert_eq!((got, size), (0, 200)),
            other => panic!("expected an incomplete read, got {other:?}"),
        }
        assert_eq!(client.transport.closed, vec![5]);
    }

    #[test]
    fn a_silent_device_gives_no_answer() {
        struct Silent;
        impl Transport for Silent {
            fn write_report(&mut self, _: &Report) -> Result<(), UsbError> {
                Ok(())
            }
            fn read_report(&mut self, timeout: Duration) -> Result<Option<Report>, UsbError> {
                std::thread::sleep(timeout.min(Duration::from_millis(5)));
                Ok(None)
            }
        }
        let mut client = Client::with_timeouts(Silent, quick());
        assert!(matches!(
            client.read_file("/sys/sysinfo"),
            Err(UsbError::NoAnswer { .. })
        ));
    }

    #[test]
    fn a_file_is_written_in_acknowledged_bursts() {
        let data: Vec<u8> = (0..1000u32).map(|i| (i % 253) as u8).collect();
        let mut client = Client::with_timeouts(FakeHub::default(), quick());
        let options = WriteOptions {
            reports_per_burst: 5,
            ..quick_write()
        };
        client.write_file("/sys/x", &data, options).unwrap();
        let hub = client.transport_ref();
        assert_eq!(hub.written.get("/sys/x"), Some(&data));
        // 17 reports of 62 bytes, in 4 bursts of 5
        assert_eq!(hub.bursts, 4);
        assert_eq!(hub.closed, vec![6]);
    }

    fn quick_write() -> WriteOptions {
        WriteOptions {
            open: Duration::from_millis(20),
            ack: Duration::from_millis(20),
            close: Duration::from_millis(20),
            reports_per_burst: 50,
            count: CountWidth::Byte,
        }
    }

    #[test]
    fn the_count_is_a_word_by_default_and_a_byte_when_asked() {
        let data = vec![7u8; 400];
        let mut client = Client::with_timeouts(FakeHub::default(), quick());
        client
            .write_file("/sys/x", &data, WriteOptions::default())
            .unwrap();
        let hub = client.transport_ref();
        assert_eq!(hub.written.get("/sys/x"), Some(&data));
        // 7 reports in bursts of 5: two counts, each a word
        assert_eq!(hub.count_types, vec![0x02, 0x02]);

        let mut client = Client::with_timeouts(FakeHub::default(), quick());
        client.write_file("/sys/x", &data, quick_write()).unwrap();
        assert_eq!(client.transport_ref().count_types, vec![0x01]);
    }

    #[test]
    fn progress_counts_the_bytes_of_each_acknowledged_burst() {
        let data = vec![1u8; 700];
        let mut seen = Vec::new();
        let mut client = Client::with_timeouts(FakeHub::default(), quick());
        client
            .write_file_with_progress(
                "/sys/x",
                &data,
                WriteOptions::default(),
                &mut |sent, total| seen.push((sent, total)),
            )
            .unwrap();
        // 12 reports of 62 bytes: bursts of 5, 5 and 2
        assert_eq!(seen, vec![(310, 700), (620, 700), (700, 700)]);
    }

    #[test]
    fn a_refused_write_open_or_burst_is_an_error() {
        let mut hub = FakeHub::default();
        hub.refuse.insert(0x01, 0x0B);
        let mut client = Client::with_timeouts(hub, quick());
        assert!(matches!(
            client.write_file("/sys/x", b"abc", quick_write()),
            Err(UsbError::Refused { code: 0x0B, .. })
        ));

        let mut hub = FakeHub::default();
        hub.refuse.insert(0x03, 0x09);
        let mut client = Client::with_timeouts(hub, quick());
        assert!(matches!(
            client.write_file("/sys/x", b"abc", quick_write()),
            Err(UsbError::Refused { code: 0x09, .. })
        ));
    }

    #[test]
    fn an_unacknowledged_burst_is_no_answer_and_the_file_is_closed() {
        let mut hub = FakeHub::default();
        hub.ack_bursts = Some(0);
        let mut client = Client::with_timeouts(hub, quick());
        assert!(matches!(
            client.write_file("/sys/x", b"abc", quick_write()),
            Err(UsbError::NoAnswer { .. })
        ));
        assert_eq!(client.transport_ref().closed, vec![6]);
    }

    #[test]
    fn sequence_127_is_never_sent() {
        let mut client = Client::with_timeouts(FakeHub::with_file("/f", b"1"), quick());
        for _ in 0..100 {
            client.read_file("/f").unwrap();
        }
        let seqs = &client.transport.seqs;
        assert!(!seqs.contains(&127) && !seqs.contains(&0));
        assert_eq!(seqs.iter().max(), Some(&126));
    }
}
