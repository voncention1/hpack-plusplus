#ifndef HPACK_FRAMING_DECODER
#define HPACK_FRAMING_DECODER
#include <cstdint>
#include <cstring>
#include <deque>
#include <string>
#include <span>
#include <array>
#include <bit>
#include <string_view>
#include <vector>
#include <algorithm>
#include <optional>


#include "expected.hpp"

#include "huffman_table.hpp"
#include "bswap.hpp"


namespace hpack {
    static_assert(std::endian::native == std::endian::little ||
              std::endian::native == std::endian::big,
                "This HPACK implementation supports only little- and big-endian targets (for now, or not at all!)");
    /*
        according to RFC 7541 Section 4.1, dtable length calculation is done with the formula:
            len(name) + len(value) + OVERHEAD
        For OVERHEAD it is defined as 32 bytes (Huffman encoding excluded)
    */
    static constexpr uint8_t entry_overhead = 32;
    
    static constexpr uint8_t static_table_length = 61;
    
    enum class error { ok, truncated, integer_overflow, bad_index,
        bad_huffman, bad_size_update, bad_state,
        too_large, invalid_argument, invalid_header };
        
    struct entry { std::string name, value; };
    enum class indexing_policy : std::uint8_t {
        incremental, // 0x40, 6-bit prefix, insert into table
        none,        // 0x00, 4-bit prefix, don't insert
        never,       // 0x10, 4-bit prefix, don't insert
    };
    struct header { std::string name, value; bool never_index = false; indexing_policy index = indexing_policy::incremental; };

    // For why this is chosen as the shortest bits,
    // see https://www.rfc-editor.org/info/rfc7541/#appendix-B on len column.
    // If you don't bother opening RFC, see huffman_table.hpp
    // The shortest predefined bits is 5. The largest predefined bits is 30.
    inline static constexpr uint8_t shortest_bits = 5;
    inline static constexpr uint8_t largest_bits = 30;

    constexpr unsigned max_bits_root = 9;

    // Nothing to do with sanity check table
    constexpr static std::uint8_t continuation_flag = 0x80;  // 10000000 or (1 << 7 / 128) low 7 bits: data
    constexpr static std::uint8_t payload_mask      = 0x7F;  // 01111111 or 127 top bit: more bytes follow


    // How many name header and value we can hold.
    inline constexpr static std::size_t max_name_len  = 256;
    inline constexpr static std::size_t max_value_len = 65536;

    /* Sanity check table to implement HPACK compression/decompression

        Hex          First byte	        Field	                    prefix_bits
        0x80        1xxxxxxx	    indexed	                            7
        0x40        01xxxxxx	    literal, add to table	            6
        0x20        001xxxxx	    size update	                        5
        0x10        0001xxxx	    literal, never indexed	            4
        0x00        0000xxxx	    literal, not indexed	            4
        0x80        Hxxxxxxx	    string length (H = Huffman (1))	    7

    */
    inline constexpr static uint8_t field_indexed = 0x80;
    inline constexpr static uint8_t field_literal_table = 0x40;
    inline constexpr static uint8_t field_size_update = 0x20;
    inline constexpr static uint8_t field_literal_never_indexed = 0x10;
    inline constexpr static uint8_t field_literal_unindexed = 0x00;
    // String length byte, a separate context from the field types above
    inline constexpr static std::uint8_t string_huffman = 0x80;

    struct fast_table_entry { std::uint8_t sym, bits{}; };

    inline constexpr auto make_fast_table() noexcept {
        // default init: 512 slots (1 << 9) all 0 fast_table_entry::bits.
        // For me, 1 << 9 is big enough. 1 << 10 gives you 1024 slots. Choose whatever you find fit
        std::array<fast_table_entry, 1u << max_bits_root> table{};
        // 256 == EOS. 257 == Invalid. So 0-255 is valid.
        for(unsigned sym = 0; sym < 256; ++sym) {
            const auto [code, len] = huffman_table[sym];
            // length too big for the fast table, fallback to slow path
            if(len > max_bits_root) continue;
            const std::uint32_t base_index = code << (max_bits_root - len);
            for (std::uint32_t i = 0; i < (1u << (max_bits_root - len)); ++i) {
                // Index every possible combinations for 9 bits (your choice) long. Why?
                // Decoder stupid af so we don't trip em
                table[base_index | i] = {static_cast<std::uint8_t>(sym), static_cast<std::uint8_t>(len)};
            }
        }
        return table;
    }

