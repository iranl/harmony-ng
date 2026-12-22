//! Quoting for the commands sent to a device's shell.
//!
//! An SSH `exec` request carries one command line that the device's shell
//! (BusyBox `ash` on the Hub and the remotes) splits and expands. Every value
//! this tool puts into such a line goes through [`quote`], so a path with
//! spaces, quotes or `$` stays one word and is never expanded.

/// Quotes `value` as one word for a POSIX shell.
///
/// The value goes between single quotes, inside which the shell expands
/// nothing; a single quote in the value closes the quotes, adds an escaped
/// quote and opens them again (`'\''`). Always quoting, even a plain word,
/// keeps the commands easy to read in a test and in a journal.
pub fn quote(value: &str) -> String {
    format!("'{}'", value.replace('\'', r"'\''"))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn plain_words_are_single_quoted() {
        assert_eq!(quote("/data/harmony/bin"), "'/data/harmony/bin'");
    }

    #[test]
    fn spaces_and_expansions_stay_literal() {
        assert_eq!(quote("/tmp/a b"), "'/tmp/a b'");
        assert_eq!(quote("$HOME `id` *"), "'$HOME `id` *'");
    }

    #[test]
    fn single_quotes_are_closed_escaped_and_reopened() {
        assert_eq!(quote("it's"), r"'it'\''s'");
        assert_eq!(quote("'"), r"''\'''");
    }

    #[test]
    fn the_empty_string_is_one_empty_word() {
        assert_eq!(quote(""), "''");
    }
}
