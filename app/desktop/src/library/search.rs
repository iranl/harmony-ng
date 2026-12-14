//! The preview's local filter. Feed IME and paste through GPUI, keeping byte
//! offsets valid even if a platform supplies an index inside a surrogate pair.
use super::{Page, PluginLibrary};
use gpui::{Bounds, Context, EntityInputHandler, Pixels, Point, UTF16Selection, Window};
use std::ops::Range;

#[derive(Default)]
pub(super) struct Query {
    pub text: String,
    pub selection: Range<usize>,
    marked: Option<Range<usize>>,
}

impl Query {
    fn byte(&self, utf16: usize) -> usize {
        let mut count = 0;
        for (at, c) in self.text.char_indices() {
            count += c.len_utf16();
            if count > utf16 {
                return at;
            }
        }
        self.text.len()
    }
    fn bytes(&self, range: Range<usize>) -> Range<usize> {
        self.byte(range.start)..self.byte(range.end.max(range.start))
    }
    fn utf16(&self, range: Range<usize>) -> Range<usize> {
        self.text[..range.start].encode_utf16().count()
            ..self.text[..range.end].encode_utf16().count()
    }
    pub(super) fn insert(&mut self, range: Option<Range<usize>>, text: &str, mark: bool) {
        let range = range
            .map(|r| self.bytes(r))
            .or_else(|| self.marked.take())
            .unwrap_or_else(|| self.selection.clone());
        let left = 128usize
            .saturating_sub(self.text.chars().count() - self.text[range.clone()].chars().count());
        let clean: String = text
            .chars()
            .filter(|c| !c.is_control())
            .take(left)
            .collect();
        let end = range.start + clean.len();
        self.marked = (mark && !clean.is_empty()).then_some(range.start..end);
        self.text.replace_range(range, &clean);
        self.selection = end..end;
    }
    pub fn edit(&mut self, key: &str, command: bool) -> bool {
        let (start, end) = (self.selection.start, self.selection.end);
        let prev = self.text[..start]
            .char_indices()
            .next_back()
            .map_or(0, |(i, _)| i);
        let next = self.text[end..]
            .chars()
            .next()
            .map_or(end, |c| end + c.len_utf8());
        self.selection = match (command, key) {
            (true, "a") => 0..self.text.len(),
            (_, "home") => 0..0,
            (_, "end") => self.text.len()..self.text.len(),
            (false, "left") => {
                let p = if start == end { prev } else { start };
                p..p
            }
            (false, "right") => {
                let p = if start == end { next } else { end };
                p..p
            }
            (false, "backspace" | "delete") => {
                if start == end {
                    self.selection = if key == "backspace" {
                        prev..end
                    } else {
                        start..next
                    };
                }
                self.insert(None, "", false);
                return true;
            }
            _ => return false,
        };
        self.marked = None;
        true
    }
}

impl PluginLibrary {
    pub(super) fn query_changed(&self, cx: &mut Context<Self>) {
        self.scroll.set_offset(Default::default());
        cx.notify();
    }
}

impl EntityInputHandler for PluginLibrary {
    fn accepts_text_input(&self, window: &mut Window, _: &mut Context<Self>) -> bool {
        self.search_focus.is_focused(window) && self.page == Page::Browse && self.snapshot.is_some()
    }
    fn text_for_range(
        &mut self,
        range: Range<usize>,
        adjusted: &mut Option<Range<usize>>,
        _: &mut Window,
        _: &mut Context<Self>,
    ) -> Option<String> {
        let bytes = self.search.bytes(range);
        *adjusted = Some(self.search.utf16(bytes.clone()));
        Some(self.search.text[bytes].to_owned())
    }
    fn selected_text_range(
        &mut self,
        _: bool,
        _: &mut Window,
        _: &mut Context<Self>,
    ) -> Option<UTF16Selection> {
        Some(UTF16Selection {
            range: self.search.utf16(self.search.selection.clone()),
            reversed: false,
        })
    }
    fn marked_text_range(&self, _: &mut Window, _: &mut Context<Self>) -> Option<Range<usize>> {
        self.search.marked.clone().map(|r| self.search.utf16(r))
    }
    fn unmark_text(&mut self, _: &mut Window, _: &mut Context<Self>) {
        self.search.marked = None;
    }
    fn set_selected_text_range(&mut self, r: Range<usize>, _: &mut Window, cx: &mut Context<Self>) {
        self.search.selection = self.search.bytes(r);
        cx.notify();
    }
    fn replace_text_in_range(
        &mut self,
        range: Option<Range<usize>>,
        text: &str,
        window: &mut Window,
        cx: &mut Context<Self>,
    ) {
        if self.accepts_text_input(window, cx) {
            self.search.insert(range, text, false);
            self.query_changed(cx);
        }
    }
    fn replace_and_mark_text_in_range(
        &mut self,
        range: Option<Range<usize>>,
        text: &str,
        selection: Option<Range<usize>>,
        window: &mut Window,
        cx: &mut Context<Self>,
    ) {
        if !self.accepts_text_input(window, cx) {
            return;
        }
        self.search.insert(range, text, true);
        if let (Some(r), Some(selection)) = (self.search.marked.clone(), selection) {
            let span = self.search.utf16(r);
            let rel = |i: usize| span.start.saturating_add(i).min(span.end);
            self.search.selection = self.search.bytes(rel(selection.start)..rel(selection.end));
        }
        self.query_changed(cx);
    }
    fn bounds_for_range(
        &mut self,
        _: Range<usize>,
        bounds: Bounds<Pixels>,
        _: &mut Window,
        _: &mut Context<Self>,
    ) -> Option<Bounds<Pixels>> {
        Some(bounds)
    }
    fn character_index_for_point(
        &mut self,
        _: Point<Pixels>,
        _: &mut Window,
        _: &mut Context<Self>,
    ) -> Option<usize> {
        None
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn query_handles_surrogates_paste_and_composition() {
        let mut q = Query::default();
        q.insert(None, "🌙 café\r\n", false);
        assert_eq!(q.text, "🌙 café");
        assert_eq!(q.bytes(1..2), 0..4);
        assert_eq!(q.utf16(0..4), 0..2);
        q.edit("home", false);
        q.edit("delete", false);
        assert_eq!(q.text, " café");
        q.edit("a", true);
        q.insert(None, "tok", true);
        q.insert(None, "東京", false);
        assert_eq!(q.text, "東京");
        q.edit("left", false);
        q.edit("backspace", false);
        assert_eq!(q.text, "京");
        q.insert(None, &"a".repeat(999), false);
        assert_eq!(q.text.chars().count(), 128);
    }
}
