# HPACK++
Header-only C++20 implementation of HPACK.

It's a from-scratch implementation attempt for me to understand HPACK.

Feel free to use it.

## License
Boost Software License.

## Usage
copy `hpack.hpp`, `huffman_table.hpp` and `expected.hpp`

```cpp
#include "hpack.hpp"
#include <cstdio>

int main() {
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
        assert(dec.dtable_size == sizes[i]);
        for (const auto& h : out)
            std::printf("%s: %s\n", h.name.c_str(), h.value.c_str());
        std::puts("");
    }
    std::puts("all tests passed");
    return 0;
}
```