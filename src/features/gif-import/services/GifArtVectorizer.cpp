#include "GifArtVectorizer.hpp"
#include "GifMotionPlanner.hpp"
#include "GifParallel.hpp"
#include "GifShapeRaster.hpp"
#include "GifVectorMath.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>

namespace paimon::gifimport {

namespace {

Primitive fitStroke(std::vector<int> const& positions, int width, int color) {
    float meanX = 0.f;
    float meanY = 0.f;
    for (int position : positions) {
        meanX += static_cast<float>(position % width) + 0.5f;
        meanY += static_cast<float>(position / width) + 0.5f;
    }
    float const count = static_cast<float>(positions.size());
    meanX /= count;
    meanY /= count;

    float xx = 0.f;
    float xy = 0.f;
    float yy = 0.f;
    for (int position : positions) {
        float const x = static_cast<float>(position % width) + 0.5f - meanX;
        float const y = static_cast<float>(position / width) + 0.5f - meanY;
        xx += x * x;
        xy += x * y;
        yy += y * y;
    }
    float const angle = 0.5f * std::atan2(2.f * xy, xx - yy);
    float const cosine = std::cos(angle);
    float const sine = std::sin(angle);
    float minMajor = std::numeric_limits<float>::max();
    float maxMajor = std::numeric_limits<float>::lowest();
    float minMinor = std::numeric_limits<float>::max();
    float maxMinor = std::numeric_limits<float>::lowest();
    for (int position : positions) {
        float const x = static_cast<float>(position % width) + 0.5f - meanX;
        float const y = static_cast<float>(position / width) + 0.5f - meanY;
        float const major = x * cosine + y * sine;
        float const minor = -x * sine + y * cosine;
        minMajor = std::min(minMajor, major);
        maxMajor = std::max(maxMajor, major);
        minMinor = std::min(minMinor, minor);
        maxMinor = std::max(maxMinor, minor);
    }

    float const padding = 0.5f * (std::abs(cosine) + std::abs(sine));
    float const middleMajor = (minMajor + maxMajor) * 0.5f;
    float const middleMinor = (minMinor + maxMinor) * 0.5f;
    float const objectWidth = maxMajor - minMajor + padding * 2.f;
    float const measuredHeight = maxMinor - minMinor + padding * 2.f;
    float const areaHeight = count / std::max(objectWidth, 0.01f);
    return {
        meanX + middleMajor * cosine - middleMinor * sine,
        meanY + middleMajor * sine + middleMinor * cosine,
        objectWidth,
        std::min(measuredHeight, std::max(areaHeight, 0.7f)),
        angle * 180.f / kPi,
        static_cast<std::uint16_t>(color),
        PrimitiveKind::Stroke
    };
}

std::vector<int> uncovered(
    std::vector<int> const& positions,
    int width,
    std::vector<Primitive> const& objects
) {
    auto const shapes = xformsOf(objects);
    std::vector<int> result;
    for (int position : positions) {
        float const x = static_cast<float>(position % width) + 0.5f;
        float const y = static_cast<float>(position / width) + 0.5f;
        bool covered = false;
        for (auto const& shape : shapes) {
            if (shape.contains(x, y)) {
                covered = true;
                break;
            }
        }
        if (!covered) result.push_back(position);
    }
    return result;
}

struct ExtraCoverage {
    int total = 0;
    int blocked = 0;
};

ExtraCoverage extraCoverage(
    std::vector<int> const& positions,
    int width,
    int height,
    std::vector<Primitive> const& objects,
    std::vector<std::uint8_t> const& blocked
) {
    std::vector<std::uint8_t> target(static_cast<std::size_t>(width) * height, 0);
    for (int position : positions) target[static_cast<std::size_t>(position)] = 1;
    auto const shapes = xformsOf(objects);
    int minX = width;
    int minY = height;
    int maxX = -1;
    int maxY = -1;
    for (auto const& shape : shapes) {
        auto const box = xformBox(shape, width, height);
        minX = std::min(minX, box[0]);
        minY = std::min(minY, box[1]);
        maxX = std::max(maxX, box[2]);
        maxY = std::max(maxY, box[3]);
    }
    ExtraCoverage coverage;
    for (int y = minY; y <= maxY; ++y) {
        for (int x = minX; x <= maxX; ++x) {
            int const position = y * width + x;
            if (target[static_cast<std::size_t>(position)]) continue;
            bool centerCovered = false;
            for (auto const& shape : shapes) {
                if (shape.contains(x + 0.5f, y + 0.5f)) {
                    centerCovered = true;
                    break;
                }
            }
            if (centerCovered) ++coverage.total;
            if (blocked.size() != target.size() ||
                !blocked[static_cast<std::size_t>(position)]) {
                continue;
            }
            bool touchesBlocked = false;
            for (int sampleY = 0; sampleY < 4 && !touchesBlocked; ++sampleY) {
                for (int sampleX = 0; sampleX < 4 && !touchesBlocked; ++sampleX) {
                    float const xx = x + (sampleX + 0.5f) / 4.f;
                    float const yy = y + (sampleY + 0.5f) / 4.f;
                    touchesBlocked = std::any_of(
                        shapes.begin(), shapes.end(), [&](ShapeXform const& shape) {
                            return shape.contains(xx, yy);
                        });
                }
            }
            if (touchesBlocked) ++coverage.blocked;
        }
    }
    return coverage;
}

void consider(
    std::vector<Primitive> objects,
    std::vector<int> const& positions,
    int width,
    int height,
    int color,
    std::vector<std::uint8_t> const& blocked,
    std::vector<Primitive>& best,
    float& bestScore
) {
    auto missing = uncovered(positions, width, objects);
    if (!missing.empty()) {
        auto residual = packBlocks(missing, width, height, color);
        objects.insert(objects.end(), residual.begin(), residual.end());
    }
    auto const extra = extraCoverage(positions, width, height, objects, blocked);
    bool const hasStroke = std::any_of(objects.begin(), objects.end(), [](Primitive const& object) {
        return object.kind == PrimitiveKind::Stroke;
    });
    int const divisor = hasStroke ? 3 : 12;
    int const extraLimit = std::max(1, static_cast<int>(positions.size() / divisor));
    if (extra.blocked > 0 || extra.total > extraLimit) return;
    float const score = static_cast<float>(objects.size()) +
        extra.total * (hasStroke ? 0.2f : 0.45f);
    if (score + 0.001f >= bestScore) return;
    bestScore = score;
    best = std::move(objects);
}

std::vector<Primitive> segmentedStrokes(
    std::vector<int> positions,
    int width,
    int height,
    int color,
    std::vector<std::uint8_t> const& blocked,
    int depth
) {
    auto best = packBlocks(positions, width, height, color);
    float bestScore = static_cast<float>(best.size());
    if (positions.size() < 3) return best;

    auto stroke = fitStroke(positions, width, color);
    float const aspect = std::max(stroke.width, stroke.height) /
        std::max(std::min(stroke.width, stroke.height), 0.01f);
    if (aspect >= 1.45f) {
        consider({stroke}, positions, width, height, color, blocked, best, bestScore);
    }
    if (depth >= 4 || positions.size() < 10) return best;

    float const angle = stroke.rotation * kPi / 180.f;
    float const cosine = std::cos(angle);
    float const sine = std::sin(angle);
    std::sort(positions.begin(), positions.end(), [&](int left, int right) {
        auto projection = [&](int position) {
            return (static_cast<float>(position % width) + 0.5f) * cosine +
                (static_cast<float>(position / width) + 0.5f) * sine;
        };
        return projection(left) < projection(right);
    });
    auto middle = positions.begin() + static_cast<std::ptrdiff_t>(positions.size() / 2);
    std::vector<int> left(positions.begin(), middle);
    std::vector<int> right(middle, positions.end());
    auto split = segmentedStrokes(std::move(left), width, height, color, blocked, depth + 1);
    auto tail = segmentedStrokes(std::move(right), width, height, color, blocked, depth + 1);
    split.insert(split.end(), tail.begin(), tail.end());
    consider(std::move(split), positions, width, height, color, blocked, best, bestScore);
    return best;
}

std::vector<Primitive> skeletonStrokes(
    std::vector<int> const& component,
    int sourceWidth,
    int color
) {
    auto skeleton = thin(component, sourceWidth);
    auto paths = skeletonPaths(skeleton);
    float pathLength = 0.f;
    std::vector<std::vector<Point>> points;
    points.reserve(paths.size());
    for (auto const& path : paths) {
        auto& converted = points.emplace_back();
        converted.reserve(path.size());
        for (int position : path) {
            converted.push_back({
                static_cast<float>(position % skeleton.width + skeleton.offsetX) + 0.5f,
                static_cast<float>(position / skeleton.width + skeleton.offsetY) + 0.5f
            });
        }
        for (std::size_t i = 1; i < converted.size(); ++i) {
            pathLength += pointDistance(converted[i - 1], converted[i]);
        }
    }
    if (pathLength <= 0.01f) return {};

    float const thickness = std::clamp(
        static_cast<float>(component.size()) / pathLength, 0.7f, 12.f);
    float const tolerance = std::clamp(thickness * 0.3f, 0.45f, 1.1f);
    std::vector<Primitive> objects;
    auto appendPath = [&](std::vector<Point> const& path) {
        auto reduced = simplify(path, tolerance);
        for (std::size_t i = 1; i < reduced.size(); ++i) {
            auto const& first = reduced[i - 1];
            auto const& last = reduced[i];
            float const length = pointDistance(first, last);
            if (length <= 0.1f) continue;
            objects.push_back({
                (first.x + last.x) * 0.5f,
                (first.y + last.y) * 0.5f,
                length + thickness * 0.72f,
                thickness * 1.05f,
                std::atan2(last.y - first.y, last.x - first.x) * 180.f / kPi,
                static_cast<std::uint16_t>(color),
                PrimitiveKind::Stroke
            });
        }
    };

    for (auto const& path : points) {
        if (path.size() < 2) continue;
        if (path.size() > 3 && pointDistance(path.front(), path.back()) < 0.01f) {
            std::size_t split = 1;
            float farthest = 0.f;
            for (std::size_t i = 1; i + 1 < path.size(); ++i) {
                float const distance = pointDistance(path.front(), path[i]);
                if (distance > farthest) {
                    farthest = distance;
                    split = i;
                }
            }
            std::vector<Point> first(
                path.begin(), path.begin() + static_cast<std::ptrdiff_t>(split + 1));
            std::vector<Point> second(
                path.begin() + static_cast<std::ptrdiff_t>(split), path.end());
            appendPath(first);
            appendPath(second);
        } else {
            appendPath(path);
        }
    }
    return objects;
}

} // namespace

std::vector<Primitive> packBlocks(
    std::vector<int> const& positions,
    int width,
    int height,
    int color,
    std::vector<std::uint8_t> const& spare
) {
    if (positions.empty() || width <= 0 || height <= 0) return {};

    auto const box = bounds(positions, width);
    int const localWidth = box[2] - box[0] + 1;
    int const localHeight = box[3] - box[1] + 1;
    std::vector<std::uint8_t> source(
        static_cast<std::size_t>(localWidth) * localHeight, 0);
    for (int position : positions) {
        if (position < 0 || position >= width * height) continue;
        int const x = position % width - box[0];
        int const y = position / width - box[1];
        source[static_cast<std::size_t>(y) * localWidth + x] = 1;
    }
    // 1 is a cell to cover, 2 a cell that may be stepped on in passing.
    bool const hasSpare = spare.size() == static_cast<std::size_t>(width) * height;
    if (hasSpare) {
        for (int y = 0; y < localHeight; ++y) {
            for (int x = 0; x < localWidth; ++x) {
                auto& cell = source[static_cast<std::size_t>(y) * localWidth + x];
                if (cell) continue;
                auto const global =
                    static_cast<std::size_t>(y + box[1]) * width + x + box[0];
                if (spare[global]) cell = 2;
            }
        }
    }

    struct Rect {
        int x = 0;
        int y = 0;
        int width = 0;
        int height = 0;
    };
    // prefers covering pending cells, not area; ties go to the largest.
    auto sweep = [](std::vector<std::uint8_t> cells, int gridWidth, int gridHeight) {
        std::vector<int> rowSum(
            static_cast<std::size_t>(gridHeight) * (gridWidth + 1), 0);
        auto rebuildRow = [&](int y) {
            auto* row = &rowSum[static_cast<std::size_t>(y) * (gridWidth + 1)];
            for (int x = 0; x < gridWidth; ++x) {
                row[x + 1] = row[x] +
                    (cells[static_cast<std::size_t>(y) * gridWidth + x] == 1 ? 1 : 0);
            }
        };
        for (int y = 0; y < gridHeight; ++y) rebuildRow(y);
        auto pending = [&](int y, int from, int to) {
            auto const* row = &rowSum[static_cast<std::size_t>(y) * (gridWidth + 1)];
            return row[to] - row[from];
        };

        std::vector<Rect> rectangles;
        for (int y = 0; y < gridHeight; ++y) {
            for (int x = 0; x < gridWidth; ++x) {
                if (cells[static_cast<std::size_t>(y) * gridWidth + x] != 1) continue;
                int maxWidth = 0;
                while (x + maxWidth < gridWidth &&
                       cells[static_cast<std::size_t>(y) * gridWidth + x + maxWidth]) {
                    ++maxWidth;
                }
                int bestWidth = maxWidth;
                int bestHeight = 1;
                int bestArea = maxWidth;
                int bestCovered = pending(y, x, x + maxWidth);
                int runningWidth = maxWidth;
                int covered = bestCovered;
                for (int yy = y + 1; yy < gridHeight; ++yy) {
                    int rowWidth = 0;
                    while (rowWidth < runningWidth &&
                           cells[static_cast<std::size_t>(yy) * gridWidth + x + rowWidth]) {
                        ++rowWidth;
                    }
                    if (rowWidth == 0) break;
                    if (rowWidth < runningWidth) {
                        runningWidth = rowWidth;
                        covered = 0;
                        for (int row = y; row < yy; ++row) {
                            covered += pending(row, x, x + runningWidth);
                        }
                    }
                    covered += pending(yy, x, x + runningWidth);
                    int const area = runningWidth * (yy - y + 1);
                    if (covered > bestCovered ||
                        (covered == bestCovered && area > bestArea)) {
                        bestCovered = covered;
                        bestArea = area;
                        bestWidth = runningWidth;
                        bestHeight = yy - y + 1;
                    }
                }
                for (int yy = y; yy < y + bestHeight; ++yy) {
                    for (int xx = x; xx < x + bestWidth; ++xx) {
                        auto& cell = cells[static_cast<std::size_t>(yy) * gridWidth + xx];
                        if (cell == 1) cell = 2;
                    }
                    rebuildRow(yy);
                }
                rectangles.push_back({x, y, bestWidth, bestHeight});
            }
        }
        return rectangles;
    };

    std::vector<Rect> best;
    // the greedy sweep is directional, so try every mirrored and transposed view.
    for (int transform = 0; transform < 8; ++transform) {
        bool const transpose = transform >= 4;
        bool const flipX = (transform & 1) != 0;
        bool const flipY = (transform & 2) != 0;
        int const transformedWidth = transpose ? localHeight : localWidth;
        int const transformedHeight = transpose ? localWidth : localHeight;
        std::vector<std::uint8_t> cells(
            static_cast<std::size_t>(transformedWidth) * transformedHeight, 0);
        for (int y = 0; y < localHeight; ++y) {
            for (int x = 0; x < localWidth; ++x) {
                auto const value = source[static_cast<std::size_t>(y) * localWidth + x];
                if (!value) continue;
                int xx = transpose ? y : x;
                int yy = transpose ? x : y;
                if (flipX) xx = transformedWidth - 1 - xx;
                if (flipY) yy = transformedHeight - 1 - yy;
                cells[static_cast<std::size_t>(yy) * transformedWidth + xx] = value;
            }
        }

        auto transformed = sweep(
            std::move(cells), transformedWidth, transformedHeight);
        std::vector<Rect> candidate;
        candidate.reserve(transformed.size());
        for (auto const& rectangle : transformed) {
            int minX = localWidth;
            int minY = localHeight;
            int maxX = -1;
            int maxY = -1;
            for (auto const [tx, ty] : std::array<std::pair<int, int>, 4>{
                     std::pair{rectangle.x, rectangle.y},
                     std::pair{rectangle.x + rectangle.width - 1, rectangle.y},
                     std::pair{rectangle.x, rectangle.y + rectangle.height - 1},
                     std::pair{rectangle.x + rectangle.width - 1,
                               rectangle.y + rectangle.height - 1}}) {
                int xx = flipX ? transformedWidth - 1 - tx : tx;
                int yy = flipY ? transformedHeight - 1 - ty : ty;
                int const x = transpose ? yy : xx;
                int const y = transpose ? xx : yy;
                minX = std::min(minX, x);
                minY = std::min(minY, y);
                maxX = std::max(maxX, x);
                maxY = std::max(maxY, y);
            }
            int const rectangleWidth = maxX - minX + 1;
            int const rectangleHeight = maxY - minY + 1;
            candidate.push_back({minX, minY, rectangleWidth, rectangleHeight});
        }
        if (best.empty() || candidate.size() < best.size()) {
            best = std::move(candidate);
        }
        if (best.size() == 1) break;
    }

    std::vector<Primitive> objects;
    objects.reserve(best.size());
    for (auto const& rectangle : best) {
        objects.push_back({
            box[0] + rectangle.x + rectangle.width * 0.5f,
            box[1] + rectangle.y + rectangle.height * 0.5f,
            static_cast<float>(rectangle.width),
            static_cast<float>(rectangle.height),
            0.f,
            static_cast<std::uint16_t>(color),
            PrimitiveKind::Block
        });
    }
    return objects;
}

std::vector<Primitive> vectorizeArt(
    std::vector<int> const& positions,
    int width,
    int height,
    int color,
    std::vector<std::uint8_t> const& blocked
) {
    std::vector<Primitive> output;
    for (auto const& component : connectedComponents(positions, width, height)) {
        auto best = packBlocks(component, width, height, color);
        float bestScore = static_cast<float>(best.size());
        auto const box = bounds(component, width);
        float const boxWidth = static_cast<float>(box[2] - box[0] + 1);
        float const boxHeight = static_cast<float>(box[3] - box[1] + 1);
        float const centerX = (box[0] + box[2] + 1) * 0.5f;
        float const centerY = (box[1] + box[3] + 1) * 0.5f;

        if (boxWidth >= 3.f && boxHeight >= 3.f) {
            consider({{
                centerX, centerY, boxWidth, boxHeight, 0.f,
                static_cast<std::uint16_t>(color), PrimitiveKind::Circle
            }}, component, width, height, color, blocked, best, bestScore);

            for (int quarter = 0; quarter < 4; ++quarter) {
                bool const sideways = quarter % 2 != 0;
                float const localWidth = sideways ? boxHeight : boxWidth;
                float const localHeight = sideways ? boxWidth : boxHeight;
                PrimitiveKind const kind = localWidth / std::max(localHeight, 0.01f) >= 1.5f
                    ? PrimitiveKind::WideTriangle
                    : PrimitiveKind::Triangle;
                consider({{
                    centerX, centerY, localWidth, localHeight, quarter * 90.f,
                    static_cast<std::uint16_t>(color), kind
                }}, component, width, height, color, blocked, best, bestScore);
            }
        }

        if (component.size() >= 3) {
            auto strokes = segmentedStrokes(component, width, height, color, blocked, 0);
            consider(
                std::move(strokes), component, width, height, color, blocked, best, bestScore);
        }
        if (component.size() >= 8) {
            auto strokes = skeletonStrokes(component, width, color);
            if (!strokes.empty()) {
                consider(
                    std::move(strokes), component, width, height, color, blocked,
                    best, bestScore);
            }
        }
        output.insert(output.end(), best.begin(), best.end());
    }
    return output;
}

std::vector<std::uint8_t> renderPlanFrame(
    ImportPlan const& plan,
    int frame,
    int scale
) {
    return renderPlanFrame(plan, frame, scale, false);
}

std::vector<std::uint8_t> renderPlanFrame(
    ImportPlan const& plan,
    int frame,
    int scale,
    bool antialias
) {
    if (!plan.gradientPatches.empty()) {
        if (antialias && scale > 0 && scale <= 4) {
            auto const samples = renderPlanFrame(plan, frame, scale * 2, false);
            int const width = plan.width * scale, height = plan.height * scale;
            std::vector<std::uint8_t> result(static_cast<std::size_t>(width) * height * 4, 0);
            for (int y = 0; y < height; ++y) {
                for (int x = 0; x < width; ++x) {
                    std::array<unsigned int, 4> sum{};
                    for (int dy = 0; dy < 2; ++dy) for (int dx = 0; dx < 2; ++dx) {
                        auto const src = (static_cast<std::size_t>(y * 2 + dy) * width * 2 + x * 2 + dx) * 4;
                        unsigned int const alpha = samples[src + 3];
                        for (int c = 0; c < 3; ++c) sum[c] += samples[src + c] * alpha;
                        sum[3] += alpha;
                    }
                    auto const dst = (static_cast<std::size_t>(y) * width + x) * 4;
                    result[dst + 3] = static_cast<std::uint8_t>((sum[3] + 2) / 4);
                    if (sum[3]) {
                        for (int c = 0; c < 3; ++c) {
                            result[dst + c] = static_cast<std::uint8_t>((sum[c] + sum[3] / 2) / sum[3]);
                        }
                    }
                }
            }
            return result;
        }
        scale = std::clamp(scale, 1, 8);
        int const outW = plan.width * scale;
        int const outH = plan.height * scale;
        int const clampedFrame = std::clamp(frame, 0, std::max(static_cast<int>(plan.frames.size()) - 1, 0));
        std::vector<float> fb(static_cast<std::size_t>(outW) * outH * 4, 0.f);

        std::vector<GradientPatch const*> active;
        active.reserve(plan.gradientPatches.size());
        for (auto const& patch : plan.gradientPatches) {
            if (patch.disable) continue;
            if (patch.frame >= 0 && patch.frame != clampedFrame) continue;
            active.push_back(&patch);
        }
        std::stable_sort(active.begin(), active.end(), [](GradientPatch const* a, GradientPatch const* b) {
            return a->triggerLayer < b->triggerLayer;
        });

        auto colorAndAlpha = [&](std::uint16_t idx) -> std::array<float, 4> {
            if (idx >= plan.palette.size()) return {0.f, 0.f, 0.f, 0.f};
            auto const& c = plan.palette[idx];
            float const op = idx < plan.paletteOpacities.size()
                ? std::clamp(plan.paletteOpacities[idx], 0.f, 1.f)
                : (static_cast<int>(idx) == plan.transparentPaletteIndex ? 0.f : 1.f);
            return {static_cast<float>(c.r), static_cast<float>(c.g), static_cast<float>(c.b), op};
        };

        auto rasterTri = [&](
            float ax, float ay, float ta,
            float bx, float by, float tb,
            float cx, float cy, float tc,
            std::array<float, 4> const& topCol,
            std::array<float, 4> const& botCol,
            GradientBlendMode blend
        ) {
            auto edge = [](float x0, float y0, float x1, float y1, float px, float py) {
                return (x1 - x0) * (py - y0) - (y1 - y0) * (px - x0);
            };
            float area2 = edge(ax, ay, bx, by, cx, cy);
            if (std::abs(area2) < 1e-4f) return;
            if (area2 < 0.f) {
                std::swap(bx, cx);
                std::swap(by, cy);
                std::swap(tb, tc);
                area2 = -area2;
            }
            float const invArea2 = 1.f / area2;
            int const xMin = std::max(0, static_cast<int>(std::floor(std::min({ax, bx, cx}) * scale)));
            int const xMax = std::min(outW - 1, static_cast<int>(std::ceil(std::max({ax, bx, cx}) * scale)));
            int const yMin = std::max(0, static_cast<int>(std::floor(std::min({ay, by, cy}) * scale)));
            int const yMax = std::min(outH - 1, static_cast<int>(std::ceil(std::max({ay, by, cy}) * scale)));
            float const invScale = 1.f / static_cast<float>(scale);

            for (int y = yMin; y <= yMax; ++y) {
                float const py = (static_cast<float>(y) + 0.5f) * invScale;
                std::size_t const rowBase = static_cast<std::size_t>(y) * outW;
                for (int x = xMin; x <= xMax; ++x) {
                    float const px = (static_cast<float>(x) + 0.5f) * invScale;
                    float const w0 = edge(bx, by, cx, cy, px, py) * invArea2;
                    float const w1 = edge(cx, cy, ax, ay, px, py) * invArea2;
                    float const w2 = 1.f - w0 - w1;
                    if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f) continue;

                    float const t = std::clamp(w0 * ta + w1 * tb + w2 * tc, 0.f, 1.f);
                    float const sr = botCol[0] * (1.f - t) + topCol[0] * t;
                    float const sg = botCol[1] * (1.f - t) + topCol[1] * t;
                    float const sb = botCol[2] * (1.f - t) + topCol[2] * t;
                    float const sa = std::clamp(botCol[3] * (1.f - t) + topCol[3] * t, 0.f, 1.f);
                    if (sa <= 0.f) continue;

                    std::size_t const idx = (rowBase + x) * 4;
                    float const da = fb[idx + 3];
                    if (blend == GradientBlendMode::Additive) {
                        fb[idx] = std::min(255.f, fb[idx] + sr * sa);
                        fb[idx + 1] = std::min(255.f, fb[idx + 1] + sg * sa);
                        fb[idx + 2] = std::min(255.f, fb[idx + 2] + sb * sa);
                        fb[idx + 3] = std::max(da, sa);
                    } else if (blend == GradientBlendMode::Multiply) {
                        float const mr = (fb[idx] / 255.f) * (sr / 255.f) * 255.f;
                        float const mg = (fb[idx + 1] / 255.f) * (sg / 255.f) * 255.f;
                        float const mb = (fb[idx + 2] / 255.f) * (sb / 255.f) * 255.f;
                        fb[idx] = mr * sa + fb[idx] * (1.f - sa);
                        fb[idx + 1] = mg * sa + fb[idx + 1] * (1.f - sa);
                        fb[idx + 2] = mb * sa + fb[idx + 2] * (1.f - sa);
                        fb[idx + 3] = std::max(da, sa);
                    } else if (blend == GradientBlendMode::Invert) {
                        float const ir = 255.f - fb[idx];
                        float const ig = 255.f - fb[idx + 1];
                        float const ib = 255.f - fb[idx + 2];
                        fb[idx] = ir * sa + fb[idx] * (1.f - sa);
                        fb[idx + 1] = ig * sa + fb[idx + 1] * (1.f - sa);
                        fb[idx + 2] = ib * sa + fb[idx + 2] * (1.f - sa);
                        fb[idx + 3] = std::max(da, sa);
                    } else {
                        float const outA = sa + da * (1.f - sa);
                        if (outA <= 0.f) continue;
                        fb[idx] = (sr * sa + fb[idx] * da * (1.f - sa)) / outA;
                        fb[idx + 1] = (sg * sa + fb[idx + 1] * da * (1.f - sa)) / outA;
                        fb[idx + 2] = (sb * sa + fb[idx + 2] * da * (1.f - sa)) / outA;
                        fb[idx + 3] = outA;
                    }
                }
            }
        };

        auto const& verts = plan.gradientVertices;
        for (auto const* patch : active) {
            if (patch->bl >= verts.size() || patch->br >= verts.size() ||
                patch->tl >= verts.size() || patch->tr >= verts.size()) {
                continue;
            }
            auto const& vBL = verts[patch->bl];
            auto const& vBR = verts[patch->br];
            auto const& vTL = verts[patch->tl];
            auto const& vTR = verts[patch->tr];
            auto const topCol = colorAndAlpha(patch->topColor);
            auto const botCol = colorAndAlpha(patch->bottomColor);

            // GL_TRIANGLE_STRIP: (BL, BR, TL, TR) -> (BL, BR, TL) and (BR, TR, TL)
            rasterTri(vBL.x, vBL.y, 0.f, vBR.x, vBR.y, 0.f, vTL.x, vTL.y, 1.f,
                topCol, botCol, patch->blend);
            rasterTri(vBR.x, vBR.y, 0.f, vTR.x, vTR.y, 1.f, vTL.x, vTL.y, 1.f,
                topCol, botCol, patch->blend);
        }

        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(outW) * outH * 4, 0);
        for (std::size_t i = 0; i < fb.size(); i += 4) {
            float const a = std::clamp(fb[i + 3], 0.f, 1.f);
            if (a <= 0.f) continue;
            pixels[i] = static_cast<std::uint8_t>(std::lround(std::clamp(fb[i], 0.f, 255.f)));
            pixels[i + 1] = static_cast<std::uint8_t>(std::lround(std::clamp(fb[i + 1], 0.f, 255.f)));
            pixels[i + 2] = static_cast<std::uint8_t>(std::lround(std::clamp(fb[i + 2], 0.f, 255.f)));
            pixels[i + 3] = static_cast<std::uint8_t>(std::lround(a * 255.f));
        }
        return pixels;
    }

    // composite all shapes on the same sample grid before filtering. Per-shape
    // coverage alpha leaves dark seams between adjacent opaque objects.
    if (antialias && usesPaintGeometry(plan.mode) && scale > 0 && scale <= 4) {
        auto const samples = renderPlanFrame(plan, frame, scale * 2, false);
        int const width = plan.width * scale, height = plan.height * scale;
        std::vector<std::uint8_t> result(static_cast<std::size_t>(width) * height * 4, 0);
        auto downsampleRows = [&](int yBegin, int yEnd) {
            for (int y = yBegin; y < yEnd; ++y) {
                for (int x = 0; x < width; ++x) {
                    std::array<unsigned int, 4> sum{};
                    for (int dy = 0; dy < 2; ++dy) for (int dx = 0; dx < 2; ++dx) {
                        auto const source = (static_cast<std::size_t>(y * 2 + dy) * width * 2 + x * 2 + dx) * 4;
                        unsigned int const alpha = samples[source + 3];
                        for (int channel = 0; channel < 3; ++channel) sum[channel] += samples[source + channel] * alpha;
                        sum[3] += alpha;
                    }
                    auto const target = (static_cast<std::size_t>(y) * width + x) * 4;
                    result[target + 3] = static_cast<std::uint8_t>((sum[3] + 2) / 4);
                    if (sum[3]) for (int channel = 0; channel < 3; ++channel)
                        result[target + channel] = static_cast<std::uint8_t>((sum[channel] + sum[3] / 2) / sum[3]);
                }
            }
        };
        if (height >= 64) {
            int const stripeH = 32;
            int const numStripes = (height + stripeH - 1) / stripeH;
            parallelFor(static_cast<std::size_t>(numStripes), [&](std::size_t s) {
                int const y0 = static_cast<int>(s) * stripeH;
                downsampleRows(y0, std::min(height, y0 + stripeH));
            });
        } else {
            downsampleRows(0, height);
        }
        return result;
    }
    scale = std::clamp(scale, 1, 8);
    int const outputWidth = plan.width * scale;
    int const outputHeight = plan.height * scale;
    std::vector<std::uint8_t> pixels(
        static_cast<std::size_t>(outputWidth) * outputHeight * 4, 0);
    frame = std::clamp(frame, 0, std::max(static_cast<int>(plan.frames.size()) - 1, 0));

    std::vector<float> light;
    if (usesSoftGeometry(plan.mode)) light.assign(pixels.size(), 0.f);

    auto draw = [&](Primitive const& object) {
        if (object.color >= plan.palette.size()) return;
        auto const& color = plan.palette[object.color];
        float const opacityScale = object.color < plan.glowOpacityScales.size()
            ? plan.glowOpacityScales[object.color] : 1.f;
        float const opacity = object.color >= plan.glowPaletteStart
            ? std::clamp(plan.glowOpacity * opacityScale, 0.f, 1.f) : 1.f;
        if (usesSoftGeometry(plan.mode) && object.kind == PrimitiveKind::Stamp &&
            object.stamp < plan.stamps.size()) {
            auto const& mask = plan.stamps[object.stamp].mask;
            if (mask.empty() || object.width <= 0.f || object.height <= 0.f) return;
            bool const rotated = std::abs(object.rotation) > 0.001f;
            float cosA = 1.f, sinA = 0.f;
            float extX = object.width * 0.5f;
            float extY = object.height * 0.5f;
            if (rotated) {
                float const rad = object.rotation * kPi / 180.f;
                cosA = std::cos(rad);
                sinA = std::sin(rad);
                extX = std::abs(cosA) * object.width * 0.5f + std::abs(sinA) * object.height * 0.5f;
                extY = std::abs(sinA) * object.width * 0.5f + std::abs(cosA) * object.height * 0.5f;
            }
            int const left = std::max(0, static_cast<int>(std::floor((object.x - extX) * scale)));
            int const right = std::min(outputWidth, static_cast<int>(std::ceil((object.x + extX) * scale)));
            int const top = std::max(0, static_cast<int>(std::floor((object.y - extY) * scale)));
            int const bottom = std::min(outputHeight, static_cast<int>(std::ceil((object.y + extY) * scale)));
            float const invScale = 1.f / static_cast<float>(scale);
            float const invW = 1.f / object.width;
            float const invH = 1.f / object.height;
            float const maxMx = static_cast<float>(mask.width - 1);
            float const maxMy = static_cast<float>(mask.height - 1);
            float const cr = color.r * opacity;
            float const cg = color.g * opacity;
            float const cb = color.b * opacity;
            float const effAlpha = std::max({cr, cg, cb}) * (1.f / 255.f);
            auto const* cov = mask.coverage.data();
            int const mw = mask.width;
            int const mh = mask.height;
            for (int y = top; y < bottom; ++y) {
                float const sy = (y + 0.5f) * invScale - object.y;
                std::size_t const rowBase = static_cast<std::size_t>(y) * outputWidth;
                if (!rotated) {
                    float const v = sy * invH + 0.5f;
                    if (v < 0.f || v >= 1.f) continue;
                    float const my = std::clamp(v * mh - 0.5f, 0.f, maxMy);
                    int const y0 = static_cast<int>(my);
                    int const y1 = std::min(y0 + 1, mh - 1);
                    float const fy = my - y0;
                    float const iy = 1.f - fy;
                    auto const* row0 = cov + static_cast<std::size_t>(y0) * mw;
                    auto const* row1 = cov + static_cast<std::size_t>(y1) * mw;
                    for (int x = left; x < right; ++x) {
                        float const u = ((x + 0.5f) * invScale - object.x) * invW + 0.5f;
                        if (u < 0.f || u >= 1.f) continue;
                        float const mx = std::clamp(u * mw - 0.5f, 0.f, maxMx);
                        int const x0 = static_cast<int>(mx);
                        int const x1 = std::min(x0 + 1, mw - 1);
                        float const fx = mx - x0;
                        float const m = ((row0[x0] * (1.f - fx) + row0[x1] * fx) * iy +
                            (row1[x0] * (1.f - fx) + row1[x1] * fx) * fy) * (1.f / 255.f);
                        if (m <= 0.f) continue;
                        std::size_t const index = (rowBase + x) * 4;
                        light[index] += cr * m;
                        light[index + 1] += cg * m;
                        light[index + 2] += cb * m;
                        light[index + 3] += effAlpha * m;
                    }
                } else {
                    for (int x = left; x < right; ++x) {
                        float const sx = (x + 0.5f) * invScale - object.x;
                        float const lx = sx * cosA + sy * sinA;
                        float const ly = -sx * sinA + sy * cosA;
                        float const u = lx * invW + 0.5f;
                        float const v = ly * invH + 0.5f;
                        if (u < 0.f || v < 0.f || u >= 1.f || v >= 1.f) continue;
                        float const mx = std::clamp(u * mw - 0.5f, 0.f, maxMx);
                        float const my = std::clamp(v * mh - 0.5f, 0.f, maxMy);
                        int const x0 = static_cast<int>(mx);
                        int const y0 = static_cast<int>(my);
                        int const x1 = std::min(x0 + 1, mw - 1);
                        int const y1 = std::min(y0 + 1, mh - 1);
                        float const fx = mx - x0;
                        float const fy = my - y0;
                        auto const* row0 = cov + static_cast<std::size_t>(y0) * mw;
                        auto const* row1 = cov + static_cast<std::size_t>(y1) * mw;
                        float const m = ((row0[x0] * (1.f - fx) + row0[x1] * fx) * (1.f - fy) +
                            (row1[x0] * (1.f - fx) + row1[x1] * fx) * fy) * (1.f / 255.f);
                        if (m <= 0.f) continue;
                        std::size_t const index = (rowBase + x) * 4;
                        light[index] += cr * m;
                        light[index + 1] += cg * m;
                        light[index + 2] += cb * m;
                        light[index + 3] += effAlpha * m;
                    }
                }
            }
            return;
        }
        auto const shape = xformOf(object, plan.stamps);
        forEachSample(shape, plan.width, plan.height, scale, [&](int x, int y) {
            auto const index = (static_cast<std::size_t>(y) * outputWidth + x) * 4;
            float const alpha = std::clamp(opacity, 0.f, 1.f);
            float const destinationAlpha = pixels[index + 3] / 255.f;
            float const outputAlpha = alpha + destinationAlpha * (1.f - alpha);
            if (outputAlpha <= 0.f) return false;
            std::array<std::uint8_t, 3> const rgb{color.r, color.g, color.b};
            for (int channel = 0; channel < 3; ++channel) {
                pixels[index + channel] = static_cast<std::uint8_t>(std::lround(std::clamp(
                    (rgb[channel] * alpha + pixels[index + channel] * destinationAlpha * (1.f - alpha)) /
                        outputAlpha, 0.f, 255.f)));
            }
            pixels[index + 3] = static_cast<std::uint8_t>(std::lround(outputAlpha * 255.f));
            return false;
        });
    };

    std::vector<Primitive> moved;
    for (auto const& track : plan.motionTracks) {
        if (!visibleAt(track.mask, frame)) continue;
        auto const* key = keyAt(track, frame);
        if (!key) continue;
        for (auto const& object : track.objects) {
            auto shifted = object;
            shifted.x += static_cast<float>(key->x);
            shifted.y += static_cast<float>(key->y);
            moved.push_back(shifted);
        }
    }

    std::vector<Primitive const*> visible;
    visible.reserve(plan.staticObjects.size() + moved.size());
    for (auto const& object : plan.staticObjects) visible.push_back(&object);
    for (auto const& object : moved) visible.push_back(&object);
    for (auto const& track : plan.tracks) {
        if (track.mask.empty() ||
            (track.mask[static_cast<std::size_t>(frame / 64)] &
             (std::uint64_t{1} << (frame % 64))) == 0) {
            continue;
        }
        for (auto const& object : track.objects) visible.push_back(&object);
    }
    std::stable_sort(visible.begin(), visible.end(), [](auto* left, auto* right) {
        return left->layer < right->layer;
    });
    if (!usesSoftGeometry(plan.mode) && visible.size() >= 16 && outputHeight >= 64) {
        struct PreparedDraw {
            ShapeXform shape{};
            Color color{};
            float alpha = 1.f;
            int yMin = 1;
            int yMax = 0;
        };
        std::vector<PreparedDraw> items(visible.size());
        auto prep = [&](std::size_t i) {
            auto const& object = *visible[i];
            if (object.color >= plan.palette.size()) return;
            auto& item = items[i];
            item.color = plan.palette[object.color];
            float const opacityScale = object.color < plan.glowOpacityScales.size()
                ? plan.glowOpacityScales[object.color] : 1.f;
            float const opacity = object.color >= plan.glowPaletteStart
                ? std::clamp(plan.glowOpacity * opacityScale, 0.f, 1.f) : 1.f;
            item.alpha = std::clamp(opacity, 0.f, 1.f);
            item.shape = xformOf(object, plan.stamps);
            auto const box = xformBox(item.shape, plan.width, plan.height);
            if (box[2] >= box[0] && box[3] >= box[1]) {
                item.yMin = box[1] * scale;
                item.yMax = (box[3] + 1) * scale - 1;
            }
        };
        if (visible.size() >= 128) parallelFor(visible.size(), prep);
        else for (std::size_t i = 0; i < visible.size(); ++i) prep(i);

        int const stripeH = 32;
        int const numStripes = (outputHeight + stripeH - 1) / stripeH;
        parallelFor(static_cast<std::size_t>(numStripes), [&](std::size_t s) {
            int const rowBegin = static_cast<int>(s) * stripeH;
            int const rowEnd = std::min(outputHeight, rowBegin + stripeH);
            for (auto const& item : items) {
                if (item.yMax < rowBegin || item.yMin >= rowEnd) continue;
                if (item.alpha >= 1.f) {
                    forEachSampleInRows(
                        item.shape, plan.width, plan.height, scale, rowBegin, rowEnd,
                        [&](int x, int y) {
                            auto const index = (static_cast<std::size_t>(y) * outputWidth + x) * 4;
                            pixels[index] = item.color.r;
                            pixels[index + 1] = item.color.g;
                            pixels[index + 2] = item.color.b;
                            pixels[index + 3] = 255;
                            return false;
                        });
                } else if (item.alpha > 0.f) {
                    float const alpha = item.alpha;
                    float const invAlpha = 1.f - alpha;
                    std::array<std::uint8_t, 3> const rgb{item.color.r, item.color.g, item.color.b};
                    forEachSampleInRows(
                        item.shape, plan.width, plan.height, scale, rowBegin, rowEnd,
                        [&](int x, int y) {
                            auto const index = (static_cast<std::size_t>(y) * outputWidth + x) * 4;
                            float const destinationAlpha = pixels[index + 3] / 255.f;
                            float const outputAlpha = alpha + destinationAlpha * invAlpha;
                            if (outputAlpha <= 0.f) return false;
                            for (int channel = 0; channel < 3; ++channel) {
                                pixels[index + channel] = static_cast<std::uint8_t>(std::lround(std::clamp(
                                    (rgb[channel] * alpha + pixels[index + channel] * destinationAlpha * invAlpha) /
                                        outputAlpha, 0.f, 255.f)));
                            }
                            pixels[index + 3] = static_cast<std::uint8_t>(std::lround(outputAlpha * 255.f));
                            return false;
                        });
                }
            }
        });
    } else {
        for (auto const* object : visible) draw(*object);
    }
    if (usesSoftGeometry(plan.mode)) {
        for (std::size_t i = 0; i < pixels.size(); i += 4) {
            float const alpha = plan.softBackdropColor >= 0 ? 1.f : std::min(1.f, light[i + 3]);
            if (alpha <= 0.f) continue;
            pixels[i + 3] = static_cast<std::uint8_t>(std::lround(alpha * 255.f));
            for (int c = 0; c < 3; ++c) pixels[i + c] = static_cast<std::uint8_t>(
                std::lround(std::clamp(light[i + c] / alpha, 0.f, 255.f)));
        }
    }
    return pixels;
}

