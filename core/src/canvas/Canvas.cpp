#include "ogfx/pch.h"
#include "ogfx/canvas/Canvas.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>

#include "ogfx/VkCommon.h"
#include "ogfx/shaders/Shader.h"
#include "ogfx/text/MsdfFont.h"
#include "ogfx/text/Utf8.h"
#include "ogfx/shaders/k_canvas_vertex.h"
#include "ogfx/shaders/k_canvas_fragment.h"

using namespace ogfx;

namespace {
    enum QuadKind : uint32_t {
        QUAD_GLYPH = 0,
        QUAD_IMAGE = 1,
        QUAD_BOX = 2,
        QUAD_CIRCLE = 3,
        QUAD_LINE = 4,
    };

    // Matches CanvasQuad in Canvas.glsl, scalar layout
    struct CanvasQuad {
        lml::vec4 rect{0.0f};
        lml::vec4 shape{0.0f};
        lml::vec4 fill{0.0f};
        lml::vec4 stroke{0.0f};
        float stroke_width = 0.0f;
        float param = 0.0f;
        uint32_t kind = 0;
        uint32_t texture_index = 0;
        uint32_t sampler_index = 0;
    };

    static_assert(sizeof(CanvasQuad) == 84, "Must match CanvasQuad in Canvas.glsl");

    struct PushConstants {
        vk::DeviceAddress quads;
        lml::vec2 target_size;
    };

    // Smoothing past a shape's edge
    constexpr float AA_MARGIN = 1.0f;

    std::unique_ptr<Shader> sp_shader;

    Shader& GetShader() {
        if (!sp_shader) {
            sp_shader = std::make_unique<Shader>();
            sp_shader->AddStage(vk::ShaderStageFlagBits::eVertex,
                                std::span{reinterpret_cast<const char*>(k_canvas_vertex),
                                          sizeof(k_canvas_vertex)});
            sp_shader->AddStage(vk::ShaderStageFlagBits::eFragment,
                                std::span{reinterpret_cast<const char*>(k_canvas_fragment),
                                          sizeof(k_canvas_fragment)});
            sp_shader->Build();
        }
        return *sp_shader;
    }

    // Fractions of the block covered left of and above the anchor point
    lml::vec2 AnchorFraction(Anchor anchor) {
        const auto i = (int)anchor;
        return {(float)(i % 3) * 0.5f, (float)(i / 3) * 0.5f};
    }

    // In em
    float MeasureLine(const MsdfFont& font, std::u32string_view line) {
        float width = 0.0f;
        for (size_t i = 0; i < line.size(); i++) {
            if (const MsdfGlyph* p_glyph = font.GetGlyph(line[i]))
                width += p_glyph->advance;
            if (i + 1 < line.size())
                width += font.GetKerning(line[i], line[i + 1]);
        }
        return width;
    }

    // Splits on '\n', and between words where lines would be wider than max_width em (0 for no
    // limit). A word wider than max_width gets its own line
    std::vector<std::u32string> WrapLines(const MsdfFont& font, std::u32string_view text,
                                          float max_width) {
        std::vector<std::u32string> lines;
        size_t start = 0;
        while (start <= text.size()) {
            const size_t end = std::min(text.find(U'\n', start), text.size());
            const std::u32string_view paragraph = text.substr(start, end - start);
            start = end + 1;

            if (max_width <= 0.0f) {
                lines.emplace_back(paragraph);
                continue;
            }

            std::u32string line;
            size_t word_start = 0;
            while (word_start <= paragraph.size()) {
                const size_t word_end = std::min(paragraph.find(U' ', word_start),
                                                 paragraph.size());
                const std::u32string_view word = paragraph.substr(word_start,
                                                                  word_end - word_start);
                word_start = word_end + 1;

                std::u32string candidate = line.empty() ? std::u32string(word)
                                                        : line + U' ' + std::u32string(word);
                if (!line.empty() && MeasureLine(font, candidate) > max_width) {
                    lines.push_back(std::move(line));
                    line = std::u32string(word);
                } else {
                    line = std::move(candidate);
                }
            }
            lines.push_back(std::move(line));
        }
        return lines;
    }

    struct TextBlock {
        std::vector<std::u32string> lines;
        lml::vec2 size{0.0f}; // In pixels
    };

