# gen_huffman.py
import re
import urllib.request

url = "https://www.rfc-editor.org/rfc/rfc7541.txt"
text = urllib.request.urlopen(url).read().decode()

row = re.compile(r"\(\s*(\d+)\)\s+\|[01|]+\s+([0-9a-f]+)\s+\[\s*(\d+)\]")
rows = row.findall(text)
assert [int(r[0]) for r in rows] == list(range(257))

with open("huffman_table.hpp", "w") as f:
    f.write("#pragma once\n#include <cstdint>\n")
    f.write("static constexpr std::size_t huffman_table_length = 257;\n\n")
    f.write("namespace hpack {\n")
    f.write("struct huffman_code { std::uint32_t code; std::uint8_t bits; };\n")
    f.write("inline constexpr huffman_code huffman_table[huffman_table_length] = {\n")
    for _, code, bits in rows:
        f.write(f"    {{0x{code}, {bits}}},\n")
    f.write("};\n}\n")