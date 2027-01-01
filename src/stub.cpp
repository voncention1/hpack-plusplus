#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include <hpack_o.hpp>

using data = std::vector<std::uint8_t>;

void ok_dint(data d, unsigned prefix, std::uint32_t expected) {
    hpack::bytes in(d);
    auto r = hpack::primitives::decode_int(in, prefix);
    assert(r);
    assert(*r == expected);
    assert(in.empty());  // consumed every byte
}

void fails_dint(data d, unsigned prefix, hpack::error expected) {
    hpack::bytes in(d);
    auto r = hpack::primitives::decode_int(in, prefix);
    assert(!r);
    assert(r.error() == expected);
}

void ok_huff(data d, const std::string& expected) {
    auto r = hpack::primitives::huffman_decode(d, expected.size());  // exact limit
    assert(r);
    assert(*r == expected);
}

void fails_huff(data d, hpack::error expected, std::size_t max_len = 100) {
    auto r = hpack::primitives::huffman_decode(d, max_len);
    assert(!r);
    assert(r.error() == expected);
}

void ok_str(data d, const std::string& expected, std::size_t left = 0) {
    hpack::bytes in(d);
    auto r = hpack::primitives::decode_string(in, 100);
    assert(r);
    assert(*r == expected);
    assert(in.size() == left);
}

void fails_str(data d, hpack::error expected, std::size_t max_len = 100) {
    hpack::bytes in(d);
    auto r = hpack::primitives::decode_string(in, max_len);
    assert(!r);
    assert(r.error() == expected);
}

data hex(const std::string& s) {
    data d;
    for (std::size_t i = 0; i < s.size(); i += 2)
        d.push_back(static_cast<std::uint8_t>(
            std::stoul(s.substr(i, 2), nullptr, 16)));
    return d;
}

// Reads the dynamic table through the public API.
// Takes a copy, so the real decoder is never touched.
std::vector<hpack::header> read_table(hpack::decoder probe) {
    std::vector<hpack::header> table;
    for (unsigned index = 62;; ++index) {   // 1..61 is the static table
        assert(index < 255);                // limit of the encoding below
        char buf[5];
        if (index < 127)
            std::snprintf(buf, sizeof buf, "%02x", 0x80u | index);
        else
            std::snprintf(buf, sizeof buf, "ff%02x", index - 127);

        const data block = hex(buf);
        const auto e = probe.decode(block, table);
        if (e == hpack::error::bad_index)
            return table;                   // walked off the end
        assert(e == hpack::error::ok);
    }
}

std::size_t table_size(const std::vector<hpack::header>& table) {
    std::size_t n = 0;
    for (const auto& h : table)
        n += h.name.size() + h.value.size() + 32;
    return n;
}


std::string size_update(std::size_t n) {
    char buf[3];
    const auto put = [&](std::size_t byte) {
        std::snprintf(buf, sizeof buf, "%02x", static_cast<unsigned>(byte));
        return std::string(buf);
    };
    if (n < 31) return put(0x20 | n);
    std::string s = put(0x3f);
    for (n -= 31; n >= 128; n /= 128)
        s += put(0x80 | (n % 128));
    return s + put(n);
}

void run(std::size_t capacity, const std::vector<std::string>& blocks,
         const std::vector<std::size_t>& sizes) {
    hpack::decoder dec;
    const auto limit = dec.set_hard_limit(capacity);
    assert(limit == hpack::error::ok);

    for (std::size_t i = 0; i < blocks.size(); ++i) {
        std::vector<hpack::header> out;
        // The RFC examples assume the capacity is already in effect,
        // so signal it at the start of the first block.
        const data block = hex((i == 0 ? size_update(capacity) : "") + blocks[i]);
        const auto e = dec.decode(block, out);
        assert(e == hpack::error::ok);

        const auto table = read_table(dec);
        const auto size = table_size(table);
        if (size != sizes[i]) {
            std::printf("capacity %zu, block %zu: got %zu, expected %zu\n",
                        capacity, i + 1, size, sizes[i]);
            for (const auto& h : out)
                std::printf("  header %s: %s\n", h.name.c_str(), h.value.c_str());
            for (const auto& t : table)
                std::printf("  table  %s: %s\n", t.name.c_str(), t.value.c_str());
        }
        assert(size == sizes[i]);

        for (const auto& h : out)
            std::printf("%s: %s\n", h.name.c_str(), h.value.c_str());
        std::puts("");
    }
}

