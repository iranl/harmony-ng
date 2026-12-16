/** Counts the writes of every sender's status line, so two lines tell which was written last. */
let writes = 0;

/**
 * A sender's status line: what went out last, and when the line was written among every
 * sender's. Writing the same text again, for a press that sent the same thing, still makes it the
 * newer line: a screen that shows two senders on one line follows the sends, not the texts.
 */
export class StatusSender {
  #status = $state('');
  #order = $state(0);

  /** The status line: what went out last. */
  get status(): string {
    return this.#status;
  }

  set status(text: string) {
    this.#status = text;
    this.#order = ++writes;
  }

  /** When the status line was last written, among every sender's. */
  get statusOrder(): number {
    return this.#order;
  }
}
