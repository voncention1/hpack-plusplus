# HPACK++
Header-only C++20 implementation of HPACK.

It's a from-scratch implementation attempt for me to understand HPACK.

Feel free to use it.

## License
Boost Software License.

## Usage
copy `hpack.hpp`, `huffman_table.hpp` and `expected.hpp`

```cpp
#include "hpack_o.hpp"
#include <cstdio>
#include <cassert>
// #include <algorithm> // ranges::equal

std::size_t table_size(const std::vector<hpack::header>& table) {
    std::size_t n = 0;
    for (const auto& h : table)
        n += h.name.size() + h.value.size() + 32;
    return n;
}
std::vector<std::uint8_t> hex(const std::string& s) {
    std::vector<std::uint8_t> d;
    for (std::size_t i = 0; i < s.size(); i += 2)
        d.push_back(static_cast<std::uint8_t>(
            std::stoul(s.substr(i, 2), nullptr, 16)));
    return d;
}

std::vector<hpack::header> read_table(hpack::decoder probe) {
    std::vector<hpack::header> table;
    for (unsigned index = 62;; ++index) {   // 1..61 is the static table
        assert(index < 255);                // limit of the encoding below
        char buf[5];
        if (index < 127)
            std::snprintf(buf, sizeof buf, "%02x", 0x80u | index);
        else
            std::snprintf(buf, sizeof buf, "ff%02x", index - 127);

        const std::vector<std::uint8_t> block = hex(buf);
        const auto e = probe.decode(block, table);
        if (e == hpack::error::bad_index)
            return table;                   // walked off the end
        assert(e == hpack::error::ok);
    }
}

int main() {
    hpack::decoder dec;
    hpack::encoder enc;

    std::vector<std::vector<std::uint8_t>> encoded_blocks;
    std::vector<std::uint8_t> encoded_once;
    const std::vector<std::vector<hpack::header>> requests = {
        {
            {.name = ":method",    .value = "GET"},
            {.name = ":scheme",    .value = "http"},
            {.name = ":path",      .value = "/"},
            {.name = ":authority", .value = "www.example.com"},
        },
        {
            {.name = ":method",       .value = "GET"},
            {.name = ":scheme",       .value = "http"},
            {.name = ":path",         .value = "/"},
            {.name = ":authority",    .value = "www.example.com"},
            {.name = "cache-control", .value = "no-cache"},
        },
        {
            {.name = ":method",    .value = "GET"},
            {.name = ":scheme",    .value = "https"},
            {.name = ":path",      .value = "/index.html"},
            {.name = ":authority", .value = "www.example.com"},
            {.name = "custom-key", .value = "custom-value"},
        },
    };
    const std::vector<std::string> on_wire_bytes = {
        "828684418cf1e3c2e5f23a6ba0ab90f4ff",
        "828684be5886a8eb10649cbf",
        "828785bf408825a849e95ba97d7f8925a849e95bb8e8b4bf",
    };
    
    const std::size_t expected_sizes[] = {57, 110, 164};

    for (std::size_t i = 0; i < requests.size(); ++i) {
        std::vector<std::uint8_t> block;
        const auto e_enc = enc.encode(requests[i], block);
        assert(e_enc == hpack::error::ok);
        // Huffman only, not yet supported.
        // const auto expected = hex(on_wire_bytes[i]);
        // if (!std::ranges::equal(block, expected)) {
        //     std::printf("block %zu\n got:      ", i + 1);
        //     for (unsigned byte : block) std::printf("%02x", byte);
        //     std::printf("\n expected: ");
        //     for (unsigned byte : expected) std::printf("%02x", byte);
        //     std::puts("");
        // }

        std::vector<hpack::header> out;
        const auto e_dec = dec.decode(block, out);
        assert(e_dec == hpack::error::ok);

        assert(out.size() == requests[i].size());
        for (std::size_t j = 0; j < out.size(); ++j) {
            assert(out[j].name == requests[i][j].name);
            assert(out[j].value == requests[i][j].value);
            std::printf("%s: %s\n", out[j].name.c_str(), out[j].value.c_str());
        }

        assert(table_size(read_table(dec)) == expected_sizes[i]);
        std::puts("");
    }
    std::puts("all tests passed");
    return 0;
}
```