    TextBlock MeasureBlock(const MsdfFont& font, std::u32string_view text, float em_px,
                           float line_spacing, float max_width_px) {
        TextBlock block;
        block.lines = WrapLines(font, text, max_width_px > 0.0f ? max_width_px / em_px : 0.0f);
        for (const auto& line : block.lines)
            block.size.x = std::max(block.size.x, MeasureLine(font, line) * em_px);
        const float line_height = font.GetLineHeight() * line_spacing;
        block.size.y = (font.GetAscender() - font.GetDescender() +
                        line_height * (float)(block.lines.size() - 1)) * em_px;
        return block;
    }
}

Canvas::TextRef& Canvas::TextRef::At(lml::vec2 position, Anchor anchor) {
    Item& item = mp_canvas->At(m_index);
    item.a = position;
    item.anchor = anchor;
    item.in_box = false;
    mp_canvas->MarkDirty();
    return *this;
}

Canvas::TextRef& Canvas::TextRef::InBox(lml::vec2 min, lml::vec2 max, Anchor anchor) {
    Item& item = mp_canvas->At(m_index);
    item.a = min;
    item.b = max;
    item.anchor = anchor;
    item.in_box = true;
    mp_canvas->MarkDirty();
    return *this;
}

Canvas::TextRef& Canvas::TextRef::ShrinkToFit(bool shrink) {
    mp_canvas->At(m_index).shrink_to_fit = shrink;
    mp_canvas->MarkDirty();
    return *this;
}

Canvas::TextRef& Canvas::TextRef::SetText(std::string_view text) {
    Item& item = mp_canvas->At(m_index);
    if (item.text != text) {
        item.text = text;
        mp_canvas->MarkDirty();
    }
    return *this;
}

Canvas::TextRef& Canvas::TextRef::SetStyle(const TextStyle& style) {
    mp_canvas->At(m_index).text_style = style;
    mp_canvas->MarkDirty();
    return *this;
}

Canvas::TextRef& Canvas::TextRef::SetColour(lml::vec4 colour) {
    lml::vec4& current = mp_canvas->At(m_index).text_style.colour;
    if (current.x != colour.x || current.y != colour.y || current.z != colour.z ||
        current.w != colour.w) {
        current = colour;
        mp_canvas->MarkDirty();
    }
    return *this;
}

Canvas::ShapeRef& Canvas::ShapeRef::SetStyle(const ShapeStyle& style) {
    mp_canvas->At(m_index).shape_style = style;
    mp_canvas->MarkDirty();
    return *this;
}

Canvas::TextRef& Canvas::TextRef::SetVisible(bool visible) {
    Item& item = mp_canvas->At(m_index);
    if (item.visible != visible) {
        item.visible = visible;
        mp_canvas->MarkDirty();
    }
    return *this;
}

Canvas::ShapeRef& Canvas::ShapeRef::SetPoints(lml::vec2 a, lml::vec2 b) {
    Item& item = mp_canvas->At(m_index);
    if (item.a != a || item.b != b) {
        item.a = a;
        item.b = b;
        mp_canvas->MarkDirty();
    }
    return *this;
}

Canvas::ShapeRef& Canvas::ShapeRef::SetVisible(bool visible) {
    Item& item = mp_canvas->At(m_index);
    if (item.visible != visible) {
        item.visible = visible;
        mp_canvas->MarkDirty();
    }
    return *this;
}

Canvas::ImageRef& Canvas::ImageRef::SetTexture(uint32_t texture) {
    Item& item = mp_canvas->At(m_index);
    if (item.texture != texture) {
        item.texture = texture;
        mp_canvas->MarkDirty();
    }
    return *this;
}

Canvas::ImageRef& Canvas::ImageRef::SetStyle(const ImageStyle& style) {
    mp_canvas->At(m_index).image_style = style;
    mp_canvas->MarkDirty();
    return *this;
}

void Canvas::SetClearColour(std::optional<lml::vec4> colour) {
    m_clear_colour = colour;
    MarkDirty();
}

uint32_t Canvas::Add(Item item) {
    m_items.push_back(std::move(item));
    MarkDirty();
    return (uint32_t)(m_items.size() - 1);
}

Canvas::TextRef Canvas::Text(std::string_view text, const TextStyle& style) {
    Item item;
    item.kind = Kind::Text;
    item.text = text;
    item.text_style = style;
    return {this, Add(std::move(item))};
}

Canvas::ShapeRef Canvas::Box(lml::vec2 min, lml::vec2 max, const ShapeStyle& style) {
    Item item;
    item.kind = Kind::Box;
    item.a = min;
    item.b = max;
    item.shape_style = style;
    return {this, Add(std::move(item))};
}

Canvas::ShapeRef Canvas::Circle(lml::vec2 centre, float radius, const ShapeStyle& style) {
    Item item;
    item.kind = Kind::Circle;
    item.a = centre;
    item.radius = radius;
    item.shape_style = style;
    return {this, Add(std::move(item))};
}