    inline constexpr auto fast_lookup_table = make_fast_table();

    struct canonical_table {
        std::array<std::uint32_t, largest_bits + 1> first{};  // first code of this length (see huffman_table.hpp for code values)
        std::array<std::uint32_t, largest_bits + 1> limit{};  // one past last, left-aligned to 30 bits (EOS is 30 bits)
        std::array<std::uint16_t, largest_bits + 1> offset{}; // index in `symbols` where this length starts (calculation: offset[i] + (code - first[i]))
        std::array<std::uint16_t, huffman_table_length> symbols{}; // // symbol values, sorted by (code length, symbol)
    };
 
    inline constexpr auto make_canonical_table() noexcept {
        canonical_table t{};
        std::uint16_t pos = 0;
        std::uint32_t code = 0;
        for (unsigned len = 1; len <= largest_bits; ++len) {
            code <<= 1;
            t.first[len] = code;
            t.offset[len] = pos;
            // Sort the flattened table based on code length
            for (unsigned sym = 0; sym < huffman_table_length; ++sym) {
                if (huffman_table[sym].bits != len) continue;
                t.symbols[pos++] = static_cast<std::uint16_t>(sym);
                ++code;
            }
            t.limit[len] = code << (largest_bits - len);
        }
        return t;
    }

    inline constexpr auto canonical = make_canonical_table();

    // See if our generated table match from huffman_table.
    inline constexpr bool canonical_matches() noexcept {
        for (unsigned i = 0; i < huffman_table_length; ++i) {
            const unsigned sym = canonical.symbols[i];
            const unsigned len = huffman_table[sym].bits;
            if (canonical.first[len] + (i - canonical.offset[len]) != huffman_table[sym].code)
                return false;
        }
        return true;
    }
    static_assert(canonical_matches());

    /* See RFC 7541 Appendix A for static table lists (exactly 61) */
    inline const entry hpack_static_table[static_table_length] = {
        {":authority",""}, {":method","GET"}, {":method","POST"}, {":path","/"},
        {":path","/index.html"}, {":scheme","http"}, {":scheme","https"},
        {":status","200"}, {":status","204"}, {":status","206"},
        {":status","304"}, {":status","400"}, {":status","404"},
        {":status","500"}, {"accept-charset",""},
        {"accept-encoding","gzip, deflate"}, {"accept-language",""},
        {"accept-ranges",""}, {"accept",""}, {"access-control-allow-origin",""},
        {"age",""}, {"allow",""}, {"authorization",""}, {"cache-control",""},
        {"content-disposition",""}, {"content-encoding",""},
        {"content-language",""}, {"content-length",""}, {"content-location",""},
        {"content-range",""}, {"content-type",""}, {"cookie",""}, {"date",""},
        {"etag",""}, {"expect",""}, {"expires",""}, {"from",""}, {"host",""},
        {"if-match",""}, {"if-modified-since",""}, {"if-none-match",""},
        {"if-range",""}, {"if-unmodified-since",""}, {"last-modified",""},
        {"link",""}, {"location",""}, {"max-forwards",""},
        {"proxy-authenticate",""}, {"proxy-authorization",""}, {"range",""},
        {"referer",""}, {"refresh",""}, {"retry-after",""}, {"server",""},
        {"set-cookie",""}, {"strict-transport-security",""},
        {"transfer-encoding",""}, {"user-agent",""}, {"vary",""}, {"via",""},
        {"www-authenticate",""},
    };

    using bytes = std::span<const std::uint8_t>;

    /*
        =================================================================
        ||                                                             ||
        ||                      hpack_context                          ||
        ||                                                             ||
        =================================================================
    */
    class hpack_context {
        std::deque<entry> dtable;
        std::size_t dtable_size = 0;
        std::size_t hard_max_capacity;
        std::size_t max_capacity = 256;
    public:
        struct match {
            std::size_t index;  // HPACK index, 0 = not found
            bool value_matched; // false = only the name matched
        };

