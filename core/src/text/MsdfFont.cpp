#include "ogfx/pch.h"
#include "ogfx/text/MsdfFont.h"

#include <algorithm>
#include <cmath>
#include <future>

#include "ogfx/VkCommon.h"

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "imstb_truetype.h"

#include <msdfgen.h>

using namespace ogfx;

namespace {
    struct GlyphBitmap {
        int width = 0;
        int height = 0;
        // Shape coordinates of the bitmap's bottom left corner, in atlas pixels
        msdfgen::Vector2 origin;
        // RGB, row 0 at the top
        std::vector<float> texels;
        lml::uvec2 atlas_pos{0};
    };

    // Corners are where the outline turns by more than this many radians
    constexpr double EDGE_COLOURING_ANGLE = 3.0;

    msdfgen::Shape LoadShape(const stbtt_fontinfo& info, int glyph, double scale) {
        msdfgen::Shape shape;
        stbtt_vertex* p_vertices = nullptr;
        const int count = stbtt_GetGlyphShape(&info, glyph, &p_vertices);

        msdfgen::Contour* p_contour = nullptr;
        msdfgen::Point2 start, pen;
        auto close_contour = [&] {
            if (p_contour && pen != start)
                p_contour->addEdge(msdfgen::EdgeHolder(pen, start));
        };

        for (int i = 0; i < count; i++) {
            const stbtt_vertex& v = p_vertices[i];
            const msdfgen::Point2 p(v.x * scale, v.y * scale);
            switch (v.type) {
            case STBTT_vmove: close_contour();
                p_contour = &shape.addContour();
                start = pen = p;
                break;
            case STBTT_vline: if (p_contour && p != pen)
                    p_contour->addEdge(msdfgen::EdgeHolder(pen, p));
                pen = p;
                break;
            case STBTT_vcurve: if (p_contour && p != pen)
                    p_contour->addEdge(
                        msdfgen::EdgeHolder(pen, msdfgen::Point2(v.cx * scale, v.cy * scale), p));
                pen = p;
                break;
            case STBTT_vcubic: if (p_contour && p != pen)
                    p_contour->addEdge(
                        msdfgen::EdgeHolder(pen, msdfgen::Point2(v.cx * scale, v.cy * scale),
                                            msdfgen::Point2(v.cx1 * scale, v.cy1 * scale), p));
                pen = p;
                break;
            default: break;
            }
        }
        close_contour();
        stbtt_FreeShape(&info, p_vertices);

        std::erase_if(shape.contours, [](const msdfgen::Contour& c) {
            return c.edges.empty();
        });
        shape.normalize();
        return shape;
    }

    // The sign is corrected with a scanline pass, so
    // outlines with the wrong winding or overlapping contours still fill correctly, then errors
    // are corrected against the fixed distances
    void GenerateMsdf(GlyphBitmap& bitmap, msdfgen::Shape& shape, double range) {
        msdfgen::edgeColoringInkTrap(shape, EDGE_COLOURING_ANGLE);

        msdfgen::Bitmap<float, 3> msdf(bitmap.width, bitmap.height, msdfgen::Y_DOWNWARD);
        const msdfgen::SDFTransformation transformation(
            msdfgen::Projection(1.0, -bitmap.origin), msdfgen::Range(range));

        msdfgen::MSDFGeneratorConfig config;
        config.errorCorrection.mode = msdfgen::ErrorCorrectionConfig::DISABLED;
        msdfgen::generateMSDF(msdf, shape, transformation, config);
        msdfgen::distanceSignCorrection(msdf, shape, transformation,
                                        msdfgen::FILL_NONZERO);

        config.errorCorrection.mode = msdfgen::ErrorCorrectionConfig::EDGE_PRIORITY;
        msdfgen::msdfErrorCorrection(msdf, shape, transformation, config);

        const auto* p_texels = static_cast<const float*>(msdf);
        bitmap.texels.assign(p_texels,
                             p_texels + (size_t)bitmap.width * bitmap.height * 3);
    }
}