Canvas::ShapeRef Canvas::Line(lml::vec2 a, lml::vec2 b, const ShapeStyle& style) {
    Item item;
    item.kind = Kind::Line;
    item.a = a;
    item.b = b;
    item.shape_style = style;
    return {this, Add(std::move(item))};
}

Canvas::ImageRef Canvas::Image(uint32_t texture, lml::vec2 min, lml::vec2 max,
                               const ImageStyle& style) {
    Item item;
    item.kind = Kind::Image;
    item.a = min;
    item.b = max;
    item.texture = texture;
    item.image_style = style;
    return {this, Add(std::move(item))};
}

namespace {
    void LayoutText(const MsdfFont& font, std::u32string_view text, const TextStyle& style,
                    Anchor anchor, bool in_box, bool shrink_to_fit, lml::vec2 a_px,
                    lml::vec2 b_px, float target_height, std::vector<CanvasQuad>& out) {
        float em_px = style.size * target_height;
        const lml::vec2 box_size = b_px - a_px;
        const float max_width = in_box ? box_size.x : 0.0f;

        TextBlock block = MeasureBlock(font, text, em_px, style.line_spacing, max_width);
        if (in_box && shrink_to_fit &&
            (block.size.x > box_size.x || block.size.y > box_size.y)) {
            float low = 0.0f, high = em_px;
            for (int i = 0; i < 12; i++) {
                const float mid = (low + high) * 0.5f;
                const TextBlock trial = MeasureBlock(font, text, mid, style.line_spacing, max_width);
                if (trial.size.x <= box_size.x && trial.size.y <= box_size.y)
                    low = mid;
                else
                    high = mid;
            }
            em_px = std::max(low, 1e-3f);
            block = MeasureBlock(font, text, em_px, style.line_spacing, max_width);
        }

        const lml::vec2 fraction = AnchorFraction(anchor);
        const lml::vec2 anchor_px = in_box ? a_px + box_size * fraction : a_px;
        const lml::vec2 top_left = anchor_px - block.size * fraction;
        const float line_height = font.GetLineHeight() * style.line_spacing * em_px;
        const float distance_range_px = font.GetDistanceRangeEm() * em_px;

        for (size_t l = 0; l < block.lines.size(); l++) {
            const std::u32string& line = block.lines[l];
            float pen = top_left.x + (block.size.x - MeasureLine(font, line) * em_px) * fraction.x;
            const float baseline = top_left.y + font.GetAscender() * em_px +
                                   line_height * (float)l;

            for (size_t i = 0; i < line.size(); i++) {
                const MsdfGlyph* p_glyph = font.GetGlyph(line[i]);
                if (!p_glyph)
                    continue;

                if (p_glyph->HasQuad()) {
                    const lml::vec4& bounds = p_glyph->plane_bounds;
                    CanvasQuad quad;
                    quad.kind = QUAD_GLYPH;
                    quad.rect = {pen + bounds.x * em_px, baseline - bounds.w * em_px,
                                 pen + bounds.z * em_px, baseline - bounds.y * em_px};
                    quad.shape = p_glyph->atlas_bounds;
                    quad.fill = style.colour;
                    quad.param = distance_range_px;
                    quad.texture_index = font.GetAtlasTexture();
                    quad.sampler_index = BindlessDescriptors::LINEAR_CLAMP_SAMPLER;
                    out.push_back(quad);
                }

                pen += p_glyph->advance * em_px;
                if (i + 1 < line.size())
                    pen += font.GetKerning(line[i], line[i + 1]) * em_px;
            }
        }
    }