        inline const entry* at(std::size_t index) const {
            if(index == 0) return nullptr;
            if(index <= static_table_length) return &hpack_static_table[index - 1];
            index -= 62;
            return index < dtable.size() ? &dtable[index] : nullptr;
        }
        inline void insert(entry e) {
            const size_t entry_len = e.name.size() + e.value.size() + entry_overhead;
            /*
                RFC 7541 Section 4.4 says:
                "It is not an error to attempt to add an entry that is larger than the maximum size;
                an attempt to add an entry larger than the maximum size causes the table
                to be emptied of all existing entries and results in an empty table"
            */
            if(entry_len > max_capacity) {
                evict_to(0);
                return;
            }
            evict_to(max_capacity - entry_len);
            dtable.push_front(std::move(e));
            dtable_size += entry_len;
        }
        // ONLY set this after the server ACK your SETTINGS_HEADER_TABLE_SIZE
        /*
            Rules: Set this to peer's advertised size.
            For example:
                Client → Server (request), advertised_by(Server), SETTINGS::SETTINGS_HEADER_TABLE_SIZE(8192)
                encoder.set_hard_limit(8192);
                Server → Client (response), advertised_by(Client), SETTINGS::SETTINGS_HEADER_TABLE_SIZE(4096)
                decoder.set_hard_limit(4096);
        */
        inline error update_capacity(std::size_t new_size) {
            if (new_size > hard_max_capacity) return error::bad_size_update;
            max_capacity = new_size;
            evict_to(max_capacity);
            return error::ok;
        }

        inline auto max_cap() const noexcept {
            return max_capacity;
        }

        inline error set_hard_limit(std::size_t new_size) {
            hard_max_capacity = new_size;
            return error::ok;
        }
        // For encoder
        inline match find(std::string_view name, std::string_view value) const {
            match result{0, false};
        
            // returns true once a full match is found
            auto check = [&](const auto& entry, std::size_t index) {
                if (entry.name != name) return false;
                if (entry.value == value) {
                    result = {index, true};
                    return true;
                }
                if (result.index == 0) result = {index, false}; // keep first name match
                return false;
            };
        
            std::size_t index = 1;
            for (const auto& entry : hpack_static_table)
                if (check(entry, index++)) return result;
        
            for (const auto& entry : dtable)    // 62.., newest first
                if (check(entry, index++)) return result;
        
            return result;
        }

        // For decoder
        inline const entry* lookup(std::size_t index) const {
            if(index == 0) return nullptr;
            if(index <= 61) return &hpack_static_table[index - 1];
            index -= 62;
            return index < dtable.size() ? &dtable[index] : nullptr;
        }
    private:
        void evict_to(std::size_t limit) {
            while(!dtable.empty() && dtable_size > limit) {
                const entry &old = dtable.back();
                dtable_size -= old.name.size() + old.value.size() + entry_overhead;
                dtable.pop_back();
            }
        }
    };

    namespace primitives {
        /*
            =================================================================
            ||                                                             ||
            ||                      PRIMITIVES                             ||
            ||                                                             ||
            =================================================================
        
        */

        /*
            ========
            ENCODER
            ========
        */

        static inline error encode_int(
            std::vector<std::uint8_t> &out,
            std::uint64_t value,
            std::uint8_t prefix_bits,
            std::uint8_t flags = 0
        ) noexcept {
            if(prefix_bits == 0 || prefix_bits > 8)
                return error::invalid_argument;
            const uint32_t highest_prefix_num = static_cast<uint32_t>((1 << prefix_bits) - 1);
            // Wrong prefix (e.g. applying 0x40 with 7-bit prefix where it should've been 6)
            // See sanity check table
            if((flags & highest_prefix_num) != 0)
                return error::invalid_argument;

            if(value < highest_prefix_num) {
                out.push_back(static_cast<std::uint8_t>(flags | value));
                return error::ok;
            }
            // More than the highest possible bits on prefix, push this one first
            out.push_back(static_cast<std::uint8_t>(flags | highest_prefix_num));
            value -= highest_prefix_num;

            // 127 is fine, still in 7 bits range.
            while(value > payload_mask) {
                out.push_back(static_cast<std::uint8_t>((value & payload_mask) | continuation_flag));
                // Shift by 7 bits. (Payload)
                value >>= 7;
            }
            out.push_back(static_cast<std::uint8_t>(value));
            return error::ok;
        }
        static inline error encode_string(std::vector<std::uint8_t> &out, std::string_view str, bool use_huffman=false) noexcept {
            // TODO: Implement Huffman
            if(use_huffman)
                return error::invalid_argument;

            // Prefix bits choice made by RFC 7541 Section 5.2 that string uses prefix 7
            error get_result = encode_int(out, str.size(), 7, 0x00); // Non huffman
            out.insert(out.end(), str.begin(), str.end());
            return get_result;
        }
        
