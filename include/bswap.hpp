#ifndef BSWAP_UTIL_DEFINED
#define BSWAP_UTIL_DEFINED

#include <concepts>
#include <cstdint>
#include <type_traits>

#if defined(_MSC_VER)
#include <cstdlib> // _byteswap_*
#endif

// non-portable
template <std::integral T>
[[nodiscard]] constexpr T byteswap_c(T value) noexcept {
    if (std::is_constant_evaluated()) {
        if constexpr (sizeof(T) == 1) {
            return value;
        } else if constexpr (sizeof(T) == 2) {
            auto v = static_cast<uint16_t>(value);
            return static_cast<T>((v << 8) | (v >> 8));
        } else if constexpr (sizeof(T) == 4) {
            auto v = static_cast<uint32_t>(value);
            return static_cast<T>(
                ((v & 0x000000FFu) << 24) |
                ((v & 0x0000FF00u) << 8)  |
                ((v & 0x00FF0000u) >> 8)  |
                ((v & 0xFF000000u) >> 24)
            );
        } else if constexpr (sizeof(T) == 8) {
            auto v = static_cast<uint64_t>(value);
            return static_cast<T>(
                ((v & 0x00000000000000FFull) << 56) |
                ((v & 0x000000000000FF00ull) << 40) |
                ((v & 0x0000000000FF0000ull) << 24) |
                ((v & 0x00000000FF000000ull) << 8)  |
                ((v & 0x000000FF00000000ull) >> 8)  |
                ((v & 0x0000FF0000000000ull) >> 24) |
                ((v & 0x00FF000000000000ull) >> 40) |
                ((v & 0xFF00000000000000ull) >> 56)
            );
        }
    }

    // Use compiler-specific bswap optimization intrinsics
    if constexpr (sizeof(T) == 1) {
        return value;
    } else if constexpr (sizeof(T) == 2) {
#if defined(_MSC_VER)
        return static_cast<T>(_byteswap_ushort(static_cast<uint16_t>(value)));
#else
        return static_cast<T>(__builtin_bswap16(static_cast<uint16_t>(value)));
#endif
    } else if constexpr (sizeof(T) == 4) {
#if defined(_MSC_VER)
        return static_cast<T>(_byteswap_ulong(static_cast<uint32_t>(value)));
#else
        return static_cast<T>(__builtin_bswap32(static_cast<uint32_t>(value)));
#endif
    } else if constexpr (sizeof(T) == 8) {
#if defined(_MSC_VER)
        return static_cast<T>(_byteswap_uint64(static_cast<uint64_t>(value)));
#else
        return static_cast<T>(__builtin_bswap64(static_cast<uint64_t>(value)));
#endif
    }

}

// Simple bswap
template <std::integral T>
[[nodiscard]] constexpr T byteswap_s(T value) noexcept {
    using U = std::make_unsigned_t<T>;

    U v = static_cast<U>(value);
    U result = 0;

    for (std::size_t i = 0; i < sizeof(T); ++i) {
        result = static_cast<U>(
            (result << 8) | (v & 0xFF)
        );
        v >>= 8;
    }

    return static_cast<T>(result);
}

#endif /* BSWAP_UTIL_DEFINED */