    void LayoutImage(uint32_t texture, const ImageStyle& style, lml::vec2 min_px,
                     lml::vec2 max_px, std::vector<CanvasQuad>& out) {
        lml::vec4 rect{min_px.x, min_px.y, max_px.x, max_px.y};
        lml::vec4 uv = style.uv;

        const lml::vec2 size = max_px - min_px;
        const float rect_aspect = size.x / std::max(size.y, 1e-6f);
        const float aspect = std::max(style.aspect, 1e-6f);
        if (style.fit == ImageFit::Contain) {
            const lml::vec2 fitted = aspect > rect_aspect
                                         ? lml::vec2{size.x, size.x / aspect}
                                         : lml::vec2{size.y * aspect, size.y};
            const lml::vec2 offset = (size - fitted) * 0.5f;
            rect = {min_px.x + offset.x, min_px.y + offset.y,
                    min_px.x + offset.x + fitted.x, min_px.y + offset.y + fitted.y};
        } else if (style.fit == ImageFit::Cover) {
            // The fraction of the image's uv span kept on each axis
            const lml::vec2 kept = aspect > rect_aspect
                                       ? lml::vec2{rect_aspect / aspect, 1.0f}
                                       : lml::vec2{1.0f, aspect / rect_aspect};
            const lml::vec2 span{uv.z - uv.x, uv.w - uv.y};
            const lml::vec2 crop = span * (1.0f - kept) * 0.5f;
            uv = {uv.x + crop.x, uv.y + crop.y, uv.z - crop.x, uv.w - crop.y};
        }

        CanvasQuad quad;
        quad.kind = QUAD_IMAGE;
        quad.rect = rect;
        quad.shape = uv;
        quad.fill = {style.tint.x * style.brightness, style.tint.y * style.brightness,
                     style.tint.z * style.brightness, style.tint.w};
        quad.texture_index = texture;
        quad.sampler_index = style.sampler;
        out.push_back(quad);
    }
}