        /*
            ========
            DECODER
            ========
        */
        inline static Expected<uint32_t, error> decode_int(bytes& in, unsigned prefix_bits) {
            if(in.empty()) return Unexpected{error::truncated};
            if (prefix_bits == 0 || prefix_bits > 8)
                return Unexpected{error::invalid_argument};

            const uint32_t highest_prefix_num = static_cast<uint32_t>((1 << prefix_bits) - 1);
            // Shift by one, we just need to check the first byte whether it exceeds K
            uint32_t result = in[0] & highest_prefix_num;
            in = in.subspan(1);

            if(result < highest_prefix_num) {
                return result;
            }

            // Code valid? Neat, let's decode the integer!
            // Please use the sanity check table above to understand what the hell is going on here
            // Also: shift += 7 because we're only checking 7-bits at a time
            for(size_t shift = 0; !in.empty(); shift += 7) {
                const uint8_t byte = in[0];
                // pop one by one
                in = in.subspan(1);

                if(shift >= 32) {
                    return Unexpected{error::integer_overflow};
                }
                // We can't check overflow if we didn't use 64-bit integer.
                const uint64_t sum_of = result + (uint64_t((byte & payload_mask)) << shift);
                if(sum_of > UINT32_MAX) return Unexpected{error::integer_overflow};

                result = static_cast<uint32_t>(sum_of);
                if((byte & continuation_flag) == 0) return result;
            }
            return Unexpected{error::truncated};
        }

