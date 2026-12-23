# Builds assets/emoji/twemoji.pack: the Twemoji pictures (72 x 72 PNG) and their names in one file that Horizon embeds.
#
#   py build_pack.py <folder of Twemoji 72x72 PNG> <emoji-test.txt of Unicode, or - for stdin> <output pack>
#
# Pictures: Twemoji 17.0.3, https://github.com/jdecked/twemoji, CC-BY 4.0 (see LICENSE-GRAPHICS beside the pack).
# Names, groups and order: Unicode emoji-test.txt. Skin-tone variants are left out: the default picture stands for them.
#
# File: "PGNEMOJI1\n", four bytes (little endian) giving the length of the index, the index (JSON, UTF-8), the pictures.
# Index: {"v":1,"source":..,"groups":[name..],"e":[[text, group, name, offset, length, [other spellings..]]..]}
# with offsets counted from the first byte after the index.
import json, os, struct, sys

TONES = {0x1F3FB, 0x1F3FC, 0x1F3FD, 0x1F3FE, 0x1F3FF}


def main(folder, listing, output):
    pictures = {name[:-4] for name in os.listdir(folder) if name.endswith(".png")}
    text = sys.stdin.buffer.read().decode("utf-8") if listing == "-" else open(listing, encoding="utf-8").read()
    groups, entries, by_file, blobs, offset, group = [], [], {}, [], 0, None
    for line in text.splitlines():
        if line.startswith("# group:"):
            group = line.split(":", 1)[1].strip()
            continue
        if not line or line[0] == "#" or ";" not in line:
            continue
        points = [int(point, 16) for point in line.split(";")[0].split()]
        status = line.split(";")[1].split("#")[0].strip()
        if any(point in TONES for point in points) or status == "component":
            continue
        spelling = "".join(chr(point) for point in points)
        plain = "-".join("%x" % point for point in points if point != 0xFE0F)
        full = "-".join("%x" % point for point in points)
        file = full if full in pictures else plain if plain in pictures else None
        if not file:
            continue
        if file in by_file:
            # Another spelling of a picture already listed. One written without its picture mark is kept only where plain
            # text never means it: "#", digits, (c), (r), TM and the arrows stay text.
            if status == "minimally-qualified" or (status == "unqualified" and points[0] >= 0x231A):
                by_file[file][5].append(spelling)
            continue
        if status != "fully-qualified":
            continue
        if group not in groups:
            groups.append(group)
        name = line.split("#", 1)[1].strip().split(" ", 2)[-1]
        data = open(os.path.join(folder, file + ".png"), "rb").read()
        entry = [spelling, groups.index(group), name, offset, len(data), []]
        entries.append(entry)
        by_file[file] = entry
        blobs.append(data)
        offset += len(data)
    index = json.dumps({"v": 1, "source": "Twemoji 17.0.3, CC-BY 4.0, https://github.com/jdecked/twemoji",
                        "groups": groups, "e": entries}, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    with open(output, "wb") as out:
        out.write(b"PGNEMOJI1\n" + struct.pack("<I", len(index)) + index + b"".join(blobs))
    print(len(entries), "pictures,", sum(len(e[5]) for e in entries), "other spellings,", len(groups), "groups,",
          len(index), "bytes of index,", os.path.getsize(output), "bytes in all")


if __name__ == "__main__":
    main(*sys.argv[1:4])
