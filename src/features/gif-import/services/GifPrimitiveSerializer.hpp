#pragma once

#include "../GifImportTypes.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <string>

namespace paimon::gifimport {

struct ObjectShape {
    int id = 211;
    float width = 30.f;
    float height = 30.f;
    int zLayer = 0;
};

using ShapeTable = std::array<ObjectShape, kPrimitiveKinds>;

inline std::size_t shapeIndex(PrimitiveKind kind) {
    return static_cast<std::size_t>(kind);
}

inline ShapeTable defaultShapes() {
    ShapeTable shapes{};
    shapes[shapeIndex(PrimitiveKind::Circle)] = {3637, 50.f, 50.f};
    shapes[shapeIndex(PrimitiveKind::Triangle)] = {693, 30.f, 30.f};
    shapes[shapeIndex(PrimitiveKind::WideTriangle)] = {694, 60.f, 30.f};
    return shapes;
}

struct PrimitiveStyle {
    ObjectShape shape;
    int channel = 1;
    PlanStamp const* stamp = nullptr;
};

struct PrimitivePlacement {
    float pixelSize = 1.f;
    float originX = 0.f;
    float originY = 0.f;
    int imageHeight = 0;
    int group = 0;
    bool layered = true;
    int zLayer = -1;
    int backdropZLayer = 0;
};

namespace serialization {

inline void field(std::string& output, int key, int value) {
    output += ',' + std::to_string(key) + ',' + std::to_string(value);
}

inline void field(std::string& output, int key, float value) {
    if (!std::isfinite(value)) {
        // non-finite coordinates cannot be serialized; emit 0 so the primitive
        // stays parseable instead of unwinding through the editor path.
        output += ',' + std::to_string(key) + ",0";
        return;
    }
    std::array<char, 64> buffer{};
    int const n = std::snprintf(buffer.data(), buffer.size(), "%.6f", static_cast<double>(value));
    if (n <= 0 || static_cast<size_t>(n) >= buffer.size()) {
        output += ',' + std::to_string(key) + ",0";
        return;
    }
    output += ',' + std::to_string(key) + ',';
    output.append(buffer.data(), static_cast<size_t>(n));
}

} // namespace serialization

// used by the editor and by the native-texture regression renderer.
inline void appendSerializedPrimitive(std::string& output, Primitive const& object,
                                      PrimitiveStyle const& style,
                                      PrimitivePlacement const& placement) {
    auto const& shape = style.shape;
    auto const* stamp = style.stamp;
    float const boxWidth = object.width * placement.pixelSize;
    float const boxHeight = object.height * placement.pixelSize;
    float offsetX = stamp ? stamp->offsetX * object.width : 0.f;
    float offsetY = stamp ? stamp->offsetY * object.height : 0.f;
    if (stamp && std::abs(object.rotation) > 0.001f && (offsetX != 0.f || offsetY != 0.f)) {
        float const rad = object.rotation * 3.14159265358979323846f / 180.f;
        float const c = std::cos(rad);
        float const s = std::sin(rad);
        float const rx = offsetX * c - offsetY * s;
        float const ry = offsetX * s + offsetY * c;
        offsetX = rx;
        offsetY = ry;
    }
    float const x = placement.originX + (object.x + offsetX) * placement.pixelSize;
    float const y = placement.originY +
        (placement.imageHeight - object.y - offsetY) * placement.pixelSize;
    float scaleX = boxWidth / shape.width;
    float scaleY = boxHeight / shape.height;
    if (stamp) {
        bool const quarter = std::abs(std::fmod(std::abs(stamp->rotation), 180.f) - 90.f) < 0.5f;
        scaleX = (quarter ? boxHeight : boxWidth) / (quarter ? stamp->baseHeight : stamp->baseWidth);
        scaleY = (quarter ? boxWidth : boxHeight) / (quarter ? stamp->baseWidth : stamp->baseHeight);
    }
    auto wrapPositiveDeg = [](float deg) {
        float r = std::fmod(deg, 360.f);
        if (r < 0.f) r += 360.f;
        if (r >= 360.f - 0.0005f || r < 0.0005f) r = 0.f;
        return r;
    };
    float const rawRotation = stamp
        ? (stamp->rotation + object.rotation)
        : object.rotation +
            ((object.kind == PrimitiveKind::Triangle || object.kind == PrimitiveKind::WideTriangle) ? 180.f : 0.f);
    float const rotation = wrapPositiveDeg(rawRotation);
    output += "1," + std::to_string(stamp ? stamp->objectId : shape.id);
    serialization::field(output, 2, x);
    serialization::field(output, 3, y);
    serialization::field(output, 21, style.channel);
    output += ",64,1,67,1,96,1,121,1,134,1";
    serialization::field(output, 128, scaleX);
    serialization::field(output, 129, scaleY);
    if (rotation > 0.001f) serialization::field(output, 6, rotation);
    if (!stamp && std::abs(object.skew) > 0.001f) {
        serialization::field(output, 131, wrapPositiveDeg(rawRotation + object.skew));
        serialization::field(output, 132, rotation);
    }
    if (stamp && stamp->flipX) output += ",4,1";
    if (placement.layered) {
        serialization::field(output, 25, std::clamp<int>(object.layer, -999, 999));
        int const layer = placement.backdropZLayer != 0 && object.layer == -999
            ? placement.backdropZLayer : placement.zLayer;
        serialization::field(output, 24, layer != 0 ? layer : -1);
    }
    if (placement.group > 0) serialization::field(output, 57, placement.group);
    output += ';';
}

inline void appendSerializedGradientAnchor(
    std::string& output,
    float wx,
    float wy,
    int blockId,
    int colorChannel,
    int groupId
) {
    output += "1," + std::to_string(blockId);
    serialization::field(output, 2, wx);
    serialization::field(output, 3, wy);
    serialization::field(output, 21, colorChannel);
    output += ",64,1,67,1,96,1,121,1,128,0.050000,129,0.050000,134,1,135,1";
    if (groupId > 0) serialization::field(output, 57, groupId);
    output += ';';
}

inline void appendSerializedGradientTrigger(
    std::string& output,
    float tx,
    float ty,
    int gradientID,
    int baseChannel,
    int detailChannel,
    int blGroup,
    int brGroup,
    int tlGroup,
    int trGroup,
    GradientBlendMode blend,
    int triggerLayer,
    int eventGroup = 0
) {
    output += "1,2903";
    serialization::field(output, 2, tx);
    serialization::field(output, 3, ty);
    serialization::field(output, 21, baseChannel);
    serialization::field(output, 22, detailChannel);
    serialization::field(output, 174, static_cast<int>(blend));
    serialization::field(output, 202, triggerLayer);
    serialization::field(output, 203, blGroup);
    serialization::field(output, 204, brGroup);
    serialization::field(output, 205, tlGroup);
    serialization::field(output, 206, trGroup);
    output += ",207,1";
    serialization::field(output, 209, gradientID);
    output += ",456,1";
    if (eventGroup > 0) {
        output += ",62,1,87,1";
        serialization::field(output, 57, eventGroup);
    }
    output += ';';
}

inline void appendSerializedGradientDisable(
    std::string& output,
    float tx,
    float ty,
    int gradientID,
    int eventGroup = 0
) {
    output += "1,2903";
    serialization::field(output, 2, tx);
    serialization::field(output, 3, ty);
    output += ",208,1";
    serialization::field(output, 209, gradientID);
    if (eventGroup > 0) {
        output += ",62,1,87,1";
        serialization::field(output, 57, eventGroup);
    }
    output += ';';
}

} // namespace paimon::gifimport