        inline static Expected<std::string, error> huffman_decode(bytes in, std::size_t max_len) {
            // Highest possible output length.
            std::string out(std::min(in.size() * 8 / shortest_bits, max_len), '\0');
            char *begin_dst = out.data();
            const char *end_dst = out.data() + out.size();

            const std::uint8_t *begin_src = in.data();
            const std::uint8_t *end_src = begin_src + in.size();

            std::uint64_t accessed = 0;
            unsigned accessed_len = 0;
        
            while(true) {
                // 56 -> We're extracting 8 bytes at once, but leave 1 bit (remember this is HPACK). So: 8 * 7 = 56
                // if you're extracting 16 bytes for SIMD or whatever, that's fine too.
                // For simplicity, I prefer 8 bytes.
                static constexpr uint8_t addition_len_leave_1bit = 56;

                // Refill 8 bytes at a time. At end: byte to byte.
                if((end_src - begin_src) >= 8) {
                    std::uint64_t word{};
                    std::memcpy(&word, begin_src, 8);
                    // For me, it's easier to decode in BE instead of LE.
                    // I used byteswap_c because it uses compiler intrinsics internally.
                    // If you prefer to use portable byteswap, use byteswap_s instead. (See bswap.hpp)
                    if constexpr (std::endian::native == std::endian::little) {
                        word = byteswap_c(word);
                    }
                    accessed |= word >> accessed_len;
                    
                    // accessed_len must stay below 64, because shifting a 64-bit value by 64
                    // (word >> accessed_len) is undefined behavior. So of the 8 bytes loaded,
                    // we count at most 7 (hence 56 bits, and 63 rather than 64 below). The
                    // uncounted byte is loaded again on the next refill.
                    begin_src += (63 - accessed_len) >> 3;
                    accessed_len |= addition_len_leave_1bit;
                } else {
                    while(accessed_len <= 56 && begin_src != end_src) {
                        accessed |= std::uint64_t(*begin_src++) << (addition_len_leave_1bit - accessed_len);
                        accessed_len += 8;
                    }
                }

                // Fast path: consume short codes while enough bits remain.

                // 64 - max_bits_root(9) -> Peek at most 9 bits.
                // Like array slicing: arr[1:9]. Since we converted into BE earlier,
                // MSB lands first before LSB
                fast_table_entry ft_entry = fast_lookup_table[accessed >> (64 - max_bits_root)];

                // our indexing check could have leading zeroes, so let's see if fast table has them validated
                // static_assert checked above, so our assumptions should work!
                // if bits are zero, we're screwed!!!11!!
                // Just kidding, it would go to the slow path (for those who loves to send custom headers).
                while (ft_entry.bits != 0 && ft_entry.bits <= accessed_len) {
                    if (begin_dst == end_dst) {
                        return Unexpected{error::too_large};
                    }

                    // Yeet the remaining bits, we already used them
                    *begin_dst++ = static_cast<char>(ft_entry.sym);
                    accessed <<= ft_entry.bits;
                    accessed_len -= ft_entry.bits;

                    if (accessed_len < largest_bits) {
                        break;
                    }
                    // zzzz, it's just next
                    ft_entry = fast_lookup_table[accessed >> (64 - max_bits_root)];
                }

                // We ain't done reading, but our len has emptied out, so refill first
                // Otherwise, we're done
                if (accessed_len < largest_bits && begin_src != end_src)
                    continue;
 
                if (accessed_len == 0)
                    break;


                // On fast path code, we may break at the earliest point of up to largest_bits size - 1
                // So, ft_entry COULD potentially be stale, so let's check what's in front
                ft_entry = fast_lookup_table[accessed >> (64 - max_bits_root)];
                if (ft_entry.bits != 0) {
                    // Padding or a cut-off code only? Yeah yeet this shit
                    // We ain't inserting padding nonsense, that would desync!
                    if (ft_entry.bits > accessed_len) break;
                    // No? Probably short code, so let's just loop back and refill
                    // You don't want half-constructed data aren't you?
                    continue;
                }
 
                // Slow path: code is longer than max_bits_root.
                // We're going to use the largest_bits possible in the predefined table
                // So we don't fuck around

                // Let's peek at what the byte offered us at the next 30 bits
                const auto window = static_cast<std::uint32_t>(accessed >> (64 - largest_bits));
                // Since we have ruled out that this is definitely longer than our 9-bit MSB, start at 10
                // I mean, it's pointless if you're reading 9 anyway lol
                unsigned len = max_bits_root + 1;
                // Ahem, okay back to business. Here, we will find the actual length of the header
                // Why use largest_bits (30) you may ask?
                // Well, "Okay, if it's below largest_bits, it's largest_bits, if not, it must be larger. If it's not too, I'm going home."
                while (len < largest_bits && window >= canonical.limit[len]) {
                    ++len;
                }

                // Because we always assume that len >= largest_bits
                // Vuln safety check so we don't overcheck 7-bit (that would cause negative integer!)
                // AND WE USED UNSIGNED INTEGER, YOU KNOW WHAT THAT DOES.
                if (len > accessed_len)
                    break;
 
                // O the sorted canonical Huffman table, what do you know?
                const std::uint32_t code = window >> (largest_bits - len);
                // Lookup the first beginning range length of the corresponding index code + offset
                // located in the Huffman table
                const unsigned sym = canonical.symbols[ canonical.offset[len] + (code - canonical.first[len]) ];

                // RFC 7541 Section 5.2:
                // "A Huffman-encoded string literal containing the EOS symbol MUST be treated as a decoding error."
                if (sym == 256) return Unexpected{error::bad_huffman}; // EOS
                if (begin_dst == end_dst) return Unexpected{error::too_large};

                // Feed before yeet
                *begin_dst++ = static_cast<char>(sym);
                accessed <<= len;
                accessed_len -= len;
            }
        
            /*
                First statement:
                    RFC 7541 Section 5.2 says
                    "A padding strictly longer
                    than 7 bits MUST be treated as a decoding error.  A padding not
                    corresponding to the most significant bits of the code for the EOS
                    symbol MUST be treated as a decoding error."
                    
                    Means:
                        Length must be less than 7 bits AND If you don't follow what MSB of EOS does, auto sus
                OR statement:
                // RFC 7541 Section 5.2:
                    An incomplete code at the end of encoded data is padding.
                    Padding MUST NOT exceed 7 bits and MUST correspond to the
                    most significant bits of the EOS symbol's Huffman code.

                    Since EOS consists of 30 consecutive 1-bits, valid padding
                    must consist entirely of 1-bits.
                    
                    How do we do that? We check the 1 << len padding (leftover bits) subtract 1.
                    What happens when you don't subtract them by one?
                    Surprise: int8_t don't give a shit. Remember they're literally ranged from
                    -128 to 127, so use uint8_t!.
                    Jokes aside, because:
                    We are checking all ones.
                    In binary, 128 (1 << 7) is 0b10000000 (0x80) and 64 (1 << 6) is 0b100 (0x40). Which will give false positive and security vuln!
                    We want end of hex to be F, like 0x7F and 0x3F, not zeroes!
                    Subtract by one, we got:
                    0b111 (what we wanted for 1 << 7, which is 0x7F and not 0x80!), 0b11 (for 1 << 6, which is 0x3F and not 0x40!)
                    And so on.
            */
            if (accessed_len > 7 || (accessed_len != 0 && (accessed >> (64 - accessed_len)) != (1u << accessed_len) - 1))
                return Unexpected{error::bad_huffman};
            out.resize(static_cast<std::size_t>(begin_dst - out.data()));
            return out;
        }

