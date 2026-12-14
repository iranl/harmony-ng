//! The Keyboard tab types into the TV as you go: each change of the phone's field becomes the
//! Backspaces and text that turn what the TV already got into what the field now holds.

/// What to send for one change of the field.
#[derive(Debug, PartialEq, Eq, Default)]
pub struct Typed {
    /// Backspaces first: the characters the TV got that the field no longer has.
    pub backspaces: usize,
    /// Then this text.
    pub text: String,
}

/// From what the TV was sent (`sent`) to what the field holds (`now`). The TV's cursor is taken
/// to be at the end of what it got, so an edit in the middle deletes back to it and types the
/// rest again.
pub fn diff(sent: &str, now: &str) -> Typed {
    let same = sent
        .chars()
        .zip(now.chars())
        .take_while(|(a, b)| a == b)
        .count();
    Typed {
        backspaces: sent.chars().count() - same,
        text: now.chars().skip(same).collect(),
    }
}

/// `bt_text` takes at most 240 characters a message (docs/API.md 10.7).
pub fn chunks(text: &str) -> Vec<String> {
    let chars: Vec<char> = text.chars().collect();
    chars.chunks(240).map(|c| c.iter().collect()).collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn t(backspaces: usize, text: &str) -> Typed {
        Typed {
            backspaces,
            text: text.into(),
        }
    }

    #[test]
    fn typing() {
        assert_eq!(diff("", "star"), t(0, "star"));
        assert_eq!(diff("star", "star w"), t(0, " w"));
        assert_eq!(diff("star w", "star"), t(2, ""));
        // Autocorrect replacing a word.
        assert_eq!(diff("teh", "the "), t(2, "he "));
        assert_eq!(diff("café", "cafés"), t(0, "s"));
        assert_eq!(diff("same", "same"), t(0, ""));
        assert_eq!(
            chunks(&"a".repeat(500))
                .iter()
                .map(|c| c.len())
                .collect::<Vec<_>>(),
            [240, 240, 20]
        );
        assert!(chunks("").is_empty());
    }
}