int main() {
    using hpack::error;

    ok_dint({0x0a}, 5, 10);
    ok_dint({0x1f, 0x9a, 0x0a}, 5, 1337);
    ok_dint({0x2a}, 8, 42);
    ok_dint({0x82}, 7, 2);              // top bit ignored
    ok_dint({0x1f, 0x00}, 5, 31);       // exactly k
    ok_dint({0x1f, 0xe0, 0xff, 0xff, 0xff, 0x0f}, 5, UINT32_MAX);

    fails_dint({}, 5, error::truncated);
    fails_dint({0x1f}, 5, error::truncated);
    fails_dint({0x1f, 0x9a}, 5, error::truncated);
    fails_dint({0x1f, 0xff, 0xff, 0xff, 0xff, 0x7f}, 5, error::integer_overflow);
    fails_dint({0x1f, 0x80, 0x80, 0x80, 0x80, 0x80, 0x00}, 5,
               error::integer_overflow);

    const data www = {0xf1, 0xe3, 0xc2, 0xe5, 0xf2, 0x3a,
                      0x6b, 0xa0, 0xab, 0x90, 0xf4, 0xff};

    // Vectors from RFC 7541 Appendix C
    ok_huff(www, "www.example.com");
    ok_huff({0xa8, 0xeb, 0x10, 0x64, 0x9c, 0xbf}, "no-cache");
    ok_huff({0x25, 0xa8, 0x49, 0xe9, 0x5b, 0xa9, 0x7d, 0x7f}, "custom-key");
    ok_huff({0x64, 0x02}, "302");
    ok_huff({0xae, 0xc3, 0x77, 0x1a, 0x4b}, "private");

    ok_huff({}, "");
    ok_huff({0x1f}, "a");                              // 00011 + 111 padding
    ok_huff({0xff, 0xaf}, "#");                                  // 12 bits
    ok_huff({0xff, 0xc7}, std::string(1, '\0'));                 // 13 bits
    ok_huff({0xff, 0xfd}, "{");                                  // 15 bits
    ok_huff({0xff, 0xff, 0xff, 0xf3}, "\n");                     // 30 bits

    fails_huff({0x18}, error::bad_huffman);            // zero padding
    fails_huff({0xff}, error::bad_huffman);            // 8 bits of padding
    fails_huff({0x1f, 0xff}, error::bad_huffman);      // padding too long
    fails_huff({0xff, 0xff, 0xff, 0xff}, error::bad_huffman);  // EOS
    fails_huff(www, error::too_large, 14);

    ok_str({0x00}, "");
    ok_str({0x03, 'a', 'b', 'c'}, "abc");
    ok_str({0x01, 'a', 'x', 'y'}, "a", 2);             // leaves the rest

    data huff_www = {0x8c};                            // Huffman, length 12
    huff_www.insert(huff_www.end(), www.begin(), www.end());
    ok_str(huff_www, "www.example.com");

    fails_str({}, error::truncated);
    fails_str({0x03, 'a', 'b'}, error::truncated);
    fails_str({0x7f}, error::truncated);               // unfinished length
    fails_str({0x03, 'a', 'b', 'c'}, error::too_large, 2);
    fails_str(huff_www, error::too_large, 14);         // decoded size over limit

    // C.4: requests with Huffman
    run(4096, {
        "828684418cf1e3c2e5f23a6ba0ab90f4ff",
        "828684be5886a8eb10649cbf",
        "828785bf408825a849e95ba97d7f8925a849e95bb8e8b4bf",
    }, {57, 110, 164});

    // C.6: responses with Huffman and eviction
    run(256, {
        "488264025885aec3771a4b6196d07abe941054d444a8200595040b8166"
        "e082a62d1bff6e919d29ad171863c78f0b97c8e9ae82ae43d3",
        "4883640effc1c0bf",
        "88c16196d07abe941054d444a8200595040b8166e084a62d1bffc05a83"
        "9bd9ab77ad94e7821dd7f2e6c7b335dfdfcd5b3960d5af27087f3672c1"
        "ab270fb5291f9587316065c003ed4ee5b1063d5007",
    }, {222, 222, 215});

    std::vector<hpack::header> out;
    hpack::decoder dec;
    const std::vector<std::vector<std::uint8_t>> blocks = {
        {0x82,0x86,0x84,0x41,0x0f,0x77,0x77,0x77,0x2e,0x65,0x78,0x61,0x6d,0x70,
         0x6c,0x65,0x2e,0x63,0x6f,0x6d},
        {0x82,0x86,0x84,0xbe,0x58,0x08,0x6e,0x6f,0x2d,0x63,0x61,0x63,0x68,0x65},
        {0x82,0x87,0x85,0xbf,0x40,0x0a,0x63,0x75,0x73,0x74,0x6f,0x6d,0x2d,0x6b,
         0x65,0x79,0x0c,0x63,0x75,0x73,0x74,0x6f,0x6d,0x2d,0x76,0x61,0x6c,0x75,0x65},
    };
    const std::size_t sizes[] = {57, 110, 164};

    for (std::size_t i = 0; i < blocks.size(); ++i) {
        std::vector<hpack::header> out;
        const auto e = dec.decode(blocks[i], out);
        assert(e == hpack::error::ok);
        assert(table_size(read_table(dec)) == sizes[i]);
        for (const auto& h : out)
            std::printf("%s: %s\n", h.name.c_str(), h.value.c_str());
        std::puts("");
    }
    std::puts("all tests passed");
}