        inline static Expected<std::string, error> decode_string(bytes& in, std::size_t max_len) {
            if(in.empty()) return Unexpected{error::truncated};
            bool is_huffman = (in[0] & string_huffman) != 0;
            // + 7 -> Rounding them up so when max_len is not multiple by 8
            // Or just use ceil?
            const size_t max_encoded_size = is_huffman ? max_len / 8 * largest_bits + (max_len % 8 * largest_bits + 7) / 8 : max_len;

            auto result_integer_decode = decode_int(in, 7);

            if(!result_integer_decode)
                return Unexpected{result_integer_decode.error()};
            uint32_t len = *result_integer_decode;

            if(len > max_encoded_size)
                return Unexpected{error::too_large};
            if(len > in.size())
                return Unexpected{error::truncated};
            
            bytes data = in.first(len);
            in = in.subspan(len);

            if(is_huffman) {
                return huffman_decode(data, max_len);
            }

            return std::string(data.begin(), data.end());
        }
    };

    /*
        =================================================================
        ||                                                             ||
        ||                      hpack::encoder                         ||
        ||                                                             ||
        =================================================================
    */
    class encoder {
        std::optional<std::size_t> pending_min_;
        hpack_context ctx;
        /*
            =================================================================
            ||                                                             ||
            ||                      ENTRY POINTS                           ||
            ||                                                             ||
            =================================================================
        
        */

        inline void encode_field(const header &h_instance, std::vector<std::uint8_t>& out) {
            const hpack_context::match find_match = ctx.find(h_instance.name, h_instance.value);
            if(find_match.value_matched && h_instance.index != indexing_policy::never) {
                (void)primitives::encode_int(out, find_match.index, 7, field_indexed);
                return;
            }
            std::uint16_t prefix = 4;
            std::uint8_t flags = field_literal_unindexed;
            if(h_instance.index == indexing_policy::incremental) {
                prefix = 6;
                flags = field_literal_table;
            } else if(h_instance.index == indexing_policy::never) {
                flags = field_literal_never_indexed;
            }

            // Send the index data first on non-zero (represents indexing from static/dynamic table),
            // so index 0 = "Not on table, decode literals with name and value present"
            (void)primitives::encode_int(out, find_match.index, prefix, flags);

            if(find_match.index == 0) {
                (void)primitives::encode_string(out, h_instance.name);
            }
            (void)primitives::encode_string(out, h_instance.value);
            if(h_instance.index == indexing_policy::incremental) {
                ctx.insert({
                    .name = h_instance.name,
                    .value = h_instance.value
                });
            }
        }

        // call at the top of encode() to announce your choosen capacity to peer
        // set_limit(N) if you need to change the max_capacity
        inline void write_size_update(std::vector<std::uint8_t>& out) {
            if (!pending_min_) return;
            if (*pending_min_ < ctx.max_cap())
                primitives::encode_int(out, *pending_min_, 5, field_size_update);
            primitives::encode_int(out, ctx.max_cap(), 5, field_size_update);
            pending_min_.reset();
        }

