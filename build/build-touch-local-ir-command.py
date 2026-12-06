"""Pack one raw 38 kHz Pronto command for the validated Touch transmitter."""

import argparse
from pathlib import Path


def pack_pronto_with_repeats(pronto, repeats):
    words = [int(word, 16) for word in pronto.split()]
    if len(words) < 6 or any(not 0 <= word <= 0xffff for word in words):
        raise ValueError("Invalid Pronto words")
    if not isinstance(repeats, int) or not 1 <= repeats <= 10:
        raise ValueError("Repeat count out of range")
    kind, period, intro_pairs, repeat_pairs = words[:4]
    if kind != 0 or not 106 <= period <= 112:
        raise ValueError("Only raw Pronto near 38 kHz is supported")
    if len(words) != 4 + 2 * (intro_pairs + repeat_pairs):
        raise ValueError("Pronto burst count does not match the data")
    intro_end = 4 + 2 * intro_pairs
    intro, repeat = words[4:intro_end], words[intro_end:]
    # Keep as many repeats as fit the Touch's 32 KiB transmitter buffer.
    # Some learned LG commands have long repeat gaps, so their Hub repeat
    # count of three cannot fit even though one complete command can.
    repeat_count = repeats
    while True:
        durations = intro + repeat * repeat_count if repeat else intro * repeat_count
        # The validated sender uses 16 serial samples per carrier cycle.
        # Each cycle occupies two bytes, with a 25% duty mark or a zero space.
        cycles = [(duration * period * 38000 * 241246 + 500_000_000_000)
                  // 1_000_000_000_000 for duration in durations]
        if not cycles or not all(cycles):
            raise ValueError("Waveform has an empty interval")
        if 2 * sum(cycles) <= 32764:
            break
        if repeat_count == 1:
            raise ValueError("Waveform exceeds transmitter buffer at one repeat")
        repeat_count -= 1
    frame = b"".join((b"\xf0\x00" if i % 2 == 0 else b"\x00\x00") * count
                     for i, count in enumerate(cycles))
    return frame + bytes(-len(frame) % 4), repeat_count


def pack_pronto(pronto, repeats):
    return pack_pronto_with_repeats(pronto, repeats)[0]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("device_id", help="Exact ID from the Touch device list")
    parser.add_argument("command", help="Exact command label shown on the Touch")
    parser.add_argument("pronto_file", type=Path)
    parser.add_argument("output_directory", type=Path)
    parser.add_argument("--repeats", type=int, choices=range(1, 4), default=1)
    args = parser.parse_args()
    device_id, command = args.device_id.encode(), args.command.encode()
    if not 1 <= len(device_id) <= 7 or not 1 <= len(command) <= 22:
        parser.error("Device ID and command must fit the Touch's synced fields")
    try:
        frame = pack_pronto(args.pronto_file.read_text(encoding="utf-8-sig"), args.repeats)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    destination = args.output_directory / device_id.hex() / (command.hex() + ".bin")
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_bytes(frame)
    print(destination)


if __name__ == "__main__":
    main()
