#version 460
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_nonuniform_qualifier : require

// ogfx::Canvas, an instanced quad per glyph, image or shape. Positions are in target pixels, y down

const uint KIND_GLYPH = 0;
const uint KIND_IMAGE = 1;
const uint KIND_BOX = 2;
const uint KIND_CIRCLE = 3;
const uint KIND_LINE = 4;

// Matches CanvasQuad in Canvas.cpp
struct CanvasQuad {
    vec4 rect; // Covered pixels, min then max
    // Glyphs and images: texture coordinates at the rect's min and max corners
    // Box: min and max. Circle: centre and radius. Line: both ends
    vec4 shape;
    vec4 fill;
    vec4 stroke;
    float stroke_width;
    // Glyphs: the distance range in pixels. Boxes: the corner radius
    float param;
    uint kind;
    uint texture_index;
    uint sampler_index;
};

layout(buffer_reference, scalar, buffer_reference_align = 4) readonly buffer CanvasQuads {
    CanvasQuad quads[];
};

layout(push_constant, scalar) uniform PushConstants {
    CanvasQuads quads;
    vec2 target_size;
} pc;

#ifdef CANVAS_VERTEX

layout(location = 0) out vec2 v_uv;
layout(location = 1) flat out uint v_quad;

void main() {
    const vec2 corners[6] = vec2[](vec2(0, 0), vec2(1, 0), vec2(1, 1),
                                   vec2(0, 0), vec2(1, 1), vec2(0, 1));
    CanvasQuad quad = pc.quads.quads[gl_InstanceIndex];
    vec2 corner = corners[gl_VertexIndex];
    v_uv = mix(quad.shape.xy, quad.shape.zw, corner);
    v_quad = gl_InstanceIndex;
    gl_Position = vec4(mix(quad.rect.xy, quad.rect.zw, corner) / pc.target_size * 2.0 - 1.0,
                       0.0, 1.0);
}

#endif

#ifdef CANVAS_FRAGMENT

layout(set = 1, binding = 0) uniform texture2D g_textures[];
layout(set = 1, binding = 1) uniform sampler g_samplers[];

layout(location = 0) in vec2 v_uv;
layout(location = 1) flat in uint v_quad;
layout(location = 0) out vec4 o_colour;

float Median(vec3 v) {
    return max(min(v.r, v.g), min(max(v.r, v.g), v.b));
}

float SdBox(vec2 p, vec2 centre, vec2 half_size, float radius) {
    vec2 d = abs(p - centre) - half_size + radius;
    return length(max(d, 0.0)) + min(max(d.x, d.y), 0.0) - radius;
}

float SdSegment(vec2 p, vec2 a, vec2 b) {
    vec2 pa = p - a, ba = b - a;
    float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);
    return length(pa - ba * h);
}

vec4 Premultiply(vec4 c) {
    return vec4(c.rgb * c.a, c.a);
}

void main() {
    CanvasQuad quad = pc.quads.quads[v_quad];
    // Taken outside the branches, which differ between neighbouring quads
    vec2 uv_dx = dFdx(v_uv);
    vec2 uv_dy = dFdy(v_uv);

    if (quad.kind == KIND_GLYPH || quad.kind == KIND_IMAGE) {
        vec4 texel = textureGrad(sampler2D(g_textures[nonuniformEXT(quad.texture_index)],
                                           g_samplers[nonuniformEXT(quad.sampler_index)]),
                                 v_uv, uv_dx, uv_dy);
        if (quad.kind == KIND_GLYPH) {
            float coverage = clamp((Median(texel.rgb) - 0.5) * quad.param + 0.5, 0.0, 1.0);
            o_colour = Premultiply(quad.fill) * coverage;
        } else {
            o_colour = Premultiply(texel * quad.fill);
        }
        return;
    }

    vec2 p = gl_FragCoord.xy;
    float d;
    if (quad.kind == KIND_BOX) {
        vec2 half_size = (quad.shape.zw - quad.shape.xy) * 0.5;
        d = SdBox(p, quad.shape.xy + half_size, half_size,
                  min(quad.param, min(half_size.x, half_size.y)));
    } else if (quad.kind == KIND_CIRCLE) {
        d = length(p - quad.shape.xy) - quad.shape.z;
    } else {
        d = SdSegment(p, quad.shape.xy, quad.shape.zw);
    }

    float fill_coverage = clamp(0.5 - d, 0.0, 1.0);
    // Strokes thinner than a pixel fade instead of breaking up
    float stroke_width = max(quad.stroke_width, 1.0);
    float stroke_coverage = quad.stroke_width > 0.0
        ? clamp(0.5 - (abs(d) - stroke_width * 0.5), 0.0, 1.0) * min(quad.stroke_width, 1.0)
        : 0.0;

    vec4 stroke = Premultiply(quad.stroke) * stroke_coverage;
    vec4 fill = Premultiply(quad.fill) * fill_coverage;
    o_colour = stroke + fill * (1.0 - stroke.a);
}

#endif
