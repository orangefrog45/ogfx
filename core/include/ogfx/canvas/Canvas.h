#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <lml/core.h>

#include "ogfx/resources/BindlessDescriptors.h"
#include "ogfx/resources/Buffer.h"
#include "ogfx/resources/Image.h"

namespace ogfx {
    class MsdfFont;

    // Where a text block sits relative to its position, or which part of its box it's placed in.
    // The horizontal part also aligns the block's lines
    enum class Anchor {
        TopLeft, Top, TopRight,
        Left, Centre, Right,
        BottomLeft, Bottom, BottomRight,
    };

    // Colours are linear and straight (not premultiplied) alpha. Sizes are fractions of the
    // target's height, so nothing stretches with its aspect ratio
    struct TextStyle {
        const MsdfFont* font = nullptr;
        // Em height
        float size = 0.1f;
        lml::vec4 colour{1.0f};
        // Multiplies the font's line height
        float line_spacing = 1.0f;
    };

    struct ShapeStyle {
        lml::vec4 fill{0.0f};
        lml::vec4 stroke{0.0f};
        // Centred on the shape's edge
        float stroke_width = 0.0f;
        // Boxes only
        float corner_radius = 0.0f;

        [[nodiscard]] static ShapeStyle Filled(lml::vec4 colour) {
            return {.fill = colour};
        }

        [[nodiscard]] static ShapeStyle Outline(lml::vec4 colour, float width) {
            return {.stroke = colour, .stroke_width = width};
        }
    };

    enum class ImageFit {
        Stretch,
        // The whole image, as large as fits the rect
        Contain,
        // Fills the rect, cropping the image
        Cover,
    };

    struct ImageStyle {
        lml::vec4 tint{1.0f};
        // Multiplies the colour, values above 1 need a float target to show
        float brightness = 1.0f;
        ImageFit fit = ImageFit::Stretch;
        // Width / height of the drawn part of the image, for Contain and Cover
        float aspect = 1.0f;
        // Left, top, right, bottom of the part of the image drawn
        lml::vec4 uv{0.0f, 0.0f, 1.0f, 1.0f};
        uint32_t sampler = BindlessDescriptors::LINEAR_CLAMP_SAMPLER;
    };

    // Draws text, shapes and images into an image of any size, laid out relative to it: positions
    // are fractions of each axis from the top left, sizes fractions of its height. Items are drawn
    // in the order they're added and kept, so a canvas is built once and the refs returned
    // change items later, only marking the canvas dirty when something actually changes.
    //
    //  canvas.Text("STATUS", style).At({0.05f, 0.05f});
    //  auto value = canvas.Text("", style).At({0.95f, 0.05f}, Anchor::TopRight);
    //  ...
    //  value.SetText(status);
    //  if (canvas.IsDirty())
    //      canvas.Record(cmd, image, ...);
    class Canvas {
    public:
        class TextRef {
        public:
            // The block's anchor point sits at position
            TextRef& At(lml::vec2 position, Anchor anchor = Anchor::TopLeft);
            // Wraps lines to the box and places the block at its anchor point
            TextRef& InBox(lml::vec2 min, lml::vec2 max, Anchor anchor = Anchor::TopLeft);
            // Shrinks text that doesn't fit its box
            TextRef& ShrinkToFit(bool shrink = true);
            TextRef& SetText(std::string_view text);
            TextRef& SetStyle(const TextStyle& style);
            TextRef& SetColour(lml::vec4 colour);
            TextRef& SetVisible(bool visible);

        private:
            friend class Canvas;
            TextRef(Canvas* p_canvas, uint32_t index) : mp_canvas(p_canvas), m_index(index) {}

            Canvas* mp_canvas;
            uint32_t m_index;
        };

        class ShapeRef {
        public:
            ShapeRef& SetStyle(const ShapeStyle& style);
            // A box's min and max or a line's ends, for a circle a is its centre and b is unused
            ShapeRef& SetPoints(lml::vec2 a, lml::vec2 b = lml::vec2{0.0f});
            ShapeRef& SetVisible(bool visible);

        private:
            friend class Canvas;
            ShapeRef(Canvas* p_canvas, uint32_t index) : mp_canvas(p_canvas), m_index(index) {}

            Canvas* mp_canvas;
            uint32_t m_index;
        };

        class ImageRef {
        public:
            ImageRef& SetTexture(uint32_t texture);
            ImageRef& SetStyle(const ImageStyle& style);

        private:
            friend class Canvas;
            ImageRef(Canvas* p_canvas, uint32_t index) : mp_canvas(p_canvas), m_index(index) {}

            Canvas* mp_canvas;
            uint32_t m_index;
        };

        Canvas() = default;
        Canvas(const Canvas&) = delete;
        Canvas& operator=(const Canvas&) = delete;
        ~Canvas() { Destroy(); }

        // Cleared to colour before drawing, otherwise items draw over the image's contents
        void SetClearColour(std::optional<lml::vec4> colour);

        TextRef Text(std::string_view text, const TextStyle& style);
        ShapeRef Box(lml::vec2 min, lml::vec2 max, const ShapeStyle& style);
        // radius is a fraction of the target's height
        ShapeRef Circle(lml::vec2 centre, float radius, const ShapeStyle& style);
        // Drawn with the style's stroke
        ShapeRef Line(lml::vec2 a, lml::vec2 b, const ShapeStyle& style);
        // texture is a BindlessDescriptors texture
        ImageRef Image(uint32_t texture, lml::vec2 min, lml::vec2 max,
                       const ImageStyle& style = {});

        // Something changed since the last Record
        [[nodiscard]] bool IsDirty() const { return m_dirty; }
        // For changes the canvas can't see, such as to the contents of an image it draws
        void MarkDirty() { m_dirty = true; }

        // Draws into image's first mip, which must have colour attachment usage and a format that
        // can be blended into, then fills any other mips from it (see Image2D::RecordMipmaps for
        // their requirements). Every mip is moved from old_layout to final_layout. Each
        // frame_index has its own buffer, which must not be in use by the GPU
        void Record(vk::CommandBuffer cmd, Image2D& image, vk::ImageLayout old_layout,
                    vk::ImageLayout final_layout, uint32_t frame_index);
        // Records, submits and waits for the GPU
        void RenderNow(Image2D& image, vk::ImageLayout old_layout, vk::ImageLayout final_layout);

        // The GPU must have finished with every Record
        void Destroy();
        // The shader shared by every canvas, destroy before the Vulkan device
        static void DestroySharedResources();

    private:
        enum class Kind {
            Text,
            Box,
            Circle,
            Line,
            Image,
        };

        struct Item {
            Kind kind = Kind::Text;
            // Text: position, or the box's min and max. Shapes and images: their corners or ends
            lml::vec2 a{0.0f};
            lml::vec2 b{0.0f};
            float radius = 0.0f;
            bool visible = true;

            std::string text;
            TextStyle text_style;
            Anchor anchor = Anchor::TopLeft;
            bool in_box = false;
            bool shrink_to_fit = false;

            ShapeStyle shape_style;

            uint32_t texture = BindlessDescriptors::INVALID_INDEX;
            ImageStyle image_style;
        };

        uint32_t Add(Item item);
        Item& At(uint32_t index) { return m_items[index]; }

        std::vector<Item> m_items;
        std::optional<lml::vec4> m_clear_colour;
        bool m_dirty = true;

        std::vector<Buffer> m_quad_buffers;

        // A view of only the target's first mip, recreated when the target changes
        vk::Image m_attachment_image = VK_NULL_HANDLE;
        vk::UniqueImageView m_attachment_view;
    };
}
