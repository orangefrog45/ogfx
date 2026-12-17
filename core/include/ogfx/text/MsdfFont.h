#pragma once

#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

#include <lml/core.h>

#include "ogfx/resources/BindlessDescriptors.h"
#include "ogfx/resources/Buffer.h"
#include "ogfx/resources/Image.h"

namespace ogfx {
    // Metrics are in em, so text scales by multiplying by the font size
    struct MsdfGlyph {
        float advance = 0.0f;
        // Left, bottom, right, top of the glyph's atlas quad relative to the pen on the baseline,
        // y up. Zero for glyphs with no outline, such as space
        lml::vec4 plane_bounds{0.0f};
        // Left, top, right, bottom in the atlas's normalized texture coordinates
        lml::vec4 atlas_bounds{0.0f};

        [[nodiscard]] bool HasQuad() const {
            return plane_bounds.z > plane_bounds.x;
        }
    };

    // A TrueType font's glyphs as a multi-channel signed distance field atlas, which stays sharp at
    // any scale. The atlas is an RGBA8 texture registered with BindlessDescriptors, the median of
    // its RGB is distance / GetDistanceRange() + 0.5 in atlas pixels, above 0.5 inside the glyph.
    // GetGlyphTableAddress points at a GlyphGPU per codepoint from the first
    class MsdfFont {
    public:
        struct Settings {
            // Atlas pixels per em
            float em_size = 48.0f;
            // Atlas pixels the distance field spans across an edge, wider gives softer effects
            // like outlines room but costs resolution
            float distance_range = 6.0f;
            uint32_t first_codepoint = 32;
            uint32_t last_codepoint = 126;
            uint32_t atlas_width = 512;
        };

        // std430/scalar layout
        struct GlyphGPU {
            lml::vec4 plane_bounds;
            lml::vec4 atlas_bounds;
        };

        MsdfFont() = default;
        MsdfFont(const MsdfFont&) = delete;
        MsdfFont& operator=(const MsdfFont&) = delete;
        ~MsdfFont() { Destroy(); }

        // Generates the atlas from a .ttf file's contents and uploads it
        bool Load(std::span<const std::byte> ttf, const Settings& settings = {});
        // The GPU must have finished every frame using the atlas and glyph table
        void Destroy();

        [[nodiscard]] bool IsLoaded() const {
            return m_atlas_texture != BindlessDescriptors::INVALID_INDEX;
        }

        // nullptr for codepoints outside the loaded range
        [[nodiscard]] const MsdfGlyph* GetGlyph(uint32_t codepoint) const;
        // Added to the left glyph's advance when followed by right
        [[nodiscard]] float GetKerning(uint32_t left, uint32_t right) const;

        // Baseline to the top of the tallest glyphs, positive
        [[nodiscard]] float GetAscender() const { return m_ascender; }
        // Baseline to the bottom of the lowest glyphs, negative
        [[nodiscard]] float GetDescender() const { return m_descender; }
        // Baseline to baseline
        [[nodiscard]] float GetLineHeight() const { return m_line_height; }

        [[nodiscard]] const Settings& GetSettings() const { return m_settings; }
        // The distance range in em
        [[nodiscard]] float GetDistanceRangeEm() const {
            return m_settings.distance_range / m_settings.em_size;
        }

        [[nodiscard]] lml::uvec2 GetAtlasSize() const { return m_atlas_size; }

        [[nodiscard]] uint32_t GetAtlasTexture() const { return m_atlas_texture; }

        [[nodiscard]] vk::DeviceAddress GetGlyphTableAddress() const {
            return m_glyph_table_address;
        }

        [[nodiscard]] uint32_t GetGlyphCount() const { return (uint32_t)m_glyphs.size(); }

    private:
        Settings m_settings;
        std::vector<MsdfGlyph> m_glyphs;
        // m_glyphs.size()^2, indexed [left * size + right]
        std::vector<float> m_kerning;
        float m_ascender = 0.0f;
        float m_descender = 0.0f;
        float m_line_height = 0.0f;

        Image2D m_atlas;
        lml::uvec2 m_atlas_size{0};
        uint32_t m_atlas_texture = BindlessDescriptors::INVALID_INDEX;
        Buffer m_glyph_table;
        vk::DeviceAddress m_glyph_table_address = 0;
    };
}