bool MsdfFont::Load(std::span<const std::byte> ttf, const Settings& settings) {
    Destroy();
    m_settings = settings;

    const auto* p_data = reinterpret_cast<const unsigned char*>(ttf.data());
    stbtt_fontinfo info;
    const int offset = stbtt_GetFontOffsetForIndex(p_data, 0);
    if (ttf.empty() || offset < 0 || !stbtt_InitFont(&info, p_data, offset)) {
        log::Error("Failed to read font");
        return false;
    }

    const float font_to_em = stbtt_ScaleForMappingEmToPixels(&info, 1.0f);
    const double font_to_px = (double)font_to_em * settings.em_size;

    int ascent, descent, line_gap;
    stbtt_GetFontVMetrics(&info, &ascent, &descent, &line_gap);
    m_ascender = (float)ascent * font_to_em;
    m_descender = (float)descent * font_to_em;
    m_line_height = (float)(ascent - descent + line_gap) * font_to_em;

    const uint32_t glyph_count = settings.last_codepoint >= settings.first_codepoint
                                     ? settings.last_codepoint - settings.first_codepoint
                                     + 1
                                     : 0;
    m_glyphs.assign(glyph_count, {});
    std::vector<int> glyph_indices(glyph_count);
    for (uint32_t i = 0; i < glyph_count; i++)
        glyph_indices[i] = stbtt_FindGlyphIndex(
            &info, (int)(settings.first_codepoint + i));

    m_kerning.assign((size_t)glyph_count * glyph_count, 0.0f);
    if (info.kern || info.gpos) {
        for (uint32_t l = 0; l < glyph_count; l++) {
            for (uint32_t r = 0; r < glyph_count; r++) {
                m_kerning[l * glyph_count + r] =
                    (float)stbtt_GetGlyphKernAdvance(&info, glyph_indices[l],
                                                     glyph_indices[r]) *
                    font_to_em;
            }
        }
    }

    // Distances out to half the range are stored either side of the outline
    const int padding = (int)std::ceil(settings.distance_range * 0.5f) + 1;

    std::vector<GlyphBitmap> bitmaps(glyph_count);
    std::vector<std::future<void>> jobs;
    for (uint32_t i = 0; i < glyph_count; i++) {
        int advance, left_bearing;
        stbtt_GetGlyphHMetrics(&info, glyph_indices[i], &advance, &left_bearing);
        m_glyphs[i].advance = (float)advance * font_to_em;

        int x0, y0, x1, y1;
        if (!stbtt_GetGlyphBox(&info, glyph_indices[i], &x0, &y0, &x1, &y1) ||
            stbtt_IsGlyphEmpty(&info, glyph_indices[i]))
            continue;

        GlyphBitmap& bitmap = bitmaps[i];
        const int left = (int)std::floor(x0 * font_to_px) - padding;
        const int bottom = (int)std::floor(y0 * font_to_px) - padding;
        bitmap.width = (int)std::ceil(x1 * font_to_px) + padding - left;
        bitmap.height = (int)std::ceil(y1 * font_to_px) + padding - bottom;
        bitmap.origin = msdfgen::Vector2((double)left, (double)bottom);

        jobs.push_back(std::async(std::launch::async,
                                  [&info, &bitmap, &settings, glyph = glyph_indices[i],
                                      font_to_px] {
                                      msdfgen::Shape shape = LoadShape(
                                          info, glyph, font_to_px);
                                      GenerateMsdf(bitmap, shape,
                                                   settings.distance_range);
                                  }));
    }
    for (auto& job : jobs)
        job.get();

    // Shelf packing, tallest first
    std::vector<uint32_t> order;
    for (uint32_t i = 0; i < glyph_count; i++) {
        if (bitmaps[i].width > 0)
            order.push_back(i);
    }
    std::ranges::sort(order, [&](uint32_t a, uint32_t b) {
        return bitmaps[a].height > bitmaps[b].height;
    });

    // Keeps bilinear filtering from reading neighbouring glyphs
    constexpr uint32_t GAP = 1;
    uint32_t atlas_width = settings.atlas_width;
    for (uint32_t i : order)
        atlas_width = std::max(atlas_width, (uint32_t)bitmaps[i].width + GAP);

    uint32_t x = 0, y = 0, row_height = 0;
    for (uint32_t i : order) {
        GlyphBitmap& bitmap = bitmaps[i];
        if (x + bitmap.width > atlas_width) {
            x = 0;
            y += row_height + GAP;
            row_height = 0;
        }
        bitmap.atlas_pos = {x, y};
        x += bitmap.width + GAP;
        row_height = std::max(row_height, (uint32_t)bitmap.height);
    }
    const uint32_t atlas_height = std::max((y + row_height + 3) / 4 * 4, 4u);
    m_atlas_size = {atlas_width, atlas_height};

    std::vector<uint8_t> pixels((size_t)atlas_width * atlas_height * 4, 0);
    for (uint32_t i : order) {
        const GlyphBitmap& bitmap = bitmaps[i];
        for (int by = 0; by < bitmap.height; by++) {
            for (int bx = 0; bx < bitmap.width; bx++) {
                const float* texel = &bitmap.texels[3 * ((size_t)by * bitmap.width + bx)];
                uint8_t* pixel = &pixels[4 * ((size_t)(bitmap.atlas_pos.y + by) *
                    atlas_width +
                    bitmap.atlas_pos.x + bx)];
                for (int c = 0; c < 3; c++)
                    pixel[c] = (uint8_t)
                        std::clamp(texel[c] * 255.0f + 0.5f, 0.0f, 255.0f);
                pixel[3] = 255;
            }
        }

        MsdfGlyph& glyph = m_glyphs[i];
        const float em = settings.em_size;
        glyph.plane_bounds = {
            (float)bitmap.origin.x / em, (float)bitmap.origin.y / em,
            (float)(bitmap.origin.x + bitmap.width) / em,
            (float)(bitmap.origin.y + bitmap.height) / em
        };
        glyph.atlas_bounds = {
            (float)bitmap.atlas_pos.x / atlas_width,
            (float)bitmap.atlas_pos.y / atlas_height,
            (float)(bitmap.atlas_pos.x + bitmap.width) / atlas_width,
            (float)(bitmap.atlas_pos.y + bitmap.height) / atlas_height
        };
    }

    Image2DSpec spec;
    spec.format = vk::Format::eR8G8B8A8Unorm;
    spec.size = m_atlas_size;
    spec.usage = vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst;
    spec.tiling = vk::ImageTiling::eOptimal;
    spec.aspect_flags = vk::ImageAspectFlagBits::eColor;
    spec.mip_levels = 1;
    m_atlas.SetSpec(spec);
    m_atlas.CreateImage();

    Buffer staging = Buffer::From(pixels.data(), pixels.size(),
                                  vk::BufferUsageFlagBits::eTransferSrc);
    m_atlas.TransitionImageLayout(vk::ImageLayout::eUndefined,
                                  vk::ImageLayout::eTransferDstOptimal,
                                  vk::AccessFlagBits::eNone,
                                  vk::AccessFlagBits::eTransferWrite,
                                  vk::PipelineStageFlagBits::eTopOfPipe,
                                  vk::PipelineStageFlagBits::eTransfer);
    CopyBufferToImage(staging.GetBuffer(), m_atlas.GetImage(), atlas_width, atlas_height);
    m_atlas.TransitionImageLayout(vk::ImageLayout::eTransferDstOptimal,
                                  vk::ImageLayout::eShaderReadOnlyOptimal,
                                  vk::AccessFlagBits::eTransferWrite,
                                  vk::AccessFlagBits::eShaderRead,
                                  vk::PipelineStageFlagBits::eTransfer,
                                  vk::PipelineStageFlagBits::eAllCommands);

    std::vector<GlyphGPU> table;
    table.reserve(glyph_count);
    for (const MsdfGlyph& glyph : m_glyphs)
        table.push_back({glyph.plane_bounds, glyph.atlas_bounds});
    if (table.empty())
        table.push_back({});
    m_glyph_table = Buffer::From(table.data(), table.size() * sizeof(GlyphGPU),
                                 vk::BufferUsageFlagBits::eStorageBuffer |
                                 vk::BufferUsageFlagBits::eShaderDeviceAddress);
    m_glyph_table_address = m_glyph_table.GetDeviceAddress();

    m_atlas_texture = BindlessDescriptors::AddTexture(m_atlas.GetImageView(),
                                                      vk::ImageLayout::eShaderReadOnlyOptimal);
    return IsLoaded();
}

void MsdfFont::Destroy() {
    if (m_atlas_texture != BindlessDescriptors::INVALID_INDEX)
        BindlessDescriptors::RemoveTexture(m_atlas_texture);
    m_atlas_texture = BindlessDescriptors::INVALID_INDEX;

    if (m_atlas.ImageIsCreated())
        m_atlas.DestroyImage();
    m_glyph_table.Destroy();
    m_glyph_table_address = 0;
    m_glyphs.clear();
    m_kerning.clear();
}

const MsdfGlyph* MsdfFont::GetGlyph(uint32_t codepoint) const {
    if (codepoint < m_settings.first_codepoint)
        return nullptr;
    const uint32_t index = codepoint - m_settings.first_codepoint;
    return index < m_glyphs.size() ? &m_glyphs[index] : nullptr;
}

float MsdfFont::GetKerning(uint32_t left, uint32_t right) const {
    const auto count = (uint32_t)m_glyphs.size();
    const uint32_t l = left - m_settings.first_codepoint;
    const uint32_t r = right - m_settings.first_codepoint;
    if (left < m_settings.first_codepoint || right < m_settings.first_codepoint || l >=
        count ||
        r >= count)
        return 0.0f;
    return m_kerning[l * count + r];
}
