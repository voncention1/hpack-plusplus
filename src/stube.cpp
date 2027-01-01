#include <cassert>
#include <cstdio>
#include <vector>
#include <cstdint>
#include <hpack_o.hpp>

using bytes = std::vector<std::uint8_t>;

void check_int(std::uint64_t value, unsigned prefix, std::uint8_t flags,
           const bytes& expected)
{
    bytes out;
    hpack::encoder enc;
    hpack::primitives::encode_int(out, value, prefix, flags);
    assert(out == expected);
}

void check_str(std::string_view value, const bytes &expected) {
    bytes out;
    hpack::encoder enc;
    hpack::primitives::encode_string(out, value);
    assert(out == expected);
}

int main()
{
    // RFC 7541 C.1
    check_int(10,   5, 0x00, {0x0A});
    check_int(1337, 5, 0x00, {0x1F, 0x9A, 0x0A});
    check_int(42,   8, 0x00, {0x2A});
    // flags
    check_int(2,    7, 0x80, {0x82});
    check_int(1337, 5, 0x20, {0x3F, 0x9A, 0x0A});
    // boundaries
    check_int(0,    5, 0x00, {0x00});
    check_int(30,   5, 0x00, {0x1E});
    check_int(31,   5, 0x00, {0x1F, 0x00});
    check_int(158,  5, 0x00, {0x1F, 0x7F});
    check_int(159,  5, 0x00, {0x1F, 0x80, 0x01});
    check_int(255,  8, 0x00, {0xFF, 0x00});
    std::puts("all encode_integer tests passed");
    check_str("", {0x00});
    check_str("custom-key", {
        0x0A, 0x63, 0x75, 0x73, 0x74, 0x6F, 0x6D, 0x2D, 0x6B, 0x65, 0x79
    });
    bytes expected{0x7F, 0x49};               // length 200
    expected.insert(expected.end(), 200, 'a');
    check_str(std::string(200, 'a'), expected);
    std::puts("all encode_string tests passed");
}