void Canvas::Record(vk::CommandBuffer cmd, Image2D& image, vk::ImageLayout old_layout,
                    vk::ImageLayout final_layout, uint32_t frame_index) {
    const Image2DSpec& spec = image.GetSpec();
    const lml::vec2 target{(float)spec.size.x, (float)spec.size.y};

    const vk::FormatProperties format_properties =
        VkContext::GetPhysicalDevice().device.getFormatProperties(spec.format);
    if (!(format_properties.optimalTilingFeatures &
          vk::FormatFeatureFlagBits::eColorAttachmentBlend)) {
        log::Error("Canvas can't draw to format {}, it doesn't support blended colour "
                   "attachments", vk::to_string(spec.format));
        return;
    }
    const vk::FormatFeatureFlags mip_features = vk::FormatFeatureFlagBits::eBlitSrc |
                                                vk::FormatFeatureFlagBits::eBlitDst |
                                                vk::FormatFeatureFlagBits::eSampledImageFilterLinear;
    if (spec.mip_levels > 1 &&
        (format_properties.optimalTilingFeatures & mip_features) != mip_features) {
        log::Error("Canvas can't generate mips for format {}, it doesn't support linear blits",
                   vk::to_string(spec.format));
        return;
    }

    if (m_attachment_image != image.GetImage()) {
        m_attachment_view = image.CreateMipView(0);
        m_attachment_image = image.GetImage();
    }

    std::vector<CanvasQuad> quads;
    for (const Item& item : m_items) {
        if (!item.visible)
            continue;
        const lml::vec2 a_px = item.a * target;
        const lml::vec2 b_px = item.b * target;
        const ShapeStyle& shape = item.shape_style;
        const float stroke_px = shape.stroke_width * target.y;
        const float margin = stroke_px * 0.5f + AA_MARGIN;

        CanvasQuad quad;
        quad.fill = shape.fill;
        quad.stroke = shape.stroke;
        quad.stroke_width = stroke_px;

        switch (item.kind) {
            case Kind::Text:
                if (item.text_style.font && item.text_style.font->IsLoaded()) {
                    LayoutText(*item.text_style.font, DecodeUtf8(item.text), item.text_style,
                               item.anchor, item.in_box, item.shrink_to_fit, a_px, b_px,
                               target.y, quads);
                }
                continue;
            case Kind::Image:
                if (item.texture != BindlessDescriptors::INVALID_INDEX)
                    LayoutImage(item.texture, item.image_style, a_px, b_px, quads);
                continue;
            case Kind::Box:
                quad.kind = QUAD_BOX;
                quad.shape = {a_px.x, a_px.y, b_px.x, b_px.y};
                quad.rect = {a_px.x - margin, a_px.y - margin, b_px.x + margin, b_px.y + margin};
                quad.param = shape.corner_radius * target.y;
                break;
            case Kind::Circle: {
                const float radius = item.radius * target.y;
                quad.kind = QUAD_CIRCLE;
                quad.shape = {a_px.x, a_px.y, radius, 0.0f};
                quad.rect = {a_px.x - radius - margin, a_px.y - radius - margin,
                             a_px.x + radius + margin, a_px.y + radius + margin};
                break;
            }
            case Kind::Line:
                quad.kind = QUAD_LINE;
                quad.fill = lml::vec4{0.0f};
                quad.shape = {a_px.x, a_px.y, b_px.x, b_px.y};
                quad.rect = {std::min(a_px.x, b_px.x) - margin, std::min(a_px.y, b_px.y) - margin,
                             std::max(a_px.x, b_px.x) + margin, std::max(a_px.y, b_px.y) + margin};
                break;
        }
        quads.push_back(quad);
    }

    if (m_quad_buffers.size() <= frame_index)
        m_quad_buffers.resize(frame_index + 1);
    Buffer& buffer = m_quad_buffers[frame_index];
    const vk::DeviceSize size = std::max<size_t>(quads.size(), 1) * sizeof(CanvasQuad);
    if (!buffer.GetBuffer() || buffer.GetSize() < size) {
        buffer.Destroy();
        buffer.Create(std::max<vk::DeviceSize>(size * 2, 64 * sizeof(CanvasQuad)),
                      vk::BufferUsageFlagBits::eStorageBuffer |
                      vk::BufferUsageFlagBits::eShaderDeviceAddress, true);
    }
    if (!quads.empty())
        buffer.Write(quads.data(), quads.size() * sizeof(CanvasQuad));

    image.TransitionImageLayout(old_layout, vk::ImageLayout::eColorAttachmentOptimal,
                                vk::AccessFlagBits::eMemoryRead | vk::AccessFlagBits::eMemoryWrite,
                                vk::AccessFlagBits::eColorAttachmentRead |
                                vk::AccessFlagBits::eColorAttachmentWrite,
                                vk::PipelineStageFlagBits::eAllCommands,
                                vk::PipelineStageFlagBits::eColorAttachmentOutput, cmd);

    const lml::vec4 clear = m_clear_colour.value_or(lml::vec4{0.0f});
    vk::RenderingAttachmentInfo attachment{};
    attachment.imageView = *m_attachment_view;
    attachment.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
    attachment.loadOp = m_clear_colour ? vk::AttachmentLoadOp::eClear
                                       : vk::AttachmentLoadOp::eLoad;
    attachment.storeOp = vk::AttachmentStoreOp::eStore;
    attachment.clearValue = vk::ClearColorValue{
        std::array<float, 4>{clear.x, clear.y, clear.z, clear.w}
    };

    const vk::Rect2D area{{0, 0}, {spec.size.x, spec.size.y}};
    vk::RenderingInfo rendering_info{};
    rendering_info.renderArea = area;
    rendering_info.layerCount = 1;
    rendering_info.setColorAttachments(attachment);
    cmd.beginRendering(rendering_info);

    if (!quads.empty()) {
        SetDefaultDrawState(cmd, area.extent, 1);
        const vk::Bool32 blend_enable = true;
        cmd.setColorBlendEnableEXT(0, blend_enable);
        // Premultiplied alpha
        const vk::ColorBlendEquationEXT blend{
            vk::BlendFactor::eOne, vk::BlendFactor::eOneMinusSrcAlpha, vk::BlendOp::eAdd,
            vk::BlendFactor::eOne, vk::BlendFactor::eOneMinusSrcAlpha, vk::BlendOp::eAdd
        };
        cmd.setColorBlendEquationEXT(0, blend);

        Shader& shader = GetShader();
        const PushConstants pc{
            buffer.GetDeviceAddress(),
            target
        };
        cmd.pushConstants(shader.GetPipelineLayout(), vk::ShaderStageFlagBits::eAll, 0,
                          sizeof(PushConstants), &pc);
        shader.Bind(cmd);
        cmd.draw(6, (uint32_t)quads.size(), 0, 0);
    }

    cmd.endRendering();

    image.RecordMipmaps(cmd, vk::ImageLayout::eColorAttachmentOptimal,
                        vk::AccessFlagBits::eColorAttachmentWrite,
                        vk::PipelineStageFlagBits::eColorAttachmentOutput, final_layout,
                        vk::AccessFlagBits::eMemoryRead | vk::AccessFlagBits::eMemoryWrite,
                        vk::PipelineStageFlagBits::eAllCommands);
    m_dirty = false;
}

void Canvas::RenderNow(Image2D& image, vk::ImageLayout old_layout,
                       vk::ImageLayout final_layout) {
    // Buffer 0 may still be in use by an earlier Record
    VkContext::GetLogicalDevice().device.waitIdle();
    vk::UniqueCommandBuffer cmd = BeginSingleTimeCommands();
    Record(*cmd, image, old_layout, final_layout, 0);
    EndSingleTimeCommands(*cmd);
}

void Canvas::Destroy() {
    m_quad_buffers.clear();
    m_attachment_view.reset();
    m_attachment_image = VK_NULL_HANDLE;
}

void Canvas::DestroySharedResources() {
    sp_shader.reset();
}
