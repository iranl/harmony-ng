//! UTC timestamps for run ids and journal entries.
//!
//! The engine needs two fixed formats of the current time, which the
//! civil-from-days conversion below gives in a few lines; a date crate would
//! bring time zones and parsing that nothing here uses.

use std::time::{SystemTime, UNIX_EPOCH};

/// An instant in UTC, to the millisecond.
pub(crate) struct Utc {
    seconds: u64,
    millis: u32,
}

impl Utc {
    pub(crate) fn now() -> Self {
        // A clock set before 1970 gives the epoch rather than an error: the
        // time only labels entries, the order comes from `seq`.
        let since_epoch = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap_or_default();
        Self {
            seconds: since_epoch.as_secs(),
            millis: since_epoch.subsec_millis(),
        }
    }

    /// `20261214T120000Z`: sorts in time order and is safe in a file name.
    pub(crate) fn compact(&self) -> String {
        let (year, month, day, hour, minute, second) = self.fields();
        format!("{year:04}{month:02}{day:02}T{hour:02}{minute:02}{second:02}Z")
    }

    /// `2026-12-14T12:00:00.000Z` (RFC 3339).
    pub(crate) fn rfc3339(&self) -> String {
        let (year, month, day, hour, minute, second) = self.fields();
        format!(
            "{year:04}-{month:02}-{day:02}T{hour:02}:{minute:02}:{second:02}.{:03}Z",
            self.millis
        )
    }

    fn fields(&self) -> (u64, u64, u64, u64, u64, u64) {
        let (year, month, day) = civil_from_days(self.seconds / 86_400);
        let time = self.seconds % 86_400;
        (year, month, day, time / 3_600, time % 3_600 / 60, time % 60)
    }
}

/// Converts a number of days since 1970-01-01 to a year, month and day of the
/// Gregorian calendar: Howard Hinnant's `civil_from_days`, for dates from
/// 1970 on.
fn civil_from_days(days: u64) -> (u64, u64, u64) {
    let shifted = days + 719_468;
    let era = shifted / 146_097;
    let day_of_era = shifted % 146_097;
    let year_of_era =
        (day_of_era - day_of_era / 1_460 + day_of_era / 36_524 - day_of_era / 146_096) / 365;
    let day_of_year = day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    let month_from_march = (5 * day_of_year + 2) / 153;
    let day = day_of_year - (153 * month_from_march + 2) / 5 + 1;
    let month = if month_from_march < 10 {
        month_from_march + 3
    } else {
        month_from_march - 9
    };
    let year = era * 400 + year_of_era + u64::from(month <= 2);
    (year, month, day)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn at(seconds: u64, millis: u32) -> Utc {
        Utc { seconds, millis }
    }

    #[test]
    fn known_instants_format_as_expected() {
        assert_eq!(at(0, 0).rfc3339(), "1970-01-01T00:00:00.000Z");
        assert_eq!(at(951_782_400, 5).rfc3339(), "2000-02-29T00:00:00.005Z");
        assert_eq!(at(1_700_000_000, 123).rfc3339(), "2023-11-14T22:13:20.123Z");
        assert_eq!(at(1_709_164_800, 0).rfc3339(), "2024-02-29T00:00:00.000Z");
        assert_eq!(at(1_798_761_599, 999).rfc3339(), "2026-12-31T23:59:59.999Z");
    }

    #[test]
    fn the_compact_form_has_no_separators() {
        assert_eq!(at(1_700_000_000, 123).compact(), "20231114T221320Z");
    }
}
