#!/usr/bin/env python3
"""Generate payload/source/ir_protocols_gen.h from logitech-harmony-ir-archive/protocols.

Source: https://github.com/pickysysadmin/logitech-harmony-ir-archive (protocols/).
Reproducible from archive commit f2d8adca (2026-11-10): regenerating from that commit
produces a byte-identical header.

The IR protocol definitions (timings, carriers, names) originate with Logitech. The
archive is released CC0-1.0, but its README's Licence section is explicit that CC0
waives only the maintainer's rights, not Logitech's, over the underlying data. This
generator copies data only (no archive code); evaluate the data's status yourself
before shipping it commercially.
"""

import glob
import json
import os
import sys


def atoms_to_ints(atoms):
    out = []
    for a in atoms or []:
        v = int(a["Value"])
        out.append(v if a["Type"] == 1 else -v)
    return tuple(out)


def main():
    if len(sys.argv) != 3:
        print(f"Usage: {sys.argv[0]} <protocols_dir> <out_header>", file=sys.stderr)
        sys.exit(1)

    pdir, out_path = sys.argv[1], sys.argv[2]

    atom_pool = []
    atom_slice_map = {}

    def intern_atoms(seq):
        seq = tuple(seq)
        if not seq:
            return (0, 0)
        if seq in atom_slice_map:
            return atom_slice_map[seq]
        off = len(atom_pool)
        atom_pool.extend(seq)
        assert len(seq) <= 255, f"atom slice too long: {len(seq)}"
        val = (off, len(seq))
        atom_slice_map[seq] = val
        return val

    bit_encs = []
    bit_enc_map = {}

    def intern_bit_encs(slices):
        key = tuple(slices)
        if key in bit_enc_map:
            return bit_enc_map[key]
        off = len(bit_encs)
        bit_encs.extend(key)
        bit_enc_map[key] = off
        return off

    ir_segs = []
    ir_seg_map = {}

    def intern_ir_seg(seg):
        hdr_off, hdr_len = intern_atoms(atoms_to_ints(seg.get("Header")))
        trl_off, trl_len = intern_atoms(atoms_to_ints(seg.get("Trailer")))
        pl = seg["Payload"]
        et = pl["EncodingType"]
        if et in (0, 1):
            bps, n_sym_vals = 1, 2
        elif et == 2:
            bps, n_sym_vals = 2, 4
        elif et == 3:
            bps, n_sym_vals = 4, 16
        else:
            raise ValueError(f"Unsupported EncodingType {et} in {seg.get('Name')}")

        by_bt = {e["BitType"]: intern_atoms(atoms_to_ints(e.get("Atoms"))) for e in pl["Encodings"]}
        slices = [by_bt.get(i, (0, 0)) for i in range(n_sym_vals)]
        enc_off = intern_bit_encs(slices)
        num_syms = int(pl["NumberOfBits"])
        total_us = int(seg.get("TotalLength") or 0)
        # ToggleBit counts from the first bit sent (MSB); 0xFF = no toggle bit
        tb = pl.get("ToggleBit")
        if tb is None:
            toggle = 0xFF
        else:
            assert et in (0, 1) and 0 <= int(tb) < num_syms, f"toggle bit {tb} in {seg.get('Name')}"
            toggle = int(tb)
        rec = (hdr_off, hdr_len, trl_off, trl_len, enc_off, num_syms, bps, toggle, total_us)
        if rec in ir_seg_map:
            return ir_seg_map[rec]
        idx = len(ir_segs)
        ir_segs.append(rec)
        ir_seg_map[rec] = idx
        return idx

    code_segs = []
    code_seg_map = {}

    def intern_code_seg(seg):
        sl = intern_atoms(atoms_to_ints(seg.get("Atoms")))
        if sl in code_seg_map:
            return code_seg_map[sl]
        idx = len(code_segs)
        code_segs.append(sl)
        code_seg_map[sl] = idx
        return idx

    seq_steps = []
    seq_map = {}

    def intern_seq(steps):
        if not steps:
            return (0, 0)
        key = tuple(steps)
        if key in seq_map:
            return seq_map[key]
        off = len(seq_steps)
        seq_steps.extend(key)
        assert len(key) <= 255
        val = (off, len(key))
        seq_map[key] = val
        return val

    protos = []
    seen_names = set()

    for path in sorted(glob.glob(os.path.join(pdir, "*.json"))):
        if os.path.basename(path) == "index.json":
            continue
        with open(path, "r", encoding="utf-8") as fh:
            raw = json.load(fh)
        d = raw.get("definition") or raw
        if d.get("__type") != "IrProtocol":
            continue
        name = d["Name"]
        if name.lower() in seen_names:
            continue
        carrier = int(d.get("CarrierFrequency") or raw.get("carrierHz") or 38000)
        if carrier > 1000000 or name.startswith("QE Frquency Test"):
            continue  # radio (ATI 21 Bit, 433 MHz) or a carrier test pattern: not an IR code
        seen_names.add(name.lower())

        ir_by_name = {s["Name"]: s for s in (d.get("IRSegments") or [])}
        code_by_name = {s["Name"]: s for s in (d.get("CodeSegments") or [])}
        kc = d.get("KeyCode") or {}

        def seg_id(segname):
            """Id a segment is filed under, per the archive README: the segment named
            like the protocol is "0", a ...KeyCode<X> name gives "X", otherwise the
            text after "<protocol name> ". IR (encoded) segment ids are single chars."""
            if segname == name:
                return "0"
            k = segname.find("KeyCode")
            if k != -1:
                return segname[k + len("KeyCode"):]
            if segname.startswith(name + " "):
                return segname[len(name) + 1:]
            return segname

        def compile_list(items):
            steps = []
            for item in items or []:
                st = item["SegmentType"]
                sn = item["SegmentName"]
                if st == 1 and sn in ir_by_name:
                    sid = seg_id(sn)
                    steps.append((1, ord(sid[0]) if sid else 0, intern_ir_seg(ir_by_name[sn])))
                elif st == 0 and sn in code_by_name:
                    steps.append((0, 0, intern_code_seg(code_by_name[sn])))
            return intern_seq(steps)

        start_off, start_len = compile_list(kc.get("Start"))
        rep_off, rep_len = compile_list(kc.get("Repeat"))
        fin_off, fin_len = compile_list(kc.get("Finish"))
        if start_len == 0 and rep_len == 0 and fin_len == 0:
            continue  # no IR sequence to send (e.g. HID 16 Bit, Sonos IP): drop it
        protos.append((name, carrier, start_off, start_len, rep_off, rep_len, fin_off, fin_len))

    protos.sort(key=lambda p: p[0].lower())

    # Names live in one string pool addressed by offset: the table then holds no pointers,
    # needs no relocations and stays in read-only data.
    name_pool = []
    name_offs = []
    pool_len = 0
    for p in protos:
        name_offs.append(pool_len)
        name_pool.append(p[0])
        pool_len += len(p[0].encode("utf-8")) + 1
    assert pool_len <= 65535, f"name pool overflow: {pool_len}"

    assert len(atom_pool) <= 65535, f"atom_pool overflow: {len(atom_pool)}"
    assert len(bit_encs) <= 65535
    assert len(ir_segs) <= 65535
    assert len(code_segs) <= 65535
    assert len(seq_steps) <= 65535

    with open(out_path, "w", encoding="utf-8", newline="\n") as out:
        out.write("/* Auto-generated from logitech-harmony-ir-archive/protocols by tools/gen_ir_protocols.py.\n")
        out.write(" * Source: https://github.com/pickysysadmin/logitech-harmony-ir-archive (protocols/),\n")
        out.write(" * archive commit f2d8adca (2026-11-10); regenerating from that commit is byte-identical.\n")
        out.write(" * Protocol definitions (timings, carriers, names) originate with Logitech. The archive\n")
        out.write(" * is CC0-1.0, but per its README CC0 waives only the maintainer's rights, not Logitech's,\n")
        out.write(" * over the underlying data. Data only is copied here; see tools/gen_ir_protocols.py.\n")
        out.write(f" * {len(protos)} IR protocols, {len(ir_segs)} IR segments, {len(atom_pool)} atoms. */\n")
        out.write("#ifndef HARMONY_IR_PROTOCOLS_GEN_H\n")
        out.write("#define HARMONY_IR_PROTOCOLS_GEN_H\n\n")
        out.write("#include <stdint.h>\n\n")
        out.write("typedef struct {\n    uint16_t off;\n    uint8_t len;\n} ir_atom_slice_t;\n\n")
        out.write("typedef struct {\n"
                  "    uint16_t hdr_off;\n    uint8_t hdr_len;\n"
                  "    uint16_t trl_off;\n    uint8_t trl_len;\n"
                  "    uint16_t enc_off;\n    uint16_t num_syms;\n"
                  "    uint8_t bits_per_sym;\n"
                  "    uint8_t toggle_pos; /* toggle bit, counted from the first bit sent; 0xFF: none */\n"
                  "    uint32_t total_us;\n"
                  "} ir_ir_seg_t;\n\n")
        out.write("typedef struct {\n    uint8_t is_ir;\n    uint8_t seg_id;\n    uint16_t idx;\n} ir_seq_step_t;\n\n")
        out.write("typedef struct {\n"
                  "    uint32_t carrier_hz;\n    uint16_t name_off; /* into ir_proto_names */\n"
                  "    uint16_t start_off;\n    uint16_t repeat_off;\n    uint16_t finish_off;\n"
                  "    uint8_t start_len;\n    uint8_t repeat_len;\n    uint8_t finish_len;\n"
                  "} ir_proto_def_t;\n\n")

        out.write("static const int32_t ir_atom_pool[] = {\n")
        for i in range(0, len(atom_pool), 16):
            out.write("    " + ", ".join(str(x) for x in atom_pool[i:i + 16]) + ",\n")
        out.write("};\n\n")

        out.write("static const ir_atom_slice_t ir_bit_encs[] = {\n")
        for i in range(0, len(bit_encs), 8):
            out.write("    " + ", ".join(f"{{{o},{l}}}" for o, l in bit_encs[i:i + 8]) + ",\n")
        out.write("};\n\n")

        out.write("static const ir_ir_seg_t ir_ir_segs[] = {\n")
        for r in ir_segs:
            out.write(f"    {{{r[0]},{r[1]},{r[2]},{r[3]},{r[4]},{r[5]},{r[6]},{r[7]},{r[8]}u}},\n")
        out.write("};\n\n")

        out.write("static const ir_atom_slice_t ir_code_segs[] = {\n")
        for i in range(0, len(code_segs), 8):
            out.write("    " + ", ".join(f"{{{o},{l}}}" for o, l in code_segs[i:i + 8]) + ",\n")
        out.write("};\n\n")

        out.write("static const ir_seq_step_t ir_seq_steps[] = {\n")
        for i in range(0, len(seq_steps), 10):
            out.write("    " + ", ".join(f"{{{t},{s},{x}}}" for t, s, x in seq_steps[i:i + 10]) + ",\n")
        out.write("};\n\n")

        out.write("static const char ir_proto_names[] =\n")
        for n in name_pool:
            esc = n.replace("\\", "\\\\").replace('"', '\\"')
            out.write(f'    "{esc}\\0"\n')
        out.write(";\n\n")

        out.write("static const ir_proto_def_t ir_proto_table[] = {\n")
        for (name, carrier, so, sl, ro, rl, fo, fl), noff in zip(protos, name_offs):
            out.write(f"    {{{carrier}u,{noff},{so},{ro},{fo},{sl},{rl},{fl}}}, /* {name} */\n")
        out.write("};\n\n")
        out.write("#define IR_PROTO_TABLE_LEN (sizeof(ir_proto_table) / sizeof(ir_proto_table[0]))\n\n")
        out.write("#endif /* HARMONY_IR_PROTOCOLS_GEN_H */\n")

    print(f"Generated {out_path}: {len(protos)} protocols, {len(ir_segs)} IR segs, "
          f"{len(code_segs)} code segs, {len(atom_pool)} atoms, {len(bit_encs)} bit encs")


if __name__ == "__main__":
    main()
