import os

out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "app", "src", "main", "cpp", "midi_cjk_tables.h")


def build(lead_ranges, codec):
    arr = [0xFFFF] * (0x100 * 256)
    count = 0
    for lo, hi in lead_ranges:
        for lead in range(lo, hi + 1):
            for trail in range(0x40, 0xFF):
                if trail == 0x7F:
                    continue
                try:
                    ch = bytes([lead, trail]).decode(codec)
                except UnicodeDecodeError:
                    continue
                if len(ch) == 1 and ord(ch) <= 0xFFFF:
                    idx = (lead - 0x81) * 256 + trail
                    if 0 <= idx < len(arr):
                        arr[idx] = ord(ch)
                        count += 1
    return arr, count


sjis, ns = build([(0x81, 0x9F), (0xE0, 0xFC)], "shift_jis")
gbk, ng = build([(0x81, 0xFE)], "gb18030")
for c in range(0xA1, 0xE0):
    sjis[(c - 0x81) * 256] = 0xFF61 + (c - 0xA1)

with open(out, "w", encoding="ascii") as f:
    f.write("/* Auto-generated Shift-JIS / GB18030 -> Unicode BMP tables for MIDI title decoding. */\n")
    f.write("#pragma once\n#include <stdint.h>\n\n")
    for label, arr, n in [("MIDI_SJIS_TO_UNI", sjis, ns), ("MIDI_GBK_TO_UNI", gbk, ng)]:
        f.write("/* %d mapped entries */\nstatic const uint16_t %s[%d] = {\n" % (n, label, len(arr)))
        for i in range(0, len(arr), 16):
            f.write("  " + ",".join("0x%04X" % v for v in arr[i:i + 16]) + ",\n")
        f.write("};\n\n")

print("sjis entries", ns, "gbk entries", ng, "size KB", round(os.path.getsize(out) / 1024, 1))
