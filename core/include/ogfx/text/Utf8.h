#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace ogfx {
    // The codepoint starting at text[i], moving i past it
    inline uint32_t DecodeUtf8(std::string_view text, size_t& i) {
        const auto lead = (uint8_t)text[i++];
        int extra = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : lead >= 0xC0 ? 1 : 0;
        uint32_t codepoint = extra == 3 ? lead & 0x07 : extra == 2 ? lead & 0x0F
                           : extra == 1 ? lead & 0x1F : lead;
        while (extra-- > 0 && i < text.size())
            codepoint = (codepoint << 6) | ((uint8_t)text[i++] & 0x3F);
        return codepoint;
    }

    inline std::u32string DecodeUtf8(std::string_view text) {
        std::u32string out;
        for (size_t i = 0; i < text.size();)
            out.push_back((char32_t)DecodeUtf8(text, i));
        return out;
    }
}