std::vector<std::int32_t> renderPlanFrameIndices(
    ImportPlan const& plan,
    int frame,
    int scale
) {
    scale = std::clamp(scale, 1, 8);
    int const outputWidth = plan.width * scale;
    int const outputHeight = plan.height * scale;
    std::vector<std::int32_t> indices(
        static_cast<std::size_t>(outputWidth) * outputHeight, -1);
    frame = std::clamp(frame, 0, std::max(static_cast<int>(plan.frames.size()) - 1, 0));

    std::vector<Primitive> moved;
    for (auto const& track : plan.motionTracks) {
        if (!visibleAt(track.mask, frame)) continue;
        auto const* key = keyAt(track, frame);
        if (!key) continue;
        for (auto const& object : track.objects) {
            auto shifted = object;
            shifted.x += static_cast<float>(key->x);
            shifted.y += static_cast<float>(key->y);
            moved.push_back(shifted);
        }
    }

    std::vector<Primitive const*> visible;
    visible.reserve(plan.staticObjects.size() + moved.size());
    for (auto const& object : plan.staticObjects) visible.push_back(&object);
    for (auto const& object : moved) visible.push_back(&object);
    for (auto const& track : plan.tracks) {
        if (track.mask.empty() ||
            (track.mask[static_cast<std::size_t>(frame / 64)] &
             (std::uint64_t{1} << (frame % 64))) == 0) {
            continue;
        }
        for (auto const& object : track.objects) visible.push_back(&object);
    }
    std::stable_sort(visible.begin(), visible.end(), [](auto* left, auto* right) {
        return left->layer < right->layer;
    });

    for (auto const* object : visible) {
        if (object->color >= plan.palette.size()) continue;
        auto const shape = xformOf(*object, plan.stamps);
        forEachSample(shape, plan.width, plan.height, scale, [&](int x, int y) {
            indices[static_cast<std::size_t>(y) * outputWidth + x] = object->color;
            return false;
        });
    }
    return indices;
}

} // namespace paimon::gifimport
