#ifndef HPACK_FRAMING_DECODER
#define HPACK_FRAMING_DECODER
#include <cstdint>
#include <deque>
#include <string>
#include <span>

#include "expected.hpp"

#include "huffman_table.hpp"

namespace hpack {
    static constexpr uint8_t static_table_len = 61;
    /*
        according to RFC 7541 Section 4.1, dtable length calculation is done with the formula:
        len(name) + len(value) + OVERHEAD
        For OVERHEAD it is defined as 32 bytes (Huffman encoding excluded)
    */
    static constexpr uint8_t entry_overhead = 32;

    static constexpr uint8_t static_table_length = 61;

    enum class error { ok, truncated, integer_overflow, bad_index,
                       bad_huffman, bad_size_update, bad_state,
                        too_large, invalid_argument };

    struct entry { std::string name, value; };
    struct header { std::string name, value; bool never_index = false; };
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
    struct decoder {
        std::deque<entry> dtable;
        std::size_t dtable_size = 0;
        std::size_t hard_max_capacity = 4096;
        std::size_t max_capacity = 256;
        bool bad = false;


        // See sanity check table below (payload_mask = continuation_flag - 1)
        constexpr static std::uint8_t continuation_flag = 0x80;  // 10000000 or (1 << 7 / 128). Sending CONTINUATION flag to client/server
        constexpr static std::uint8_t payload_mask      = 0x7F;  // 01111111 or 127


        // How many name header and value we can hold.
        inline constexpr static std::size_t max_name_len  = 256;
        inline constexpr static std::size_t max_value_len = 65536;

        /* Sanity check table to implement the int decoder

            Hex          First byte	        Field	                    prefix_bits
            0x80        1xxxxxxx	    indexed	                            7
            0x40        01xxxxxx	    literal, add to table	            6
            0x20        001xxxxx	    size update	                        5
            0x10        0001xxxx	    literal, never indexed	            4
            anyh        0000xxxx	    literal, not indexed	            4
            0x80        Hxxxxxxx	    string length (H = Huffman (1))	    7

        */
        inline constexpr static uint8_t field_indexed = 0x80;
        inline constexpr static uint8_t field_literal_table = 0x40;
        inline constexpr static uint8_t field_size_update = 0x20;
        inline constexpr static uint8_t field_literal_never_indexed = 0x10;
        /* const static uint8_t field_literal_unindexed = anything, really.; */


        // Primitives
        static Expected<uint32_t, error> decode_int(bytes& in, unsigned prefix_bits) {
            if(in.empty()) return Unexpected{error::truncated};
            if (prefix_bits == 0 || prefix_bits > 8)
                return Unexpected{error::invalid_argument};

            const uint32_t highest_prefix_num = static_cast<uint8_t>((1 << prefix_bits) - 1);
            uint32_t result = in[0] & highest_prefix_num;
            // Shift by one, we just need to check the byte
            in = in.subspan(1);

            if(result < highest_prefix_num) {
                return result;
            }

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

        static Expected<std::string, error> decode_string(bytes& in, std::size_t max_len) {
            if(in.empty()) return Unexpected{error::truncated};
            bool is_huffman = (in[0] & continuation_flag) != 0;

            auto result_integer_decode = decode_int(in, 7);

            if(!result_integer_decode)
                return Unexpected{result_integer_decode.error()};
            uint32_t len = *result_integer_decode;

            if(len > in.size())
                return Unexpected{error::truncated};
            if(len > max_len)
                return Unexpected{error::too_large};
            
            bytes data = in.first(len);
            in = in.subspan(len);

            if(is_huffman) {
                return huffman_decode(data, max_len);
            }

            return std::string(data.begin(), data.end());
        }

        static Expected<std::string, error> huffman_decode(bytes in, std::size_t max_len) {
            std::string out;
            std::uint32_t code = 0;
            unsigned len = 0;
        
            for (std::uint8_t byte : in) {
                for (int i = 7; i >= 0; --i) {
                    code = (code << 1) | ((byte >> i) & 1u);
                    ++len;
                
                    for (int sym = 0; sym < huffman_table_length; ++sym) {
                        if (huffman_table[sym].bits != len ||
                            huffman_table[sym].code != code) continue;

                        if (sym == 256) return Unexpected{error::bad_huffman};  // EOS
                        if (out.size() == max_len) return Unexpected{error::too_large};
                        out.push_back(static_cast<char>(sym));
                        code = 0;
                        len = 0;
                        break;
                    }
                }
            }
        
            // Leftover padding: at most 7 bits, all ones.
            // Len more than 7 (e.g. 0xff, 0xffff) = no padding, invalid huffman.
            if (len > 7 || code != (1u << len) - 1)
                return Unexpected{error::bad_huffman};
            return out;
        }

        // Table
        const entry* lookup(std::size_t index) const {
            if(index == 0) return nullptr;
            if(index <= 61) return &hpack_static_table[index - 1];
            index -= 62;
            return index < dtable.size() ? &dtable[index] : nullptr;
        }
        void evict_to(std::size_t limit) {
            while(!dtable.empty() && dtable_size > limit) {
                const entry &old = dtable.back();
                dtable_size -= old.name.size() + old.value.size() + entry_overhead;
                dtable.pop_back();
            }
        }
        void insert(entry e) {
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
        error update_capacity(std::size_t new_size) {
            if(new_size > max_capacity) return error::bad_size_update;
            max_capacity = new_size;
            evict_to(max_capacity);
            return error::ok;
        }

        // Representations
        error decode_indexed(bytes& in, std::vector<header>& out) {
            auto get_index = decode_int(in, 7);
            if(!get_index) return get_index.error();
            const entry *found = lookup(*get_index);
            if(!found) return error::bad_index;
            out.push_back({
                .name = found->name,
                .value = found->value,
                .never_index = false
            });
            return error::ok;
        }
        error decode_literal(
            bytes& in, unsigned prefix_bits,
            bool add_to_table, bool never_index, std::vector<header>& out
        ) {
            auto get_index_expect = decode_int(in, prefix_bits);
            if(!get_index_expect) return get_index_expect.error();
            uint32_t index = *get_index_expect;

            entry e_new;

            if(index == 0) {
                auto get_name = decode_string(in, max_name_len);
                if(!get_name) return get_name.error();
                e_new.name = std::move(*get_name);
            } else {
                const entry *found = lookup(index);
                if(!found) return error::bad_index;
                e_new.name = found->name;
            }

            auto get_value = decode_string(in, max_value_len);
            if(!get_value) return get_value.error();
            e_new.value = std::move(*get_value);
            out.push_back({
                .name = e_new.name,
                .value = e_new.value,
                .never_index = never_index,
            });
            if(add_to_table) {
                insert(std::move(e_new));
            }
            return error::ok;
        }
        
        
        // Entry point
        error decode(bytes block, std::vector<header>& out) {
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
                    } else if (auto size = decode_int(block, 5)) {
                        e = update_capacity(*size);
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
    };
}

#endif /* HPACK_FRAMING_DECODER */