        inline static bool is_valid(const header& h) {
            if (h.name.empty()) return false;

            for (unsigned char c : h.name)
                if (c <= 0x20 || c >= 0x7F || (c >= 'A' && c <= 'Z'))
                    return false;

            return h.value.find_first_of(std::string_view("\0\r\n", 3)) == std::string::npos;
        }

    public:
        inline error encode(std::span<const header> headers, std::vector<std::uint8_t>& out) {
            for (const auto& h : headers) {
                if (!is_valid(h))
                    return error::invalid_header;
            }

            // Idempotent call.
            write_size_update(out);
        
            for (const auto& h : headers)
                encode_field(h, out);
        
            return error::ok;
        }

        // REQUIRE ANNOUNCE: YES
        inline error on_peer_settings(std::size_t peer_limit) {
            if (auto e = ctx.set_hard_limit(peer_limit); e != error::ok)
                return e;

            const auto n = std::min(peer_limit, decltype(peer_limit){4096});
            if (n == ctx.max_cap()) return error::ok;

            pending_min_ = std::min(n, pending_min_.value_or(n));
            return ctx.update_capacity(n); // evicts
        }
    };

    /*
        =================================================================
        ||                                                             ||
        ||                      hpack::decoder                         ||
        ||                                                             ||
        =================================================================
    */
    class decoder {
        hpack_context ctx;
        bool bad = false;

        // Representations
        inline error decode_indexed(bytes& in, std::vector<header>& out) {
            auto get_index = primitives::decode_int(in, 7);
            if(!get_index) return get_index.error();
            const entry *found = ctx.lookup(*get_index);
            if(!found) return error::bad_index;
            out.push_back({
                .name = found->name,
                .value = found->value,
                .never_index = false
            });
            return error::ok;
        }
        inline error decode_literal(
            bytes& in, unsigned prefix_bits,
            bool add_to_table, bool never_index, std::vector<header>& out
        ) {
            auto get_index_expect = primitives::decode_int(in, prefix_bits);
            if(!get_index_expect) return get_index_expect.error();
            uint32_t index = *get_index_expect;

            entry e_new;

            if(index == 0) {
                auto get_name = primitives::decode_string(in, max_name_len);
                if(!get_name) return get_name.error();
                e_new.name = std::move(*get_name);
            } else {
                const entry *found = ctx.lookup(index);
                if(!found) return error::bad_index;
                e_new.name = found->name;
            }

            auto get_value = primitives::decode_string(in, max_value_len);
            if(!get_value) return get_value.error();
            e_new.value = std::move(*get_value);
            out.push_back({
                .name = e_new.name,
                .value = e_new.value,
                .never_index = never_index,
            });
            if(add_to_table) {
                ctx.insert(std::move(e_new));
            }
            return error::ok;
        }
        
    public:
        // Entry point
        inline error decode(bytes block, std::vector<header>& out) {
            if (bad) return error::bad_state;

            bool seen_header = false;

            while (!block.empty()) {
                const std::uint8_t first = block[0];
                error e = error::ok;

                if (first & field_indexed) {
                    e = decode_indexed(block, out);
                    seen_header = true;
                } else if (first & field_literal_table) {
                    e = decode_literal(block, 6, true, false, out);
                    seen_header = true;
                } else if (first & field_size_update) {
                    if (seen_header) {
                        e = error::bad_size_update;
                    } else if (auto size = primitives::decode_int(block, 5)) {
                        e = ctx.update_capacity(*size);
                    } else {
                        e = size.error();
                    }
                } else if (first & field_literal_never_indexed) {
                    e = decode_literal(block, 4, false, true, out);
                    seen_header = true;
                } else {                            // 0000xxxx
                    e = decode_literal(block, 4, false, false, out);
                    seen_header = true;
                }

                if (e != error::ok) {
                    bad = true;
                    return e;
                }
            }
            return error::ok;
        }
        
        // Only after server ACK
        inline error set_hard_limit(size_t nlen) noexcept {
            return ctx.set_hard_limit(nlen);
        }
    };
}

#endif /* HPACK_FRAMING_DECODER */