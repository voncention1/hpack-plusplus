#if defined(__clang__) && !defined(__apple_build_version__)
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>
#include <hpack_o.hpp>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    hpack::decoder dec;                 // fresh each run, so crashes reproduce
    dec.max_capacity = 4096;
    hpack::bytes in(data, size);

    // Split into several blocks: [length][block][length][block]...
    while (!in.empty()) {
        const std::size_t n = std::min<std::size_t>(in[0], in.size() - 1);
        const std::vector<std::uint8_t> block(in.begin() + 1, in.begin() + 1 + n);
        in = in.subspan(1 + n);

        std::vector<hpack::header> out;
        const auto e = dec.decode(block, out);

        if (dec.dtable_size > dec.max_capacity) std::abort();   // invariant
        if (e != hpack::error::ok) break;
    }
    return 0;
}
#else
#error "Non clang (and some Apple Clang) didn't have libFuzzer."
#endif