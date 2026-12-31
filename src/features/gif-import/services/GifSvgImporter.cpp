#include "GifSvgImporter.hpp"

#include "ColorSpace.hpp"
#include "GifMotionPlanner.hpp"
#include "GifParallel.hpp"
#include "GifShapeRaster.hpp"
#include "GifVectorMath.hpp"

#ifdef PAIM_USE_GEODE
#include "../../../utils/Localization.hpp"
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <map>
#include <mutex>
#include <numeric>
#include <optional>
#include <queue>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace paimon::gifimport {

namespace {

char const* tx(char const* es, char const* en) {
#ifdef PAIM_USE_GEODE
    return paimon::loc::tx(es, en);
#else
    (void)es;
    return en;
#endif
}

} // namespace

namespace {

constexpr double kPiD = 3.14159265358979323846;

struct Pt {
    double x = 0.0;
    double y = 0.0;
};

Pt operator+(Pt a, Pt b) { return {a.x + b.x, a.y + b.y}; }
Pt operator-(Pt a, Pt b) { return {a.x - b.x, a.y - b.y}; }
Pt operator*(Pt a, double s) { return {a.x * s, a.y * s}; }

double ptDistSq(Pt a, Pt b) {
    double dx = a.x - b.x;
    double dy = a.y - b.y;
    return dx * dx + dy * dy;
}
double ptDist(Pt a, Pt b) { return std::hypot(a.x - b.x, a.y - b.y); }
double ptCross(Pt a, Pt b) { return a.x * b.y - a.y * b.x; }
double ptDot(Pt a, Pt b) { return a.x * b.x + a.y * b.y; }

struct Mat2D {
    double a = 1.0, b = 0.0, c = 0.0, d = 1.0, e = 0.0, f = 0.0;

    Pt apply(Pt p) const {
        return {a * p.x + c * p.y + e, b * p.x + d * p.y + f};
    }

    Mat2D mul(Mat2D const& o) const {
        return {
            a * o.a + c * o.b,
            b * o.a + d * o.b,
            a * o.c + c * o.d,
            b * o.c + d * o.d,
            a * o.e + c * o.f + e,
            b * o.e + d * o.f + f
        };
    }
};

struct Seg {
    bool cubic = false;
    Pt p0{}, c1{}, c2{}, p1{};
};

Seg reverseSeg(Seg const& s) {
    if (!s.cubic) return {false, s.p1, s.p1, s.p0, s.p0};
    return {true, s.p1, s.c2, s.c1, s.p0};
}

double segChordLen(Seg const& s) {
    return ptDist(s.p0, s.p1);
}

using Ring = std::vector<Seg>;

struct ParsedShape {
    std::vector<Ring> rings;
    Color color{};
    float opacity = 1.f;
    bool evenOdd = false;
    // Direct parametric hints for layered SVGs (rectangles / circles / ellipses).
    bool isDirectEllipse = false;
    Pt ellipseCenter{};
    double ellipseRx = 0.0;
    double ellipseRy = 0.0;
    double ellipseAngleRad = 0.0;
    bool isDirectRect = false;
    std::array<Pt, 4> rectCorners{};
};

// -------------------- String / Color / Transform Parsing --------------------

std::string trim(std::string_view sv) {
    std::size_t s = 0;
    while (s < sv.size() && std::isspace(static_cast<unsigned char>(sv[s]))) ++s;
    std::size_t e = sv.size();
    while (e > s && std::isspace(static_cast<unsigned char>(sv[e - 1]))) --e;
    return std::string(sv.substr(s, e - s));
}

std::string toLower(std::string_view sv) {
    std::string out(sv);
    for (char& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

double parseLength(std::string_view sv, double fallback = 0.0) {
    std::string s = trim(sv);
    if (s.empty()) return fallback;
    char* end = nullptr;
    double val = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || !std::isfinite(val)) return fallback;
    std::string unit = toLower(trim(std::string_view(end)));
    if (unit == "pt") val *= 1.3333333333;
    else if (unit == "pc") val *= 16.0;
    else if (unit == "mm") val *= 3.7795275591;
    else if (unit == "cm") val *= 37.795275591;
    else if (unit == "in") val *= 96.0;
    return val;
}

std::vector<double> parseNumbers(std::string_view sv) {
    std::vector<double> out;
    char const* p = sv.data();
    char const* end = sv.data() + sv.size();
    while (p < end) {
        while (p < end && !(std::isdigit(static_cast<unsigned char>(*p)) ||
                            *p == '-' || *p == '+' || *p == '.')) {
            ++p;
        }
        if (p >= end) break;
        char* next = nullptr;
        double v = std::strtod(p, &next);
        if (next == p) {
            ++p;
            continue;
        }
        out.push_back(std::isfinite(v) ? v : 0.0);
        p = next;
    }
    return out;
}

std::optional<Color> parseSvgColor(std::string_view raw, bool& isNone) {
    isNone = false;
    std::string s = toLower(trim(raw));
    if (s.empty()) return std::nullopt;
    if (s == "none" || s == "transparent") {
        isNone = true;
        return std::nullopt;
    }
    if (s[0] == '#') {
        auto hexVal = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
            return -1;
        };
        if (s.size() == 4) {
            int r = hexVal(s[1]), g = hexVal(s[2]), b = hexVal(s[3]);
            if (r >= 0 && g >= 0 && b >= 0) {
                return Color{static_cast<std::uint8_t>(r * 17),
                             static_cast<std::uint8_t>(g * 17),
                             static_cast<std::uint8_t>(b * 17)};
            }
        } else if (s.size() == 7 || s.size() == 9) {
            int r1 = hexVal(s[1]), r2 = hexVal(s[2]);
            int g1 = hexVal(s[3]), g2 = hexVal(s[4]);
            int b1 = hexVal(s[5]), b2 = hexVal(s[6]);
            if (r1 >= 0 && r2 >= 0 && g1 >= 0 && g2 >= 0 && b1 >= 0 && b2 >= 0) {
                return Color{static_cast<std::uint8_t>((r1 << 4) | r2),
                             static_cast<std::uint8_t>((g1 << 4) | g2),
                             static_cast<std::uint8_t>((b1 << 4) | b2)};
            }
        }
        return std::nullopt;
    }
    if (s.rfind("rgb(", 0) == 0 || s.rfind("rgba(", 0) == 0) {
        auto nums = parseNumbers(s);
        if (nums.size() >= 3) {
            return Color{
                static_cast<std::uint8_t>(std::clamp(std::lround(nums[0]), 0l, 255l)),
                static_cast<std::uint8_t>(std::clamp(std::lround(nums[1]), 0l, 255l)),
                static_cast<std::uint8_t>(std::clamp(std::lround(nums[2]), 0l, 255l))
            };
        }
        return std::nullopt;
    }
    static std::unordered_map<std::string, Color> const kNamed{
        {"black", {0, 0, 0}}, {"white", {255, 255, 255}}, {"red", {255, 0, 0}},
        {"green", {0, 128, 0}}, {"lime", {0, 255, 0}}, {"blue", {0, 0, 255}},
        {"yellow", {255, 255, 0}}, {"cyan", {0, 255, 255}}, {"magenta", {255, 0, 255}},
        {"gray", {128, 128, 128}}, {"grey", {128, 128, 128}}, {"silver", {192, 192, 192}},
        {"orange", {255, 165, 0}}, {"purple", {128, 0, 128}}, {"pink", {255, 192, 203}},
        {"brown", {165, 42, 42}}, {"navy", {0, 0, 128}}, {"teal", {0, 128, 128}},
        {"maroon", {128, 0, 0}}, {"olive", {128, 128, 0}}, {"gold", {255, 215, 0}},
    };
    auto it = kNamed.find(s);
    if (it != kNamed.end()) return it->second;
    return std::nullopt;
}

Mat2D parseTransform(std::string_view sv) {
    Mat2D result{};
    std::size_t pos = 0;
    while (pos < sv.size()) {
        while (pos < sv.size() && !std::isalpha(static_cast<unsigned char>(sv[pos]))) ++pos;
        if (pos >= sv.size()) break;
        std::size_t nameStart = pos;
        while (pos < sv.size() && std::isalpha(static_cast<unsigned char>(sv[pos]))) ++pos;
        std::string name = toLower(sv.substr(nameStart, pos - nameStart));
        std::size_t open = sv.find('(', pos);
        if (open == std::string_view::npos) break;
        std::size_t close = sv.find(')', open + 1);
        if (close == std::string_view::npos) break;
        auto nums = parseNumbers(sv.substr(open + 1, close - open - 1));
        pos = close + 1;

        Mat2D m{};
        if (name == "matrix" && nums.size() >= 6) {
            m = {nums[0], nums[1], nums[2], nums[3], nums[4], nums[5]};
        } else if (name == "translate" && !nums.empty()) {
            m.e = nums[0];
            m.f = nums.size() >= 2 ? nums[1] : 0.0;
        } else if (name == "scale" && !nums.empty()) {
            m.a = nums[0];
            m.d = nums.size() >= 2 ? nums[1] : nums[0];
        } else if (name == "rotate" && !nums.empty()) {
            double rad = nums[0] * kPiD / 180.0;
            double cs = std::cos(rad), sn = std::sin(rad);
            if (nums.size() >= 3) {
                double cx = nums[1], cy = nums[2];
                Mat2D t1{1, 0, 0, 1, cx, cy};
                Mat2D r{cs, sn, -sn, cs, 0, 0};
                Mat2D t2{1, 0, 0, 1, -cx, -cy};
                m = t1.mul(r).mul(t2);
            } else {
                m = {cs, sn, -sn, cs, 0, 0};
            }
        } else if (name == "skewx" && !nums.empty()) {
            m.c = std::tan(nums[0] * kPiD / 180.0);
        } else if (name == "skewy" && !nums.empty()) {
            m.b = std::tan(nums[0] * kPiD / 180.0);
        }
        result = result.mul(m);
    }
    return result;
}

// Convert SVG elliptical arc to 1..4 cubic Bezier segments.
void appendArcAsCubics(
    Ring& ring, Pt p0, double rx, double ry, double xAxisRotDeg,
    bool largeArc, bool sweep, Pt p1, Mat2D const& xform
) {
    if (ptDist(p0, p1) < 1e-9) return;
    rx = std::abs(rx);
    ry = std::abs(ry);
    if (rx < 1e-9 || ry < 1e-9) {
        ring.push_back({false, xform.apply(p0), {}, {}, xform.apply(p1)});
        return;
    }
    double phi = xAxisRotDeg * kPiD / 180.0;
    double cPhi = std::cos(phi), sPhi = std::sin(phi);
    double dx2 = (p0.x - p1.x) * 0.5;
    double dy2 = (p0.y - p1.y) * 0.5;
    double x1p = cPhi * dx2 + sPhi * dy2;
    double y1p = -sPhi * dx2 + cPhi * dy2;
    double lambda = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry);
    if (lambda > 1.0) {
        double s = std::sqrt(lambda);
        rx *= s;
        ry *= s;
    }
    double rx2 = rx * rx, ry2 = ry * ry;
    double x1p2 = x1p * x1p, y1p2 = y1p * y1p;
    double num = std::max(0.0, rx2 * ry2 - rx2 * y1p2 - ry2 * x1p2);
    double den = rx2 * y1p2 + ry2 * x1p2;
    double coef = (den > 1e-12) ? std::sqrt(num / den) : 0.0;
    if (largeArc == sweep) coef = -coef;
    double cxp = coef * (rx * y1p / ry);
    double cyp = coef * (-ry * x1p / rx);
    double cx = cPhi * cxp - sPhi * cyp + (p0.x + p1.x) * 0.5;
    double cy = sPhi * cxp + cPhi * cyp + (p0.y + p1.y) * 0.5;

    auto vecAngle = [](double ux, double uy, double vx, double vy) {
        double dot = ux * vx + uy * vy;
        double len = std::hypot(ux, uy) * std::hypot(vx, vy);
        double c = std::clamp(len > 1e-12 ? dot / len : 1.0, -1.0, 1.0);
        double ang = std::acos(c);
        return (ux * vy - uy * vx) < 0.0 ? -ang : ang;
    };

    double theta1 = vecAngle(1.0, 0.0, (x1p - cxp) / rx, (y1p - cyp) / ry);
    double dTheta = vecAngle((x1p - cxp) / rx, (y1p - cyp) / ry,
                             (-x1p - cxp) / rx, (-y1p - cyp) / ry);
    if (!sweep && dTheta > 0.0) dTheta -= 2.0 * kPiD;
    if (sweep && dTheta < 0.0) dTheta += 2.0 * kPiD;

    int segs = std::max(1, static_cast<int>(std::ceil(std::abs(dTheta) / (kPiD * 0.5))));
    double delta = dTheta / segs;
    double alpha = (4.0 / 3.0) * std::tan(delta * 0.25);

    auto evalPt = [&](double t) -> Pt {
        double ct = std::cos(t), st = std::sin(t);
        return {cx + cPhi * rx * ct - sPhi * ry * st,
                cy + sPhi * rx * ct + cPhi * ry * st};
    };
    auto evalTan = [&](double t) -> Pt {
        double ct = std::cos(t), st = std::sin(t);
        return {-cPhi * rx * st - sPhi * ry * ct,
                -sPhi * rx * st + cPhi * ry * ct};
    };

    for (int i = 0; i < segs; ++i) {
        double t0 = theta1 + i * delta;
        double t1 = t0 + delta;
        Pt a = evalPt(t0);
        Pt b = evalPt(t1);
        Pt ta = evalTan(t0);
        Pt tb = evalTan(t1);
        Pt q1 = a + ta * alpha;
        Pt q2 = b - tb * alpha;
        ring.push_back({true, xform.apply(a), xform.apply(q1), xform.apply(q2), xform.apply(b)});
    }
}

std::vector<Ring> parsePathD(std::string_view d, Mat2D const& xform) {
    std::vector<Ring> rings;
    Ring current;

    char const* p = d.data();
    char const* end = d.data() + d.size();
    auto skipSep = [&]() {
        while (p < end && (std::isspace(static_cast<unsigned char>(*p)) || *p == ',')) ++p;
    };
    auto readNumber = [&](double& val) -> bool {
        skipSep();
        if (p >= end) return false;
        char* next = nullptr;
        val = std::strtod(p, &next);
        if (next == p || !std::isfinite(val)) return false;
        p = next;
        return true;
    };
    auto readFlag = [&](bool& val) -> bool {
        skipSep();
        if (p >= end || (*p != '0' && *p != '1')) return false;
        val = (*p == '1');
        ++p;
        return true;
    };
    auto flushRing = [&]() {
        if (!current.empty()) {
            rings.push_back(std::move(current));
            current.clear();
        }
    };

    Pt cur{0, 0}, start{0, 0};
    Pt lastCubicCtrl{0, 0}, lastQuadCtrl{0, 0};
    char prevCmd = 0;
    char cmd = 0;

    while (p < end) {
        skipSep();
        if (p >= end) break;
        if (std::isalpha(static_cast<unsigned char>(*p))) {
            cmd = *p++;
        } else if (cmd == 0) {
            break;
        }
        bool rel = std::islower(static_cast<unsigned char>(cmd)) != 0;
        char uc = static_cast<char>(std::toupper(static_cast<unsigned char>(cmd)));

        if (uc == 'Z') {
            if (ptDist(cur, start) > 1e-6) {
                current.push_back({false, xform.apply(cur), {}, {}, xform.apply(start)});
            }
            cur = start;
            flushRing();
            prevCmd = uc;
            cmd = 0;
            continue;
        }

        if (uc == 'M') {
            double x = 0, y = 0;
            if (!readNumber(x) || !readNumber(y)) break;
            if (!current.empty()) {
                if (ptDist(cur, start) > 1e-6) {
                    current.push_back({false, xform.apply(cur), {}, {}, xform.apply(start)});
                }
                flushRing();
            }
            cur = rel ? Pt{cur.x + x, cur.y + y} : Pt{x, y};
            start = cur;
            prevCmd = uc;
            cmd = rel ? 'l' : 'L';
            continue;
        }
        if (uc == 'L') {
            double x = 0, y = 0;
            if (!readNumber(x) || !readNumber(y)) break;
            Pt next = rel ? Pt{cur.x + x, cur.y + y} : Pt{x, y};
            if (ptDist(cur, next) > 1e-6) {
                current.push_back({false, xform.apply(cur), {}, {}, xform.apply(next)});
            }
            cur = next;
            prevCmd = uc;
            continue;
        }
        if (uc == 'H') {
            double x = 0;
            if (!readNumber(x)) break;
            Pt next = rel ? Pt{cur.x + x, cur.y} : Pt{x, cur.y};
            if (ptDist(cur, next) > 1e-6) {
                current.push_back({false, xform.apply(cur), {}, {}, xform.apply(next)});
            }
            cur = next;
            prevCmd = uc;
            continue;
        }
        if (uc == 'V') {
            double y = 0;
            if (!readNumber(y)) break;
            Pt next = rel ? Pt{cur.x, cur.y + y} : Pt{cur.x, y};
            if (ptDist(cur, next) > 1e-6) {
                current.push_back({false, xform.apply(cur), {}, {}, xform.apply(next)});
            }
            cur = next;
            prevCmd = uc;
            continue;
        }
        if (uc == 'C') {
            double x1 = 0, y1 = 0, x2 = 0, y2 = 0, x = 0, y = 0;
            if (!readNumber(x1) || !readNumber(y1) || !readNumber(x2) ||
                !readNumber(y2) || !readNumber(x) || !readNumber(y)) break;
            Pt c1 = rel ? Pt{cur.x + x1, cur.y + y1} : Pt{x1, y1};
            Pt c2 = rel ? Pt{cur.x + x2, cur.y + y2} : Pt{x2, y2};
            Pt next = rel ? Pt{cur.x + x, cur.y + y} : Pt{x, y};
            if (ptDist(cur, next) > 1e-6 || ptDist(cur, c1) > 1e-6 || ptDist(cur, c2) > 1e-6) {
                current.push_back({true, xform.apply(cur), xform.apply(c1),
                                   xform.apply(c2), xform.apply(next)});
            }
            lastCubicCtrl = c2;
            cur = next;
            prevCmd = uc;
            continue;
        }
        if (uc == 'S') {
            double x2 = 0, y2 = 0, x = 0, y = 0;
            if (!readNumber(x2) || !readNumber(y2) || !readNumber(x) || !readNumber(y)) break;
            Pt c1 = (prevCmd == 'C' || prevCmd == 'S')
                ? Pt{2.0 * cur.x - lastCubicCtrl.x, 2.0 * cur.y - lastCubicCtrl.y}
                : cur;
            Pt c2 = rel ? Pt{cur.x + x2, cur.y + y2} : Pt{x2, y2};
            Pt next = rel ? Pt{cur.x + x, cur.y + y} : Pt{x, y};
            current.push_back({true, xform.apply(cur), xform.apply(c1),
                               xform.apply(c2), xform.apply(next)});
            lastCubicCtrl = c2;
            cur = next;
            prevCmd = uc;
            continue;
        }
        if (uc == 'Q') {
            double x1 = 0, y1 = 0, x = 0, y = 0;
            if (!readNumber(x1) || !readNumber(y1) || !readNumber(x) || !readNumber(y)) break;
            Pt q = rel ? Pt{cur.x + x1, cur.y + y1} : Pt{x1, y1};
            Pt next = rel ? Pt{cur.x + x, cur.y + y} : Pt{x, y};
            Pt c1 = cur + (q - cur) * (2.0 / 3.0);
            Pt c2 = next + (q - next) * (2.0 / 3.0);
            current.push_back({true, xform.apply(cur), xform.apply(c1),
                               xform.apply(c2), xform.apply(next)});
            lastQuadCtrl = q;
            cur = next;
            prevCmd = uc;
            continue;
        }
        if (uc == 'T') {
            double x = 0, y = 0;
            if (!readNumber(x) || !readNumber(y)) break;
            Pt q = (prevCmd == 'Q' || prevCmd == 'T')
                ? Pt{2.0 * cur.x - lastQuadCtrl.x, 2.0 * cur.y - lastQuadCtrl.y}
                : cur;
            Pt next = rel ? Pt{cur.x + x, cur.y + y} : Pt{x, y};
            Pt c1 = cur + (q - cur) * (2.0 / 3.0);
            Pt c2 = next + (q - next) * (2.0 / 3.0);
            current.push_back({true, xform.apply(cur), xform.apply(c1),
                               xform.apply(c2), xform.apply(next)});
            lastQuadCtrl = q;
            cur = next;
            prevCmd = uc;
            continue;
        }
        if (uc == 'A') {
            double rx = 0, ry = 0, rot = 0, x = 0, y = 0;
            bool large = false, sweep = false;
            if (!readNumber(rx) || !readNumber(ry) || !readNumber(rot) ||
                !readFlag(large) || !readFlag(sweep) ||
                !readNumber(x) || !readNumber(y)) break;
            Pt next = rel ? Pt{cur.x + x, cur.y + y} : Pt{x, y};
            appendArcAsCubics(current, cur, rx, ry, rot, large, sweep, next, xform);
            cur = next;
            prevCmd = uc;
            continue;
        }
        break;
    }

    if (!current.empty()) {
        if (ptDist(cur, start) > 1e-6) {
            current.push_back({false, xform.apply(cur), {}, {}, xform.apply(start)});
        }
        flushRing();
    }
    return rings;
}

struct StyleState {
    std::optional<Color> fill = Color{0, 0, 0};
    bool fillNone = false;
    float opacity = 1.f;
    float fillOpacity = 1.f;
    bool evenOdd = false;
    bool hidden = false;
    Mat2D xform{};
};

void applyInlineStyle(std::string_view style, std::unordered_map<std::string, std::string>& attrs) {
    std::size_t pos = 0;
    while (pos < style.size()) {
        std::size_t semi = style.find(';', pos);
        if (semi == std::string_view::npos) semi = style.size();
        std::string_view decl = style.substr(pos, semi - pos);
        std::size_t colon = decl.find(':');
        if (colon != std::string_view::npos) {
            std::string k = toLower(trim(decl.substr(0, colon)));
            std::string v = trim(decl.substr(colon + 1));
            if (!k.empty()) attrs[k] = std::move(v);
        }
        pos = semi + 1;
    }
}

StyleState inheritStyle(StyleState parent, std::unordered_map<std::string, std::string> const& attrs) {
    auto it = attrs.find("transform");
    if (it != attrs.end()) parent.xform = parent.xform.mul(parseTransform(it->second));
    if (auto f = attrs.find("fill"); f != attrs.end()) {
        bool none = false;
        auto col = parseSvgColor(f->second, none);
        if (none) {
            parent.fillNone = true;
            parent.fill = std::nullopt;
        } else if (col) {
            parent.fillNone = false;
            parent.fill = *col;
        }
    }
    if (auto op = attrs.find("opacity"); op != attrs.end()) {
        parent.opacity *= static_cast<float>(std::clamp(parseLength(op->second, 1.0), 0.0, 1.0));
    }
    if (auto fop = attrs.find("fill-opacity"); fop != attrs.end()) {
        parent.fillOpacity *= static_cast<float>(std::clamp(parseLength(fop->second, 1.0), 0.0, 1.0));
    }
    if (auto fr = attrs.find("fill-rule"); fr != attrs.end()) {
        parent.evenOdd = (toLower(trim(fr->second)) == "evenodd");
    }
    if (auto disp = attrs.find("display"); disp != attrs.end()) {
        if (toLower(trim(disp->second)) == "none") parent.hidden = true;
    }
    if (auto vis = attrs.find("visibility"); vis != attrs.end()) {
        if (toLower(trim(vis->second)) == "hidden") parent.hidden = true;
    }
    return parent;
}

struct ParsedSvgDoc {
    double vbX = 0.0, vbY = 0.0, vbW = 0.0, vbH = 0.0;
    std::vector<ParsedShape> shapes;
};

ParsedSvgDoc parseSvgDocument(std::string_view xml) {
    ParsedSvgDoc doc;
    std::vector<StyleState> stack(1);
    int skipDepth = 0;
    struct PendingPath {
        std::size_t shapeIdx = 0;
        std::string d;
        Mat2D xform{};
    };
    std::vector<PendingPath> pendingPaths;

    std::size_t pos = 0;
    while (pos < xml.size()) {
        std::size_t lt = xml.find('<', pos);
        if (lt == std::string_view::npos) break;
        pos = lt + 1;
        if (pos >= xml.size()) break;

        if (xml.substr(lt, 4) == "<!--") {
            std::size_t endC = xml.find("-->", lt + 4);
            pos = (endC == std::string_view::npos) ? xml.size() : endC + 3;
            continue;
        }
        if (xml[pos] == '?' || xml[pos] == '!') {
            std::size_t gt = xml.find('>', pos);
            pos = (gt == std::string_view::npos) ? xml.size() : gt + 1;
            continue;
        }
        bool closing = false;
        if (xml[pos] == '/') {
            closing = true;
            ++pos;
        }
        std::size_t nameStart = pos;
        while (pos < xml.size() && !std::isspace(static_cast<unsigned char>(xml[pos])) &&
               xml[pos] != '>' && xml[pos] != '/') {
            ++pos;
        }
        std::string tag = toLower(xml.substr(nameStart, pos - nameStart));
        if (auto colon = tag.rfind(':'); colon != std::string::npos) {
            tag = tag.substr(colon + 1);
        }

        // Parse attributes until '>'
        std::unordered_map<std::string, std::string> attrs;
        bool selfClosing = false;
        while (pos < xml.size()) {
            while (pos < xml.size() && std::isspace(static_cast<unsigned char>(xml[pos]))) ++pos;
            if (pos >= xml.size()) break;
            if (xml[pos] == '>') {
                ++pos;
                break;
            }
            if (xml[pos] == '/' && pos + 1 < xml.size() && xml[pos + 1] == '>') {
                selfClosing = true;
                pos += 2;
                break;
            }
            std::size_t kStart = pos;
            while (pos < xml.size() && !std::isspace(static_cast<unsigned char>(xml[pos])) &&
                   xml[pos] != '=' && xml[pos] != '>' && xml[pos] != '/') {
                ++pos;
            }
            std::string key = toLower(xml.substr(kStart, pos - kStart));
            while (pos < xml.size() && std::isspace(static_cast<unsigned char>(xml[pos]))) ++pos;
            std::string val;
            if (pos < xml.size() && xml[pos] == '=') {
                ++pos;
                while (pos < xml.size() && std::isspace(static_cast<unsigned char>(xml[pos]))) ++pos;
                if (pos < xml.size() && (xml[pos] == '"' || xml[pos] == '\'')) {
                    char q = xml[pos++];
                    std::size_t vStart = pos;
                    while (pos < xml.size() && xml[pos] != q) ++pos;
                    val = std::string(xml.substr(vStart, pos - vStart));
                    if (pos < xml.size()) ++pos;
                } else {
                    std::size_t vStart = pos;
                    while (pos < xml.size() && !std::isspace(static_cast<unsigned char>(xml[pos])) &&
                           xml[pos] != '>') ++pos;
                    val = std::string(xml.substr(vStart, pos - vStart));
                }
            }
            if (!key.empty()) attrs[key] = std::move(val);
        }

        auto isSkippedContainer = [](std::string const& t) {
            return t == "defs" || t == "clippath" || t == "mask" ||
                t == "symbol" || t == "lineargradient" || t == "radialgradient" ||
                t == "pattern" || t == "style" || t == "title" || t == "desc";
        };

        if (closing) {
            if (isSkippedContainer(tag)) {
                if (skipDepth > 0) --skipDepth;
            } else if (skipDepth == 0 && stack.size() > 1) {
                stack.pop_back();
            }
            continue;
        }

        if (isSkippedContainer(tag)) {
            if (!selfClosing) ++skipDepth;
            continue;
        }
        if (skipDepth > 0) continue;

        if (auto stIt = attrs.find("style"); stIt != attrs.end()) {
            applyInlineStyle(stIt->second, attrs);
        }

        StyleState state = inheritStyle(stack.back(), attrs);
        if (!selfClosing) stack.push_back(state);

        if (tag == "svg") {
            if (auto vb = attrs.find("viewbox"); vb != attrs.end()) {
                auto nums = parseNumbers(vb->second);
                if (nums.size() >= 4) {
                    doc.vbX = nums[0];
                    doc.vbY = nums[1];
                    doc.vbW = nums[2];
                    doc.vbH = nums[3];
                }
            }
            if (doc.vbW <= 0.0 && attrs.count("width")) doc.vbW = parseLength(attrs["width"]);
            if (doc.vbH <= 0.0 && attrs.count("height")) doc.vbH = parseLength(attrs["height"]);
            continue;
        }

        float const totalOpacity = state.opacity * state.fillOpacity;
        if (state.hidden || state.fillNone || !state.fill || totalOpacity < 0.05f) continue;

        ParsedShape shape;
        shape.color = *state.fill;
        shape.opacity = totalOpacity;
        shape.evenOdd = state.evenOdd;

        if (tag == "path") {
            auto dIt = attrs.find("d");
            if (dIt == attrs.end()) continue;
            std::size_t const slot = doc.shapes.size();
            doc.shapes.push_back(std::move(shape));
            pendingPaths.push_back({slot, std::move(dIt->second), state.xform});
            continue;
        } else if (tag == "rect") {
            double x = attrs.count("x") ? parseLength(attrs["x"]) : 0.0;
            double y = attrs.count("y") ? parseLength(attrs["y"]) : 0.0;
            double w = attrs.count("width") ? parseLength(attrs["width"]) : 0.0;
            double h = attrs.count("height") ? parseLength(attrs["height"]) : 0.0;
            if (w <= 0.0 || h <= 0.0) continue;
            double rx = attrs.count("rx") ? parseLength(attrs["rx"]) : 0.0;
            double ry = attrs.count("ry") ? parseLength(attrs["ry"]) : rx;
            if (rx <= 0.0 && ry > 0.0) rx = ry;
            rx = std::min(rx, w * 0.5);
            ry = std::min(ry, h * 0.5);
            if (rx < 1e-4 && ry < 1e-4) {
                Pt p0 = state.xform.apply({x, y});
                Pt p1 = state.xform.apply({x + w, y});
                Pt p2 = state.xform.apply({x + w, y + h});
                Pt p3 = state.xform.apply({x, y + h});
                Ring ring{{false, p0, {}, {}, p1}, {false, p1, {}, {}, p2},
                          {false, p2, {}, {}, p3}, {false, p3, {}, {}, p0}};
                shape.rings.push_back(std::move(ring));
                shape.isDirectRect = true;
                shape.rectCorners = {p0, p1, p2, p3};
            } else {
                constexpr double k = 0.5522847498;
                Ring ring;
                auto addL = [&](Pt a, Pt b) {
                    ring.push_back({false, state.xform.apply(a), {}, {}, state.xform.apply(b)});
                };
                auto addC = [&](Pt a, Pt c1, Pt c2, Pt b) {
                    ring.push_back({true, state.xform.apply(a), state.xform.apply(c1),
                                    state.xform.apply(c2), state.xform.apply(b)});
                };
                addL({x + rx, y}, {x + w - rx, y});
                addC({x + w - rx, y}, {x + w - rx * (1 - k), y}, {x + w, y + ry * (1 - k)}, {x + w, y + ry});
                addL({x + w, y + ry}, {x + w, y + h - ry});
                addC({x + w, y + h - ry}, {x + w, y + h - ry * (1 - k)}, {x + w - rx * (1 - k), y + h}, {x + w - rx, y + h});
                addL({x + w - rx, y + h}, {x + rx, y + h});
                addC({x + rx, y + h}, {x + rx * (1 - k), y + h}, {x, y + h - ry * (1 - k)}, {x, y + h - ry});
                addL({x, y + h - ry}, {x, y + ry});
                addC({x, y + ry}, {x, y + ry * (1 - k)}, {x + rx * (1 - k), y}, {x + rx, y});
                shape.rings.push_back(std::move(ring));
            }
        } else if (tag == "circle" || tag == "ellipse") {
            double cx = attrs.count("cx") ? parseLength(attrs["cx"]) : 0.0;
            double cy = attrs.count("cy") ? parseLength(attrs["cy"]) : 0.0;
            double rx = (tag == "circle")
                ? (attrs.count("r") ? parseLength(attrs["r"]) : 0.0)
                : (attrs.count("rx") ? parseLength(attrs["rx"]) : 0.0);
            double ry = (tag == "circle")
                ? rx
                : (attrs.count("ry") ? parseLength(attrs["ry"]) : 0.0);
            if (rx <= 0.0 || ry <= 0.0) continue;
            constexpr double k = 0.5522847498;
            Ring ring;
            auto addC = [&](Pt a, Pt c1, Pt c2, Pt b) {
                ring.push_back({true, state.xform.apply(a), state.xform.apply(c1),
                                state.xform.apply(c2), state.xform.apply(b)});
            };
            addC({cx + rx, cy}, {cx + rx, cy + ry * k}, {cx + rx * k, cy + ry}, {cx, cy + ry});
            addC({cx, cy + ry}, {cx - rx * k, cy + ry}, {cx - rx, cy + ry * k}, {cx - rx, cy});
            addC({cx - rx, cy}, {cx - rx, cy - ry * k}, {cx - rx * k, cy - ry}, {cx, cy - ry});
            addC({cx, cy - ry}, {cx + rx * k, cy - ry}, {cx + rx, cy - ry * k}, {cx + rx, cy});
            shape.rings.push_back(std::move(ring));
            // Check if transform preserves orthogonal axes (no shear) for direct ellipse.
            Pt ux{state.xform.a * rx, state.xform.b * rx};
            Pt uy{state.xform.c * ry, state.xform.d * ry};
            double uLen = std::hypot(ux.x, ux.y);
            double vLen = std::hypot(uy.x, uy.y);
            if (uLen > 1e-6 && vLen > 1e-6 && std::abs(ptDot(ux, uy)) / (uLen * vLen) < 1e-3) {
                shape.isDirectEllipse = true;
                shape.ellipseCenter = state.xform.apply({cx, cy});
                shape.ellipseRx = uLen;
                shape.ellipseRy = vLen;
                shape.ellipseAngleRad = std::atan2(ux.y, ux.x);
            }
        } else if (tag == "polygon") {
            auto ptIt = attrs.find("points");
            if (ptIt == attrs.end()) continue;
            auto nums = parseNumbers(ptIt->second);
            if (nums.size() < 6) continue;
            Ring ring;
            std::size_t n = nums.size() / 2;
            for (std::size_t i = 0; i < n; ++i) {
                Pt a = state.xform.apply({nums[i * 2], nums[i * 2 + 1]});
                Pt b = state.xform.apply({nums[((i + 1) % n) * 2], nums[((i + 1) % n) * 2 + 1]});
                if (ptDist(a, b) > 1e-6) ring.push_back({false, a, {}, {}, b});
            }
            if (ring.size() >= 3) shape.rings.push_back(std::move(ring));
        } else {
            continue;
        }

        if (!shape.rings.empty()) doc.shapes.push_back(std::move(shape));
    }

    if (!pendingPaths.empty()) {
        if (pendingPaths.size() >= 16) {
            parallelFor(pendingPaths.size(), [&](std::size_t i) {
                auto const& job = pendingPaths[i];
                doc.shapes[job.shapeIdx].rings = parsePathD(job.d, job.xform);
            });
        } else {
            for (auto const& job : pendingPaths) {
                doc.shapes[job.shapeIdx].rings = parsePathD(job.d, job.xform);
            }
        }
        std::erase_if(doc.shapes, [](ParsedShape const& sh) { return sh.rings.empty(); });
    }

    // Fallback viewBox from geometry bounds if missing.
    if (doc.vbW <= 0.0 || doc.vbH <= 0.0) {
        double minX = 1e30, minY = 1e30, maxX = -1e30, maxY = -1e30;
        for (auto const& sh : doc.shapes) {
            for (auto const& r : sh.rings) {
                for (auto const& s : r) {
                    for (Pt pt : {s.p0, s.p1}) {
                        minX = std::min(minX, pt.x);
                        minY = std::min(minY, pt.y);
                        maxX = std::max(maxX, pt.x);
                        maxY = std::max(maxY, pt.y);
                    }
                }
            }
        }
        if (maxX > minX && maxY > minY) {
            doc.vbX = minX;
            doc.vbY = minY;
            doc.vbW = maxX - minX;
            doc.vbH = maxY - minY;
        }
    }
    return doc;
}

// -------------------- Curve Flattening & Polygon Utilities --------------------

void flattenCubicRec(Pt p0, Pt c1, Pt c2, Pt p1, double tolSq, int depth, std::vector<Pt>& out) {
    Pt d = p1 - p0;
    double lenSq = d.x * d.x + d.y * d.y;
    double d1Sq = 0.0, d2Sq = 0.0;
    if (lenSq < 1e-12) {
        d1Sq = ptDot(c1 - p0, c1 - p0);
        d2Sq = ptDot(c2 - p0, c2 - p0);
    } else {
        double cross1 = ptCross(c1 - p0, d);
        double cross2 = ptCross(c2 - p0, d);
        d1Sq = (cross1 * cross1) / lenSq;
        d2Sq = (cross2 * cross2) / lenSq;
    }
    if (depth >= 10 || (d1Sq <= tolSq && d2Sq <= tolSq)) {
        out.push_back(p1);
        return;
    }
    Pt p01 = (p0 + c1) * 0.5;
    Pt p12 = (c1 + c2) * 0.5;
    Pt p23 = (c2 + p1) * 0.5;
    Pt p012 = (p01 + p12) * 0.5;
    Pt p123 = (p12 + p23) * 0.5;
    Pt mid = (p012 + p123) * 0.5;
    flattenCubicRec(p0, p01, p012, mid, tolSq, depth + 1, out);
    flattenCubicRec(mid, p123, p23, p1, tolSq, depth + 1, out);
}

std::vector<Pt> flattenRing(Ring const& ring, double tol) {
    std::vector<Pt> pts;
    if (ring.empty()) return pts;
    double tolSq = tol * tol;
    pts.reserve(ring.size() * 2);
    pts.push_back(ring.front().p0);
    for (auto const& s : ring) {
        if (!s.cubic) {
            pts.push_back(s.p1);
        } else {
            flattenCubicRec(s.p0, s.c1, s.c2, s.p1, tolSq, 0, pts);
        }
    }
    if (pts.size() > 1 && ptDist(pts.front(), pts.back()) < 1e-5) pts.pop_back();
    return pts;
}

double polygonSignedArea(std::vector<Pt> const& poly) {
    double sum = 0.0;
    std::size_t n = poly.size();
    if (n < 3) return 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        auto const& a = poly[i];
        auto const& b = poly[(i + 1) % n];
        sum += a.x * b.y - b.x * a.y;
    }
    return sum * 0.5;
}

bool pointInPolygon(Pt p, std::vector<Pt> const& poly) {
    bool inside = false;
    std::size_t n = poly.size();
    for (std::size_t i = 0, j = n - 1; i < n; j = i++) {
        auto const& a = poly[i];
        auto const& b = poly[j];
        bool cond = ((a.y > p.y) != (b.y > p.y)) &&
            (p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y + 1e-30) + a.x);
        if (cond) inside = !inside;
    }
    return inside;
}

struct BBox {
    double minX = 1e30, minY = 1e30, maxX = -1e30, maxY = -1e30;
    void include(Pt p) {
        minX = std::min(minX, p.x);
        minY = std::min(minY, p.y);
        maxX = std::max(maxX, p.x);
        maxY = std::max(maxY, p.y);
    }
    bool contains(Pt p) const {
        return p.x >= minX && p.x <= maxX && p.y >= minY && p.y <= maxY;
    }
};

BBox polyBBox(std::vector<Pt> const& poly) {
    BBox b;
    for (auto const& p : poly) b.include(p);
    return b;
}

// Find a guaranteed interior sample point of a simple polygon (via horizontal scanline midpoint).
Pt interiorSamplePoint(std::vector<Pt> const& poly) {
    if (poly.empty()) return {};
    BBox box = polyBBox(poly);
    // Try 5 horizontal scanlines through the polygon to find a clean interior midpoint.
    for (double frac : {0.5, 0.35, 0.65, 0.2, 0.8}) {
        double y = box.minY + (box.maxY - box.minY) * frac;
        std::vector<double> xs;
        std::size_t n = poly.size();
        for (std::size_t i = 0; i < n; ++i) {
            Pt a = poly[i];
            Pt b = poly[(i + 1) % n];
            if ((a.y <= y && b.y > y) || (b.y <= y && a.y > y)) {
                double t = (y - a.y) / (b.y - a.y);
                xs.push_back(a.x + t * (b.x - a.x));
            }
        }
        std::sort(xs.begin(), xs.end());
        double bestGap = -1.0;
        Pt bestPt{};
        for (std::size_t i = 0; i + 1 < xs.size(); i += 2) {
            double gap = xs[i + 1] - xs[i];
            if (gap > bestGap) {
                bestGap = gap;
                bestPt = {(xs[i] + xs[i + 1]) * 0.5, y};
            }
        }
        if (bestGap > 1e-6 && pointInPolygon(bestPt, poly)) return bestPt;
    }
    // Fallback to centroid of first triangle or average vertex.
    Pt sum{};
    for (auto const& p : poly) sum = sum + p;
    return sum * (1.0 / static_cast<double>(poly.size()));
}

void reverseRingInPlace(Ring& ring) {
    std::reverse(ring.begin(), ring.end());
    for (auto& s : ring) s = reverseSeg(s);
}

// Normalize winding of a shape's rings: outer rings positive signed area, holes negative.
// Returns the exact net area (std::abs(sum of normalized signed areas)) so callers avoid
// flattening every ring a second time.
double normalizeShapeWinding(ParsedShape& shape) {
    std::size_t n = shape.rings.size();
    if (n == 0) return 0.0;
    std::vector<std::vector<Pt>> polys(n);
    std::vector<double> areas(n, 0.0);
    std::vector<BBox> boxes(n);
    std::vector<Pt> samples(n);
    for (std::size_t i = 0; i < n; ++i) {
        polys[i] = flattenRing(shape.rings[i], 1.5);
        areas[i] = polygonSignedArea(polys[i]);
        boxes[i] = polyBBox(polys[i]);
        samples[i] = interiorSamplePoint(polys[i]);
    }
    double net = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        int depth = 0;
        for (std::size_t j = 0; j < n; ++j) {
            if (i == j || std::abs(areas[j]) <= std::abs(areas[i])) continue;
            if (!boxes[j].contains(samples[i])) continue;
            if (pointInPolygon(samples[i], polys[j])) ++depth;
        }
        bool wantPositive = (depth % 2 == 0);
        if ((wantPositive && areas[i] < 0.0) || (!wantPositive && areas[i] > 0.0)) {
            reverseRingInPlace(shape.rings[i]);
            areas[i] = -areas[i];
        }
        net += areas[i];
    }
    return std::abs(net);
}

// -------------------- Quantized Topological Keys --------------------

struct PtKey {
    std::int64_t x = 0;
    std::int64_t y = 0;
    bool operator==(PtKey const&) const = default;
    auto operator<=>(PtKey const&) const = default;
};

PtKey quantPt(Pt p) {
    return {static_cast<std::int64_t>(std::llround(p.x * 100.0)),
            static_cast<std::int64_t>(std::llround(p.y * 100.0))};
}

struct PtKeyHash {
    std::size_t operator()(PtKey const& k) const noexcept {
        std::uint64_t a = static_cast<std::uint64_t>(k.x) * 0x9e3779b97f4a7c15ULL;
        std::uint64_t b = static_cast<std::uint64_t>(k.y) * 0xbf58476d1ce4e5b9ULL;
        return static_cast<std::size_t>(a ^ (b + 0x9e3779b9 + (a << 6) + (a >> 2)));
    }
};

struct DirSegKey {
    bool cubic = false;
    PtKey p0, c1, c2, p1;
    bool operator==(DirSegKey const&) const = default;
    auto operator<=>(DirSegKey const&) const = default;
};

DirSegKey dirKeyOf(Seg const& s) {
    if (!s.cubic) return {false, quantPt(s.p0), {}, {}, quantPt(s.p1)};
    return {true, quantPt(s.p0), quantPt(s.c1), quantPt(s.c2), quantPt(s.p1)};
}

DirSegKey reverseDirKey(DirSegKey const& k) {
    if (!k.cubic) return {false, k.p1, {}, {}, k.p0};
    return {true, k.p1, k.c2, k.c1, k.p0};
}

struct UndirSegKey {
    DirSegKey a;
    bool operator==(UndirSegKey const&) const = default;
    auto operator<=>(UndirSegKey const&) const = default;
};

UndirSegKey undirKeyOf(Seg const& s) {
    DirSegKey fwd = dirKeyOf(s);
    DirSegKey rev = reverseDirKey(fwd);
    return {fwd < rev ? fwd : rev};
}

struct DirSegHash {
    std::size_t operator()(DirSegKey const& k) const noexcept {
        PtKeyHash ph;
        std::size_t h = static_cast<std::size_t>(k.cubic);
        auto mix = [&](std::size_t v) {
            h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        };
        mix(ph(k.p0));
        mix(ph(k.p1));
        if (k.cubic) {
            mix(ph(k.c1));
            mix(ph(k.c2));
        }
        return h;
    }
};

struct UndirSegHash {
    std::size_t operator()(UndirSegKey const& k) const noexcept {
        return DirSegHash{}(k.a);
    }
};

// -------------------- Perceptual OkLab Palette Quantization --------------------

struct QuantizedPalette {
    std::vector<Color> palette;
    std::vector<int> shapeColor;
    int uniqueInputColors = 0;
};

QuantizedPalette quantizeShapeColors(
    std::vector<ParsedShape> const& shapes,
    std::vector<double> const& areas,
    SvgOptions const& options,
    std::vector<Color> const* forcedPalette = nullptr
) {
    QuantizedPalette out;
    out.shapeColor.assign(shapes.size(), 0);
    if (shapes.empty()) return out;

    if (forcedPalette && !forcedPalette->empty()) {
        std::unordered_set<std::uint32_t> uniqueRgb;
        uniqueRgb.reserve(shapes.size());
        std::vector<OkLab> forcedLabs;
        forcedLabs.reserve(forcedPalette->size());
        for (auto const& c : *forcedPalette) forcedLabs.push_back(rgbToOkLab(c));
        out.palette = *forcedPalette;
        for (std::size_t i = 0; i < shapes.size(); ++i) {
            Color c = shapes[i].color;
            uniqueRgb.insert((static_cast<std::uint32_t>(c.r) << 16) |
                             (static_cast<std::uint32_t>(c.g) << 8) | c.b);
            OkLab lab = rgbToOkLab(c);
            int best = 0;
            float bestD = std::numeric_limits<float>::max();
            for (std::size_t k = 0; k < forcedLabs.size(); ++k) {
                float d = oklabDistance(lab, forcedLabs[k]);
                if (d < bestD) {
                    bestD = d;
                    best = static_cast<int>(k);
                }
            }
            out.shapeColor[i] = best;
        }
        out.uniqueInputColors = static_cast<int>(uniqueRgb.size());
        return out;
    }

    struct ColorEntry {
        Color color{};
        OkLab lab{};
        double area = 0.0;
        int count = 0;
    };
    std::unordered_map<std::uint32_t, std::size_t> byRgb;
    std::vector<ColorEntry> unique;
    for (std::size_t i = 0; i < shapes.size(); ++i) {
        Color c = shapes[i].color;
        std::uint32_t key = (static_cast<std::uint32_t>(c.r) << 16) |
                            (static_cast<std::uint32_t>(c.g) << 8) | c.b;
        auto it = byRgb.find(key);
        if (it == byRgb.end()) {
            byRgb[key] = unique.size();
            unique.push_back({c, rgbToOkLab(c), std::max(areas[i], 1.0), 1});
        } else {
            unique[it->second].area += std::max(areas[i], 1.0);
            ++unique[it->second].count;
        }
    }
    out.uniqueInputColors = static_cast<int>(unique.size());

    // Step 1: Collapse near-identical colors within minColorDistance (area-priority greedy).
    std::vector<std::size_t> order(unique.size());
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        return unique[a].area > unique[b].area;
    });

    struct Cluster {
        OkLab lab{};
        double sumL = 0.0, sumA = 0.0, sumB = 0.0;
        double sumR = 0.0, sumG = 0.0, sumBl = 0.0;
        double weight = 0.0;
        double totalArea = 0.0;
    };
    std::vector<Cluster> clusters;
    for (std::size_t idx : order) {
        auto const& u = unique[idx];
        int best = -1;
        float bestDist = std::numeric_limits<float>::max();
        for (int ci = 0; ci < static_cast<int>(clusters.size()); ++ci) {
            auto const& cl = clusters[static_cast<std::size_t>(ci)];
            // Dark lineart tones (L < 0.44) are far less sensitive to tiny OkLab shifts than
            // bright pastels, and fusing jittered dark lineart eliminates fragmented stroke islands!
            float thresh = (u.lab.L < 0.44f && cl.lab.L < 0.44f)
                ? options.minColorDistance * 1.45f
                : options.minColorDistance;
            float d = oklabDistance(u.lab, cl.lab);
            if (d < thresh && d < bestDist) {
                bestDist = d;
                best = ci;
            }
        }
        double w = std::pow(u.area, 0.55);
        if (best < 0) {
            Cluster c;
            c.lab = u.lab;
            c.sumL = u.lab.L * w;
            c.sumA = u.lab.a * w;
            c.sumB = u.lab.b * w;
            c.sumR = u.color.r * u.area;
            c.sumG = u.color.g * u.area;
            c.sumBl = u.color.b * u.area;
            c.weight = w;
            c.totalArea = u.area;
            clusters.push_back(c);
        } else {
            auto& c = clusters[static_cast<std::size_t>(best)];
            c.sumL += u.lab.L * w;
            c.sumA += u.lab.a * w;
            c.sumB += u.lab.b * w;
            c.sumR += u.color.r * u.area;
            c.sumG += u.color.g * u.area;
            c.sumBl += u.color.b * u.area;
            c.weight += w;
            c.totalArea += u.area;
            c.lab = {static_cast<float>(c.sumL / c.weight),
                     static_cast<float>(c.sumA / c.weight),
                     static_cast<float>(c.sumB / c.weight)};
        }
    }

    // Step 2: If maxColors > 0 and clusters exceed maxColors, weighted farthest-point + k-means in OkLab.
    int const targetK = options.maxColors > 0 ? std::min(options.maxColors, static_cast<int>(clusters.size())) : static_cast<int>(clusters.size());
    std::vector<OkLab> centers;
    if (targetK < static_cast<int>(clusters.size())) {
        // Seed 0 = largest-area cluster (e.g. canvas white).
        centers.push_back(clusters[0].lab);
        while (static_cast<int>(centers.size()) < targetK) {
            int bestIdx = -1;
            double bestScore = -1.0;
            for (int i = 0; i < static_cast<int>(clusters.size()); ++i) {
                float minD = std::numeric_limits<float>::max();
                for (auto const& c : centers) {
                    minD = std::min(minD, oklabDistance(clusters[static_cast<std::size_t>(i)].lab, c));
                }
                // Balance contrast (minD^2) with visual importance (pow(area, 0.35)).
                double score = static_cast<double>(minD) * static_cast<double>(minD) *
                               std::pow(clusters[static_cast<std::size_t>(i)].totalArea, 0.35);
                if (score > bestScore) {
                    bestScore = score;
                    bestIdx = i;
                }
            }
            if (bestIdx < 0) break;
            centers.push_back(clusters[static_cast<std::size_t>(bestIdx)].lab);
        }

        // Lloyd iterations weighted by pow(area, 0.55) on unique input colors.
        std::vector<int> assign(unique.size(), 0);
        for (int iter = 0; iter < 18; ++iter) {
            bool changed = false;
            for (std::size_t i = 0; i < unique.size(); ++i) {
                int best = 0;
                float bestD = std::numeric_limits<float>::max();
                for (int k = 0; k < static_cast<int>(centers.size()); ++k) {
                    float d = oklabDistance(unique[i].lab, centers[static_cast<std::size_t>(k)]);
                    if (d < bestD) {
                        bestD = d;
                        best = k;
                    }
                }
                if (assign[i] != best) {
                    assign[i] = best;
                    changed = true;
                }
            }
            std::vector<double> sL(centers.size(), 0.0), sA(centers.size(), 0.0),
                sB(centers.size(), 0.0), sW(centers.size(), 0.0);
            for (std::size_t i = 0; i < unique.size(); ++i) {
                int k = assign[i];
                double w = std::pow(unique[i].area, 0.55);
                sL[static_cast<std::size_t>(k)] += unique[i].lab.L * w;
                sA[static_cast<std::size_t>(k)] += unique[i].lab.a * w;
                sB[static_cast<std::size_t>(k)] += unique[i].lab.b * w;
                sW[static_cast<std::size_t>(k)] += w;
            }
            for (std::size_t k = 0; k < centers.size(); ++k) {
                if (sW[k] > 0.0) {
                    centers[k] = {static_cast<float>(sL[k] / sW[k]),
                                  static_cast<float>(sA[k] / sW[k]),
                                  static_cast<float>(sB[k] / sW[k])};
                }
            }
            if (!changed) break;
        }
    } else {
        for (auto const& c : clusters) centers.push_back(c.lab);
    }

    // Assign each shape to nearest center, then compute exact area-weighted RGB per used center.
    std::vector<double> sumR(centers.size(), 0.0), sumG(centers.size(), 0.0),
        sumB(centers.size(), 0.0), sumA(centers.size(), 0.0);
    std::vector<int> rawAssign(shapes.size(), 0);
    for (std::size_t i = 0; i < shapes.size(); ++i) {
        OkLab lab = rgbToOkLab(shapes[i].color);
        int best = 0;
        float bestD = std::numeric_limits<float>::max();
        for (int k = 0; k < static_cast<int>(centers.size()); ++k) {
            float d = oklabDistance(lab, centers[static_cast<std::size_t>(k)]);
            if (d < bestD) {
                bestD = d;
                best = k;
            }
        }
        rawAssign[i] = best;
        double a = std::max(areas[i], 1.0);
        sumR[static_cast<std::size_t>(best)] += shapes[i].color.r * a;
        sumG[static_cast<std::size_t>(best)] += shapes[i].color.g * a;
        sumB[static_cast<std::size_t>(best)] += shapes[i].color.b * a;
        sumA[static_cast<std::size_t>(best)] += a;
    }

    // Compact to used colors only.
    std::vector<int> remap(centers.size(), -1);
    for (std::size_t k = 0; k < centers.size(); ++k) {
        if (sumA[k] <= 0.0) continue;
        remap[k] = static_cast<int>(out.palette.size());
        out.palette.push_back({
            static_cast<std::uint8_t>(std::clamp(std::lround(sumR[k] / sumA[k]), 0l, 255l)),
            static_cast<std::uint8_t>(std::clamp(std::lround(sumG[k] / sumA[k]), 0l, 255l)),
            static_cast<std::uint8_t>(std::clamp(std::lround(sumB[k] / sumA[k]), 0l, 255l))
        });
    }
    for (std::size_t i = 0; i < shapes.size(); ++i) {
        out.shapeColor[i] = remap[static_cast<std::size_t>(rawAssign[i])];
    }
    return out;
}

// -------------------- Planar Half-Edge Chaining --------------------

double segStartAngle(Seg const& s) {
    Pt d = s.cubic ? (s.c1 - s.p0) : (s.p1 - s.p0);
    if (std::hypot(d.x, d.y) < 1e-9) d = s.cubic ? (s.c2 - s.p0) : (s.p1 - s.p0);
    if (std::hypot(d.x, d.y) < 1e-9) d = s.p1 - s.p0;
    return std::atan2(d.y, d.x);
}

double segEndAngle(Seg const& s) {
    Pt d = s.cubic ? (s.p1 - s.c2) : (s.p1 - s.p0);
    if (std::hypot(d.x, d.y) < 1e-9) d = s.cubic ? (s.p1 - s.c1) : (s.p1 - s.p0);
    if (std::hypot(d.x, d.y) < 1e-9) d = s.p1 - s.p0;
    return std::atan2(d.y, d.x);
}

std::vector<Ring> chainHalfEdges(std::vector<Seg> const& edges) {
    std::vector<Ring> loops;
    if (edges.empty()) return loops;

    std::unordered_map<PtKey, std::vector<std::size_t>, PtKeyHash> outgoing;
    outgoing.reserve(edges.size());
    for (std::size_t i = 0; i < edges.size(); ++i) {
        outgoing[quantPt(edges[i].p0)].push_back(i);
    }
    std::vector<std::uint8_t> used(edges.size(), 0);

    for (std::size_t startIdx = 0; startIdx < edges.size(); ++startIdx) {
        if (used[startIdx]) continue;
        Ring loop;
        std::size_t cur = startIdx;
        PtKey startKey = quantPt(edges[startIdx].p0);
        while (true) {
            used[cur] = 1;
            loop.push_back(edges[cur]);
            PtKey tip = quantPt(edges[cur].p1);
            if (tip == startKey && !loop.empty()) break;
            auto it = outgoing.find(tip);
            if (it == outgoing.end()) break;

            // Choose unused outgoing edge; if multiple exist (pinch vertex), pick sharpest right turn
            // relative to incoming direction so faces never self-cross.
            double inBack = segEndAngle(edges[cur]) + kPiD;
            std::size_t bestNext = edges.size();
            double bestTurn = 1e30;
            for (std::size_t cand : it->second) {
                if (used[cand]) continue;
                double outA = segStartAngle(edges[cand]);
                double diff = std::fmod(outA - inBack, 2.0 * kPiD);
                if (diff <= 0.0) diff += 2.0 * kPiD;
                if (diff < bestTurn) {
                    bestTurn = diff;
                    bestNext = cand;
                }
            }
            if (bestNext >= edges.size()) break;
            cur = bestNext;
        }
        if (loop.size() >= 2) loops.push_back(std::move(loop));
    }
    return loops;
}

// -------------------- Polyline Simplification (VW + Exact Deviation Guard) --------------------

double pointToSegmentDistSq(Pt p, Pt a, Pt b) {
    Pt d = b - a;
    double lenSq = d.x * d.x + d.y * d.y;
    if (lenSq < 1e-12) {
        Pt diff = p - a;
        return diff.x * diff.x + diff.y * diff.y;
    }
    double t = std::clamp(ptDot(p - a, d) / lenSq, 0.0, 1.0);
    Pt proj = a + d * t;
    Pt diff = p - proj;
    return diff.x * diff.x + diff.y * diff.y;
}

// Visvalingam-Whyatt simplification with strict max-deviation guard against ALL
// original flattened points between prev and next: kills microscopic sliver vertices
// while guaranteeing curves never deviate > maxDev (zero sierras!).
std::vector<Pt> simplifyOpenChainVW(
    std::vector<Pt> const& orig,
    double maxDev,
    double minTriArea,
    double gentleRatio = 0.65
) {
    std::size_t const n = orig.size();
    if (n <= 2) return orig;
    double const maxDevSq = maxDev * maxDev;
    double const gentleSq = maxDevSq * gentleRatio * gentleRatio;

    // Doubly-linked list of active indices into `orig`.
    std::vector<int> prev(n), next(n);
    std::vector<std::uint8_t> alive(n, 1);
    for (std::size_t i = 0; i < n; ++i) {
        prev[i] = static_cast<int>(i) - 1;
        next[i] = (i + 1 < n) ? static_cast<int>(i) + 1 : -1;
    }

    auto spanFits = [&](int a, int b) -> bool {
        Pt pa = orig[static_cast<std::size_t>(a)];
        Pt pb = orig[static_cast<std::size_t>(b)];
        for (int k = a + 1; k < b; ++k) {
            if (pointToSegmentDistSq(orig[static_cast<std::size_t>(k)], pa, pb) > maxDevSq) {
                return false;
            }
        }
        return true;
    };

    auto vertexCost = [&](int i) -> double {
        int p = prev[static_cast<std::size_t>(i)];
        int q = next[static_cast<std::size_t>(i)];
        if (p < 0 || q < 0) return 1e30;
        double area = 0.5 * std::abs(ptCross(
            orig[static_cast<std::size_t>(i)] - orig[static_cast<std::size_t>(p)],
            orig[static_cast<std::size_t>(q)] - orig[static_cast<std::size_t>(p)]));
        double devSq = pointToSegmentDistSq(
            orig[static_cast<std::size_t>(i)],
            orig[static_cast<std::size_t>(p)],
            orig[static_cast<std::size_t>(q)]);
        // Eligible if either (dev <= maxDev AND area <= minTriArea) OR gentle curve (dev <= gentleRatio*maxDev).
        if (devSq > maxDevSq) return 1e30;
        if (area > minTriArea && devSq > gentleSq) return 1e30;
        return area;
    };

    using Entry = std::pair<double, int>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> pq;
    for (int i = 1; i + 1 < static_cast<int>(n); ++i) {
        double c = vertexCost(i);
        if (c < 1e29) pq.push({c, i});
    }

    while (!pq.empty()) {
        auto [cost, idx] = pq.top();
        pq.pop();
        if (!alive[static_cast<std::size_t>(idx)]) continue;
        int p = prev[static_cast<std::size_t>(idx)];
        int q = next[static_cast<std::size_t>(idx)];
        if (p < 0 || q < 0) continue;
        double curCost = vertexCost(idx);
        if (curCost >= 1e29 || std::abs(curCost - cost) > 1e-6) continue;
        if (!spanFits(p, q)) continue;

        alive[static_cast<std::size_t>(idx)] = 0;
        next[static_cast<std::size_t>(p)] = q;
        prev[static_cast<std::size_t>(q)] = p;
        if (p > 0) {
            double cp = vertexCost(p);
            if (cp < 1e29) pq.push({cp, p});
        }
        if (q + 1 < static_cast<int>(n)) {
            double cq = vertexCost(q);
            if (cq < 1e29) pq.push({cq, q});
        }
    }

    std::vector<Pt> out;
    out.reserve(n);
    for (int i = 0; i >= 0; i = next[static_cast<std::size_t>(i)]) {
        out.push_back(orig[static_cast<std::size_t>(i)]);
    }
    return out;
}

std::vector<Pt> simplifyClosedLoopVW(
    std::vector<Pt> const& pts,
    double maxDev,
    double minTriArea
) {
    if (pts.size() <= 4) return pts;
    std::size_t idxA = 0, idxB = pts.size() / 2;
    double bestD = -1.0;
    for (std::size_t i = 0; i < pts.size(); ++i) {
        double d = ptDist(pts[0], pts[i]);
        if (d > bestD) { bestD = d; idxA = i; }
    }
    bestD = -1.0;
    for (std::size_t i = 0; i < pts.size(); ++i) {
        double d = ptDist(pts[idxA], pts[i]);
        if (d > bestD) { bestD = d; idxB = i; }
    }
    if (idxA == idxB) return pts;
    std::vector<Pt> half1, half2;
    for (std::size_t i = idxA;; i = (i + 1) % pts.size()) {
        half1.push_back(pts[i]);
        if (i == idxB) break;
    }
    for (std::size_t i = idxB;; i = (i + 1) % pts.size()) {
        half2.push_back(pts[i]);
        if (i == idxA) break;
    }
    auto s1 = simplifyOpenChainVW(half1, maxDev, minTriArea);
    auto s2 = simplifyOpenChainVW(half2, maxDev, minTriArea);
    std::vector<Pt> out;
    out.reserve(s1.size() + s2.size());
    for (std::size_t i = 0; i + 1 < s1.size(); ++i) out.push_back(s1[i]);
    for (std::size_t i = 0; i + 1 < s2.size(); ++i) out.push_back(s2[i]);
    return out;
}

// Clean consecutive duplicate vertices and exact collinear points (strictly preserving shape).
std::vector<Pt> cleanPolygon(std::vector<Pt> poly, double minEdge = 0.25) {
    double const minEdgeSq = minEdge * minEdge;
    bool changed = true;
    while (changed && poly.size() >= 3) {
        changed = false;
        std::vector<Pt> next;
        next.reserve(poly.size());
        for (std::size_t i = 0; i < poly.size(); ++i) {
            Pt prev = next.empty() ? poly.back() : next.back();
            if (ptDistSq(prev, poly[i]) < minEdgeSq && poly.size() > 3) {
                changed = true;
                continue;
            }
            next.push_back(poly[i]);
        }
        if (next.size() >= 3 && ptDistSq(next.front(), next.back()) < minEdgeSq) {
            next.pop_back();
            changed = true;
        }
        poly = std::move(next);
        if (poly.size() < 3) break;
        // Remove near-collinear intermediate vertices (area change < 0.01) in O(N).
        std::size_t const n = poly.size();
        if (n > 3) {
            std::vector<Pt> compacted;
            compacted.reserve(n);
            std::size_t remaining = n;
            for (std::size_t i = 0; i < n; ++i) {
                Pt a = compacted.empty() ? poly[n - 1] : compacted.back();
                Pt b = poly[i];
                Pt c = poly[(i + 1) % n];
                double acSq = ptDistSq(a, c);
                bool collinear = false;
                if (acSq > 1e-18) {
                    double cross = ptCross(b - a, c - a);
                    collinear = (cross * cross < 0.0009 * acSq) && (ptDot(b - a, c - b) >= 0.0);
                } else {
                    collinear = (ptDistSq(a, b) < 0.0009) && (ptDot(b - a, c - b) >= 0.0);
                }
                if (collinear && remaining > 3) {
                    --remaining;
                    changed = true;
                    continue;
                }
                compacted.push_back(b);
            }
            poly = std::move(compacted);
        }
    }
    return poly;
}

// -------------------- Exact Ellipse / Circle Fitting --------------------

struct FittedEllipse {
    Pt center{};
    double rx = 0.0;
    double ry = 0.0;
    double angleRad = 0.0;
    double maxErr = 1e30;
};

std::optional<FittedEllipse> tryFitEllipse(
    std::vector<Pt> const& poly,
    double maxTol,
    std::size_t minVerts = 8
) {
    if (poly.size() < minVerts) return std::nullopt;
    double area = std::abs(polygonSignedArea(poly));
    if (area < 4.0) return std::nullopt;

    // Area-weighted centroid + second moments via triangle fan from poly[0].
    Pt origin = poly[0];
    double m0 = 0.0, mx = 0.0, my = 0.0;
    for (std::size_t i = 1; i + 1 < poly.size(); ++i) {
        Pt a = poly[i] - origin;
        Pt b = poly[i + 1] - origin;
        double tri = ptCross(a, b) * 0.5;
        m0 += tri;
        mx += tri * (a.x + b.x) / 3.0;
        my += tri * (a.y + b.y) / 3.0;
    }
    if (std::abs(m0) < 1e-6) return std::nullopt;
    Pt center{origin.x + mx / m0, origin.y + my / m0};

    double ixx = 0.0, ixy = 0.0, iyy = 0.0;
    for (std::size_t i = 0; i < poly.size(); ++i) {
        Pt a = poly[i] - center;
        Pt b = poly[(i + 1) % poly.size()] - center;
        double tri = ptCross(a, b);
        ixx += tri * (a.x * a.x + a.x * b.x + b.x * b.x);
        ixy += tri * (a.x * b.y + 2.0 * a.x * a.y + 2.0 * b.x * b.y + b.x * a.y) * 0.5;
        iyy += tri * (a.y * a.y + a.y * b.y + b.y * b.y);
    }
    double denom = 12.0 * m0;
    double cxx = ixx / denom;
    double cxy = ixy / denom;
    double cyy = iyy / denom;
    double angle = 0.5 * std::atan2(2.0 * cxy, cxx - cyy);
    double cs = std::cos(angle), sn = std::sin(angle);

    // Exact covariance eigenvalues of an ellipse are (rx^2 / 4, ry^2 / 4) -> immune to small bumps!
    double trace = cxx + cyy;
    double diff = cxx - cyy;
    double disc = std::sqrt(std::max(0.0, diff * diff + 4.0 * cxy * cxy));
    double lam1 = 0.5 * (trace + disc);
    double lam2 = 0.5 * (trace - disc);
    if (lam1 <= 1e-6 || lam2 <= 1e-6) return std::nullopt;
    // Match eigenvector orientation for angle: rotated covariance along `angle` has u-var = lam1 or lam2.
    double uVar = cxx * cs * cs + 2.0 * cxy * cs * sn + cyy * sn * sn;
    double vVar = cxx * sn * sn - 2.0 * cxy * cs * sn + cyy * cs * cs;
    if (uVar <= 1e-6 || vVar <= 1e-6) return std::nullopt;
    double rx = 2.0 * std::sqrt(uVar);
    double ry = 2.0 * std::sqrt(vVar);
    if (rx < 0.8 || ry < 0.8) return std::nullopt;

    double ellipseArea = kPiD * rx * ry;
    if (std::abs(ellipseArea - area) > std::max(0.08 * ellipseArea, 8.0)) return std::nullopt;

    // Check max and mean geometric radial error on every vertex and edge midpoint.
    double effMaxTol = std::max(maxTol, 0.065 * std::min(rx, ry));
    double maxErr = 0.0;
    double sumErr = 0.0;
    int samples = 0;
    for (std::size_t i = 0; i < poly.size(); ++i) {
        Pt pts[2] = {poly[i], (poly[i] + poly[(i + 1) % poly.size()]) * 0.5};
        for (Pt p : pts) {
            Pt d = p - center;
            double u = (d.x * cs + d.y * sn) / rx;
            double v = (-d.x * sn + d.y * cs) / ry;
            double r = std::hypot(u, v);
            if (r < 1e-6) return std::nullopt;
            double gx = u / rx;
            double gy = v / ry;
            double grad = std::hypot(gx, gy);
            double dist = (grad > 1e-9) ? std::abs(r * r - 1.0) / (2.0 * grad) : 1e9;
            maxErr = std::max(maxErr, dist);
            sumErr += dist;
            ++samples;
            if (maxErr > effMaxTol) return std::nullopt;
        }
    }
    if (samples > 0 && (sumErr / samples) > effMaxTol * 0.48) return std::nullopt;
    return FittedEllipse{center, rx, ry, angle, maxErr};
}

// -------------------- Earcut + Hole Bridging + Delaunay Flipping --------------------

struct Tri {
    int a = 0, b = 0, c = 0;
};

bool pointInTri(Pt p, Pt a, Pt b, Pt c) {
    double c1 = ptCross(b - a, p - a);
    double c2 = ptCross(c - b, p - b);
    double c3 = ptCross(a - c, p - c);
    return (c1 >= -1e-9 && c2 >= -1e-9 && c3 >= -1e-9);
}

// Merge holes (negative signed area) into outer ring (positive signed area) using visible bridge cuts.
std::vector<Pt> mergeHolesIntoOuter(
    std::vector<Pt> outer,
    std::vector<std::vector<Pt>> holes
) {
    if (holes.empty()) return outer;
    // Sort holes by rightmost vertex X descending (standard Eberly / Earcut order).
    struct HoleInfo {
        std::vector<Pt> pts;
        std::size_t rightIdx = 0;
        double maxX = -1e30;
    };
    std::vector<HoleInfo> list;
    list.reserve(holes.size());
    for (auto& h : holes) {
        if (h.size() < 3) continue;
        if (polygonSignedArea(h) > 0.0) std::reverse(h.begin(), h.end());
        std::size_t best = 0;
        for (std::size_t i = 1; i < h.size(); ++i) {
            if (h[i].x > h[best].x) best = i;
        }
        double const maxX = h[best].x;
        list.push_back({std::move(h), best, maxX});
    }
    std::sort(list.begin(), list.end(), [](auto const& a, auto const& b) {
        return a.maxX > b.maxX;
    });

    for (auto const& hole : list) {
        Pt M = hole.pts[hole.rightIdx];
        // Cast horizontal ray +X from M to find closest intersection with outer polygon edges.
        double bestX = 1e30;
        std::size_t bestEdge = outer.size();
        for (std::size_t i = 0; i < outer.size(); ++i) {
            Pt a = outer[i];
            Pt b = outer[(i + 1) % outer.size()];
            if ((a.y <= M.y && b.y > M.y) || (b.y <= M.y && a.y > M.y)) {
                double t = (M.y - a.y) / (b.y - a.y);
                double ix = a.x + t * (b.x - a.x);
                if (ix >= M.x - 1e-9 && ix < bestX) {
                    bestX = ix;
                    bestEdge = i;
                }
            }
        }
        if (bestEdge >= outer.size()) continue;
        Pt I{bestX, M.y};
        std::size_t cand = (outer[bestEdge].x >= outer[(bestEdge + 1) % outer.size()].x)
            ? bestEdge : (bestEdge + 1) % outer.size();
        Pt P = outer[cand];

        // Check if any reflex vertex of outer lies inside triangle (M, I, P); pick minimum angle.
        double bestAngle = 1e30;
        double bestDist = 1e30;
        std::size_t bridgeIdx = cand;
        bool hasInside = false;
        Pt triA = M, triB = I, triC = P;
        if (ptCross(triB - triA, triC - triA) < 0.0) std::swap(triB, triC);
        for (std::size_t i = 0; i < outer.size(); ++i) {
            if (i == cand) continue;
            Pt prev = outer[(i + outer.size() - 1) % outer.size()];
            Pt cur = outer[i];
            Pt next = outer[(i + 1) % outer.size()];
            if (ptCross(cur - prev, next - cur) >= 0.0) continue; // not reflex
            if (cur.x < M.x - 1e-9) continue;
            if (!pointInTri(cur, triA, triB, triC)) continue;
            double ang = std::abs(std::atan2(cur.y - M.y, cur.x - M.x));
            double d = ptDist(cur, M);
            if (!hasInside || ang < bestAngle - 1e-9 || (std::abs(ang - bestAngle) <= 1e-9 && d < bestDist)) {
                hasInside = true;
                bestAngle = ang;
                bestDist = d;
                bridgeIdx = i;
            }
        }

        // Splice hole into outer at bridgeIdx <-> hole.rightIdx.
        std::vector<Pt> merged;
        merged.reserve(outer.size() + hole.pts.size() + 2);
        for (std::size_t i = 0; i <= bridgeIdx; ++i) merged.push_back(outer[i]);
        for (std::size_t k = 0; k < hole.pts.size(); ++k) {
            merged.push_back(hole.pts[(hole.rightIdx + k) % hole.pts.size()]);
        }
        merged.push_back(hole.pts[hole.rightIdx]);
        merged.push_back(outer[bridgeIdx]);
        for (std::size_t i = bridgeIdx + 1; i < outer.size(); ++i) merged.push_back(outer[i]);
        outer = std::move(merged);
    }
    return outer;
}

double triMinAngleCos(Pt a, Pt b, Pt c) {
    auto ang = [](Pt p, Pt q, Pt r) {
        Pt u = p - q, v = r - q;
        double den = std::hypot(u.x, u.y) * std::hypot(v.x, v.y);
        if (den < 1e-12) return 0.0;
        return std::acos(std::clamp(ptDot(u, v) / den, -1.0, 1.0));
    };
    return std::min({ang(b, a, c), ang(a, b, c), ang(a, c, b)});
}

// Returns true iff this triangle has all interior angles <= 164 deg (so |skew| <= 74 deg -> 1 object, no split!).
bool triNeedsObtuseSplit(Pt a, Pt b, Pt c) {
    auto ang = [](Pt p, Pt q, Pt r) {
        Pt u = p - q, v = r - q;
        double den = std::hypot(u.x, u.y) * std::hypot(v.x, v.y);
        if (den < 1e-12) return kPiD;
        return std::acos(std::clamp(ptDot(u, v) / den, -1.0, 1.0));
    };
    double a0 = ang(b, a, c), a1 = ang(a, b, c), a2 = ang(a, c, b);
    double best = std::min({std::abs(a0 - kPiD * 0.5), std::abs(a1 - kPiD * 0.5), std::abs(a2 - kPiD * 0.5)});
    return best > (74.0 * kPiD / 180.0);
}

std::vector<Tri> triangulatePolygon(std::vector<Pt> const& pts) {
    std::vector<Tri> tris;
    int const n = static_cast<int>(pts.size());
    if (n < 3) return tris;
    if (n == 3) {
        if (std::abs(ptCross(pts[1] - pts[0], pts[2] - pts[0])) > 1e-6) tris.push_back({0, 1, 2});
        return tris;
    }

    std::vector<int> idx(static_cast<std::size_t>(n));
    std::iota(idx.begin(), idx.end(), 0);
    if (polygonSignedArea(pts) < 0.0) std::reverse(idx.begin(), idx.end());

    // Quality-preferring ear clipping: among valid ears, pick the one with best min-angle.
    long long guard = static_cast<long long>(n) * n + 16;
    while (idx.size() > 3 && guard-- > 0) {
        std::size_t m = idx.size();
        std::size_t bestPos = m;
        double bestQual = -1.0;

        auto checkEar = [&](std::size_t pos, bool strict) -> bool {
            int ia = idx[(pos + m - 1) % m];
            int ib = idx[pos];
            int ic = idx[(pos + 1) % m];
            Pt a = pts[static_cast<std::size_t>(ia)];
            Pt b = pts[static_cast<std::size_t>(ib)];
            Pt c = pts[static_cast<std::size_t>(ic)];
            double cross = ptCross(b - a, c - a);
            if (strict ? (cross <= 1e-7) : (cross < -1e-7)) return false;
            if (cross <= 1e-9) return true; // degenerate collinear ear
            double minX = std::min({a.x, b.x, c.x}) - 1e-7;
            double maxX = std::max({a.x, b.x, c.x}) + 1e-7;
            double minY = std::min({a.y, b.y, c.y}) - 1e-7;
            double maxY = std::max({a.y, b.y, c.y}) + 1e-7;
            for (std::size_t k = 0; k < m; ++k) {
                int ik = idx[k];
                if (ik == ia || ik == ib || ik == ic) continue;
                Pt p = pts[static_cast<std::size_t>(ik)];
                // Skip duplicate bridge vertices coinciding with triangle corners.
                if (ptDist(p, a) < 1e-6 || ptDist(p, b) < 1e-6 || ptDist(p, c) < 1e-6) continue;
                if (p.x < minX || p.x > maxX || p.y < minY || p.y > maxY) continue;
                if (pointInTri(p, a, b, c)) return false;
            }
            return true;
        };

        // Scan ears; for large polygons check up to 64 evenly distributed candidates to stay fast.
        std::size_t step = m > 96 ? std::max<std::size_t>(1, m / 64) : 1;
        for (std::size_t pass = 0; pass < 2 && bestPos == m; ++pass) {
            std::size_t curStep = pass == 0 ? step : 1;
            for (std::size_t i = 0; i < m; i += curStep) {
                if (!checkEar(i, true)) continue;
                Pt a = pts[static_cast<std::size_t>(idx[(i + m - 1) % m])];
                Pt b = pts[static_cast<std::size_t>(idx[i])];
                Pt c = pts[static_cast<std::size_t>(idx[(i + 1) % m])];
                double q = triMinAngleCos(a, b, c);
                if (q > bestQual) {
                    bestQual = q;
                    bestPos = i;
                }
            }
        }
        // Fallback for slightly self-touching / bridge polygons.
        if (bestPos == m) {
            for (std::size_t i = 0; i < m; ++i) {
                if (checkEar(i, false)) {
                    bestPos = i;
                    break;
                }
            }
        }
        if (bestPos == m) {
            // Last resort: clip sharpest positive corner.
            double bestArea = -1e30;
            for (std::size_t i = 0; i < m; ++i) {
                Pt a = pts[static_cast<std::size_t>(idx[(i + m - 1) % m])];
                Pt b = pts[static_cast<std::size_t>(idx[i])];
                Pt c = pts[static_cast<std::size_t>(idx[(i + 1) % m])];
                double cr = ptCross(b - a, c - a);
                if (cr > bestArea) {
                    bestArea = cr;
                    bestPos = i;
                }
            }
        }
        if (bestPos >= idx.size()) break;
        int ia = idx[(bestPos + m - 1) % m];
        int ib = idx[bestPos];
        int ic = idx[(bestPos + 1) % m];
        if (ptCross(pts[static_cast<std::size_t>(ib)] - pts[static_cast<std::size_t>(ia)],
                    pts[static_cast<std::size_t>(ic)] - pts[static_cast<std::size_t>(ia)]) > 1e-6) {
            tris.push_back({ia, ib, ic});
        }
        idx.erase(idx.begin() + static_cast<std::ptrdiff_t>(bestPos));
    }
    if (idx.size() == 3) {
        if (ptCross(pts[static_cast<std::size_t>(idx[1])] - pts[static_cast<std::size_t>(idx[0])],
                    pts[static_cast<std::size_t>(idx[2])] - pts[static_cast<std::size_t>(idx[0])]) > 1e-6) {
            tris.push_back({idx[0], idx[1], idx[2]});
        }
    }

    // Weld coincident vertices (e.g. hole-bridging cuts from mergeHolesIntoOuter) so
    // Delaunay edge flipping and downstream quad/cluster merging work seamlessly across bridges
    // (equivalent to Constrained Delaunay Triangulation without artificial bridge slivers!).
    if (tris.size() >= 2) {
        std::vector<int> canon(static_cast<std::size_t>(n));
        std::unordered_map<PtKey, int, PtKeyHash> seenPt;
        seenPt.reserve(static_cast<std::size_t>(n));
        bool anyWelded = false;
        for (int i = 0; i < n; ++i) {
            PtKey pk = quantPt(pts[static_cast<std::size_t>(i)]);
            auto [it, inserted] = seenPt.emplace(pk, i);
            if (!inserted && ptDistSq(pts[static_cast<std::size_t>(i)], pts[static_cast<std::size_t>(it->second)]) < 1e-6) {
                canon[static_cast<std::size_t>(i)] = it->second;
                anyWelded = true;
            } else {
                canon[static_cast<std::size_t>(i)] = i;
            }
        }
        if (anyWelded) {
            std::vector<Tri> welded;
            welded.reserve(tris.size());
            for (auto t : tris) {
                t.a = canon[static_cast<std::size_t>(t.a)];
                t.b = canon[static_cast<std::size_t>(t.b)];
                t.c = canon[static_cast<std::size_t>(t.c)];
                if (t.a != t.b && t.b != t.c && t.c != t.a) {
                    welded.push_back(t);
                }
            }
            tris = std::move(welded);
        }
    }

    // Delaunay-like edge flipping on internal diagonals to eliminate thin slivers and obtuse splits.
    auto edgeKey = [](int u, int v) -> std::uint64_t {
        if (u > v) std::swap(u, v);
        return (static_cast<std::uint64_t>(u) << 32) | static_cast<std::uint32_t>(v);
    };
    auto triVerts = [](Tri const& t) -> std::array<int, 3> { return {t.a, t.b, t.c}; };
    auto oppVert = [](Tri const& t, int u, int v) -> int {
        if (t.a != u && t.a != v) return t.a;
        if (t.b != u && t.b != v) return t.b;
        return t.c;
    };

    for (int iter = 0; iter < 16 && tris.size() >= 2; ++iter) {
        std::unordered_map<std::uint64_t, std::pair<int, int>> adj;
        adj.reserve(tris.size() * 3);
        for (int ti = 0; ti < static_cast<int>(tris.size()); ++ti) {
            auto v = triVerts(tris[static_cast<std::size_t>(ti)]);
            for (int e = 0; e < 3; ++e) {
                auto k = edgeKey(v[static_cast<std::size_t>(e)], v[static_cast<std::size_t>((e + 1) % 3)]);
                auto it = adj.find(k);
                if (it == adj.end()) adj[k] = {ti, -1};
                else it->second.second = ti;
            }
        }
        bool flippedAny = false;
        std::vector<std::uint8_t> touched(tris.size(), 0);
        for (auto const& [k, pair] : adj) {
            int t1 = pair.first, t2 = pair.second;
            if (t2 < 0 || touched[static_cast<std::size_t>(t1)] || touched[static_cast<std::size_t>(t2)]) continue;
            int u = static_cast<int>(k >> 32);
            int v = static_cast<int>(k & 0xffffffffu);
            int p = oppVert(tris[static_cast<std::size_t>(t1)], u, v);
            int q = oppVert(tris[static_cast<std::size_t>(t2)], u, v);
            if (p == q) continue;
            // Ensure CCW quad (u, p, v, q) or (u, q, v, p).
            if (ptCross(pts[static_cast<std::size_t>(p)] - pts[static_cast<std::size_t>(u)],
                        pts[static_cast<std::size_t>(v)] - pts[static_cast<std::size_t>(u)]) < 0.0) {
                std::swap(p, q);
            }
            Pt pu = pts[static_cast<std::size_t>(u)];
            Pt pp = pts[static_cast<std::size_t>(p)];
            Pt pv = pts[static_cast<std::size_t>(v)];
            Pt pq = pts[static_cast<std::size_t>(q)];
            // Strictly convex check on quad (u, p, v, q).
            if (ptCross(pp - pu, pv - pp) <= 1e-6 || ptCross(pv - pp, pq - pv) <= 1e-6 ||
                ptCross(pq - pv, pu - pq) <= 1e-6 || ptCross(pu - pq, pp - pu) <= 1e-6) {
                continue;
            }
            double oldMin = std::min(triMinAngleCos(pu, pp, pv), triMinAngleCos(pu, pv, pq));
            double newMin = std::min(triMinAngleCos(pu, pp, pq), triMinAngleCos(pp, pv, pq));
            int oldSplits = (triNeedsObtuseSplit(pu, pp, pv) ? 1 : 0) +
                            (triNeedsObtuseSplit(pu, pv, pq) ? 1 : 0);
            int newSplits = (triNeedsObtuseSplit(pu, pp, pq) ? 1 : 0) +
                            (triNeedsObtuseSplit(pp, pv, pq) ? 1 : 0);
            bool betterSplit = (newSplits < oldSplits && newMin > 0.045);
            bool betterAngle = (newSplits <= oldSplits && newMin > oldMin + 0.02);
            if (betterSplit || betterAngle) {
                tris[static_cast<std::size_t>(t1)] = {u, p, q};
                tris[static_cast<std::size_t>(t2)] = {p, v, q};
                touched[static_cast<std::size_t>(t1)] = 1;
                touched[static_cast<std::size_t>(t2)] = 1;
                flippedAny = true;
            }
        }
        if (!flippedAny) break;
    }

    return tris;
}

// -------------------- Exact Z-Layer Cover Grid (Lossless Under-Layer Expansion) --------------------

bool segmentsProperlyIntersect(Pt a, Pt b, Pt c, Pt d) {
    auto orient = [](Pt p, Pt q, Pt r) { return ptCross(q - p, r - p); };
    double o1 = orient(a, b, c);
    double o2 = orient(a, b, d);
    double o3 = orient(c, d, a);
    double o4 = orient(c, d, b);
    return ((o1 > 1e-6 && o2 < -1e-6) || (o1 < -1e-6 && o2 > 1e-6)) &&
           ((o3 > 1e-6 && o4 < -1e-6) || (o3 < -1e-6 && o4 > 1e-6));
}

struct LayerCoverGrid {
    int w = 0;
    int h = 0;
    double normW = 1000.0;
    double normH = 1000.0;
    double toGridX = 1.0;
    double toGridY = 1.0;
    std::vector<std::int16_t> rawZ;
    std::vector<std::int32_t> rawId;

    bool valid() const { return w > 0 && h > 0 && !rawZ.empty(); }

    void init(double nw, double nh, int maxDim, std::int16_t baseVal) {
        normW = std::max(nw, 1.0);
        normH = std::max(nh, 1.0);
        double scale = static_cast<double>(maxDim) / std::max(normW, normH);
        w = std::max(4, static_cast<int>(std::lround(normW * scale)));
        h = std::max(4, static_cast<int>(std::lround(normH * scale)));
        toGridX = static_cast<double>(w) / normW;
        toGridY = static_cast<double>(h) / normH;
        rawZ.assign(static_cast<std::size_t>(w) * h, baseVal);
        rawId.assign(static_cast<std::size_t>(w) * h, -1);
    }

    struct RasterItem {
        std::vector<Pt> const* outer = nullptr;
        std::vector<std::vector<Pt>> const* holes = nullptr;
        std::int16_t zVal = 0;
        std::int32_t regId = -1;
        int y0 = 0;
        int y1 = -1;
    };

    RasterItem makeRasterItem(
        std::vector<Pt> const* outer,
        std::vector<std::vector<Pt>> const* holes,
        std::int16_t zVal,
        std::int32_t regId
    ) const {
        RasterItem item{outer, holes, zVal, regId, 0, -1};
        if (!outer || outer->size() < 3) return item;
        double minY = 1e30, maxY = -1e30;
        for (auto const& p : *outer) {
            minY = std::min(minY, p.y);
            maxY = std::max(maxY, p.y);
        }
        item.y0 = std::clamp(static_cast<int>(std::floor(minY * toGridY)), 0, h - 1);
        item.y1 = std::clamp(static_cast<int>(std::ceil(maxY * toGridY)), 0, h - 1);
        return item;
    }

    void rasterizePolygonInRows(
        std::vector<Pt> const& outer,
        std::vector<std::vector<Pt>> const* holes,
        std::int16_t zVal,
        std::int32_t regId,
        int yStart,
        int yEnd,
        std::vector<double>& xs
    ) {
        if (outer.size() < 3 || yStart > yEnd) return;

        auto collectCrossings = [&](std::vector<Pt> const& ring, double yNorm) {
            std::size_t const m = ring.size();
            for (std::size_t i = 0; i < m; ++i) {
                Pt a = ring[i];
                Pt b = ring[(i + 1) % m];
                if ((a.y <= yNorm && b.y > yNorm) || (b.y <= yNorm && a.y > yNorm)) {
                    double t = (yNorm - a.y) / (b.y - a.y);
                    xs.push_back(a.x + t * (b.x - a.x));
                }
            }
        };

        for (int gy = yStart; gy <= yEnd; ++gy) {
            double yNorm = (static_cast<double>(gy) + 0.5) / toGridY;
            xs.clear();
            collectCrossings(outer, yNorm);
            if (holes) {
                for (auto const& hole : *holes) collectCrossings(hole, yNorm);
            }
            if (xs.size() < 2) continue;
            std::sort(xs.begin(), xs.end());
            std::size_t const rowOff = static_cast<std::size_t>(gy) * w;
            for (std::size_t k = 0; k + 1 < xs.size(); k += 2) {
                int x0 = std::clamp(static_cast<int>(std::floor(xs[k] * toGridX)), 0, w - 1);
                int x1 = std::clamp(static_cast<int>(std::ceil(xs[k + 1] * toGridX)) - 1, 0, w - 1);
                for (int gx = x0; gx <= x1; ++gx) {
                    std::size_t const idx = rowOff + static_cast<std::size_t>(gx);
                    if (zVal >= rawZ[idx]) {
                        rawZ[idx] = zVal;
                        rawId[idx] = regId;
                    }
                }
            }
        }
    }

    void rasterizePolygon(
        std::vector<Pt> const& outer,
        std::vector<std::vector<Pt>> const& holes,
        std::int16_t zVal,
        std::int32_t regId
    ) {
        auto item = makeRasterItem(&outer, holes.empty() ? nullptr : &holes, zVal, regId);
        if (item.y0 > item.y1) return;
        std::vector<double> xs;
        xs.reserve(64);
        rasterizePolygonInRows(outer, item.holes, zVal, regId, item.y0, item.y1, xs);
    }

    // Parallel scanline rasterization over disjoint horizontal row stripes (lock-free, deterministic).
    void rasterizeBatchParallel(std::vector<RasterItem> const& items) {
        if (!valid() || items.empty()) return;
        int const stripeH = 32;
        int const numStripes = (h + stripeH - 1) / stripeH;
        parallelFor(static_cast<std::size_t>(numStripes), [&](std::size_t s) {
            int const r0 = static_cast<int>(s) * stripeH;
            int const r1 = std::min(h - 1, r0 + stripeH - 1);
            std::vector<double> xs;
            xs.reserve(64);
            for (auto const& item : items) {
                if (item.y1 < r0 || item.y0 > r1 || !item.outer) continue;
                int const yStart = std::max(r0, item.y0);
                int const yEnd = std::min(r1, item.y1);
                rasterizePolygonInRows(
                    *item.outer, item.holes, item.zVal, item.regId, yStart, yEnd, xs);
            }
        });
    }

    // Exact per-region safety invariant: a cell is safe to expand onto iff it belongs
    // to THIS exact region (rawId == myId) OR to a STRICTLY HIGHER layer (rawZ > myZ).
    inline bool cellRawSafe(std::size_t idx, std::int16_t myZ, std::int32_t myId) const {
        return rawId[idx] == myId || rawZ[idx] > myZ;
    }

    // 5-point cross margin (~1.0u at 1024x1024): guarantees zero AA bleed across lower-Z
    // boundaries while fitting cleanly inside thin 3.0-4.5u lineart strokes!
    inline bool cellMarginSafe(int gx, int gy, std::int16_t myZ, std::int32_t myId) const {
        if (gx <= 0 || gy <= 0 || gx >= w - 1 || gy >= h - 1) return false;
        std::size_t const row = static_cast<std::size_t>(gy) * w;
        std::size_t const col = static_cast<std::size_t>(gx);
        return cellRawSafe(row + col, myZ, myId) &&
               cellRawSafe(row + col - 1, myZ, myId) &&
               cellRawSafe(row + col + 1, myZ, myId) &&
               cellRawSafe(row - static_cast<std::size_t>(w) + col, myZ, myId) &&
               cellRawSafe(row + static_cast<std::size_t>(w) + col, myZ, myId);
    }

    bool pointRawSafe(Pt p, std::int16_t myZ, std::int32_t myId) const {
        if (p.x < 0.0 || p.y < 0.0 || p.x >= normW || p.y >= normH) return false;
        int gx = std::clamp(static_cast<int>(std::floor(p.x * toGridX)), 0, w - 1);
        int gy = std::clamp(static_cast<int>(std::floor(p.y * toGridY)), 0, h - 1);
        return cellRawSafe(static_cast<std::size_t>(gy) * w + static_cast<std::size_t>(gx), myZ, myId);
    }

    bool pointMarginSafe(Pt p, std::int16_t myZ, std::int32_t myId) const {
        if (p.x < 0.0 || p.y < 0.0 || p.x >= normW || p.y >= normH) return false;
        int gx = std::clamp(static_cast<int>(std::floor(p.x * toGridX)), 0, w - 1);
        int gy = std::clamp(static_cast<int>(std::floor(p.y * toGridY)), 0, h - 1);
        return cellMarginSafe(gx, gy, myZ, myId);
    }

    bool edgeMarginSafe(Pt u, Pt v, std::int16_t myZ, std::int32_t myId, Pt fixed1, Pt fixed2) const {
        constexpr double kNearFixedSq = 2.6 * 2.6;
        double len = ptDist(u, v);
        int steps = std::max(2, static_cast<int>(std::ceil(len * 0.75)));
        for (int s = 0; s <= steps; ++s) {
            double t = static_cast<double>(s) / static_cast<double>(steps);
            Pt p = u + (v - u) * t;
            bool nearFixed = (ptDistSq(p, fixed1) <= kNearFixedSq) || (ptDistSq(p, fixed2) <= kNearFixedSq);
            if (!nearFixed) {
                if (!pointMarginSafe(p, myZ, myId)) return false;
            } else {
                if (!pointRawSafe(p, myZ, myId)) return false;
            }
        }
        return true;
    }

    // Verifies that expanding region (myZ, myId) by triangle (a, b, c) never touches
    // any other region at layer <= myZ or transparent background.
    bool triangleSafe(Pt a, Pt b, Pt c, std::int16_t myZ, std::int32_t myId, Pt fixed1, Pt fixed2) const {
        if (!valid()) return false;
        if (a.x < 0.0 || a.y < 0.0 || a.x > normW || a.y > normH ||
            b.x < 0.0 || b.y < 0.0 || b.x > normW || b.y > normH ||
            c.x < 0.0 || c.y < 0.0 || c.x > normW || c.y > normH) {
            return false;
        }
        if (ptCross(b - a, c - a) < 0.0) std::swap(b, c);
        if (!edgeMarginSafe(a, b, myZ, myId, fixed1, fixed2) ||
            !edgeMarginSafe(b, c, myZ, myId, fixed1, fixed2) ||
            !edgeMarginSafe(c, a, myZ, myId, fixed1, fixed2)) {
            return false;
        }
        constexpr double kNearFixedSq = 2.6 * 2.6;
        int x0 = std::clamp(static_cast<int>(std::floor(std::min({a.x, b.x, c.x}) * toGridX)), 0, w - 1);
        int x1 = std::clamp(static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}) * toGridX)), 0, w - 1);
        int y0 = std::clamp(static_cast<int>(std::floor(std::min({a.y, b.y, c.y}) * toGridY)), 0, h - 1);
        int y1 = std::clamp(static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}) * toGridY)), 0, h - 1);
        for (int gy = y0; gy <= y1; ++gy) {
            double py = (static_cast<double>(gy) + 0.5) / toGridY;
            std::size_t row = static_cast<std::size_t>(gy) * w;
            for (int gx = x0; gx <= x1; ++gx) {
                Pt p{(static_cast<double>(gx) + 0.5) / toGridX, py};
                if (!pointInTri(p, a, b, c)) continue;
                std::size_t idx = row + static_cast<std::size_t>(gx);
                if (!cellRawSafe(idx, myZ, myId)) return false;
                if (ptDistSq(p, fixed1) > kNearFixedSq && ptDistSq(p, fixed2) > kNearFixedSq) {
                    if (!cellMarginSafe(gx, gy, myZ, myId)) return false;
                }
            }
        }
        return true;
    }

    // Verifies that all excess pixels of enclosing parallelogram (c0,c1,c2,c3) outside
    // original quad (q0,q1,q2,q3) stay strictly on (rawId == myId || rawZ > myZ).
    bool quadExcessSafe(
        Pt c0, Pt c1, Pt c2, Pt c3,
        Pt q0, Pt q1, Pt q2, Pt q3,
        std::int16_t myZ,
        std::int32_t myId
    ) const {
        if (!valid()) return false;
        Pt corners[4] = {c0, c1, c2, c3};
        double minX = 1e30, maxX = -1e30, minY = 1e30, maxY = -1e30;
        for (Pt p : corners) {
            if (p.x < 0.0 || p.y < 0.0 || p.x > normW || p.y > normH) return false;
            minX = std::min(minX, p.x); maxX = std::max(maxX, p.x);
            minY = std::min(minY, p.y); maxY = std::max(maxY, p.y);
        }
        auto quadSignedArea2 = [](Pt a, Pt b, Pt c, Pt d) {
            return (a.x * b.y - b.x * a.y) + (b.x * c.y - c.x * b.y) +
                   (c.x * d.y - d.x * c.y) + (d.x * a.y - a.x * d.y);
        };
        if (quadSignedArea2(c0, c1, c2, c3) < 0.0) std::swap(c1, c3);
        if (quadSignedArea2(q0, q1, q2, q3) < 0.0) std::swap(q1, q3);

        auto inConvex4 = [](Pt p, Pt a, Pt b, Pt c, Pt d) {
            return ptCross(b - a, p - a) >= -1e-6 &&
                   ptCross(c - b, p - b) >= -1e-6 &&
                   ptCross(d - c, p - c) >= -1e-6 &&
                   ptCross(a - d, p - d) >= -1e-6;
        };
        auto distToQuadEdge = [&](Pt p) {
            double d = pointToSegmentDistSq(p, q0, q1);
            d = std::min(d, pointToSegmentDistSq(p, q1, q2));
            d = std::min(d, pointToSegmentDistSq(p, q2, q3));
            d = std::min(d, pointToSegmentDistSq(p, q3, q0));
            return d;
        };

        constexpr double kNearVertSq = 2.5 * 2.5;
        Pt qPts[4] = {q0, q1, q2, q3};
        for (int e = 0; e < 4; ++e) {
            Pt u = corners[e], v = corners[(e + 1) % 4];
            int steps = std::max(2, static_cast<int>(std::ceil(ptDist(u, v) * 0.7)));
            for (int s = 0; s <= steps; ++s) {
                Pt p = u + (v - u) * (static_cast<double>(s) / steps);
                if (inConvex4(p, q0, q1, q2, q3)) continue;
                bool nearVertex = false;
                for (Pt qp : qPts) if (ptDistSq(p, qp) <= kNearVertSq) { nearVertex = true; break; }
                if (nearVertex) {
                    if (!pointRawSafe(p, myZ, myId)) return false;
                } else {
                    if (!pointMarginSafe(p, myZ, myId)) return false;
                }
            }
        }

        int x0 = std::clamp(static_cast<int>(std::floor(minX * toGridX)), 0, w - 1);
        int x1 = std::clamp(static_cast<int>(std::ceil(maxX * toGridX)), 0, w - 1);
        int y0 = std::clamp(static_cast<int>(std::floor(minY * toGridY)), 0, h - 1);
        int y1 = std::clamp(static_cast<int>(std::ceil(maxY * toGridY)), 0, h - 1);
        for (int gy = y0; gy <= y1; ++gy) {
            double py = (static_cast<double>(gy) + 0.5) / toGridY;
            std::size_t row = static_cast<std::size_t>(gy) * w;
            for (int gx = x0; gx <= x1; ++gx) {
                Pt p{(static_cast<double>(gx) + 0.5) / toGridX, py};
                if (!inConvex4(p, c0, c1, c2, c3)) continue;
                if (inConvex4(p, q0, q1, q2, q3)) continue;
                std::size_t idx = row + static_cast<std::size_t>(gx);
                if (!cellRawSafe(idx, myZ, myId)) return false;
                if (distToQuadEdge(p) > 4.0) {
                    if (!cellMarginSafe(gx, gy, myZ, myId)) return false;
                }
            }
        }
        return true;
    }

    // Verifies that all excess pixels of a convex candidate polygon `cand` outside `origOuter`
    // stay strictly on (rawId == myId || rawZ > myZ) with safety margin away from `origOuter`.
    bool polygonExcessSafe(
        std::vector<Pt> const& cand,
        std::vector<Pt> const& origOuter,
        std::int16_t myZ,
        std::int32_t myId,
        bool allowTightRawSameId = false
    ) const {
        if (!valid() || cand.size() < 3) return false;
        double minX = 1e30, maxX = -1e30, minY = 1e30, maxY = -1e30;
        for (Pt p : cand) {
            if (p.x < 0.0 || p.y < 0.0 || p.x > normW || p.y > normH) return false;
            minX = std::min(minX, p.x); maxX = std::max(maxX, p.x);
            minY = std::min(minY, p.y); maxY = std::max(maxY, p.y);
        }
        BBox const origBox = polyBBox(origOuter);
        auto inOrig = [&](Pt p) -> bool {
            return origBox.contains(p) && pointInPolygon(p, origOuter);
        };
        auto inConvex = [&](Pt p) -> bool {
            std::size_t const m = cand.size();
            for (std::size_t i = 0; i < m; ++i) {
                Pt a = cand[i], b = cand[(i + 1) % m];
                if (ptCross(b - a, p - a) < -1e-6) return false;
            }
            return true;
        };
        auto nearOrigEdge = [&](Pt p, double threshSq) -> bool {
            std::size_t const m = origOuter.size();
            for (std::size_t i = 0; i < m; ++i) {
                if (pointToSegmentDistSq(p, origOuter[i], origOuter[(i + 1) % m]) <= threshSq) {
                    return true;
                }
            }
            return false;
        };

        // Fast reject along candidate perimeter first.
        for (std::size_t i = 0; i < cand.size(); ++i) {
            Pt u = cand[i], v = cand[(i + 1) % cand.size()];
            int steps = std::max(2, static_cast<int>(std::ceil(ptDist(u, v) * 0.8)));
            for (int s = 0; s <= steps; ++s) {
                Pt p = u + (v - u) * (static_cast<double>(s) / steps);
                if (inOrig(p)) continue;
                if (!pointRawSafe(p, myZ, myId)) return false;
                int gx = std::clamp(static_cast<int>(std::floor(p.x * toGridX)), 0, w - 1);
                int gy = std::clamp(static_cast<int>(std::floor(p.y * toGridY)), 0, h - 1);
                std::size_t idx = static_cast<std::size_t>(gy) * w + static_cast<std::size_t>(gx);
                if (allowTightRawSameId && rawId[idx] == myId) continue;
                if (!nearOrigEdge(p, 5.5)) {
                    if (!cellMarginSafe(gx, gy, myZ, myId)) return false;
                }
            }
        }

        int x0 = std::clamp(static_cast<int>(std::floor(minX * toGridX)), 0, w - 1);
        int x1 = std::clamp(static_cast<int>(std::ceil(maxX * toGridX)), 0, w - 1);
        int y0 = std::clamp(static_cast<int>(std::floor(minY * toGridY)), 0, h - 1);
        int y1 = std::clamp(static_cast<int>(std::ceil(maxY * toGridY)), 0, h - 1);
        for (int gy = y0; gy <= y1; ++gy) {
            double py = (static_cast<double>(gy) + 0.5) / toGridY;
            std::size_t row = static_cast<std::size_t>(gy) * w;
            for (int gx = x0; gx <= x1; ++gx) {
                Pt p{(static_cast<double>(gx) + 0.5) / toGridX, py};
                if (!inConvex(p)) continue;
                if (inOrig(p)) continue;
                std::size_t idx = row + static_cast<std::size_t>(gx);
                if (!cellRawSafe(idx, myZ, myId)) return false;
                if (allowTightRawSameId && rawId[idx] == myId) continue;
                if (!nearOrigEdge(p, 5.5)) {
                    if (!cellMarginSafe(gx, gy, myZ, myId)) return false;
                }
            }
        }
        return true;
    }

    inline bool cellStrictlyMarginSafe(int gx, int gy, std::int16_t myZ) const {
        if (gx <= 0 || gy <= 0 || gx >= w - 1 || gy >= h - 1) return false;
        std::size_t const row = static_cast<std::size_t>(gy) * w;
        std::size_t const col = static_cast<std::size_t>(gx);
        return rawZ[row + col] > myZ &&
               rawZ[row + col - 1] > myZ &&
               rawZ[row + col + 1] > myZ &&
               rawZ[row - static_cast<std::size_t>(w) + col] > myZ &&
               rawZ[row + static_cast<std::size_t>(w) + col] > myZ;
    }

    // True iff triangle (a, b, c) is 100% covered by strictly higher-Z layers (rawZ > myZ),
    // allowing lossless SHRINKING of lower-layer polygons underneath occluding upper layers.
    bool triangleStrictlyCovered(Pt a, Pt b, Pt c, std::int16_t myZ) const {
        if (!valid()) return false;
        if (a.x < 0.0 || a.y < 0.0 || a.x > normW || a.y > normH ||
            b.x < 0.0 || b.y < 0.0 || b.x > normW || b.y > normH ||
            c.x < 0.0 || c.y < 0.0 || c.x > normW || c.y > normH) {
            return false;
        }
        if (ptCross(b - a, c - a) < 0.0) std::swap(b, c);
        auto edgeStrict = [&](Pt u, Pt v) -> bool {
            int steps = std::max(2, static_cast<int>(std::ceil(ptDist(u, v) * 0.75)));
            for (int s = 0; s <= steps; ++s) {
                Pt p = u + (v - u) * (static_cast<double>(s) / steps);
                int gx = std::clamp(static_cast<int>(std::floor(p.x * toGridX)), 0, w - 1);
                int gy = std::clamp(static_cast<int>(std::floor(p.y * toGridY)), 0, h - 1);
                if (!cellStrictlyMarginSafe(gx, gy, myZ)) return false;
            }
            return true;
        };
        if (!edgeStrict(a, b) || !edgeStrict(b, c) || !edgeStrict(c, a)) return false;
        int x0 = std::clamp(static_cast<int>(std::floor(std::min({a.x, b.x, c.x}) * toGridX)), 0, w - 1);
        int x1 = std::clamp(static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}) * toGridX)), 0, w - 1);
        int y0 = std::clamp(static_cast<int>(std::floor(std::min({a.y, b.y, c.y}) * toGridY)), 0, h - 1);
        int y1 = std::clamp(static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}) * toGridY)), 0, h - 1);
        for (int gy = y0; gy <= y1; ++gy) {
            double py = (static_cast<double>(gy) + 0.5) / toGridY;
            for (int gx = x0; gx <= x1; ++gx) {
                Pt p{(static_cast<double>(gx) + 0.5) / toGridX, py};
                if (!pointInTri(p, a, b, c)) continue;
                if (!cellStrictlyMarginSafe(gx, gy, myZ)) return false;
            }
        }
        return true;
    }

    // Verifies that a convex candidate primitive `cand` enclosing a connected cluster of
    // triangles `clusterTris` (all belonging to region myId at layer myZ) never bleeds onto
    // lower/same-Z foreign regions beyond `maxExposedTol` (0.0 = strictly lossless!).
    // Excess pixels inside the SAME region (rawId == myId) overlap freely; excess on strictly
    // higher layers (rawZ > myZ) gets margin-checked.
    bool convexClusterSafe(
        std::vector<Pt> const& cand,
        std::vector<std::array<Pt, 3>> const& clusterTris,
        std::int16_t myZ,
        std::int32_t myId,
        double maxExposedTol = 0.0
    ) const {
        if (!valid() || cand.size() < 3 || clusterTris.empty()) return false;
        double minX = 1e30, maxX = -1e30, minY = 1e30, maxY = -1e30;
        for (Pt p : cand) {
            if (p.x < 0.0 || p.y < 0.0 || p.x > normW || p.y > normH) return false;
            minX = std::min(minX, p.x); maxX = std::max(maxX, p.x);
            minY = std::min(minY, p.y); maxY = std::max(maxY, p.y);
        }
        BBox clBox;
        for (auto const& t : clusterTris) {
            for (Pt p : t) clBox.include(p);
        }
        double const expSq = maxExposedTol * maxExposedTol;
        double const voidTol = std::min(maxExposedTol * 0.65, 0.95);
        double const voidSq = voidTol * voidTol;

        auto inCluster = [&](Pt p) -> bool {
            if (!clBox.contains(p)) return false;
            for (auto const& t : clusterTris) {
                if (pointInTri(p, t[0], t[1], t[2])) return true;
            }
            return false;
        };
        auto nearClusterEdge = [&](Pt p, double threshSq) -> bool {
            for (auto const& t : clusterTris) {
                if (pointToSegmentDistSq(p, t[0], t[1]) <= threshSq ||
                    pointToSegmentDistSq(p, t[1], t[2]) <= threshSq ||
                    pointToSegmentDistSq(p, t[2], t[0]) <= threshSq) {
                    return true;
                }
            }
            return false;
        };
        auto inConvex = [&](Pt p) -> bool {
            std::size_t const m = cand.size();
            for (std::size_t i = 0; i < m; ++i) {
                Pt a = cand[i], b = cand[(i + 1) % m];
                if (ptCross(b - a, p - a) < -1e-6) return false;
            }
            return true;
        };
        auto pointAllowed = [&](Pt p, int gx, int gy, std::size_t idx) -> bool {
            if (cellRawSafe(idx, myZ, myId)) {
                if (rawId[idx] == myId) return true;
                if (nearClusterEdge(p, 5.5)) return true;
                return cellMarginSafe(gx, gy, myZ, myId);
            }
            if (maxExposedTol <= 0.0) return false;
            double const limSq = (rawZ[idx] < 0) ? voidSq : expSq;
            return limSq > 0.0 && nearClusterEdge(p, limSq);
        };

        // Fast reject on candidate corners & perimeter edges first.
        for (Pt p : cand) {
            if (inCluster(p)) continue;
            int gx = std::clamp(static_cast<int>(std::floor(p.x * toGridX)), 0, w - 1);
            int gy = std::clamp(static_cast<int>(std::floor(p.y * toGridY)), 0, h - 1);
            std::size_t idx = static_cast<std::size_t>(gy) * w + static_cast<std::size_t>(gx);
            if (!pointAllowed(p, gx, gy, idx)) return false;
        }
        for (std::size_t i = 0; i < cand.size(); ++i) {
            Pt u = cand[i], v = cand[(i + 1) % cand.size()];
            int steps = std::max(2, static_cast<int>(std::ceil(ptDist(u, v) * 0.8)));
            for (int s = 1; s < steps; ++s) {
                Pt p = u + (v - u) * (static_cast<double>(s) / steps);
                if (inCluster(p)) continue;
                int gx = std::clamp(static_cast<int>(std::floor(p.x * toGridX)), 0, w - 1);
                int gy = std::clamp(static_cast<int>(std::floor(p.y * toGridY)), 0, h - 1);
                std::size_t idx = static_cast<std::size_t>(gy) * w + static_cast<std::size_t>(gx);
                if (!pointAllowed(p, gx, gy, idx)) return false;
            }
        }

        int x0 = std::clamp(static_cast<int>(std::floor(minX * toGridX)), 0, w - 1);
        int x1 = std::clamp(static_cast<int>(std::ceil(maxX * toGridX)), 0, w - 1);
        int y0 = std::clamp(static_cast<int>(std::floor(minY * toGridY)), 0, h - 1);
        int y1 = std::clamp(static_cast<int>(std::ceil(maxY * toGridY)), 0, h - 1);
        for (int gy = y0; gy <= y1; ++gy) {
            double py = (static_cast<double>(gy) + 0.5) / toGridY;
            std::size_t row = static_cast<std::size_t>(gy) * w;
            for (int gx = x0; gx <= x1; ++gx) {
                Pt p{(static_cast<double>(gx) + 0.5) / toGridX, py};
                if (!inConvex(p)) continue;
                if (inCluster(p)) continue;
                std::size_t idx = row + static_cast<std::size_t>(gx);
                if (!pointAllowed(p, gx, gy, idx)) return false;
            }
        }
        return true;
    }

    // Verifies that a rotated Ellipse (center, rx, ry, angleRad) enclosing `clusterTris`
    // stays safely inside (rawId == myId || rawZ > myZ) or within `maxExposedTol` on exposed edges.
    bool ellipseClusterSafe(
        Pt center,
        double rx,
        double ry,
        double angleRad,
        std::vector<std::array<Pt, 3>> const& clusterTris,
        std::int16_t myZ,
        std::int32_t myId,
        double maxExposedTol = 0.0
    ) const {
        if (!valid() || rx < 1.2 || ry < 1.2 || clusterTris.empty()) return false;
        double const cs = std::cos(angleRad), sn = std::sin(angleRad);
        double const exX = std::hypot(rx * cs, ry * sn);
        double const exY = std::hypot(rx * sn, ry * cs);
        if (center.x - exX < 0.0 || center.y - exY < 0.0 ||
            center.x + exX > normW || center.y + exY > normH) {
            return false;
        }
        BBox clBox;
        for (auto const& t : clusterTris) {
            for (Pt p : t) clBox.include(p);
        }
        double const expSq = maxExposedTol * maxExposedTol;
        double const voidTol = std::min(maxExposedTol * 0.65, 0.95);
        double const voidSq = voidTol * voidTol;

        auto inCluster = [&](Pt p) -> bool {
            if (!clBox.contains(p)) return false;
            for (auto const& t : clusterTris) {
                if (pointInTri(p, t[0], t[1], t[2])) return true;
            }
            return false;
        };
        auto nearClusterEdge = [&](Pt p, double threshSq) -> bool {
            for (auto const& t : clusterTris) {
                if (pointToSegmentDistSq(p, t[0], t[1]) <= threshSq ||
                    pointToSegmentDistSq(p, t[1], t[2]) <= threshSq ||
                    pointToSegmentDistSq(p, t[2], t[0]) <= threshSq) {
                    return true;
                }
            }
            return false;
        };
        auto pointAllowed = [&](Pt p, int gx, int gy, std::size_t idx) -> bool {
            if (cellRawSafe(idx, myZ, myId)) {
                if (rawId[idx] == myId) return true;
                if (nearClusterEdge(p, 5.5)) return true;
                return cellMarginSafe(gx, gy, myZ, myId);
            }
            if (maxExposedTol <= 0.0) return false;
            double const limSq = (rawZ[idx] < 0) ? voidSq : expSq;
            return limSq > 0.0 && nearClusterEdge(p, limSq);
        };

        // Fast perimeter check first.
        int const perimSteps = std::clamp(static_cast<int>(std::ceil(kPiD * (rx + ry) * 0.7)), 16, 160);
        for (int s = 0; s < perimSteps; ++s) {
            double a = (2.0 * kPiD * s) / perimSteps;
            double lx = rx * std::cos(a), ly = ry * std::sin(a);
            Pt p{center.x + lx * cs - ly * sn, center.y + lx * sn + ly * cs};
            if (inCluster(p)) continue;
            int gx = std::clamp(static_cast<int>(std::floor(p.x * toGridX)), 0, w - 1);
            int gy = std::clamp(static_cast<int>(std::floor(p.y * toGridY)), 0, h - 1);
            std::size_t idx = static_cast<std::size_t>(gy) * w + static_cast<std::size_t>(gx);
            if (!pointAllowed(p, gx, gy, idx)) return false;
        }

        int x0 = std::clamp(static_cast<int>(std::floor((center.x - exX) * toGridX)), 0, w - 1);
        int x1 = std::clamp(static_cast<int>(std::ceil((center.x + exX) * toGridX)), 0, w - 1);
        int y0 = std::clamp(static_cast<int>(std::floor((center.y - exY) * toGridY)), 0, h - 1);
        int y1 = std::clamp(static_cast<int>(std::ceil((center.y + exY) * toGridY)), 0, h - 1);
        double const invRx = 1.0 / rx, invRy = 1.0 / ry;
        for (int gy = y0; gy <= y1; ++gy) {
            double py = (static_cast<double>(gy) + 0.5) / toGridY;
            double dy = py - center.y;
            std::size_t row = static_cast<std::size_t>(gy) * w;
            for (int gx = x0; gx <= x1; ++gx) {
                double px = (static_cast<double>(gx) + 0.5) / toGridX;
                double dx = px - center.x;
                double u = (dx * cs + dy * sn) * invRx;
                double v = (-dx * sn + dy * cs) * invRy;
                if (u * u + v * v > 1.0) continue;
                Pt p{px, py};
                if (inCluster(p)) continue;
                std::size_t idx = row + static_cast<std::size_t>(gx);
                if (!pointAllowed(p, gx, gy, idx)) return false;
            }
        }
        return true;
    }

    // Verifies that a ribbon Block `box` (enclosing a strip of 2-4 consecutive triangles `stripPoly`)
    // never protrudes more than `maxOuterDev` units onto lower-Z regions, while allowing free
    // longitudinal tucking inside the same region (rawId == myId) or higher-Z cover (rawZ > myZ)!
    bool ribbonBoxFits(
        std::vector<Pt> const& box,
        std::vector<Pt> const& stripHull,
        double maxOuterDev,
        std::int16_t myZ,
        std::int32_t myId
    ) const {
        if (box.size() != 4 || stripHull.size() < 3) return false;
        double const maxDevSq = maxOuterDev * maxOuterDev;
        BBox const hullBox = polyBBox(stripHull);
        auto distSqToStrip = [&](Pt p) -> double {
            if (hullBox.contains(p) && pointInPolygon(p, stripHull)) return 0.0;
            double best = 1e30;
            std::size_t const m = stripHull.size();
            for (std::size_t i = 0; i < m; ++i) {
                best = std::min(best, pointToSegmentDistSq(p, stripHull[i], stripHull[(i + 1) % m]));
            }
            return best;
        };
        for (int e = 0; e < 4; ++e) {
            Pt u = box[static_cast<std::size_t>(e)];
            Pt v = box[static_cast<std::size_t>((e + 1) % 4)];
            int steps = std::max(3, static_cast<int>(std::ceil(ptDist(u, v) * 0.7)));
            for (int s = 0; s <= steps; ++s) {
                Pt p = u + (v - u) * (static_cast<double>(s) / steps);
                if (p.x < -0.5 || p.y < -0.5 || p.x > normW + 0.5 || p.y > normH + 0.5) return false;
                if (distSqToStrip(p) <= maxDevSq) continue;
                if (valid() && pointRawSafe(p, myZ, myId)) continue;
                return false;
            }
        }
        return true;
    }

    // Verifies that an enclosing circle (center, radius) has all excess outside `origOuter`
    // hidden strictly on (rawId == myId || rawZ > myZ).
    bool circleExcessSafe(
        Pt center,
        double radius,
        std::vector<Pt> const& origOuter,
        std::int16_t myZ,
        std::int32_t myId,
        double maxExposedTol = 0.0
    ) const {
        if (!valid() || radius < 1.0) return false;
        if (center.x - radius < 0.0 || center.y - radius < 0.0 ||
            center.x + radius > normW || center.y + radius > normH) {
            return false;
        }
        double const rSq = radius * radius;
        double const innerRSq = (radius - 2.0) * (radius - 2.0);
        BBox const origBox = polyBBox(origOuter);
        double const expSq = maxExposedTol * maxExposedTol;
        double const voidTol = std::min(maxExposedTol * 0.65, 0.95);
        double const voidSq = voidTol * voidTol;
        auto nearOuterEdge = [&](Pt p, double threshSq) -> bool {
            std::size_t const m = origOuter.size();
            for (std::size_t i = 0; i < m; ++i) {
                if (pointToSegmentDistSq(p, origOuter[i], origOuter[(i + 1) % m]) <= threshSq) {
                    return true;
                }
            }
            return false;
        };
        auto cellAllowed = [&](Pt p, int gx, int gy, std::size_t idx, bool checkMargin) -> bool {
            if (cellRawSafe(idx, myZ, myId)) {
                if (rawId[idx] == myId) return true;
                if (!checkMargin) return true;
                return cellMarginSafe(gx, gy, myZ, myId);
            }
            if (maxExposedTol <= 0.0) return false;
            double const limSq = (rawZ[idx] < 0) ? voidSq : expSq;
            return limSq > 0.0 && nearOuterEdge(p, limSq);
        };
        // Perimeter fast check
        int const perimSteps = std::clamp(static_cast<int>(std::ceil(2.0 * kPiD * radius * 0.7)), 16, 180);
        for (int s = 0; s < perimSteps; ++s) {
            double a = 2.0 * kPiD * s / perimSteps;
            Pt p{center.x + radius * std::cos(a), center.y + radius * std::sin(a)};
            if (origBox.contains(p) && pointInPolygon(p, origOuter)) continue;
            int gx = std::clamp(static_cast<int>(std::floor(p.x * toGridX)), 0, w - 1);
            int gy = std::clamp(static_cast<int>(std::floor(p.y * toGridY)), 0, h - 1);
            std::size_t idx = static_cast<std::size_t>(gy) * w + static_cast<std::size_t>(gx);
            if (!cellAllowed(p, gx, gy, idx, false)) return false;
        }
        int x0 = std::clamp(static_cast<int>(std::floor((center.x - radius) * toGridX)), 0, w - 1);
        int x1 = std::clamp(static_cast<int>(std::ceil((center.x + radius) * toGridX)), 0, w - 1);
        int y0 = std::clamp(static_cast<int>(std::floor((center.y - radius) * toGridY)), 0, h - 1);
        int y1 = std::clamp(static_cast<int>(std::ceil((center.y + radius) * toGridY)), 0, h - 1);
        for (int gy = y0; gy <= y1; ++gy) {
            double py = (static_cast<double>(gy) + 0.5) / toGridY;
            double dy = py - center.y;
            double dySq = dy * dy;
            std::size_t row = static_cast<std::size_t>(gy) * w;
            for (int gx = x0; gx <= x1; ++gx) {
                double px = (static_cast<double>(gx) + 0.5) / toGridX;
                double dx = px - center.x;
                double dSq = dx * dx + dySq;
                if (dSq > rSq) continue;
                Pt p{px, py};
                if (origBox.contains(p) && pointInPolygon(p, origOuter)) continue;
                std::size_t idx = row + static_cast<std::size_t>(gx);
                if (!cellAllowed(p, gx, gy, idx, dSq < innerRSq)) return false;
            }
        }
        return true;
    }
};

std::vector<Pt> convexHullCCW(std::vector<Pt> pts) {
    if (pts.size() <= 3) {
        if (pts.size() == 3 && polygonSignedArea(pts) < 0.0) std::swap(pts[1], pts[2]);
        return pts;
    }
    std::sort(pts.begin(), pts.end(), [](Pt a, Pt b) {
        return a.x < b.x || (a.x == b.x && a.y < b.y);
    });
    std::vector<Pt> h;
    h.reserve(pts.size() * 2);
    for (Pt p : pts) {
        while (h.size() >= 2 && ptCross(h[h.size() - 1] - h[h.size() - 2], p - h[h.size() - 2]) <= 1e-6) {
            h.pop_back();
        }
        h.push_back(p);
    }
    std::size_t const lower = h.size() + 1;
    for (std::size_t i = pts.size(); i-- > 0;) {
        Pt p = pts[i];
        while (h.size() >= lower && ptCross(h[h.size() - 1] - h[h.size() - 2], p - h[h.size() - 2]) <= 1e-6) {
            h.pop_back();
        }
        h.push_back(p);
    }
    if (!h.empty()) h.pop_back();
    if (polygonSignedArea(h) < 0.0) std::reverse(h.begin(), h.end());
    return h;
}

// Losslessly simplify vertices of `poly` that border strictly higher-Z regions by expanding
// `poly` slightly UNDERNEATH those higher-Z regions (P <= P' <= S => 0.00 dB visual loss!).
void simplifyCoveredPolygon(
    std::vector<Pt>& poly,
    std::vector<std::vector<Pt>> const& holes,
    std::int16_t myZ,
    std::int32_t myId,
    LayerCoverGrid const& coverGrid,
    SvgStats& stats
) {
    if (!coverGrid.valid() || poly.size() < 4) return;
    if (polygonSignedArea(poly) < 0.0) std::reverse(poly.begin(), poly.end());

    auto noSelfHit = [&](Pt t0, Pt t1, Pt t2, std::size_t skipA, std::size_t skipB, std::size_t skipC,
                         Pt newE0a, Pt newE0b, bool hasSecondEdge, Pt newE1a, Pt newE1b) -> bool {
        if (ptCross(t1 - t0, t2 - t0) < 0.0) std::swap(t1, t2);
        std::size_t const n = poly.size();
        for (std::size_t k = 0; k < n; ++k) {
            if (k == skipA || k == skipB || k == skipC) continue;
            if (pointInTri(poly[k], t0, t1, t2)) return false;
        }
        for (auto const& h : holes) {
            for (std::size_t k = 0; k < h.size(); ++k) {
                if (pointInTri(h[k], t0, t1, t2)) return false;
                Pt ha = h[k], hb = h[(k + 1) % h.size()];
                if (segmentsProperlyIntersect(newE0a, newE0b, ha, hb)) return false;
                if (hasSecondEdge && segmentsProperlyIntersect(newE1a, newE1b, ha, hb)) return false;
            }
        }
        for (std::size_t k = 0; k < n; ++k) {
            std::size_t k2 = (k + 1) % n;
            if (k == skipA || k == skipB || k == skipC ||
                k2 == skipA || k2 == skipB || k2 == skipC) continue;
            if (segmentsProperlyIntersect(newE0a, newE0b, poly[k], poly[k2])) return false;
            if (hasSecondEdge && segmentsProperlyIntersect(newE1a, newE1b, poly[k], poly[k2])) return false;
        }
        return true;
    };

    for (int pass = 0; pass < 14 && poly.size() > 3; ++pass) {
        bool changed = false;

        // Move A: Collapse reflex (concave) vertices whose exterior bay is completely covered by Z > myZ.
        for (std::size_t i = 0; i < poly.size() && poly.size() > 3; ) {
            std::size_t const n = poly.size();
            std::size_t const ip = (i + n - 1) % n;
            std::size_t const in = (i + 1) % n;
            Pt a = poly[ip], b = poly[i], c = poly[in];
            double cr = ptCross(b - a, c - b);
            if (cr < -1e-4) {
                if (coverGrid.triangleSafe(a, c, b, myZ, myId, a, c) &&
                    noSelfHit(a, c, b, ip, i, in, a, c, false, {}, {})) {
                    poly.erase(poly.begin() + static_cast<std::ptrdiff_t>(i));
                    ++stats.coverVerticesCollapsed;
                    changed = true;
                    continue;
                }
            }
            ++i;
        }

        // Move B: Collapse pairs of consecutive convex vertices (b, c) into outer tangent corner X
        // whenever triangle (b, X, c) sits completely underneath higher-Z regions!
        for (std::size_t i = 0; i < poly.size() && poly.size() > 4; ) {
            std::size_t const n = poly.size();
            std::size_t const ia = (i + n - 1) % n;
            std::size_t const ib = i;
            std::size_t const ic = (i + 1) % n;
            std::size_t const id = (i + 2) % n;
            Pt a = poly[ia], b = poly[ib], c = poly[ic], d = poly[id];
            if (ptCross(b - a, c - b) > 1e-4 && ptCross(c - b, d - c) > 1e-4) {
                Pt d1 = b - a;
                Pt d2 = c - d;
                double den = ptCross(d1, d2);
                if (std::abs(den) > 1e-5) {
                    double t = ptCross(c - b, d2) / den;
                    double u = ptCross(c - b, d1) / den;
                    if (t > 1e-4 && u > 1e-4) {
                        Pt X = b + d1 * t;
                        if (ptDist(X, b) <= 110.0 && ptDist(X, c) <= 110.0 &&
                            ptCross(X - b, c - b) > 1e-4 &&
                            coverGrid.triangleSafe(b, X, c, myZ, myId, b, c) &&
                            noSelfHit(b, X, c, ib, ic, ia, a, X, true, X, d)) {
                            poly[ib] = X;
                            poly.erase(poly.begin() + static_cast<std::ptrdiff_t>(ic));
                            ++stats.coverVerticesCollapsed;
                            changed = true;
                            continue;
                        }
                    }
                }
            }
            ++i;
        }

        // Move B2: Multi-vertex convex arc tangent collapse (v_i .. v_{i+k-1}, k = 3..12 -> 1 corner X)!
        // Collapses strictly convex curved boundaries tucked underneath higher-Z regions in one shot.
        for (std::size_t i = 0; i < poly.size() && poly.size() > 5; ++i) {
            std::size_t const n = poly.size();
            std::size_t const maxK = std::min<std::size_t>(12, n - 3);
            bool collapsed = false;
            std::size_t const iPrev = (i + n - 1) % n;
            Pt a = poly[iPrev], b = poly[i];
            Pt d1 = b - a;
            // Require strictly convex chain starting at i.
            if (ptCross(b - a, poly[(i + 1) % n] - b) <= 1e-4) continue;
            for (std::size_t k = maxK; k >= 3; --k) {
                std::size_t const iLast = (i + k - 1) % n;
                std::size_t const iNext = (i + k) % n;
                // Every vertex in the chain v_i .. v_{i+k-1} must be a strictly convex turn.
                bool allConvex = true;
                for (std::size_t s = 0; s < k; ++s) {
                    Pt vp = poly[(i + s + n - 1) % n];
                    Pt vc = poly[(i + s) % n];
                    Pt vn = poly[(i + s + 1) % n];
                    if (ptCross(vc - vp, vn - vc) <= 1e-4) { allConvex = false; break; }
                }
                if (!allConvex) continue;
                Pt c = poly[iLast], d = poly[iNext];
                Pt d2 = c - d;
                double den = ptCross(d1, d2);
                if (std::abs(den) <= 1e-5) continue;
                double t = ptCross(c - b, d2) / den;
                double u = ptCross(c - b, d1) / den;
                if (t <= 1e-4 || u <= 1e-4) continue;
                Pt X = b + d1 * t;
                if (ptDist(X, b) > 110.0 || ptDist(X, c) > 110.0) continue;
                if (ptCross(X - b, c - b) <= 1e-4) continue;
                // Every intermediate vertex v_{i+1}..v_{i+k-2} must lie inside triangle (b, X, c)
                // so replacing v_i..v_{i+k-1} with X strictly expands poly (P <= P').
                bool allInCap = true;
                for (std::size_t s = 1; s + 1 < k; ++s) {
                    if (!pointInTri(poly[(i + s) % n], b, X, c)) { allInCap = false; break; }
                }
                if (!allInCap) continue;
                if (!coverGrid.triangleSafe(b, X, c, myZ, myId, b, c)) continue;
                // Verify no non-chain vertex or hole vertex lies inside (b, X, c) and no edge crossings.
                bool clean = true;
                for (std::size_t pIdx = 0; pIdx < n && clean; ++pIdx) {
                    bool inChain = (pIdx == iPrev || pIdx == iNext);
                    for (std::size_t s = 0; s < k && !inChain; ++s) {
                        if (pIdx == (i + s) % n) inChain = true;
                    }
                    if (!inChain && pointInTri(poly[pIdx], b, X, c)) clean = false;
                }
                if (!clean) continue;
                for (std::size_t e = 0; e < n && clean; ++e) {
                    std::size_t e2 = (e + 1) % n;
                    bool touch = (e == iPrev || e2 == iPrev || e == iNext || e2 == iNext);
                    for (std::size_t s = 0; s < k && !touch; ++s) {
                        std::size_t vi = (i + s) % n;
                        if (e == vi || e2 == vi) touch = true;
                    }
                    if (touch) continue;
                    if (segmentsProperlyIntersect(a, X, poly[e], poly[e2]) ||
                        segmentsProperlyIntersect(X, d, poly[e], poly[e2])) {
                        clean = false;
                    }
                }
                if (!clean) continue;
                for (auto const& h : holes) {
                    for (std::size_t e = 0; e < h.size() && clean; ++e) {
                        if (pointInTri(h[e], b, X, c) ||
                            segmentsProperlyIntersect(a, X, h[e], h[(e + 1) % h.size()]) ||
                            segmentsProperlyIntersect(X, d, h[e], h[(e + 1) % h.size()])) {
                            clean = false;
                        }
                    }
                    if (!clean) break;
                }
                if (!clean) continue;

                std::vector<Pt> rebuilt;
                rebuilt.reserve(n - (k - 1));
                for (std::size_t pIdx = 0; pIdx < n; ++pIdx) {
                    if (pIdx == i) {
                        rebuilt.push_back(X);
                        continue;
                    }
                    bool drop = false;
                    for (std::size_t s = 1; s < k; ++s) {
                        if (pIdx == (i + s) % n) { drop = true; break; }
                    }
                    if (!drop) rebuilt.push_back(poly[pIdx]);
                }
                poly = std::move(rebuilt);
                stats.coverVerticesCollapsed += static_cast<int>(k - 1);
                changed = true;
                collapsed = true;
                break;
            }
            if (collapsed) break;
        }

        // Move C: Multi-vertex concave bay chord shortcut (v_i -> v_{i+k}, k = 2..20)
        // Collapses wavy/stepped concave chains underneath higher-Z regions in one shot!
        for (std::size_t i = 0; i < poly.size() && poly.size() > 4; ++i) {
            std::size_t const n = poly.size();
            std::size_t const maxK = std::min<std::size_t>(20, n - 3);
            bool collapsed = false;
            for (std::size_t k = maxK; k >= 2; --k) {
                std::size_t const j = (i + k) % n;
                Pt a = poly[i], c = poly[j];
                // Check all intermediate vertices lie on the interior (positive cross) side of a->c
                // so replacing i..j by chord a->c strictly EXPANDS poly (P <= P').
                bool allBehind = true;
                for (std::size_t step = 1; step < k; ++step) {
                    Pt m = poly[(i + step) % n];
                    if (ptCross(c - a, m - a) <= 1e-4) { allBehind = false; break; }
                }
                if (!allBehind) continue;
                // Check edge a->c doesn't intersect any other edge of poly or holes.
                bool edgeCrosses = false;
                for (std::size_t e = 0; e < n && !edgeCrosses; ++e) {
                    std::size_t e2 = (e + 1) % n;
                    if (e == i || e2 == i || e == j || e2 == j) continue;
                    // Skip edges inside the collapsed sub-chain i..j
                    bool inChain = false;
                    for (std::size_t s = 0; s < k; ++s) {
                        if (e == (i + s) % n) { inChain = true; break; }
                    }
                    if (inChain) continue;
                    if (segmentsProperlyIntersect(a, c, poly[e], poly[e2])) edgeCrosses = true;
                }
                if (edgeCrosses) continue;
                for (auto const& h : holes) {
                    for (std::size_t e = 0; e < h.size() && !edgeCrosses; ++e) {
                        if (segmentsProperlyIntersect(a, c, h[e], h[(e + 1) % h.size()])) edgeCrosses = true;
                    }
                    if (edgeCrosses) break;
                }
                if (edgeCrosses) continue;
                // Verify the entire bay polygon (a, c, v_{j-1}, ..., v_{i+1}) is simple & cover-safe!
                std::vector<Pt> bay;
                bay.reserve(k + 1);
                bay.push_back(a);
                bay.push_back(c);
                for (std::size_t step = k - 1; step >= 1; --step) {
                    bay.push_back(poly[(i + step) % n]);
                }
                if (polygonSignedArea(bay) <= 1e-3) continue;
                auto bayTris = triangulatePolygon(bay);
                if (bayTris.empty()) continue;
                bool baySafe = true;
                for (auto const& bt : bayTris) {
                    Pt ta = bay[static_cast<std::size_t>(bt.a)];
                    Pt tb = bay[static_cast<std::size_t>(bt.b)];
                    Pt tc = bay[static_cast<std::size_t>(bt.c)];
                    if (!coverGrid.triangleSafe(ta, tb, tc, myZ, myId, a, c)) {
                        baySafe = false;
                        break;
                    }
                    // Ensure no remaining vertex of poly or holes lies inside this bay triangle.
                    for (std::size_t pIdx = 0; pIdx < n && baySafe; ++pIdx) {
                        bool onChain = false;
                        for (std::size_t s = 0; s <= k; ++s) {
                            if (pIdx == (i + s) % n) { onChain = true; break; }
                        }
                        if (onChain) continue;
                        if (pointInTri(poly[pIdx], ta, tb, tc)) baySafe = false;
                    }
                    for (auto const& h : holes) {
                        for (Pt hp : h) {
                            if (pointInTri(hp, ta, tb, tc)) { baySafe = false; break; }
                        }
                        if (!baySafe) break;
                    }
                    if (!baySafe) break;
                }
                if (!baySafe) continue;

                // Remove the k - 1 intermediate vertices!
                std::vector<Pt> rebuilt;
                rebuilt.reserve(n - (k - 1));
                for (std::size_t pIdx = 0; pIdx < n; ++pIdx) {
                    bool drop = false;
                    for (std::size_t s = 1; s < k; ++s) {
                        if (pIdx == (i + s) % n) { drop = true; break; }
                    }
                    if (!drop) rebuilt.push_back(poly[pIdx]);
                }
                poly = std::move(rebuilt);
                stats.coverVerticesCollapsed += static_cast<int>(k - 1);
                changed = true;
                collapsed = true;
                break;
            }
            if (collapsed) break;
        }

        // Move D: Lossless SHRINK of convex ears (a, b, c) that lie 100% strictly underneath
        // higher-Z layers (rawZ > myZ with safety margin) — huge win on layered/stacked SVGs!
        for (std::size_t i = 0; i < poly.size() && poly.size() > 3; ) {
            std::size_t const n = poly.size();
            std::size_t const ip = (i + n - 1) % n;
            std::size_t const in = (i + 1) % n;
            Pt a = poly[ip], b = poly[i], c = poly[in];
            if (ptCross(b - a, c - b) > 1e-4) {
                if (coverGrid.triangleStrictlyCovered(a, b, c, myZ) &&
                    noSelfHit(a, b, c, ip, i, in, a, c, false, {}, {})) {
                    poly.erase(poly.begin() + static_cast<std::ptrdiff_t>(i));
                    ++stats.coverVerticesCollapsed;
                    changed = true;
                    continue;
                }
            }
            ++i;
        }

        if (!changed) break;
    }
}

// -------------------- Exact GD Primitive Emission --------------------

double normalizePositiveAngle(double rad) {
    double a = std::fmod(rad, 2.0 * kPiD);
    if (a <= 0.0) a += 2.0 * kPiD;
    return a;
}

void emitSingleTriangle(
    std::vector<Primitive>& out,
    Pt p0, Pt p1, Pt p2,
    double toGrid,
    std::uint16_t color,
    std::int16_t layer
) {
    double cross = ptCross(p1 - p0, p2 - p0);
    if (std::abs(cross) < 1e-4) return;
    if (cross < 0.0) std::swap(p1, p2);

    // Choose the vertex whose interior angle is closest to 90 degrees so |skew| is minimized!
    Pt verts[3] = {p0, p1, p2};
    int bestCorner = 0;
    double bestSkewAbs = 1e30;
    double bestXAngle = 0.0, bestSkew = 0.0;
    for (int i = 0; i < 3; ++i) {
        Pt a = verts[i];
        Pt b = verts[(i + 1) % 3];
        Pt c = verts[(i + 2) % 3];
        double xa = std::atan2(b.y - a.y, b.x - a.x);
        double ya = std::atan2(c.y - a.y, c.x - a.x);
        double delta = normalizePositiveAngle(ya - xa); // strictly in (0, pi) since CCW
        double skewDeg = delta * 180.0 / kPiD - 90.0;
        if (std::abs(skewDeg) < bestSkewAbs) {
            bestSkewAbs = std::abs(skewDeg);
            bestCorner = i;
            bestXAngle = xa;
            bestSkew = skewDeg;
        }
    }

    Pt a = verts[bestCorner];
    Pt b = verts[(bestCorner + 1) % 3];
    Pt c = verts[(bestCorner + 2) % 3];

    // If super obtuse (|skew| > 74 deg), drop altitude onto BC -> 2 right triangles with skew = 0!
    // Skip splitting if the altitude is a sub-pixel needle (< 0.75 units in 1000u space).
    if (bestSkewAbs > 74.0) {
        Pt bc = c - b;
        double lenSq = ptDot(bc, bc);
        if (lenSq > 1e-8) {
            double alt = std::abs(ptCross(b - a, c - a)) / std::sqrt(lenSq);
            if (alt < 0.75) return;
            double t = ptDot(a - b, bc) / lenSq;
            if (t > 0.002 && t < 0.998) {
                Pt h = b + bc * t;
                emitSingleTriangle(out, h, a, b, toGrid, color, layer);
                emitSingleTriangle(out, h, c, a, toGrid, color, layer);
                return;
            }
        }
        // Extreme degenerate needle (altitude practically zero): drop it.
        return;
    }

    double w = ptDist(a, b) * toGrid;
    double h = ptDist(a, c) * toGrid;
    if (w < 1e-4 || h < 1e-4 || std::abs(bestSkew) >= 74.5) return;

    Primitive prim{
        static_cast<float>((b.x + c.x) * 0.5 * toGrid),
        static_cast<float>((b.y + c.y) * 0.5 * toGrid),
        static_cast<float>(w),
        static_cast<float>(h),
        static_cast<float>(bestXAngle * 180.0 / kPiD),
        color,
        PrimitiveKind::Triangle,
        layer,
        0
    };
    prim.skew = static_cast<float>(bestSkew);
    out.push_back(prim);
}

double triangleBestSkewAbs(Pt p0, Pt p1, Pt p2) {
    if (ptCross(p1 - p0, p2 - p0) < 0.0) std::swap(p1, p2);
    Pt verts[3] = {p0, p1, p2};
    double best = 1e30;
    for (int i = 0; i < 3; ++i) {
        Pt a = verts[i], b = verts[(i + 1) % 3], c = verts[(i + 2) % 3];
        double xa = std::atan2(b.y - a.y, b.x - a.x);
        double ya = std::atan2(c.y - a.y, c.x - a.x);
        double delta = normalizePositiveAngle(ya - xa);
        best = std::min(best, std::abs(delta * 180.0 / kPiD - 90.0));
    }
    return best;
}

bool tryEmitParallelogram(
    std::vector<Primitive>& out,
    Pt p0, Pt p1, Pt p2, Pt p3,
    double maxCornerErr,
    double toGrid,
    std::uint16_t color,
    std::int16_t layer,
    double bleed = 0.0,
    LayerCoverGrid const* coverGrid = nullptr,
    std::int16_t coverZ = 0,
    std::int32_t coverId = -1
) {
    // Ensure positive orientation (CCW in Y-down).
    if (polygonSignedArea({p0, p1, p2, p3}) < 0.0) std::swap(p1, p3);
    // Strict convexity.
    if (ptCross(p1 - p0, p2 - p1) <= 1e-5 || ptCross(p2 - p1, p3 - p2) <= 1e-5 ||
        ptCross(p3 - p2, p0 - p3) <= 1e-5 || ptCross(p0 - p3, p1 - p0) <= 1e-5) {
        return false;
    }
    Pt center = (p0 + p1 + p2 + p3) * 0.25;
    Pt u = ((p1 - p0) + (p2 - p3)) * 0.5;
    Pt v = ((p3 - p0) + (p2 - p1)) * 0.5;
    Pt errVec = (p0 + p2) - (p1 + p3);
    double cornerErr = 0.25 * std::hypot(errVec.x, errVec.y);
    bool const needsCoverCheck = (cornerErr > maxCornerErr);
    if (needsCoverCheck && (!coverGrid || !coverGrid->valid() || cornerErr > 22.0)) return false;
    double det = ptCross(u, v);
    if (det <= 1e-5) return false;

    double uLen = std::hypot(u.x, u.y);
    double vLen = std::hypot(v.x, v.y);
    if (uLen < 1e-4 || vLen < 1e-4) return false;

    double xa = std::atan2(u.y, u.x);
    double ya = std::atan2(v.y, v.x);
    double delta = normalizePositiveAngle(ya - xa);
    double skewDeg = delta * 180.0 / kPiD - 90.0;
    if (std::abs(skewDeg) > 72.0) return false;

    // Expand strictly to enclose all 4 vertices in (u, v) basis coordinates -> ZERO inward cracks!
    Pt uHat = u * (1.0 / uLen);
    Pt vHat = v * (1.0 / vLen);
    double basisDet = ptCross(uHat, vHat);
    double maxAbsU = uLen * 0.5;
    double maxAbsV = vLen * 0.5;
    if (std::abs(basisDet) > 1e-4) {
        for (Pt pt : {p0, p1, p2, p3}) {
            Pt d = pt - center;
            double cu = ptCross(d, vHat) / basisDet;
            double cv = ptCross(uHat, d) / basisDet;
            maxAbsU = std::max(maxAbsU, std::abs(cu));
            maxAbsV = std::max(maxAbsV, std::abs(cv));
        }
    }
    bool const tightBloatOk =
        (maxAbsU * 2.0 - uLen) <= maxCornerErr * 2.5 + 0.2 &&
        (maxAbsV * 2.0 - vLen) <= maxCornerErr * 2.5 + 0.2;
    if (needsCoverCheck || !tightBloatOk) {
        if (!coverGrid || !coverGrid->valid()) return false;
        Pt hu = uHat * (maxAbsU + bleed * 0.5);
        Pt hv = vHat * (maxAbsV + bleed * 0.5);
        Pt c0 = center - hu - hv;
        Pt c1 = center + hu - hv;
        Pt c2 = center + hu + hv;
        Pt c3 = center - hu + hv;
        if (!coverGrid->quadExcessSafe(c0, c1, c2, c3, p0, p1, p2, p3, coverZ, coverId)) return false;
    }

    Primitive prim{
        static_cast<float>(center.x * toGrid),
        static_cast<float>(center.y * toGrid),
        static_cast<float>((maxAbsU * 2.0 + bleed) * toGrid),
        static_cast<float>((maxAbsV * 2.0 + bleed) * toGrid),
        static_cast<float>(xa * 180.0 / kPiD),
        color,
        PrimitiveKind::Block,
        layer,
        0
    };
    prim.skew = static_cast<float>(skewDeg);
    out.push_back(prim);
    return true;
}

// Exact half-plane offset of ONLY internal shared triangle edges (outer boundary moves by 0.000!).
void bleedTriangleInternalEdges(
    Pt& a, Pt& b, Pt& c,
    bool intAB, bool intBC, bool intCA,
    double bleed
) {
    if (bleed <= 0.0 || (!intAB && !intBC && !intCA)) return;
    if (ptCross(b - a, c - a) < 0.0) {
        std::swap(b, c);
        std::swap(intAB, intCA);
    }
    struct Line { Pt p; Pt d; };
    auto makeEdge = [&](Pt u, Pt v, bool isInt) -> Line {
        Pt d = v - u;
        double l = std::hypot(d.x, d.y);
        if (l < 1e-9 || !isInt) return {u, d};
        // Outward normal for CCW in Y-down (cross > 0) is (dy/l, -dx/l).
        Pt n{d.y / l, -d.x / l};
        return {u + n * bleed, d};
    };
    auto intersect = [](Line const& l1, Line const& l2, Pt fallback) -> Pt {
        double den = ptCross(l1.d, l2.d);
        if (std::abs(den) < 1e-7) return fallback;
        double t = ptCross(l2.p - l1.p, l2.d) / den;
        Pt hit = l1.p + l1.d * t;
        // Clamp miter displacement smoothly on ultra-acute angles instead of dropping bleed to zero.
        double const dist = ptDist(hit, fallback);
        if (dist > 1.5) return fallback + (hit - fallback) * (1.5 / dist);
        return hit;
    };
    Line eAB = makeEdge(a, b, intAB);
    Line eBC = makeEdge(b, c, intBC);
    Line eCA = makeEdge(c, a, intCA);
    Pt na = intersect(eCA, eAB, a);
    Pt nb = intersect(eAB, eBC, b);
    Pt nc = intersect(eBC, eCA, c);
    if (ptCross(nb - na, nc - na) > 1e-4) {
        a = na;
        b = nb;
        c = nc;
    }
}

// Fits a single minimal-area GD primitive (OBB Block, Skewed Parallelogram Block, or Triangle)
// enclosing `hull` and passing the caller's exact safety predicate `checkSafe(corners)`.
template <typename SafeFn>
bool fitSingleConvexPrimitive(
    std::vector<Pt> const& hull,
    double refArea,
    bool allowBlocks,
    double seamBleed,
    double toGrid,
    std::uint16_t color,
    std::int16_t layer,
    SafeFn&& checkSafe,
    Primitive& outPrim
) {
    if (hull.size() < 3) return false;

    double bestArea = 1e30;
    bool found = false;

    // Collect hull edges sorted by length descending (dominant boundary edges make the tightest frames).
    struct HullEdge {
        Pt p{};
        Pt d{};
        Pt unit{};
        double len = 0.0;
    };
    std::vector<HullEdge> edges;
    edges.reserve(hull.size());
    for (std::size_t i = 0; i < hull.size(); ++i) {
        Pt d = hull[(i + 1) % hull.size()] - hull[i];
        double l = std::hypot(d.x, d.y);
        if (l > 1e-4) edges.push_back({hull[i], d, d * (1.0 / l), l});
    }
    if (edges.empty()) return false;
    std::sort(edges.begin(), edges.end(), [](auto const& a, auto const& b) { return a.len > b.len; });

    // (A) Orthogonal OBBs (AABB + top 12 longest hull edge axes).
    if (allowBlocks && hull.size() <= 48) {
        struct BoxCand {
            double area = 1e30;
            double cx = 0, cy = 0, w = 0, h = 0, angle = 0, skew = 0;
            std::vector<Pt> corners;
        };
        std::vector<BoxCand> cands;
        auto evalObb = [&](double ux, double uy) {
            double vx = -uy, vy = ux;
            double minU = 1e30, maxU = -1e30, minV = 1e30, maxV = -1e30;
            for (Pt p : hull) {
                double pu = p.x * ux + p.y * uy;
                double pv = p.x * vx + p.y * vy;
                minU = std::min(minU, pu); maxU = std::max(maxU, pu);
                minV = std::min(minV, pv); maxV = std::max(maxV, pv);
            }
            double bw = maxU - minU, bh = maxV - minV;
            if (bw < 0.25 || bh < 0.25) return;
            double area = bw * bh;
            if (area > std::max(refArea * 4.5, 64.0)) return;
            double cu = 0.5 * (minU + maxU), cv = 0.5 * (minV + maxV);
            Pt c{cu * ux + cv * vx, cu * uy + cv * vy};
            Pt hu{ux * (bw * 0.5), uy * (bw * 0.5)};
            Pt hv{vx * (bh * 0.5), vy * (bh * 0.5)};
            std::vector<Pt> box{c - hu - hv, c + hu - hv, c + hu + hv, c - hu + hv};
            if (polygonSignedArea(box) < 0.0) std::swap(box[1], box[3]);
            cands.push_back({area, c.x, c.y, bw, bh, std::atan2(uy, ux), 0.0, std::move(box)});
        };
        evalObb(1.0, 0.0);
        std::size_t const obbAxes = std::min<std::size_t>(edges.size(), 12);
        for (std::size_t i = 0; i < obbAxes; ++i) {
            evalObb(edges[i].unit.x, edges[i].unit.y);
        }

        // (B) Skewed Parallelograms from pairs of top 6 longest non-parallel hull edges!
        std::size_t const skewAxes = std::min<std::size_t>(edges.size(), 6);
        for (std::size_t i = 0; i < skewAxes; ++i) {
            for (std::size_t j = i + 1; j < skewAxes; ++j) {
                Pt uAxis = edges[i].unit;
                Pt vAxis = edges[j].unit;
                double det = ptCross(uAxis, vAxis);
                if (det < 0.0) { vAxis = vAxis * -1.0; det = -det; }
                if (det < 0.34) continue; // |skew| > ~70 deg
                double xa = std::atan2(uAxis.y, uAxis.x);
                double ya = std::atan2(vAxis.y, vAxis.x);
                double delta = normalizePositiveAngle(ya - xa);
                double skewDeg = delta * 180.0 / kPiD - 90.0;
                if (std::abs(skewDeg) > 70.0) continue;
                double minCu = 1e30, maxCu = -1e30, minCv = 1e30, maxCv = -1e30;
                for (Pt p : hull) {
                    double cu = ptCross(p, vAxis) / det;
                    double cv = ptCross(uAxis, p) / det;
                    minCu = std::min(minCu, cu); maxCu = std::max(maxCu, cu);
                    minCv = std::min(minCv, cv); maxCv = std::max(maxCv, cv);
                }
                double bw = maxCu - minCu, bv = maxCv - minCv;
                if (bw < 0.25 || bv < 0.25) continue;
                double area = bw * bv * det;
                if (area > std::max(refArea * 4.5, 64.0)) continue;
                double midCu = 0.5 * (minCu + maxCu), midCv = 0.5 * (minCv + maxCv);
                Pt ctr = uAxis * midCu + vAxis * midCv;
                Pt hu = uAxis * (bw * 0.5);
                Pt hv = vAxis * (bv * 0.5);
                std::vector<Pt> box{ctr - hu - hv, ctr + hu - hv, ctr + hu + hv, ctr - hu + hv};
                if (polygonSignedArea(box) < 0.0) std::swap(box[1], box[3]);
                cands.push_back({area, ctr.x, ctr.y, bw, bv, xa, skewDeg, std::move(box)});
            }
        }

        std::sort(cands.begin(), cands.end(), [](auto const& a, auto const& b) {
            return a.area < b.area;
        });
        std::size_t const tries = std::min<std::size_t>(cands.size(), 6);
        for (std::size_t k = 0; k < tries; ++k) {
            auto const& o = cands[k];
            if (o.area >= bestArea) break;
            if (checkSafe(o.corners)) {
                bestArea = o.area;
                outPrim = Primitive{
                    static_cast<float>(o.cx * toGrid),
                    static_cast<float>(o.cy * toGrid),
                    static_cast<float>((o.w + seamBleed) * toGrid),
                    static_cast<float>((o.h + seamBleed) * toGrid),
                    static_cast<float>(o.angle * 180.0 / kPiD),
                    color, PrimitiveKind::Block, layer, 0
                };
                outPrim.skew = static_cast<float>(o.skew);
                found = true;
                break;
            }
        }
    }

    // (C) Enclosing Triangle from triples among top 8 longest hull edges!
    if (edges.size() >= 3 && hull.size() <= 32) {
        auto intersectLines = [](Pt p1, Pt d1, Pt p2, Pt d2, Pt& hit) -> bool {
            double den = ptCross(d1, d2);
            if (std::abs(den) < 1e-6) return false;
            double t = ptCross(p2 - p1, d2) / den;
            hit = p1 + d1 * t;
            return std::isfinite(hit.x) && std::isfinite(hit.y);
        };
        std::size_t const triEdges = std::min<std::size_t>(edges.size(), 8);
        struct TriCand {
            double area = 1e30;
            Pt t0{}, t1{}, t2{};
        };
        std::vector<TriCand> tcands;
        for (std::size_t i = 0; i < triEdges; ++i) {
            for (std::size_t j = i + 1; j < triEdges; ++j) {
                Pt v01{};
                if (!intersectLines(edges[i].p, edges[i].d, edges[j].p, edges[j].d, v01)) continue;
                for (std::size_t k = j + 1; k < triEdges; ++k) {
                    Pt v12{}, v20{};
                    if (!intersectLines(edges[j].p, edges[j].d, edges[k].p, edges[k].d, v12)) continue;
                    if (!intersectLines(edges[k].p, edges[k].d, edges[i].p, edges[i].d, v20)) continue;
                    double area = 0.5 * std::abs(ptCross(v12 - v01, v20 - v01));
                    if (area < 1.0 || area >= bestArea || area > std::max(refArea * 4.5, 64.0)) continue;
                    Pt t0 = v01, t1 = v12, t2 = v20;
                    if (ptCross(t1 - t0, t2 - t0) < 0.0) std::swap(t1, t2);
                    bool coversAll = true;
                    for (Pt hp : hull) {
                        if (!pointInTri(hp, t0, t1, t2)) { coversAll = false; break; }
                    }
                    if (!coversAll) continue;
                    if (triangleBestSkewAbs(t0, t1, t2) > 73.5) continue;
                    tcands.push_back({area, t0, t1, t2});
                }
            }
        }
        std::sort(tcands.begin(), tcands.end(), [](auto const& a, auto const& b) {
            return a.area < b.area;
        });
        std::size_t const tries = std::min<std::size_t>(tcands.size(), 4);
        for (std::size_t k = 0; k < tries; ++k) {
            auto const& tc = tcands[k];
            if (tc.area >= bestArea) break;
            if (!checkSafe({tc.t0, tc.t1, tc.t2})) continue;
            std::vector<Primitive> tmp;
            Pt a = tc.t0, b = tc.t1, c = tc.t2;
            if (seamBleed > 0.0) {
                bleedTriangleInternalEdges(a, b, c, true, true, true, seamBleed * 0.5);
            }
            emitSingleTriangle(tmp, a, b, c, toGrid, color, layer);
            if (tmp.size() == 1) {
                bestArea = tc.area;
                outPrim = tmp.front();
                found = true;
                break;
            }
        }
    }

    return found;
}

void emitPolygonPrimitives(
    std::vector<Primitive>& out,
    std::vector<Pt> const& outerIn,
    std::vector<Pt> const& outerHighRes,
    std::vector<std::vector<Pt>> const& holesIn,
    double toGrid,
    std::uint16_t color,
    std::int16_t layer,
    SvgOptions const& options,
    SvgStats& stats,
    LayerCoverGrid const* coverGrid = nullptr,
    std::int16_t coverZ = 0,
    std::int32_t coverId = -1
) {
    // 1. Direct ellipse / circle detection on HIGH-RES unsimplified ring (zero chord sag!).
    if (holesIn.empty() && options.detectEllipses && outerHighRes.size() >= 8) {
        if (auto ell = tryFitEllipse(outerHighRes, options.ellipseTolerance)) {
            Primitive prim{
                static_cast<float>(ell->center.x * toGrid),
                static_cast<float>(ell->center.y * toGrid),
                static_cast<float>(ell->rx * 2.0 * toGrid),
                static_cast<float>(ell->ry * 2.0 * toGrid),
                static_cast<float>(ell->angleRad * 180.0 / kPiD),
                color,
                PrimitiveKind::Circle,
                layer,
                0
            };
            out.push_back(prim);
            ++stats.ellipsesFitted;
            return;
        }
    }

    auto outer = cleanPolygon(outerIn, std::clamp(options.simplifyTolerance * 0.55, 0.35, 1.4));
    if (outer.size() < 3 || std::abs(polygonSignedArea(outer)) < 0.5) return;
    if (polygonSignedArea(outer) < 0.0) std::reverse(outer.begin(), outer.end());

    std::vector<std::vector<Pt>> cleanHoles;
    for (auto const& h : holesIn) {
        auto ch = cleanPolygon(h, std::clamp(options.simplifyTolerance * 0.55, 0.35, 1.4));
        if (ch.size() >= 3 && std::abs(polygonSignedArea(ch)) >= 0.5) {
            cleanHoles.push_back(std::move(ch));
        }
    }

    // 1b. Lossless cover expansion under strictly higher-Z regions (0.00 dB visual loss!).
    if (coverGrid && coverGrid->valid() && outer.size() >= 4) {
        simplifyCoveredPolygon(outer, cleanHoles, coverZ, coverId, *coverGrid, stats);
        outer = cleanPolygon(outer, std::clamp(options.simplifyTolerance * 0.55, 0.35, 1.4));
        if (outer.size() < 3 || std::abs(polygonSignedArea(outer)) < 0.5) return;
        if (polygonSignedArea(outer) < 0.0) std::reverse(outer.begin(), outer.end());
    }

    // 2. Direct single-primitive detection BEFORE triangulation!
    //    2a) Direct 4-vertex parallelogram / rectangle (tight OR cover-verified).
    if (cleanHoles.empty() && outer.size() == 4 && options.mergeParallelograms) {
        if (tryEmitParallelogram(out, outer[0], outer[1], outer[2], outer[3],
                                 options.quadTolerance, toGrid, color, layer,
                                 0.0, coverGrid, coverZ, coverId)) {
            ++stats.parallelogramsMerged;
            return;
        }
    }

    //    2b) Whole-region lossless cover fitting (1 Block OBB, 1 Skewed Parallelogram, 1 Triangle,
    //        or 1 Partial-Arc Circle) for ANY hole-free covered polygon (0.00 dB visual loss!).
    if (cleanHoles.empty() && outer.size() >= 4 && coverGrid && coverGrid->valid()) {
        auto hull = convexHullCCW(outer);
        double const outerArea = std::abs(polygonSignedArea(outer));

        // (i) & (ii) Try whole-region enclosing OBB, Skewed Parallelogram, or Triangle!
        Primitive wholePrim{};
        if (fitSingleConvexPrimitive(
                hull, outerArea, options.mergeParallelograms, 0.0,
                toGrid, color, layer,
                [&](std::vector<Pt> const& corners) {
                    return coverGrid->polygonExcessSafe(corners, outer, coverZ, coverId);
                },
                wholePrim)) {
            out.push_back(wholePrim);
            if (wholePrim.kind == PrimitiveKind::Block) ++stats.parallelogramsMerged;
            else ++stats.triPairsCollapsed;
            return;
        }

        // (iii) Partial-arc covered Circle fitting (e.g. cheek blush, iris behind eyelid, round buttons!)
        if (options.detectEllipses && outerHighRes.size() >= 10 && outer.size() >= 6) {
            std::vector<Pt> exposed;
            std::size_t const m = outerHighRes.size();
            for (std::size_t i = 0; i < m; ++i) {
                Pt prev = outerHighRes[(i + m - 1) % m];
                Pt cur = outerHighRes[i];
                Pt next = outerHighRes[(i + 1) % m];
                Pt tang = next - prev;
                double tl = std::hypot(tang.x, tang.y);
                if (tl < 1e-6) continue;
                Pt outN{tang.y / tl, -tang.x / tl}; // outward normal for CCW in Y-down
                if (!coverGrid->pointRawSafe(cur + outN * 2.0, coverZ, coverId)) {
                    exposed.push_back(cur);
                }
            }
            if (exposed.size() >= 6 && exposed.size() * 10 < m * 9) {
                // Kasa algebraic circle fit on exposed arc points (fast closed-form 3x3 linear system).
                double sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0, sz = 0, sxz = 0, syz = 0;
                double nExp = static_cast<double>(exposed.size());
                for (Pt p : exposed) {
                    double z = p.x * p.x + p.y * p.y;
                    sx += p.x; sy += p.y;
                    sxx += p.x * p.x; syy += p.y * p.y; sxy += p.x * p.y;
                    sz += z; sxz += p.x * z; syz += p.y * z;
                }
                double A = nExp * sxx - sx * sx;
                double B = nExp * sxy - sx * sy;
                double C = nExp * syy - sy * sy;
                double D = 0.5 * (nExp * sxz - sx * sz);
                double E = 0.5 * (nExp * syz - sy * sz);
                double det = A * C - B * B;
                if (std::abs(det) > 1e-4) {
                    double cx = (D * C - B * E) / det;
                    double cy = (A * E - B * D) / det;
                    double rSum = 0.0;
                    for (Pt p : exposed) rSum += std::hypot(p.x - cx, p.y - cy);
                    double r = rSum / nExp;
                    if (r >= 2.5 && r <= 600.0) {
                        double maxArcErr = 0.0;
                        for (Pt p : exposed) {
                            maxArcErr = std::max(maxArcErr, std::abs(std::hypot(p.x - cx, p.y - cy) - r));
                        }
                        bool coversOuter = true;
                        for (Pt p : outer) {
                            if (std::hypot(p.x - cx, p.y - cy) > r + 0.65) {
                                coversOuter = false;
                                break;
                            }
                        }
                        if (maxArcErr <= std::max<double>(options.ellipseTolerance, 0.05 * r) &&
                            coversOuter &&
                            coverGrid->circleExcessSafe({cx, cy}, r, outer, coverZ, coverId)) {
                            out.push_back({
                                static_cast<float>(cx * toGrid),
                                static_cast<float>(cy * toGrid),
                                static_cast<float>(r * 2.0 * toGrid),
                                static_cast<float>(r * 2.0 * toGrid),
                                0.f, color, PrimitiveKind::Circle, layer, 0
                            });
                            ++stats.ellipsesFitted;
                            return;
                        }
                    }
                }
            }
        }
    }

    //    2c) Exact Rounded Rectangle / Capsule detection (2 Blocks + 4 Circles = 6 objects, or
    //        1 Block + 2 Circles = 3 objects for capsules -> replaces 20..50 boundary triangles
    //        with perfectly smooth circular corners!).
    if (cleanHoles.empty() && options.detectEllipses && options.mergeParallelograms && outer.size() >= 10) {
        auto const& refPoly = (outerHighRes.size() >= outer.size()) ? outerHighRes : outer;
        double const polyArea = std::abs(polygonSignedArea(refPoly));
        if (polyArea >= 64.0) {
            auto hull = convexHullCCW(refPoly);
            if (hull.size() >= 8) {
                // Gather candidate axes: axis-aligned (1,0) + top 6 longest hull edges.
                std::vector<std::pair<double, Pt>> axes;
                axes.push_back({1e9, {1.0, 0.0}});
                for (std::size_t i = 0; i < hull.size(); ++i) {
                    Pt d = hull[(i + 1) % hull.size()] - hull[i];
                    double l = std::hypot(d.x, d.y);
                    if (l > 4.0) axes.push_back({l, d * (1.0 / l)});
                }
                std::sort(axes.begin() + 1, axes.end(), [](auto const& a, auto const& b) { return a.first > b.first; });
                std::size_t const maxAxes = std::min<std::size_t>(axes.size(), 7);
                for (std::size_t ai = 0; ai < maxAxes; ++ai) {
                    Pt u = axes[ai].second;
                    Pt v{-u.y, u.x};
                    double minU = 1e30, maxU = -1e30, minV = 1e30, maxV = -1e30;
                    for (Pt p : refPoly) {
                        double pu = ptDot(p, u), pv = ptDot(p, v);
                        minU = std::min(minU, pu); maxU = std::max(maxU, pu);
                        minV = std::min(minV, pv); maxV = std::max(maxV, pv);
                    }
                    double bw = maxU - minU, bh = maxV - minV;
                    double minSide = std::min(bw, bh);
                    if (minSide < 8.0) continue;
                    double boxArea = bw * bh;
                    double cornerCut = boxArea - polyArea;
                    if (cornerCut <= 2.0) continue;
                    double r = std::sqrt(cornerCut / (4.0 - kPiD));
                    r = std::min(r, minSide * 0.5);
                    if (r < 2.5) continue;
                    double const hw = bw * 0.5, hh = bh * 0.5;
                    double const cu = 0.5 * (minU + maxU), cv = 0.5 * (minV + maxV);
                    Pt const ctr = u * cu + v * cv;
                    double const ix = std::max(0.0, hw - r);
                    double const iy = std::max(0.0, hh - r);
                    double const tol = std::min<double>(options.ellipseTolerance * 0.90, 1.55);
                    double maxSdfErr = 0.0;
                    double sumSdfErr = 0.0;
                    int samples = 0;
                    bool fits = true;
                    for (std::size_t pi = 0; pi < refPoly.size(); ++pi) {
                        Pt pts2[2] = {refPoly[pi], (refPoly[pi] + refPoly[(pi + 1) % refPoly.size()]) * 0.5};
                        for (Pt p : pts2) {
                            Pt d = p - ctr;
                            double qx = std::abs(ptDot(d, u)) - ix;
                            double qy = std::abs(ptDot(d, v)) - iy;
                            double outD = std::hypot(std::max(qx, 0.0), std::max(qy, 0.0));
                            double inD = std::min(std::max(qx, qy), 0.0);
                            double sdf = std::abs(outD + inD - r);
                            maxSdfErr = std::max(maxSdfErr, sdf);
                            sumSdfErr += sdf;
                            ++samples;
                            if (maxSdfErr > tol) { fits = false; break; }
                        }
                        if (!fits) break;
                    }
                    if (!fits || (samples > 0 && sumSdfErr / samples > tol * 0.42)) continue;

                    // Emit Capsule (1 Block + 2 Circles = 3 objs) or Rounded Rect (2 Blocks + 4 Circles = 6 objs)!
                    float const angDeg = static_cast<float>(std::atan2(u.y, u.x) * 180.0 / kPiD);
                    bool const capsuleX = (iy <= 0.35);
                    bool const capsuleY = (ix <= 0.35);
                    if (capsuleX && capsuleY) {
                        // Actually a pure circle!
                        out.push_back({
                            static_cast<float>(ctr.x * toGrid), static_cast<float>(ctr.y * toGrid),
                            static_cast<float>(bw * toGrid), static_cast<float>(bh * toGrid),
                            angDeg, color, PrimitiveKind::Circle, layer, 0
                        });
                        ++stats.ellipsesFitted;
                        return;
                    }
                    if (capsuleX) {
                        out.push_back({
                            static_cast<float>(ctr.x * toGrid), static_cast<float>(ctr.y * toGrid),
                            static_cast<float>((ix * 2.0) * toGrid), static_cast<float>(bh * toGrid),
                            angDeg, color, PrimitiveKind::Block, layer, 0
                        });
                        for (double sgn : {-1.0, 1.0}) {
                            Pt cc = ctr + u * (sgn * ix);
                            out.push_back({
                                static_cast<float>(cc.x * toGrid), static_cast<float>(cc.y * toGrid),
                                static_cast<float>(r * 2.0 * toGrid), static_cast<float>(r * 2.0 * toGrid),
                                0.f, color, PrimitiveKind::Circle, layer, 0
                            });
                        }
                        stats.ellipsesFitted += 2;
                        ++stats.parallelogramsMerged;
                        return;
                    }
                    if (capsuleY) {
                        out.push_back({
                            static_cast<float>(ctr.x * toGrid), static_cast<float>(ctr.y * toGrid),
                            static_cast<float>(bw * toGrid), static_cast<float>((iy * 2.0) * toGrid),
                            angDeg, color, PrimitiveKind::Block, layer, 0
                        });
                        for (double sgn : {-1.0, 1.0}) {
                            Pt cc = ctr + v * (sgn * iy);
                            out.push_back({
                                static_cast<float>(cc.x * toGrid), static_cast<float>(cc.y * toGrid),
                                static_cast<float>(r * 2.0 * toGrid), static_cast<float>(r * 2.0 * toGrid),
                                0.f, color, PrimitiveKind::Circle, layer, 0
                            });
                        }
                        stats.ellipsesFitted += 2;
                        ++stats.parallelogramsMerged;
                        return;
                    }
                    // Full Rounded Rectangle (only if strictly cheaper than triangulation: >= 9 vertices -> >= 7 tris).
                    if (outer.size() >= 9) {
                        out.push_back({
                            static_cast<float>(ctr.x * toGrid), static_cast<float>(ctr.y * toGrid),
                            static_cast<float>(bw * toGrid), static_cast<float>((iy * 2.0) * toGrid),
                            angDeg, color, PrimitiveKind::Block, layer, 0
                        });
                        out.push_back({
                            static_cast<float>(ctr.x * toGrid), static_cast<float>(ctr.y * toGrid),
                            static_cast<float>((ix * 2.0) * toGrid), static_cast<float>(bh * toGrid),
                            angDeg, color, PrimitiveKind::Block, layer, 0
                        });
                        for (double su : {-1.0, 1.0}) {
                            for (double sv : {-1.0, 1.0}) {
                                Pt cc = ctr + u * (su * ix) + v * (sv * iy);
                                out.push_back({
                                    static_cast<float>(cc.x * toGrid), static_cast<float>(cc.y * toGrid),
                                    static_cast<float>(r * 2.0 * toGrid), static_cast<float>(r * 2.0 * toGrid),
                                    0.f, color, PrimitiveKind::Circle, layer, 0
                                });
                            }
                        }
                        stats.ellipsesFitted += 4;
                        stats.parallelogramsMerged += 2;
                        return;
                    }
                }
            }
        }
    }

    //    2d) Pre-Triangulation Convex Curved Arc -> Circle Chopper!
    //        Detects smooth convex arcs along ANY polygon boundary (k >= 4 edges -> k-1 >= 3 interior
    //        vertices), replaces the entire arc with 1 mathematically smooth Circle (ID 3637) verified
    //        on coverGrid (safe inside own region & under higher-Z cover, sub-pixel on exposed arc),
    //        and deletes the k-1 arc vertices so the remaining core triangulates with k-2 fewer objects!
    if (options.detectEllipses && coverGrid && coverGrid->valid() && outer.size() >= 6) {
        double const arcTol = std::clamp<double>(options.ellipseTolerance * 1.25, 1.0, 2.6);
        double const arcExpTol = std::clamp<double>(options.quadTolerance * 1.15, 0.65, 1.65);
        double const origPolyArea = std::abs(polygonSignedArea(outer));
        int choppedArcs = 0;
        bool choppedAny = true;
        while (choppedAny && outer.size() >= 6 && choppedArcs < 16) {
            choppedAny = false;
            std::size_t const n = outer.size();
            std::size_t const maxK = std::min<std::size_t>(n - 3, 64);
            // Greedy by longest arc k first to maximize triangles eliminated per Circle.
            for (std::size_t k = maxK; k >= 3 && !choppedAny; --k) {
                for (std::size_t i = 0; i < n && !choppedAny; ++i) {
                    Pt p0 = outer[i];
                    Pt pK = outer[(i + k) % n];
                    Pt chord = pK - p0;
                    double chordLenSq = ptDistSq(p0, pK);
                    if (chordLenSq < 9.0) continue;

                    // Verify every interior vertex is strictly convex, smoothly curved, and bulges outward.
                    bool arcValid = true;
                    double maxBulgeSq = 0.0;
                    double totalTurn = 0.0;
                    std::vector<Pt> arcPts;
                    arcPts.reserve(k + 1);
                    for (std::size_t s = 0; s <= k; ++s) {
                        arcPts.push_back(outer[(i + s) % n]);
                    }
                    for (std::size_t s = 1; s < k; ++s) {
                        Pt e1 = arcPts[s] - arcPts[s - 1];
                        Pt e2 = arcPts[s + 1] - arcPts[s];
                        double l1 = std::hypot(e1.x, e1.y);
                        double l2 = std::hypot(e2.x, e2.y);
                        if (l1 < 1e-4 || l2 < 1e-4) { arcValid = false; break; }
                        if (ptCross(e1, e2) <= 1e-3) { arcValid = false; break; }
                        double cs = std::clamp(ptDot(e1, e2) / (l1 * l2), -1.0, 1.0);
                        if (cs < 0.42) { arcValid = false; break; } // turn > ~65 deg
                        totalTurn += std::acos(cs);
                        if (ptCross(chord, arcPts[s] - p0) >= -1e-3) { arcValid = false; break; }
                        maxBulgeSq = std::max(maxBulgeSq, pointToSegmentDistSq(arcPts[s], p0, pK));
                    }
                    if (!arcValid || maxBulgeSq < 1.32) continue;
                    if (k == 3 && totalTurn < 0.60) continue; // ~34 deg minimum sweep for 3-edge arc

                    // Kasa least-squares circle fit on arcPts[0..k].
                    double sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0, sz = 0, sxz = 0, syz = 0;
                    double const mPts = static_cast<double>(arcPts.size());
                    for (Pt p : arcPts) {
                        double z = p.x * p.x + p.y * p.y;
                        sx += p.x; sy += p.y;
                        sxx += p.x * p.x; syy += p.y * p.y; sxy += p.x * p.y;
                        sz += z; sxz += p.x * z; syz += p.y * z;
                    }
                    double A = mPts * sxx - sx * sx;
                    double B = mPts * sxy - sx * sy;
                    double C = mPts * syy - sy * sy;
                    double D = 0.5 * (mPts * sxz - sx * sz);
                    double E = 0.5 * (mPts * syz - sy * sz);
                    double det = A * C - B * B;
                    if (std::abs(det) < 1e-4) continue;
                    double cx = (D * C - B * E) / det;
                    double cy = (A * E - B * D) / det;
                    double rSum = 0.0;
                    for (Pt p : arcPts) rSum += std::hypot(p.x - cx, p.y - cy);
                    double r = rSum / mPts;
                    if (r < 3.0 || r > 900.0) continue;
                    if (kPiD * r * r > std::max(origPolyArea * 4.0, 640.0)) continue;

                    // Verify every arc vertex lies on the circle within effArcTol AND no single chord
                    // subtends an excessive sagitta (preventing a long straight edge from pretending to be an arc).
                    double const effArcTol = (k == 3) ? (arcTol * 0.65) : arcTol;
                    double maxErr = 0.0, sumErr = 0.0;
                    bool fitOk = true;
                    for (std::size_t s = 0; s <= k; ++s) {
                        double err = std::abs(std::hypot(arcPts[s].x - cx, arcPts[s].y - cy) - r);
                        maxErr = std::max(maxErr, err);
                        sumErr += err;
                        if (err > effArcTol) { fitOk = false; break; }
                        if (s < k) {
                            double segL = ptDist(arcPts[s], arcPts[s + 1]);
                            // Chord sagitta = r - sqrt(r^2 - (L/2)^2); reject huge chords > 0.9*r.
                            if (segL > r * 0.90) { fitOk = false; break; }
                        }
                    }
                    if (!fitOk || (sumErr / mPts) > effArcTol * 0.50) continue;

                    // Build convex cap fan triangles (CCW) and verify chord doesn't cross polygon or holes.
                    std::vector<std::array<Pt, 3>> capTris;
                    capTris.reserve(k - 1);
                    for (std::size_t s = 1; s < k; ++s) {
                        Pt ta = arcPts[0], tb = arcPts[s], tc = arcPts[s + 1];
                        if (ptCross(tb - ta, tc - ta) < 0.0) std::swap(tb, tc);
                        capTris.push_back({ta, tb, tc});
                    }
                    bool geomClean = true;
                    for (std::size_t e = 0; e < n && geomClean; ++e) {
                        std::size_t e2 = (e + 1) % n;
                        bool inArc = false;
                        for (std::size_t s = 0; s < k; ++s) {
                            if (e == (i + s) % n) { inArc = true; break; }
                        }
                        if (inArc) continue;
                        if (e != i && e2 != i && e != (i + k) % n && e2 != (i + k) % n) {
                            if (segmentsProperlyIntersect(p0, pK, outer[e], outer[e2])) {
                                geomClean = false;
                                break;
                            }
                        }
                        // Ensure no non-arc vertex lies inside the removed cap.
                        bool isArcVert = false;
                        for (std::size_t s = 0; s <= k; ++s) {
                            if (e == (i + s) % n) { isArcVert = true; break; }
                        }
                        if (!isArcVert) {
                            for (auto const& ct : capTris) {
                                if (pointInTri(outer[e], ct[0], ct[1], ct[2])) {
                                    geomClean = false;
                                    break;
                                }
                            }
                        }
                    }
                    if (!geomClean) continue;
                    for (auto const& h : cleanHoles) {
                        for (std::size_t e = 0; e < h.size() && geomClean; ++e) {
                            if (segmentsProperlyIntersect(p0, pK, h[e], h[(e + 1) % h.size()])) {
                                geomClean = false;
                                break;
                            }
                            for (auto const& ct : capTris) {
                                if (pointInTri(h[e], ct[0], ct[1], ct[2])) {
                                    geomClean = false;
                                    break;
                                }
                            }
                        }
                        if (!geomClean) break;
                    }
                    if (!geomClean) continue;

                    // Verify full 360-deg circle stays inside own region / higher-Z cover / sub-pixel arc!
                    if (!coverGrid->circleExcessSafe({cx, cy}, r, outer, coverZ, coverId, arcExpTol)) {
                        continue;
                    }

                    // Commit: emit 1 Circle and delete the k-1 interior arc vertices!
                    out.push_back({
                        static_cast<float>(cx * toGrid),
                        static_cast<float>(cy * toGrid),
                        static_cast<float>(r * 2.0 * toGrid),
                        static_cast<float>(r * 2.0 * toGrid),
                        0.f, color, PrimitiveKind::Circle, layer, 0
                    });
                    ++stats.ellipsesFitted;
                    ++choppedArcs;

                    std::vector<Pt> nextOuter;
                    nextOuter.reserve(n - (k - 1));
                    for (std::size_t vi = 0; vi < n; ++vi) {
                        bool drop = false;
                        for (std::size_t s = 1; s < k; ++s) {
                            if (vi == (i + s) % n) { drop = true; break; }
                        }
                        if (!drop) nextOuter.push_back(outer[vi]);
                    }
                    outer = std::move(nextOuter);
                    choppedAny = true;
                }
            }
        }
        if (choppedArcs > 0) {
            outer = cleanPolygon(outer, std::clamp(options.simplifyTolerance * 0.45, 0.30, 1.0));
            if (outer.size() < 3 || std::abs(polygonSignedArea(outer)) < 0.5) return;
            if (polygonSignedArea(outer) < 0.0) std::reverse(outer.begin(), outer.end());
            if (cleanHoles.empty() && outer.size() == 4 && options.mergeParallelograms) {
                if (tryEmitParallelogram(out, outer[0], outer[1], outer[2], outer[3],
                                         options.quadTolerance, toGrid, color, layer,
                                         0.0, coverGrid, coverZ, coverId)) {
                    ++stats.parallelogramsMerged;
                    return;
                }
            }
        }
    }

    // 3. Merge any remaining holes & triangulate.
    auto merged = mergeHolesIntoOuter(std::move(outer), std::move(cleanHoles));
    auto tris = triangulatePolygon(merged);
    if (tris.empty()) return;

    // 3b. Iterative lossless 2 Tri -> 1 Tri mesh decimation under higher-Z cover!
    //     By updating the mesh directly, Pass 2 can collapse newly merged triangles again (4->2->1)!
    auto edgeKey = [](int u, int v) -> std::uint64_t {
        if (u > v) std::swap(u, v);
        return (static_cast<std::uint64_t>(u) << 32) | static_cast<std::uint32_t>(v);
    };
    auto oppVert = [](Tri const& t, int u, int v) -> int {
        if (t.a != u && t.a != v) return t.a;
        if (t.b != u && t.b != v) return t.b;
        return t.c;
    };

    if (coverGrid && coverGrid->valid() && tris.size() >= 2) {
        for (int pass = 0; pass < 6 && tris.size() >= 2; ++pass) {
            std::unordered_map<std::uint64_t, std::pair<int, int>> mAdj;
            mAdj.reserve(tris.size() * 3);
            for (int ti = 0; ti < static_cast<int>(tris.size()); ++ti) {
                int v[3] = {tris[static_cast<std::size_t>(ti)].a,
                            tris[static_cast<std::size_t>(ti)].b,
                            tris[static_cast<std::size_t>(ti)].c};
                for (int e = 0; e < 3; ++e) {
                    auto k = edgeKey(v[e], v[(e + 1) % 3]);
                    auto it = mAdj.find(k);
                    if (it == mAdj.end()) mAdj[k] = {ti, -1};
                    else it->second.second = ti;
                }
            }
            struct TriMerge {
                int t1 = 0, t2 = 0;
                int ia = 0, id = 0;
                Pt X{};
                double excess = 1e30;
            };
            std::vector<TriMerge> merges;
            for (auto const& [k, pair] : mAdj) {
                if (pair.second < 0) continue;
                int u = static_cast<int>(k >> 32);
                int v = static_cast<int>(k & 0xffffffffu);
                int p = oppVert(tris[static_cast<std::size_t>(pair.first)], u, v);
                int q = oppVert(tris[static_cast<std::size_t>(pair.second)], u, v);
                if (p == q) continue;
                int qIdx[4] = {u, p, v, q};
                if (ptCross(merged[static_cast<std::size_t>(p)] - merged[static_cast<std::size_t>(u)],
                            merged[static_cast<std::size_t>(v)] - merged[static_cast<std::size_t>(u)]) < 0.0) {
                    std::swap(qIdx[1], qIdx[3]);
                }
                Pt qp[4] = {merged[static_cast<std::size_t>(qIdx[0])],
                            merged[static_cast<std::size_t>(qIdx[1])],
                            merged[static_cast<std::size_t>(qIdx[2])],
                            merged[static_cast<std::size_t>(qIdx[3])]};
                if (ptCross(qp[1] - qp[0], qp[2] - qp[1]) <= 1e-5 ||
                    ptCross(qp[2] - qp[1], qp[3] - qp[2]) <= 1e-5 ||
                    ptCross(qp[3] - qp[2], qp[0] - qp[3]) <= 1e-5 ||
                    ptCross(qp[0] - qp[3], qp[1] - qp[0]) <= 1e-5) {
                    continue;
                }
                TriMerge best;
                bool ok = false;
                for (int side = 0; side < 4; ++side) {
                    int ia = qIdx[side];
                    int ib = qIdx[(side + 1) % 4];
                    int ic = qIdx[(side + 2) % 4];
                    int id = qIdx[(side + 3) % 4];
                    // Only collapse across an outer boundary edge (ib -> ic) so we don't break mesh connectivity!
                    auto itBC = mAdj.find(edgeKey(ib, ic));
                    if (itBC != mAdj.end() && itBC->second.second >= 0) continue;
                    Pt a = qp[side], b = qp[(side + 1) % 4], cc = qp[(side + 2) % 4], d = qp[(side + 3) % 4];
                    Pt d1 = b - a, d2 = cc - d;
                    double den = ptCross(d1, d2);
                    if (std::abs(den) < 1e-5) continue;
                    double t = ptCross(cc - b, d2) / den;
                    double uPar = ptCross(cc - b, d1) / den;
                    if (t <= 1e-4 || uPar <= 1e-4) continue;
                    Pt X = b + d1 * t;
                    if (ptDist(X, b) > 110.0 || ptDist(X, cc) > 110.0) continue;
                    double excess = 0.5 * ptCross(X - b, cc - b);
                    if (excess <= 1e-4 || excess >= best.excess) continue;
                    if (triangleBestSkewAbs(a, X, d) > 73.5) continue;
                    if (!coverGrid->triangleSafe(b, X, cc, coverZ, coverId, b, cc)) continue;
                    best = {pair.first, pair.second, ia, id, X, excess};
                    ok = true;
                }
                if (ok) merges.push_back(best);
            }
            if (merges.empty()) break;
            std::sort(merges.begin(), merges.end(), [](auto const& a, auto const& b) {
                return a.excess < b.excess;
            });
            std::vector<std::uint8_t> dead(tris.size(), 0);
            std::vector<Tri> nextTris;
            nextTris.reserve(tris.size());
            bool anyMerged = false;
            for (auto const& m : merges) {
                if (dead[static_cast<std::size_t>(m.t1)] || dead[static_cast<std::size_t>(m.t2)]) continue;
                int xIdx = static_cast<int>(merged.size());
                merged.push_back(m.X);
                nextTris.push_back({m.ia, xIdx, m.id});
                dead[static_cast<std::size_t>(m.t1)] = 1;
                dead[static_cast<std::size_t>(m.t2)] = 1;
                ++stats.triPairsCollapsed;
                anyMerged = true;
            }
            if (!anyMerged) break;
            for (std::size_t ti = 0; ti < tris.size(); ++ti) {
                if (!dead[ti]) nextTris.push_back(tris[ti]);
            }
            tris = std::move(nextTris);
        }
    }

    // 3b2. Lossless Parallelogram-Seeking Diagonal Flips (Allium-inspired):
    //      Before building final adjacency, flip internal diagonals of convex quads whenever
    //      the flip strictly increases the count of parallelogram-mergeable adjacent pairs
    //      without creating obtuse >74-deg split triangles (0.00 dB visual change!).
    if (options.mergeParallelograms && tris.size() >= 3) {
        double const flipParTol = options.quadTolerance * 1.35;
        auto isQuadParallelogram = [&](Pt a, Pt b, Pt c, Pt d) -> bool {
            if (ptCross(b - a, c - b) <= 1e-5 || ptCross(c - b, d - c) <= 1e-5 ||
                ptCross(d - c, a - d) <= 1e-5 || ptCross(a - d, b - a) <= 1e-5) return false;
            Pt err = (a + c) - (b + d);
            if (0.25 * std::hypot(err.x, err.y) > flipParTol) return false;
            Pt u = ((b - a) + (c - d)) * 0.5;
            Pt v = ((d - a) + (c - b)) * 0.5;
            if (ptCross(u, v) <= 1e-5) return false;
            double xa = std::atan2(u.y, u.x), ya = std::atan2(v.y, v.x);
            double skewDeg = normalizePositiveAngle(ya - xa) * 180.0 / kPiD - 90.0;
            return std::abs(skewDeg) <= 71.0;
        };
        auto pairFormsPar = [&](Tri const& ta, Tri const& tb, int eu, int ev) -> bool {
            int p = oppVert(ta, eu, ev);
            int q = oppVert(tb, eu, ev);
            if (p == q) return false;
            Pt pu = merged[static_cast<std::size_t>(eu)];
            Pt pp = merged[static_cast<std::size_t>(p)];
            Pt pv = merged[static_cast<std::size_t>(ev)];
            Pt pq = merged[static_cast<std::size_t>(q)];
            if (ptCross(pp - pu, pv - pu) < 0.0) std::swap(pp, pq);
            return isQuadParallelogram(pu, pp, pv, pq);
        };
        for (int pass = 0; pass < 3; ++pass) {
            std::unordered_map<std::uint64_t, std::pair<int, int>> fAdj;
            fAdj.reserve(tris.size() * 3);
            for (int ti = 0; ti < static_cast<int>(tris.size()); ++ti) {
                int v[3] = {tris[static_cast<std::size_t>(ti)].a,
                            tris[static_cast<std::size_t>(ti)].b,
                            tris[static_cast<std::size_t>(ti)].c};
                for (int e = 0; e < 3; ++e) {
                    auto k = edgeKey(v[e], v[(e + 1) % 3]);
                    auto it = fAdj.find(k);
                    if (it == fAdj.end()) fAdj[k] = {ti, -1};
                    else it->second.second = ti;
                }
            }
            bool flippedAny = false;
            std::vector<std::uint8_t> touched(tris.size(), 0);
            for (auto const& [k, pair] : fAdj) {
                int t1 = pair.first, t2 = pair.second;
                if (t2 < 0 || touched[static_cast<std::size_t>(t1)] || touched[static_cast<std::size_t>(t2)]) continue;
                int u = static_cast<int>(k >> 32);
                int v = static_cast<int>(k & 0xffffffffu);
                int p = oppVert(tris[static_cast<std::size_t>(t1)], u, v);
                int q = oppVert(tris[static_cast<std::size_t>(t2)], u, v);
                if (p == q) continue;
                if (ptCross(merged[static_cast<std::size_t>(p)] - merged[static_cast<std::size_t>(u)],
                            merged[static_cast<std::size_t>(v)] - merged[static_cast<std::size_t>(u)]) < 0.0) {
                    std::swap(p, q);
                }
                Pt pu = merged[static_cast<std::size_t>(u)];
                Pt pp = merged[static_cast<std::size_t>(p)];
                Pt pv = merged[static_cast<std::size_t>(v)];
                Pt pq = merged[static_cast<std::size_t>(q)];
                if (ptCross(pp - pu, pv - pp) <= 1e-5 || ptCross(pv - pp, pq - pv) <= 1e-5 ||
                    ptCross(pq - pv, pu - pq) <= 1e-5 || ptCross(pu - pq, pp - pu) <= 1e-5) {
                    continue;
                }
                // Don't break an existing parallelogram between t1 and t2!
                if (isQuadParallelogram(pu, pp, pv, pq)) continue;
                // Never introduce an obtuse >74-deg split or ultra-thin sliver!
                int oldSplits = (triNeedsObtuseSplit(pu, pp, pv) ? 1 : 0) +
                                (triNeedsObtuseSplit(pu, pv, pq) ? 1 : 0);
                int newSplits = (triNeedsObtuseSplit(pu, pp, pq) ? 1 : 0) +
                                (triNeedsObtuseSplit(pp, pv, pq) ? 1 : 0);
                if (newSplits > oldSplits) continue;
                if (std::min(triMinAngleCos(pu, pp, pq), triMinAngleCos(pp, pv, pq)) < 0.06) continue;

                // Score adjacent parallelogram matches on the 4 perimeter edges of quad (u,p,v,q) before vs after.
                auto otherTri = [&](int a, int b) -> int {
                    auto it = fAdj.find(edgeKey(a, b));
                    if (it == fAdj.end() || it->second.second < 0) return -1;
                    int x = it->second.first, y = it->second.second;
                    if (x != t1 && x != t2) return x;
                    if (y != t1 && y != t2) return y;
                    return -1;
                };
                Tri oldT1 = {u, p, v}, oldT2 = {u, v, q};
                Tri newT1 = {u, p, q}, newT2 = {p, v, q};
                int nUP = otherTri(u, p), nPV = otherTri(p, v), nVQ = otherTri(v, q), nQU = otherTri(q, u);
                int scoreOld = 0, scoreNew = 0;
                if (nUP >= 0) {
                    if (pairFormsPar(oldT1, tris[static_cast<std::size_t>(nUP)], u, p)) ++scoreOld;
                    if (pairFormsPar(newT1, tris[static_cast<std::size_t>(nUP)], u, p)) ++scoreNew;
                }
                if (nPV >= 0) {
                    if (pairFormsPar(oldT1, tris[static_cast<std::size_t>(nPV)], p, v)) ++scoreOld;
                    if (pairFormsPar(newT2, tris[static_cast<std::size_t>(nPV)], p, v)) ++scoreNew;
                }
                if (nVQ >= 0) {
                    if (pairFormsPar(oldT2, tris[static_cast<std::size_t>(nVQ)], v, q)) ++scoreOld;
                    if (pairFormsPar(newT2, tris[static_cast<std::size_t>(nVQ)], v, q)) ++scoreNew;
                }
                if (nQU >= 0) {
                    if (pairFormsPar(oldT2, tris[static_cast<std::size_t>(nQU)], q, u)) ++scoreOld;
                    if (pairFormsPar(newT1, tris[static_cast<std::size_t>(nQU)], q, u)) ++scoreNew;
                }
                if (scoreNew > scoreOld) {
                    tris[static_cast<std::size_t>(t1)] = newT1;
                    tris[static_cast<std::size_t>(t2)] = newT2;
                    touched[static_cast<std::size_t>(t1)] = 1;
                    touched[static_cast<std::size_t>(t2)] = 1;
                    if (nUP >= 0) touched[static_cast<std::size_t>(nUP)] = 1;
                    if (nPV >= 0) touched[static_cast<std::size_t>(nPV)] = 1;
                    if (nVQ >= 0) touched[static_cast<std::size_t>(nVQ)] = 1;
                    if (nQU >= 0) touched[static_cast<std::size_t>(nQU)] = 1;
                    flippedAny = true;
                }
            }
            if (!flippedAny) break;
        }
    }

    // Build internal-diagonal adjacency for parallelogram / ribbon merging + seam bleed.
    std::unordered_map<std::uint64_t, std::pair<int, int>> adj;
    adj.reserve(tris.size() * 3);
    for (int ti = 0; ti < static_cast<int>(tris.size()); ++ti) {
        int v[3] = {tris[static_cast<std::size_t>(ti)].a,
                    tris[static_cast<std::size_t>(ti)].b,
                    tris[static_cast<std::size_t>(ti)].c};
        for (int e = 0; e < 3; ++e) {
            auto k = edgeKey(v[e], v[(e + 1) % 3]);
            auto it = adj.find(k);
            if (it == adj.end()) adj[k] = {ti, -1};
            else it->second.second = ti;
        }
    }

    auto isInternal = [&](int u, int v) {
        auto it = adj.find(edgeKey(u, v));
        return it != adj.end() && it->second.second >= 0;
    };

    // 4. Greedy multi-triangle -> Block merging:
    //    4a0) Chordal-Axis Ribbon-Chain Skewed Block Fitter (collapses 2..16 consecutive thin
    //         lineart/ribbon triangles into 1 skewed Block along the ribbon's exact centerline!)
    //    4a)  3-Triangle & 4-Triangle ribbon strip -> 1 Oriented Block
    //    4b)  Tight parallelograms (exact/near-exact Block)
    //    4c)  Outer-edge-aligned 2-Tri Ribbon Trapezoid -> 1 Block
    //    4d)  Lossless cover-verified enclosing Parallelograms!
    std::vector<std::uint8_t> consumed(tris.size(), 0);
    if (options.mergeParallelograms && tris.size() >= 2) {
        std::vector<std::vector<std::pair<int, std::uint64_t>>> triNbrs(tris.size());
        for (auto const& [k, pair] : adj) {
            if (pair.second < 0) continue;
            triNbrs[static_cast<std::size_t>(pair.first)].push_back({pair.second, k});
            triNbrs[static_cast<std::size_t>(pair.second)].push_back({pair.first, k});
        }

        // 3c) Lossless Multi-Triangle Connected-Cluster Collapsing (3..28 triangles -> 1 Primitive)!
        //     Grows connected clusters of triangles and fits 1 minimal OBB, Skewed Parallelogram,
        //     or Enclosing Triangle whose excess stays strictly inside (rawId == myId || rawZ > myZ).
        //     Works on BOTH covered under-layers AND exposed top-layer interior lobes (0.00 dB loss!).
        if (coverGrid && coverGrid->valid() && tris.size() >= 3) {
            std::vector<double> triArea(tris.size(), 0.0);
            std::vector<std::array<Pt, 3>> triPts(tris.size());
            for (std::size_t ti = 0; ti < tris.size(); ++ti) {
                Pt a = merged[static_cast<std::size_t>(tris[ti].a)];
                Pt b = merged[static_cast<std::size_t>(tris[ti].b)];
                Pt c = merged[static_cast<std::size_t>(tris[ti].c)];
                if (ptCross(b - a, c - a) < 0.0) std::swap(b, c);
                triPts[ti] = {a, b, c};
                triArea[ti] = 0.5 * std::abs(ptCross(b - a, c - a));
            }
            std::vector<int> seedOrder(tris.size());
            std::iota(seedOrder.begin(), seedOrder.end(), 0);
            std::sort(seedOrder.begin(), seedOrder.end(), [&](int a, int b) {
                return triArea[static_cast<std::size_t>(a)] > triArea[static_cast<std::size_t>(b)];
            });

            std::vector<std::uint8_t> inCl(tris.size(), 0);
            std::vector<int> cluster;
            std::vector<std::array<Pt, 3>> clTris;
            std::vector<Pt> clVerts;

            for (int seed : seedOrder) {
                if (consumed[static_cast<std::size_t>(seed)]) continue;
                cluster.clear();
                clTris.clear();
                clVerts.clear();
                cluster.push_back(seed);
                inCl[static_cast<std::size_t>(seed)] = 1;
                clTris.push_back(triPts[static_cast<std::size_t>(seed)]);
                for (Pt p : triPts[static_cast<std::size_t>(seed)]) clVerts.push_back(p);
                double clArea = triArea[static_cast<std::size_t>(seed)];
                Primitive bestPrim{};
                bool hasBest = false;

                while (cluster.size() < 28) {
                    // Collect unique adjacent unconsumed neighbor triangles.
                    std::vector<std::pair<double, int>> nbrCands;
                    for (int tid : cluster) {
                        for (auto const& [nb, k] : triNbrs[static_cast<std::size_t>(tid)]) {
                            if (consumed[static_cast<std::size_t>(nb)] || inCl[static_cast<std::size_t>(nb)]) continue;
                            bool dup = false;
                            for (auto const& nc : nbrCands) {
                                if (nc.second == nb) { dup = true; break; }
                            }
                            if (dup) continue;
                            std::vector<Pt> trialPts = clVerts;
                            for (Pt p : triPts[static_cast<std::size_t>(nb)]) trialPts.push_back(p);
                            auto h = convexHullCCW(trialPts);
                            double hArea = std::abs(polygonSignedArea(h));
                            double ratio = hArea / std::max(clArea + triArea[static_cast<std::size_t>(nb)], 1e-3);
                            nbrCands.push_back({ratio, nb});
                        }
                    }
                    if (nbrCands.empty()) break;
                    std::sort(nbrCands.begin(), nbrCands.end(), [](auto const& a, auto const& b) {
                        return a.first < b.first;
                    });

                    bool grew = false;
                    std::size_t const maxTries = std::min<std::size_t>(nbrCands.size(), 4);
                    for (std::size_t ci = 0; ci < maxTries; ++ci) {
                        int nb = nbrCands[ci].second;
                        clTris.push_back(triPts[static_cast<std::size_t>(nb)]);
                        std::vector<Pt> trialPts = clVerts;
                        for (Pt p : triPts[static_cast<std::size_t>(nb)]) trialPts.push_back(p);
                        auto h = convexHullCCW(trialPts);
                        double trialArea = clArea + triArea[static_cast<std::size_t>(nb)];
                        Primitive candPrim{};
                        bool ok = fitSingleConvexPrimitive(
                            h, trialArea, options.mergeParallelograms,
                            options.internalSeamBleed * 0.35,
                            toGrid, color, layer,
                            [&](std::vector<Pt> const& corners) {
                                return coverGrid->convexClusterSafe(corners, clTris, coverZ, coverId);
                            },
                            candPrim);
                        if (ok) {
                            cluster.push_back(nb);
                            inCl[static_cast<std::size_t>(nb)] = 1;
                            clVerts = std::move(trialPts);
                            clArea = trialArea;
                            bestPrim = candPrim;
                            hasBest = true;
                            grew = true;
                            break;
                        }
                        clTris.pop_back();
                    }
                    if (!grew) break;
                }

                for (int tid : cluster) inCl[static_cast<std::size_t>(tid)] = 0;
                if (hasBest && cluster.size() >= 3) {
                    out.push_back(bestPrim);
                    for (int tid : cluster) consumed[static_cast<std::size_t>(tid)] = 1;
                    int saved = static_cast<int>(cluster.size()) - 1;
                    if (bestPrim.kind == PrimitiveKind::Block) stats.parallelogramsMerged += saved;
                    else stats.triPairsCollapsed += saved;
                }
            }
        }

        // 4a0) Chordal-Axis Ribbon-Chain Skewed Block Fitter!
        //      Walks maximal degree-2 sleeve chains in the triangulation dual graph (thin strokes
        //      whose perpendicular ribbon thickness <= 16u, regardless of diagonal length!)
        //      and fits minimal skewed/rect Blocks along the ribbon's exact outer axis.
        if (tris.size() >= 3) {
            auto triRibbonWidth = [&](int ti) -> double {
                auto const& nb = triNbrs[static_cast<std::size_t>(ti)];
                if (nb.size() != 2) return 1e30;
                auto const& tr = tris[static_cast<std::size_t>(ti)];
                int tv[3] = {tr.a, tr.b, tr.c};
                double area2 = std::abs(ptCross(
                    merged[static_cast<std::size_t>(tr.b)] - merged[static_cast<std::size_t>(tr.a)],
                    merged[static_cast<std::size_t>(tr.c)] - merged[static_cast<std::size_t>(tr.a)]));
                for (int e = 0; e < 3; ++e) {
                    std::uint64_t ek = edgeKey(tv[e], tv[(e + 1) % 3]);
                    if (ek != nb[0].second && ek != nb[1].second) {
                        double outLen = ptDist(merged[static_cast<std::size_t>(tv[e])],
                                               merged[static_cast<std::size_t>(tv[(e + 1) % 3])]);
                        if (outLen > 1e-4) return area2 / outLen;
                    }
                }
                return 1e30;
            };
            auto isSleeveTri = [&](int ti) -> bool {
                if (consumed[static_cast<std::size_t>(ti)]) return false;
                auto const& nb = triNbrs[static_cast<std::size_t>(ti)];
                if (nb.size() != 2) return false;
                return triRibbonWidth(ti) <= 32.0;
            };

            std::vector<std::uint8_t> visitedSleeve(tris.size(), 0);
            double const maxRibbonTol = std::min<double>(options.quadTolerance * 1.05, 1.25);

            for (int seed = 0; seed < static_cast<int>(tris.size()); ++seed) {
                if (visitedSleeve[static_cast<std::size_t>(seed)] || !isSleeveTri(seed)) continue;

                // Walk backward to start of this degree-2 chain (or detect closed loop).
                int cur = seed;
                int prev = -1;
                bool isLoop = false;
                while (true) {
                    auto const& nb = triNbrs[static_cast<std::size_t>(cur)];
                    int next = (nb[0].first == prev) ? nb[1].first : nb[0].first;
                    if (next == seed) { isLoop = true; break; }
                    if (!isSleeveTri(next) || visitedSleeve[static_cast<std::size_t>(next)]) break;
                    prev = cur;
                    cur = next;
                }
                int startTri = cur;
                int entryNbr = -1;
                if (!isLoop) {
                    auto const& nb = triNbrs[static_cast<std::size_t>(startTri)];
                    if (!isSleeveTri(nb[0].first) || visitedSleeve[static_cast<std::size_t>(nb[0].first)]) {
                        entryNbr = nb[0].first;
                    } else {
                        entryNbr = nb[1].first;
                    }
                } else {
                    entryNbr = triNbrs[static_cast<std::size_t>(startTri)][0].first;
                }

                // Walk forward collecting ordered sleeve triangles and their m+1 cross-section edges!
                std::vector<int> chainTris;
                std::vector<std::pair<int, int>> crossEdges; // (L_k, R_k) consistently oriented!
                auto edgeVertsOf = [&](int tA, int tB) -> std::pair<int, int> {
                    for (auto const& [n, k] : triNbrs[static_cast<std::size_t>(tA)]) {
                        if (n == tB) {
                            return {static_cast<int>(k >> 32), static_cast<int>(k & 0xffffffffu)};
                        }
                    }
                    return {-1, -1};
                };

                auto e0 = edgeVertsOf(startTri, entryNbr);
                if (e0.first < 0) { visitedSleeve[static_cast<std::size_t>(startTri)] = 1; continue; }
                int third0 = oppVert(tris[static_cast<std::size_t>(startTri)], e0.first, e0.second);
                if (ptCross(merged[static_cast<std::size_t>(e0.second)] - merged[static_cast<std::size_t>(e0.first)],
                            merged[static_cast<std::size_t>(third0)] - merged[static_cast<std::size_t>(e0.first)]) < 0.0) {
                    std::swap(e0.first, e0.second);
                }
                crossEdges.push_back(e0);

                cur = startTri;
                prev = entryNbr;
                int exitNbr = -1;
                while (true) {
                    if (visitedSleeve[static_cast<std::size_t>(cur)]) break;
                    visitedSleeve[static_cast<std::size_t>(cur)] = 1;
                    chainTris.push_back(cur);
                    auto const& nb = triNbrs[static_cast<std::size_t>(cur)];
                    int next = (nb[0].first == prev) ? nb[1].first : nb[0].first;
                    auto ek = edgeVertsOf(cur, next);
                    if (ek.first < 0) break;
                    auto prevE = crossEdges.back();
                    if (ek.first == prevE.first || ek.second == prevE.second) {
                        crossEdges.push_back(ek);
                    } else {
                        crossEdges.push_back({ek.second, ek.first});
                    }
                    if (!isSleeveTri(next) || visitedSleeve[static_cast<std::size_t>(next)]) {
                        exitNbr = next;
                        break;
                    }
                    prev = cur;
                    cur = next;
                }

                // Absorb degree-1 end-cap tip triangles at either end of open sleeve chains
                // so tapered stroke tips can collapse directly into 1 tapered Triangle or Block!
                if (!isLoop && crossEdges.size() == chainTris.size() + 1) {
                    if (entryNbr >= 0 && !consumed[static_cast<std::size_t>(entryNbr)] &&
                        !visitedSleeve[static_cast<std::size_t>(entryNbr)] &&
                        triNbrs[static_cast<std::size_t>(entryNbr)].size() == 1) {
                        int tip = oppVert(tris[static_cast<std::size_t>(entryNbr)],
                                          crossEdges.front().first, crossEdges.front().second);
                        if (tip >= 0) {
                            visitedSleeve[static_cast<std::size_t>(entryNbr)] = 1;
                            chainTris.insert(chainTris.begin(), entryNbr);
                            crossEdges.insert(crossEdges.begin(), {tip, tip});
                        }
                    }
                    if (exitNbr >= 0 && exitNbr != entryNbr &&
                        !consumed[static_cast<std::size_t>(exitNbr)] &&
                        !visitedSleeve[static_cast<std::size_t>(exitNbr)] &&
                        triNbrs[static_cast<std::size_t>(exitNbr)].size() == 1) {
                        int tip = oppVert(tris[static_cast<std::size_t>(exitNbr)],
                                          crossEdges.back().first, crossEdges.back().second);
                        if (tip >= 0) {
                            visitedSleeve[static_cast<std::size_t>(exitNbr)] = 1;
                            chainTris.push_back(exitNbr);
                            crossEdges.push_back({tip, tip});
                        }
                    }
                }

                std::size_t const m = chainTris.size();
                if (m < 2 || crossEdges.size() != m + 1) continue;

                // Try fitting a single skewed or rectangular Block to sub-chain [lo .. hi) (hi - lo >= 2).
                auto fitSubChain = [&](std::size_t lo, std::size_t hi, Primitive& outPrim) -> bool {
                    if (hi - lo < 2) return false;
                    Pt L0 = merged[static_cast<std::size_t>(crossEdges[lo].first)];
                    Pt R0 = merged[static_cast<std::size_t>(crossEdges[lo].second)];
                    Pt L1 = merged[static_cast<std::size_t>(crossEdges[hi].first)];
                    Pt R1 = merged[static_cast<std::size_t>(crossEdges[hi].second)];

                    // Collect unique boundary vertices of this sub-chain on Left and Right sides.
                    std::vector<Pt> leftPts, rightPts, allPts;
                    leftPts.reserve(hi - lo + 1);
                    rightPts.reserve(hi - lo + 1);
                    allPts.reserve((hi - lo + 1) * 2);
                    int lastL = -1, lastR = -1;
                    for (std::size_t k = lo; k <= hi; ++k) {
                        int li = crossEdges[k].first, ri = crossEdges[k].second;
                        if (li != lastL) {
                            leftPts.push_back(merged[static_cast<std::size_t>(li)]);
                            allPts.push_back(leftPts.back());
                            lastL = li;
                        }
                        if (ri != lastR) {
                            rightPts.push_back(merged[static_cast<std::size_t>(ri)]);
                            allPts.push_back(rightPts.back());
                            lastR = ri;
                        }
                    }
                    if (leftPts.empty() || rightPts.empty() || allPts.size() < 4) return false;

                    // Compute true ribbon axis from the actual outer boundary vectors (immune to slanted diagonals!).
                    Pt dL = leftPts.back() - leftPts.front();
                    Pt dR = rightPts.back() - rightPts.front();
                    Pt axis = dL + dR;
                    double axisLen = std::hypot(axis.x, axis.y);
                    if (axisLen < 1.5) {
                        axis = (L1 + R1) * 0.5 - (L0 + R0) * 0.5;
                        axisLen = std::hypot(axis.x, axis.y);
                    }
                    if (axisLen < 1.5) return false;
                    Pt uBase = axis * (1.0 / axisLen);
                    Pt nBase{-uBase.y, uBase.x};

                    // Verify both outer boundaries stay flat within maxRibbonTol along uBase!
                    double lMin = 1e30, lMax = -1e30, rMin = 1e30, rMax = -1e30;
                    for (Pt p : leftPts) {
                        double v = ptDot(p, nBase);
                        lMin = std::min(lMin, v); lMax = std::max(lMax, v);
                    }
                    for (Pt p : rightPts) {
                        double v = ptDot(p, nBase);
                        rMin = std::min(rMin, v); rMax = std::max(rMax, v);
                    }
                    double devL = 0.5 * (lMax - lMin);
                    double devR = 0.5 * (rMax - rMin);

                    auto stripHull = convexHullCCW(allPts);
                    if (stripHull.size() < 3) return false;

                    // If the ribbon tapers smoothly (straight converging left & right sides!),
                    // try fitting 1 SINGLE TRIANGLE instead of failing the parallel-sides check!
                    if (std::max(devL, devR) > maxRibbonTol) {
                        if (leftPts.size() >= 2 && rightPts.size() >= 2 && (hi - lo) >= 2) {
                            Pt la = leftPts.front(), lb = leftPts.back();
                            Pt ra = rightPts.front(), rb = rightPts.back();
                            double maxSideErr = 0.0;
                            for (Pt p : leftPts) maxSideErr = std::max(maxSideErr, std::sqrt(pointToSegmentDistSq(p, la, lb)));
                            for (Pt p : rightPts) maxSideErr = std::max(maxSideErr, std::sqrt(pointToSegmentDistSq(p, ra, rb)));
                            if (maxSideErr <= maxRibbonTol) {
                                Pt d1 = lb - la, d2 = rb - ra;
                                double den = ptCross(d1, d2);
                                if (std::abs(den) > 1e-4) {
                                    double t = ptCross(ra - la, d2) / den;
                                    Pt apex = la + d1 * t;
                                    // Pick wider base (start vs end) opposite the apex.
                                    double dStart = ptDist(la, ra), dEnd = ptDist(lb, rb);
                                    Pt b0 = (dStart >= dEnd) ? la : lb;
                                    Pt b1 = (dStart >= dEnd) ? ra : rb;
                                    if (ptCross(b1 - b0, apex - b0) < 0.0) std::swap(b0, b1);
                                    double triArea = 0.5 * ptCross(b1 - b0, apex - b0);
                                    double hullArea = std::abs(polygonSignedArea(stripHull));
                                    if (triArea >= 1.0 && triArea <= hullArea * 1.48 &&
                                        triangleBestSkewAbs(b0, b1, apex) <= 73.5) {
                                        // Verify all points lie inside (with small tolerance) and triangle edges fit ribbon!
                                        bool coversPts = true;
                                        for (Pt p : allPts) {
                                            double d = std::min({
                                                pointToSegmentDistSq(p, b0, b1),
                                                pointToSegmentDistSq(p, b1, apex),
                                                pointToSegmentDistSq(p, apex, b0)
                                            });
                                            if (!pointInTri(p, b0, b1, apex) && d > maxRibbonTol * maxRibbonTol) {
                                                coversPts = false;
                                                break;
                                            }
                                        }
                                        if (coversPts) {
                                            // Check triangle boundary stays within maxRibbonTol of stripHull or cover-safe.
                                            double const maxDevSq = (maxRibbonTol * 1.05) * (maxRibbonTol * 1.05);
                                            BBox const hBox = polyBBox(stripHull);
                                            auto triEdgeFits = [&](Pt u, Pt v) -> bool {
                                                int steps = std::max(3, static_cast<int>(std::ceil(ptDist(u, v) * 0.7)));
                                                for (int s = 0; s <= steps; ++s) {
                                                    Pt p = u + (v - u) * (static_cast<double>(s) / steps);
                                                    if (p.x < -0.5 || p.y < -0.5 || p.x > coverGrid->normW + 0.5 || p.y > coverGrid->normH + 0.5) return false;
                                                    if (hBox.contains(p) && pointInPolygon(p, stripHull)) continue;
                                                    double bestD = 1e30;
                                                    for (std::size_t ei = 0; ei < stripHull.size(); ++ei) {
                                                        bestD = std::min(bestD, pointToSegmentDistSq(p, stripHull[ei], stripHull[(ei + 1) % stripHull.size()]));
                                                    }
                                                    if (bestD <= maxDevSq) continue;
                                                    if (coverGrid && coverGrid->valid() && coverGrid->pointRawSafe(p, coverZ, coverId)) continue;
                                                    return false;
                                                }
                                                return true;
                                            };
                                            if (!coverGrid || (triEdgeFits(b0, b1) && triEdgeFits(b1, apex) && triEdgeFits(apex, b0))) {
                                                std::vector<Primitive> tmp;
                                                emitSingleTriangle(tmp, b0, b1, apex, toGrid, color, layer);
                                                if (tmp.size() == 1) {
                                                    outPrim = tmp.front();
                                                    return true;
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                        return false;
                    }

                    double lSide = 0.5 * (lMin + lMax);
                    double rSide = 0.5 * (rMin + rMax);
                    double bh = std::abs(rSide - lSide);
                    if (bh < 0.7 || bh > 32.0) return false;

                    // Evaluate candidate v-axes: average end-cap, start cap, end cap, and perpendicular!
                    double signN = (rSide >= lSide) ? 1.0 : -1.0;
                    Pt vNorm = nBase * signN;
                    std::vector<Pt> vCands;
                    Pt eStart = R0 - L0;
                    Pt eEnd = R1 - L1;
                    double lStart = std::hypot(eStart.x, eStart.y);
                    double lEnd = std::hypot(eEnd.x, eEnd.y);
                    if (lStart > 0.5 && lEnd > 0.5) {
                        Pt cv = eStart * (1.0 / lStart) + eEnd * (1.0 / lEnd);
                        double cl = std::hypot(cv.x, cv.y);
                        if (cl > 0.25) {
                            cv = cv * (1.0 / cl);
                            if (ptDot(cv, vNorm) > 0.40) vCands.push_back(cv);
                        }
                    }
                    if (lStart > 0.5) {
                        Pt cs = eStart * (1.0 / lStart);
                        if (ptDot(cs, vNorm) > 0.40) vCands.push_back(cs);
                    }
                    if (lEnd > 0.5) {
                        Pt ce = eEnd * (1.0 / lEnd);
                        if (ptDot(ce, vNorm) > 0.40) vCands.push_back(ce);
                    }
                    vCands.push_back(vNorm);

                    double bestArea = 1e30;
                    bool found = false;
                    for (Pt vAxis : vCands) {
                        Pt uAxis = uBase;
                        if (ptCross(uAxis, vAxis) < 0.0) uAxis = uAxis * -1.0;
                        double xa = std::atan2(uAxis.y, uAxis.x);
                        double ya = std::atan2(vAxis.y, vAxis.x);
                        double delta = normalizePositiveAngle(ya - xa);
                        double skewDeg = delta * 180.0 / kPiD - 90.0;
                        if (std::abs(skewDeg) > 68.0) continue;
                        double bDet = ptCross(uAxis, vAxis);
                        if (std::abs(bDet) < 0.30) continue;

                        double minCu = 1e30, maxCu = -1e30, minCv = 1e30, maxCv = -1e30;
                        for (Pt p : allPts) {
                            double cu = ptCross(p, vAxis) / bDet;
                            double cv = ptCross(uAxis, p) / bDet;
                            minCu = std::min(minCu, cu); maxCu = std::max(maxCu, cu);
                            minCv = std::min(minCv, cv); maxCv = std::max(maxCv, cv);
                        }
                        double bw = maxCu - minCu;
                        double bv = maxCv - minCv;
                        if (bw < 1.2 || bv < 0.7) continue;
                        double area = bw * bv * std::abs(bDet);
                        if (area >= bestArea) continue;

                        double midCu = 0.5 * (minCu + maxCu);
                        double midCv = 0.5 * (minCv + maxCv);
                        Pt ctr = uAxis * midCu + vAxis * midCv;
                        Pt hu = uAxis * (bw * 0.5);
                        Pt hv = vAxis * (bv * 0.5);
                        std::vector<Pt> box{ctr - hu - hv, ctr + hu - hv, ctr + hu + hv, ctr - hu + hv};
                        if (polygonSignedArea(box) < 0.0) std::swap(box[1], box[3]);

                        if (coverGrid && !coverGrid->ribbonBoxFits(box, stripHull, maxRibbonTol * 1.05, coverZ, coverId)) {
                            continue;
                        }
                        bestArea = area;
                        outPrim = Primitive{
                            static_cast<float>(ctr.x * toGrid),
                            static_cast<float>(ctr.y * toGrid),
                            static_cast<float>((bw + options.internalSeamBleed * 0.45) * toGrid),
                            static_cast<float>((bv + options.internalSeamBleed * 0.20) * toGrid),
                            static_cast<float>(xa * 180.0 / kPiD),
                            color,
                            PrimitiveKind::Block,
                            layer,
                            0
                        };
                        outPrim.skew = static_cast<float>(skewDeg);
                        found = true;
                    }
                    return found;
                };

                // Allium-inspired local-width enclosing OBB Stroke Block fitter for curved ribbon spans
                // [lo .. hi) (hi - lo >= 3). Guarantees 100% coverage of all triangles in [lo..hi) with
                // zero gaps and strictly verified sub-pixel boundary safety on coverGrid!
                double const strokeExpTol = std::min<double>(options.quadTolerance * 1.05, 1.20);
                auto fitStrokeBlock = [&](std::size_t lo, std::size_t hi, Primitive& outPrim) -> bool {
                    if (!coverGrid || !coverGrid->valid() || hi - lo < 3) return false;
                    Pt c0 = (merged[static_cast<std::size_t>(crossEdges[lo].first)] +
                             merged[static_cast<std::size_t>(crossEdges[lo].second)]) * 0.5;
                    Pt c1 = (merged[static_cast<std::size_t>(crossEdges[hi].first)] +
                             merged[static_cast<std::size_t>(crossEdges[hi].second)]) * 0.5;
                    Pt dir = c1 - c0;
                    double len = std::hypot(dir.x, dir.y);
                    if (len < 1.5) return false;
                    Pt uHat = dir * (1.0 / len);
                    Pt nHat{-uHat.y, uHat.x};

                    std::vector<std::array<Pt, 3>> subTris;
                    subTris.reserve(hi - lo);
                    double minU = 1e30, maxU = -1e30, minV = 1e30, maxV = -1e30;
                    double subArea = 0.0;
                    for (std::size_t k = lo; k < hi; ++k) {
                        auto const& tr = tris[static_cast<std::size_t>(chainTris[k])];
                        Pt a = merged[static_cast<std::size_t>(tr.a)];
                        Pt b = merged[static_cast<std::size_t>(tr.b)];
                        Pt c = merged[static_cast<std::size_t>(tr.c)];
                        if (ptCross(b - a, c - a) < 0.0) std::swap(b, c);
                        subTris.push_back({a, b, c});
                        subArea += 0.5 * std::abs(ptCross(b - a, c - a));
                        for (Pt p : {a, b, c}) {
                            double pu = ptDot(p, uHat), pv = ptDot(p, nHat);
                            minU = std::min(minU, pu); maxU = std::max(maxU, pu);
                            minV = std::min(minV, pv); maxV = std::max(maxV, pv);
                        }
                    }
                    double bw = maxU - minU, bh = maxV - minV;
                    if (bw < 0.5 || bh < 0.5 || bw * bh > std::max(subArea * 2.4, 36.0)) return false;
                    Pt ctr = uHat * (0.5 * (minU + maxU)) + nHat * (0.5 * (minV + maxV));
                    Pt hu = uHat * (bw * 0.5), hv = nHat * (bh * 0.5);
                    std::vector<Pt> box{ctr - hu - hv, ctr + hu - hv, ctr + hu + hv, ctr - hu + hv};
                    if (polygonSignedArea(box) < 0.0) std::swap(box[1], box[3]);
                    if (!coverGrid->convexClusterSafe(box, subTris, coverZ, coverId, strokeExpTol)) return false;
                    outPrim = Primitive{
                        static_cast<float>(ctr.x * toGrid),
                        static_cast<float>(ctr.y * toGrid),
                        static_cast<float>((bw + options.internalSeamBleed * 0.35) * toGrid),
                        static_cast<float>((bh + options.internalSeamBleed * 0.20) * toGrid),
                        static_cast<float>(std::atan2(uHat.y, uHat.x) * 180.0 / kPiD),
                        color, PrimitiveKind::Block, layer, 0
                    };
                    return true;
                };

                // Exact Dynamic Programming over the sleeve chain [0..m] to find the global minimum
                // object count combining straight Blocks, tapered Triangles, and curved stroke Blocks!
                struct DpStep {
                    int cost = 1000000;
                    int prev = -1;
                    bool isPrim = false;
                    Primitive prim{};
                };
                std::vector<DpStep> dp(m + 1);
                dp[0].cost = 0;
                for (std::size_t i = 0; i < m; ++i) {
                    if (dp[i].cost >= 1000000) continue;
                    // Option 0: leave triangle i unconsumed for later exact matching / emission (cost +1).
                    if (dp[i].cost + 1 < dp[i + 1].cost) {
                        dp[i + 1] = {dp[i].cost + 1, static_cast<int>(i), false, {}};
                    }
                    // Option 1: collapse sub-chain [i .. i + span) into 1 primitive (cost +1).
                    std::size_t const maxSpan = std::min<std::size_t>(m - i, 20);
                    for (std::size_t span = maxSpan; span >= 2; --span) {
                        std::size_t const j = i + span;
                        if (dp[i].cost + 1 >= dp[j].cost) continue;
                        Primitive cand{};
                        bool ok = fitSubChain(i, j, cand);
                        if (!ok && span >= 3) ok = fitStrokeBlock(i, j, cand);
                        if (ok) {
                            dp[j] = {dp[i].cost + 1, static_cast<int>(i), true, cand};
                            // Once the longest span from i achieves dp[i]+1 at j, shorter spans can
                            // still unlock better transitions at earlier indices, so keep scanning.
                        }
                    }
                }

                // Backtrack optimal segmentation and commit only collapsed spans (span >= 2)!
                if (dp[m].cost < static_cast<int>(m)) {
                    int curIdx = static_cast<int>(m);
                    while (curIdx > 0) {
                        auto const& st = dp[static_cast<std::size_t>(curIdx)];
                        if (st.prev < 0) break;
                        if (st.isPrim) {
                            out.push_back(st.prim);
                            for (int k = st.prev; k < curIdx; ++k) {
                                consumed[static_cast<std::size_t>(chainTris[static_cast<std::size_t>(k)])] = 1;
                            }
                            int saved = (curIdx - st.prev) - 1;
                            if (st.prim.kind == PrimitiveKind::Block) stats.parallelogramsMerged += saved;
                            else stats.triPairsCollapsed += saved;
                        }
                        curIdx = st.prev;
                    }
                }
            }
        }

        // 4a-sub) Sub-pixel Multi-Triangle Cluster Collapsing (3..20 triangles -> 1 Block,
        //         Skewed Parallelogram, Enclosing Triangle, or Fitted Circle/Ellipse)!
        //         Allows up to ~0.14px exposed deviation (smaller than quadTolerance, strictly tighter
        //         on void silhouettes) while overlapping freely inside rawId==myId and rawZ>myZ.
        if (coverGrid && coverGrid->valid() && tris.size() >= 3) {
            double const subExpTol = std::min<double>(options.quadTolerance * 0.92, 1.05);
            std::vector<double> triArea(tris.size(), 0.0);
            std::vector<std::array<Pt, 3>> triPts(tris.size());
            std::size_t remainCount = 0;
            for (std::size_t ti = 0; ti < tris.size(); ++ti) {
                if (!consumed[ti]) ++remainCount;
                Pt a = merged[static_cast<std::size_t>(tris[ti].a)];
                Pt b = merged[static_cast<std::size_t>(tris[ti].b)];
                Pt c = merged[static_cast<std::size_t>(tris[ti].c)];
                if (ptCross(b - a, c - a) < 0.0) std::swap(b, c);
                triPts[ti] = {a, b, c};
                triArea[ti] = 0.5 * std::abs(ptCross(b - a, c - a));
            }
            if (remainCount >= 3) {
                std::vector<int> seedOrder;
                seedOrder.reserve(remainCount);
                for (int ti = 0; ti < static_cast<int>(tris.size()); ++ti) {
                    if (!consumed[static_cast<std::size_t>(ti)]) seedOrder.push_back(ti);
                }
                std::sort(seedOrder.begin(), seedOrder.end(), [&](int a, int b) {
                    return triArea[static_cast<std::size_t>(a)] > triArea[static_cast<std::size_t>(b)];
                });

                auto tryFitClusterEllipse = [&](
                    std::vector<Pt> const& hull,
                    std::vector<std::array<Pt, 3>> const& clTris,
                    double clArea,
                    Primitive& outPrim
                ) -> bool {
                    if (!options.detectEllipses || hull.size() < 5 || clTris.size() < 4) return false;
                    // Try exact moment-based ellipse fit on the cluster hull (supports rotated ellipses!).
                    if (auto ell = tryFitEllipse(hull, std::max<double>(options.ellipseTolerance, subExpTol * 1.6), 5)) {
                        double ellArea = kPiD * ell->rx * ell->ry;
                        if (ellArea <= std::max(clArea * 2.2, 48.0) &&
                            coverGrid->ellipseClusterSafe(
                                ell->center, ell->rx, ell->ry, ell->angleRad,
                                clTris, coverZ, coverId, subExpTol)) {
                            outPrim = Primitive{
                                static_cast<float>(ell->center.x * toGrid),
                                static_cast<float>(ell->center.y * toGrid),
                                static_cast<float>(ell->rx * 2.0 * toGrid),
                                static_cast<float>(ell->ry * 2.0 * toGrid),
                                static_cast<float>(ell->angleRad * 180.0 / kPiD),
                                color, PrimitiveKind::Circle, layer, 0
                            };
                            return true;
                        }
                    }
                    // Also try Kasa circle fit on outer (exposed) hull vertices for partial curved lobes!
                    std::vector<Pt> expPts;
                    expPts.reserve(hull.size());
                    for (std::size_t hi = 0; hi < hull.size(); ++hi) {
                        Pt prev = hull[(hi + hull.size() - 1) % hull.size()];
                        Pt cur = hull[hi];
                        Pt next = hull[(hi + 1) % hull.size()];
                        Pt tang = next - prev;
                        double tl = std::hypot(tang.x, tang.y);
                        if (tl < 1e-5) continue;
                        Pt outN{tang.y / tl, -tang.x / tl};
                        if (!coverGrid->pointRawSafe(cur + outN * 2.0, coverZ, coverId)) {
                            expPts.push_back(cur);
                        }
                    }
                    if (expPts.size() >= 4) {
                        double sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0, sz = 0, sxz = 0, syz = 0;
                        double nExp = static_cast<double>(expPts.size());
                        for (Pt p : expPts) {
                            double z = p.x * p.x + p.y * p.y;
                            sx += p.x; sy += p.y;
                            sxx += p.x * p.x; syy += p.y * p.y; sxy += p.x * p.y;
                            sz += z; sxz += p.x * z; syz += p.y * z;
                        }
                        double A = nExp * sxx - sx * sx;
                        double B = nExp * sxy - sx * sy;
                        double C = nExp * syy - sy * sy;
                        double D = 0.5 * (nExp * sxz - sx * sz);
                        double E = 0.5 * (nExp * syz - sy * sz);
                        double det = A * C - B * B;
                        if (std::abs(det) > 1e-4) {
                            double cx = (D * C - B * E) / det;
                            double cy = (A * E - B * D) / det;
                            double rSum = 0.0;
                            for (Pt p : expPts) rSum += std::hypot(p.x - cx, p.y - cy);
                            double r = rSum / nExp;
                            if (r >= 3.0 && r <= 400.0 && kPiD * r * r <= std::max(clArea * 3.2, 64.0)) {
                                double maxArcErr = 0.0;
                                for (Pt p : expPts) maxArcErr = std::max(maxArcErr, std::abs(std::hypot(p.x - cx, p.y - cy) - r));
                                bool coversAll = true;
                                for (Pt p : hull) {
                                    if (std::hypot(p.x - cx, p.y - cy) > r + subExpTol) { coversAll = false; break; }
                                }
                                if (maxArcErr <= std::max(subExpTol * 1.4, 0.04 * r) && coversAll &&
                                    coverGrid->ellipseClusterSafe({cx, cy}, r, r, 0.0, clTris, coverZ, coverId, subExpTol)) {
                                    outPrim = Primitive{
                                        static_cast<float>(cx * toGrid),
                                        static_cast<float>(cy * toGrid),
                                        static_cast<float>(r * 2.0 * toGrid),
                                        static_cast<float>(r * 2.0 * toGrid),
                                        0.f, color, PrimitiveKind::Circle, layer, 0
                                    };
                                    return true;
                                }
                            }
                        }
                    }
                    return false;
                };

                // 4a-hm) Hertel-Mehlhorn Convex Partition + Convex Ellipse + 2-Primitive Bisection!
                //        Merges unconsumed adjacent triangles into maximal convex polygons directly
                //        (so curved 5..16-gon lobes don't stall at size==2!), then collapses each
                //        convex m-gon into 1 Circle/Ellipse, 1 Block/Triangle, OR 2 overlapping
                //        primitives via chord bisection (replacing 4..10 triangles with 2 objects!).
                {
                    struct ConvPiece {
                        std::vector<int> verts; // CCW vertex indices into `merged`
                        std::vector<int> tids;
                    };
                    std::vector<std::uint8_t> hmUsed(tris.size(), 0);
                    std::vector<ConvPiece> pieces;
                    auto isConvexVerts = [&](std::vector<int> const& v) -> bool {
                        std::size_t const vn = v.size();
                        if (vn < 3) return false;
                        for (std::size_t i = 0; i < vn; ++i) {
                            Pt a = merged[static_cast<std::size_t>(v[i])];
                            Pt b = merged[static_cast<std::size_t>(v[(i + 1) % vn])];
                            Pt c = merged[static_cast<std::size_t>(v[(i + 2) % vn])];
                            if (ptCross(b - a, c - b) <= 1e-4) return false;
                        }
                        return true;
                    };
                    for (int seed : seedOrder) {
                        if (consumed[static_cast<std::size_t>(seed)] || hmUsed[static_cast<std::size_t>(seed)]) continue;
                        auto const& st = tris[static_cast<std::size_t>(seed)];
                        std::vector<int> polyV{st.a, st.b, st.c};
                        if (ptCross(merged[static_cast<std::size_t>(st.b)] - merged[static_cast<std::size_t>(st.a)],
                                    merged[static_cast<std::size_t>(st.c)] - merged[static_cast<std::size_t>(st.a)]) < 0.0) {
                            std::swap(polyV[1], polyV[2]);
                        }
                        ConvPiece cp{std::move(polyV), {seed}};
                        hmUsed[static_cast<std::size_t>(seed)] = 1;

                        bool mergedAny = true;
                        while (mergedAny && cp.tids.size() < 24) {
                            mergedAny = false;
                            std::size_t const vn = cp.verts.size();
                            for (std::size_t ei = 0; ei < vn; ++ei) {
                                int u = cp.verts[ei];
                                int v = cp.verts[(ei + 1) % vn];
                                auto it = adj.find(edgeKey(u, v));
                                if (it == adj.end() || it->second.second < 0) continue;
                                int nb = -1;
                                for (int cand : {it->second.first, it->second.second}) {
                                    if (!consumed[static_cast<std::size_t>(cand)] && !hmUsed[static_cast<std::size_t>(cand)]) {
                                        nb = cand;
                                        break;
                                    }
                                }
                                if (nb < 0) continue;
                                int w = oppVert(tris[static_cast<std::size_t>(nb)], u, v);
                                // Check if inserting w between u and v keeps cp.verts strictly convex!
                                Pt pu = merged[static_cast<std::size_t>(u)];
                                Pt pv = merged[static_cast<std::size_t>(v)];
                                Pt pw = merged[static_cast<std::size_t>(w)];
                                Pt pPrev = merged[static_cast<std::size_t>(cp.verts[(ei + vn - 1) % vn])];
                                Pt pNext = merged[static_cast<std::size_t>(cp.verts[(ei + 2) % vn])];
                                if (ptCross(pu - pPrev, pw - pu) <= 1e-4 ||
                                    ptCross(pw - pu, pv - pw) <= 1e-4 ||
                                    ptCross(pv - pw, pNext - pv) <= 1e-4) {
                                    continue;
                                }
                                std::vector<int> trial = cp.verts;
                                trial.insert(trial.begin() + static_cast<std::ptrdiff_t>(ei + 1), w);
                                if (!isConvexVerts(trial)) continue;
                                cp.verts = std::move(trial);
                                cp.tids.push_back(nb);
                                hmUsed[static_cast<std::size_t>(nb)] = 1;
                                mergedAny = true;
                                break;
                            }
                        }
                        if (cp.tids.size() >= 3) pieces.push_back(std::move(cp));
                    }

                    for (auto const& cp : pieces) {
                        std::vector<Pt> hull;
                        hull.reserve(cp.verts.size());
                        for (int vi : cp.verts) hull.push_back(merged[static_cast<std::size_t>(vi)]);
                        std::vector<std::array<Pt, 3>> cpTris;
                        cpTris.reserve(cp.tids.size());
                        double cpArea = 0.0;
                        for (int tid : cp.tids) {
                            cpTris.push_back(triPts[static_cast<std::size_t>(tid)]);
                            cpArea += triArea[static_cast<std::size_t>(tid)];
                        }

                        // (1) Try 1 Circle / Rotated Ellipse for curved convex lobes (>= 4 tris)!
                        Primitive prim1{};
                        if (cp.tids.size() >= 4 && tryFitClusterEllipse(hull, cpTris, cpArea, prim1)) {
                            out.push_back(prim1);
                            for (int tid : cp.tids) consumed[static_cast<std::size_t>(tid)] = 1;
                            ++stats.ellipsesFitted;
                            continue;
                        }
                        // (2) Try 1 Block / Skewed Parallelogram / Triangle!
                        if (fitSingleConvexPrimitive(
                                hull, cpArea, options.mergeParallelograms,
                                options.internalSeamBleed * 0.30,
                                toGrid, color, layer,
                                [&](std::vector<Pt> const& corners) {
                                    return coverGrid->convexClusterSafe(corners, cpTris, coverZ, coverId, subExpTol);
                                },
                                prim1)) {
                            out.push_back(prim1);
                            for (int tid : cp.tids) consumed[static_cast<std::size_t>(tid)] = 1;
                            int saved = static_cast<int>(cp.tids.size()) - 1;
                            if (prim1.kind == PrimitiveKind::Block) stats.parallelogramsMerged += saved;
                            else stats.triPairsCollapsed += saved;
                            continue;
                        }
                        // (3) For convex m-gons with >= 4 triangles (m >= 6): try 2-Primitive Bisection!
                        //     Splits C into two convex halves H1 & H2 along a chord; both halves
                        //     overlap freely across the split chord inside rawId==myId -> 4..10 tris -> 2 objs!
                        std::size_t const vn = hull.size();
                        if (cp.tids.size() >= 4 && vn >= 6) {
                            bool bisected = false;
                            std::size_t const step = std::max<std::size_t>(1, vn / 4);
                            for (std::size_t i = 0; i < vn / 2 && !bisected; i += step) {
                                std::size_t const j = (i + vn / 2) % vn;
                                std::vector<Pt> h1, h2;
                                for (std::size_t k = i;; k = (k + 1) % vn) {
                                    h1.push_back(hull[k]);
                                    if (k == j) break;
                                }
                                for (std::size_t k = j;; k = (k + 1) % vn) {
                                    h2.push_back(hull[k]);
                                    if (k == i) break;
                                }
                                if (h1.size() < 3 || h2.size() < 3) continue;
                                auto fanTris = [](std::vector<Pt> const& poly) {
                                    std::vector<std::array<Pt, 3>> ft;
                                    for (std::size_t k = 1; k + 1 < poly.size(); ++k) {
                                        Pt a = poly[0], b = poly[k], c = poly[k + 1];
                                        if (ptCross(b - a, c - a) < 0.0) std::swap(b, c);
                                        ft.push_back({a, b, c});
                                    }
                                    return ft;
                                };
                                auto ft1 = fanTris(h1);
                                auto ft2 = fanTris(h2);
                                double a1 = std::abs(polygonSignedArea(h1));
                                double a2 = std::abs(polygonSignedArea(h2));
                                Primitive p1{}, p2{};
                                if (fitSingleConvexPrimitive(
                                        h1, a1, options.mergeParallelograms,
                                        options.internalSeamBleed * 0.30,
                                        toGrid, color, layer,
                                        [&](std::vector<Pt> const& corners) {
                                            return coverGrid->convexClusterSafe(corners, ft1, coverZ, coverId, subExpTol);
                                        },
                                        p1) &&
                                    fitSingleConvexPrimitive(
                                        h2, a2, options.mergeParallelograms,
                                        options.internalSeamBleed * 0.30,
                                        toGrid, color, layer,
                                        [&](std::vector<Pt> const& corners) {
                                            return coverGrid->convexClusterSafe(corners, ft2, coverZ, coverId, subExpTol);
                                        },
                                        p2)) {
                                    out.push_back(p1);
                                    out.push_back(p2);
                                    for (int tid : cp.tids) consumed[static_cast<std::size_t>(tid)] = 1;
                                    stats.parallelogramsMerged += static_cast<int>(cp.tids.size()) - 2;
                                    bisected = true;
                                }
                            }
                        }
                    }
                }

                std::vector<std::uint8_t> inCl(tris.size(), 0);
                std::vector<int> cluster;
                std::vector<std::array<Pt, 3>> clTris;
                std::vector<Pt> clVerts;

                for (int seed : seedOrder) {
                    if (consumed[static_cast<std::size_t>(seed)]) continue;
                    cluster.clear();
                    clTris.clear();
                    clVerts.clear();
                    cluster.push_back(seed);
                    inCl[static_cast<std::size_t>(seed)] = 1;
                    clTris.push_back(triPts[static_cast<std::size_t>(seed)]);
                    for (Pt p : triPts[static_cast<std::size_t>(seed)]) clVerts.push_back(p);
                    double clArea = triArea[static_cast<std::size_t>(seed)];
                    Primitive bestPrim{};
                    bool hasBest = false;

                    while (cluster.size() < 20) {
                        std::vector<std::pair<double, int>> nbrCands;
                        for (int tid : cluster) {
                            for (auto const& [nb, k] : triNbrs[static_cast<std::size_t>(tid)]) {
                                if (consumed[static_cast<std::size_t>(nb)] || inCl[static_cast<std::size_t>(nb)]) continue;
                                bool dup = false;
                                for (auto const& nc : nbrCands) {
                                    if (nc.second == nb) { dup = true; break; }
                                }
                                if (dup) continue;
                                std::vector<Pt> trialPts = clVerts;
                                for (Pt p : triPts[static_cast<std::size_t>(nb)]) trialPts.push_back(p);
                                auto h = convexHullCCW(trialPts);
                                double hArea = std::abs(polygonSignedArea(h));
                                double ratio = hArea / std::max(clArea + triArea[static_cast<std::size_t>(nb)], 1e-3);
                                nbrCands.push_back({ratio, nb});
                            }
                        }
                        if (nbrCands.empty()) break;
                        std::sort(nbrCands.begin(), nbrCands.end(), [](auto const& a, auto const& b) {
                            return a.first < b.first;
                        });

                        bool grew = false;
                        std::size_t const maxTries = std::min<std::size_t>(nbrCands.size(), 3);
                        for (std::size_t ci = 0; ci < maxTries; ++ci) {
                            int nb = nbrCands[ci].second;
                            clTris.push_back(triPts[static_cast<std::size_t>(nb)]);
                            std::vector<Pt> trialPts = clVerts;
                            for (Pt p : triPts[static_cast<std::size_t>(nb)]) trialPts.push_back(p);
                            auto h = convexHullCCW(trialPts);
                            double trialArea = clArea + triArea[static_cast<std::size_t>(nb)];
                            Primitive candPrim{};
                            bool ok = fitSingleConvexPrimitive(
                                h, trialArea, options.mergeParallelograms,
                                options.internalSeamBleed * 0.30,
                                toGrid, color, layer,
                                [&](std::vector<Pt> const& corners) {
                                    return coverGrid->convexClusterSafe(corners, clTris, coverZ, coverId, subExpTol);
                                },
                                candPrim);
                            if (!ok && clTris.size() >= 4) {
                                ok = tryFitClusterEllipse(h, clTris, trialArea, candPrim);
                            }
                            if (ok) {
                                cluster.push_back(nb);
                                inCl[static_cast<std::size_t>(nb)] = 1;
                                clVerts = std::move(trialPts);
                                clArea = trialArea;
                                bestPrim = candPrim;
                                hasBest = true;
                                grew = true;
                                break;
                            }
                            clTris.pop_back();
                        }
                        if (!grew) break;
                    }

                    for (int tid : cluster) inCl[static_cast<std::size_t>(tid)] = 0;
                    if (hasBest && cluster.size() >= 3) {
                        out.push_back(bestPrim);
                        for (int tid : cluster) consumed[static_cast<std::size_t>(tid)] = 1;
                        int saved = static_cast<int>(cluster.size()) - 1;
                        if (bestPrim.kind == PrimitiveKind::Circle) ++stats.ellipsesFitted;
                        else if (bestPrim.kind == PrimitiveKind::Block) stats.parallelogramsMerged += saved;
                        else stats.triPairsCollapsed += saved;
                    }
                }
            }
        }

        // 4a) 3-Triangle & 4-Triangle ribbon strip -> 1 Oriented Block (for remaining triangles near junctions)!
        if (tris.size() >= 3) {
            struct StripCand {
                std::vector<int> tids;
                double cx = 0, cy = 0, w = 0, h = 0, angle = 0;
                double err = 0.0;
            };
            std::vector<StripCand> strips;

            auto tryAddStrip = [&](std::vector<int> const& tids, std::vector<std::uint64_t> const& sharedKeys) {
                std::vector<int> uniq;
                std::vector<Pt> pts;
                double stripArea = 0.0;
                for (int tid : tids) {
                    auto const& tr = tris[static_cast<std::size_t>(tid)];
                    int rv[3] = {tr.a, tr.b, tr.c};
                    stripArea += 0.5 * std::abs(ptCross(
                        merged[static_cast<std::size_t>(tr.b)] - merged[static_cast<std::size_t>(tr.a)],
                        merged[static_cast<std::size_t>(tr.c)] - merged[static_cast<std::size_t>(tr.a)]));
                    for (int vi : rv) {
                        if (std::find(uniq.begin(), uniq.end(), vi) == uniq.end()) {
                            uniq.push_back(vi);
                            pts.push_back(merged[static_cast<std::size_t>(vi)]);
                        }
                    }
                }
                if (pts.size() < 4 || stripArea < 1.0) return;
                auto stripHull = convexHullCCW(pts);
                if (stripHull.size() < 4) return;

                // Evaluate OBB along the 2 longest edges of the strip's convex hull.
                std::vector<std::pair<double, Pt>> axes;
                for (std::size_t ei = 0; ei < stripHull.size(); ++ei) {
                    Pt d = stripHull[(ei + 1) % stripHull.size()] - stripHull[ei];
                    double l = std::hypot(d.x, d.y);
                    if (l > 1.5) axes.push_back({l, d * (1.0 / l)});
                }
                if (axes.empty()) return;
                std::sort(axes.begin(), axes.end(), [](auto const& a, auto const& b) { return a.first > b.first; });

                double const maxSideTol = std::min<double>(options.quadTolerance * 0.88, 0.72);
                std::size_t const tryAxes = std::min<std::size_t>(axes.size(), 2);
                for (std::size_t ai = 0; ai < tryAxes; ++ai) {
                    Pt uHat = axes[ai].second;
                    Pt nHat{-uHat.y, uHat.x};
                    double minU = 1e30, maxU = -1e30, minV = 1e30, maxV = -1e30;
                    for (Pt p : pts) {
                        double pu = ptDot(p, uHat), pv = ptDot(p, nHat);
                        minU = std::min(minU, pu); maxU = std::max(maxU, pu);
                        minV = std::min(minV, pv); maxV = std::max(maxV, pv);
                    }
                    double bw = maxU - minU, bh = maxV - minV;
                    if (bw < 2.0 || bh < 0.7 || bh > bw * 0.72) continue;
                    double obbArea = bw * bh;
                    if (obbArea > stripArea * 1.50) continue;

                    double maxSideDev = 0.0;
                    bool outerFits = true;
                    for (int tid : tids) {
                        auto const& tr = tris[static_cast<std::size_t>(tid)];
                        int tv[3] = {tr.a, tr.b, tr.c};
                        for (int e = 0; e < 3; ++e) {
                            std::uint64_t ek = edgeKey(tv[e], tv[(e + 1) % 3]);
                            if (std::find(sharedKeys.begin(), sharedKeys.end(), ek) != sharedKeys.end()) continue;
                            if (isInternal(tv[e], tv[(e + 1) % 3])) continue;
                            Pt pa = merged[static_cast<std::size_t>(tv[e])];
                            Pt pb = merged[static_cast<std::size_t>(tv[(e + 1) % 3])];
                            double va = ptDot(pa, nHat), vb = ptDot(pb, nHat);
                            double dMin = std::max(std::abs(va - minV), std::abs(vb - minV));
                            double dMax = std::max(std::abs(va - maxV), std::abs(vb - maxV));
                            double dEnd = std::min(
                                std::max(std::abs(ptDot(pa, uHat) - minU), std::abs(ptDot(pb, uHat) - minU)),
                                std::max(std::abs(ptDot(pa, uHat) - maxU), std::abs(ptDot(pb, uHat) - maxU)));
                            double bestD = std::min({dMin, dMax, dEnd});
                            maxSideDev = std::max(maxSideDev, bestD);
                            if (bestD > maxSideTol) { outerFits = false; break; }
                        }
                        if (!outerFits) break;
                    }
                    if (!outerFits) continue;

                    double cu = 0.5 * (minU + maxU), cv = 0.5 * (minV + maxV);
                    Pt c{cu * uHat.x + cv * nHat.x, cu * uHat.y + cv * nHat.y};
                    Pt hu = uHat * (bw * 0.5), hv = nHat * (bh * 0.5);
                    std::vector<Pt> box{c - hu - hv, c + hu - hv, c + hu + hv, c - hu + hv};
                    if (polygonSignedArea(box) < 0.0) std::swap(box[1], box[3]);
                    if (coverGrid && !coverGrid->ribbonBoxFits(box, stripHull, maxSideTol, coverZ, coverId)) {
                        continue;
                    }
                    strips.push_back({tids, c.x, c.y, bw, bh, std::atan2(uHat.y, uHat.x), maxSideDev});
                    break;
                }
            };

            // Collect 4-triangle strips first (bigger savings!), then 3-triangle strips.
            for (int t1 = 0; t1 < static_cast<int>(tris.size()); ++t1) {
                if (consumed[static_cast<std::size_t>(t1)]) continue;
                for (auto const& [t2, k12] : triNbrs[static_cast<std::size_t>(t1)]) {
                    if (t2 <= t1 || consumed[static_cast<std::size_t>(t2)]) continue;
                    for (auto const& [t3, k23] : triNbrs[static_cast<std::size_t>(t2)]) {
                        if (t3 == t1 || consumed[static_cast<std::size_t>(t3)]) continue;
                        tryAddStrip({t1, t2, t3}, {k12, k23});
                        for (auto const& [t4, k34] : triNbrs[static_cast<std::size_t>(t3)]) {
                            if (t4 == t1 || t4 == t2 || consumed[static_cast<std::size_t>(t4)]) continue;
                            tryAddStrip({t1, t2, t3, t4}, {k12, k23, k34});
                        }
                    }
                }
            }
            // Prefer larger strips (4 before 3), then lowest error!
            std::sort(strips.begin(), strips.end(), [](auto const& a, auto const& b) {
                if (a.tids.size() != b.tids.size()) return a.tids.size() > b.tids.size();
                return a.err < b.err;
            });
            for (auto const& s : strips) {
                bool clash = false;
                for (int tid : s.tids) {
                    if (consumed[static_cast<std::size_t>(tid)]) { clash = true; break; }
                }
                if (clash) continue;
                out.push_back({
                    static_cast<float>(s.cx * toGrid),
                    static_cast<float>(s.cy * toGrid),
                    static_cast<float>((s.w + options.internalSeamBleed * 0.4) * toGrid),
                    static_cast<float>((s.h + options.internalSeamBleed * 0.2) * toGrid),
                    static_cast<float>(s.angle * 180.0 / kPiD),
                    color, PrimitiveKind::Block, layer, 0
                });
                for (int tid : s.tids) consumed[static_cast<std::size_t>(tid)] = 1;
                stats.parallelogramsMerged += static_cast<int>(s.tids.size()) - 1;
            }
        }

        // 4b + 4c + 4d Unified Exact Maximum-Cardinality Matching on the Triangle Dual Graph!
        // Pre-validate every mergeable adjacent triangle pair (tight parallelogram, outer-aligned
        // ribbon trapezoid, or lossless cover-verified parallelogram) into one graph, then compute
        // maximum-cardinality matching (Karp-Sipser degree-1 leaf reduction + augmenting paths)
        // so we NEVER leave isolated stranded triangles in chains!
        struct ValidQuadEdge {
            int t1 = 0, t2 = 0;
            Primitive prim{};
            double weight = 0.0;
        };
        std::vector<ValidQuadEdge> validEdges;
        for (auto const& [k, pair] : adj) {
            if (pair.second < 0) continue;
            if (consumed[static_cast<std::size_t>(pair.first)] || consumed[static_cast<std::size_t>(pair.second)]) continue;
            int u = static_cast<int>(k >> 32);
            int v = static_cast<int>(k & 0xffffffffu);
            int p = oppVert(tris[static_cast<std::size_t>(pair.first)], u, v);
            int q = oppVert(tris[static_cast<std::size_t>(pair.second)], u, v);
            if (p == q) continue;
            Pt pu = merged[static_cast<std::size_t>(u)];
            Pt pp = merged[static_cast<std::size_t>(p)];
            Pt pv = merged[static_cast<std::size_t>(v)];
            Pt pq = merged[static_cast<std::size_t>(q)];
            if (ptCross(pp - pu, pv - pu) < 0.0) {
                std::swap(pp, pq);
                std::swap(p, q);
            }
            if (ptCross(pp - pu, pv - pp) <= 1e-5 || ptCross(pv - pp, pq - pv) <= 1e-5 ||
                ptCross(pq - pv, pu - pq) <= 1e-5 || ptCross(pu - pq, pp - pu) <= 1e-5) {
                continue;
            }
            bool i01 = isInternal(u, p);
            bool i12 = isInternal(p, v);
            bool i23 = isInternal(v, q);
            bool i30 = isInternal(q, u);
            int intSides = (i01 ? 1 : 0) + (i12 ? 1 : 0) + (i23 ? 1 : 0) + (i30 ? 1 : 0);
            double tol = options.quadTolerance * (intSides >= 2 ? 1.45 : (intSides == 1 ? 1.20 : 1.0));
            Pt errVec = (pu + pv) - (pp + pq);
            double err = 0.25 * std::hypot(errVec.x, errVec.y);

            std::vector<Primitive> tmp;
            if (err <= tol && tryEmitParallelogram(tmp, pu, pp, pv, pq, tol, toGrid, color, layer,
                                                   options.internalSeamBleed * 0.4)) {
                validEdges.push_back({pair.first, pair.second, tmp.front(), 3000.0 - err});
                continue;
            }
            if (coverGrid && coverGrid->valid() && intSides >= 1) {
                bool pairAOuter = !i01 && !i23 && (i12 || i30);
                bool pairBOuter = !i12 && !i30 && (i01 || i23);
                if (pairAOuter || pairBOuter) {
                    Pt e1 = pairAOuter ? (pp - pu) : (pv - pp);
                    Pt e2 = pairAOuter ? (pv - pq) : (pq - pu);
                    Pt axis = e1 + e2;
                    double aLen = std::hypot(axis.x, axis.y);
                    if (aLen >= 1.0) {
                        Pt uHat = axis * (1.0 / aLen);
                        Pt nHat{-uHat.y, uHat.x};
                        Pt qPts[4] = {pu, pp, pv, pq};
                        double minU = 1e30, maxU = -1e30, minV = 1e30, maxV = -1e30;
                        for (Pt pt : qPts) {
                            double pu2 = ptDot(pt, uHat), pv2 = ptDot(pt, nHat);
                            minU = std::min(minU, pu2); maxU = std::max(maxU, pu2);
                            minV = std::min(minV, pv2); maxV = std::max(maxV, pv2);
                        }
                        Pt oA0 = pairAOuter ? pu : pp;
                        Pt oA1 = pairAOuter ? pp : pv;
                        Pt oB0 = pairAOuter ? pq : pu;
                        Pt oB1 = pairAOuter ? pv : pq;
                        double vA0 = ptDot(oA0, nHat), vA1 = ptDot(oA1, nHat);
                        double vB0 = ptDot(oB0, nHat), vB1 = ptDot(oB1, nHat);
                        double devA = std::min(std::max(std::abs(vA0 - minV), std::abs(vA1 - minV)),
                                               std::max(std::abs(vA0 - maxV), std::abs(vA1 - maxV)));
                        double devB = std::min(std::max(std::abs(vB0 - minV), std::abs(vB1 - minV)),
                                               std::max(std::abs(vB0 - maxV), std::abs(vB1 - maxV)));
                        double bw = maxU - minU, bh = maxV - minV;
                        if (std::max(devA, devB) <= std::min<double>(options.quadTolerance * 0.90, 0.72) &&
                            bw >= 1.0 && bh >= 0.6) {
                            double cu = 0.5 * (minU + maxU), cv = 0.5 * (minV + maxV);
                            Pt ctr{cu * uHat.x + cv * nHat.x, cu * uHat.y + cv * nHat.y};
                            Pt hu = uHat * (bw * 0.5), hv = nHat * (bh * 0.5);
                            std::vector<Pt> box{ctr - hu - hv, ctr + hu - hv, ctr + hu + hv, ctr - hu + hv};
                            if (polygonSignedArea(box) < 0.0) std::swap(box[1], box[3]);
                            if (coverGrid->ribbonBoxFits(box, {pu, pp, pv, pq},
                                                         std::min<double>(options.quadTolerance * 0.85, 0.68),
                                                         coverZ, coverId)) {
                                Primitive rPrim{
                                    static_cast<float>(ctr.x * toGrid),
                                    static_cast<float>(ctr.y * toGrid),
                                    static_cast<float>((bw + options.internalSeamBleed * 0.4) * toGrid),
                                    static_cast<float>((bh + options.internalSeamBleed * 0.2) * toGrid),
                                    static_cast<float>(std::atan2(uHat.y, uHat.x) * 180.0 / kPiD),
                                    color, PrimitiveKind::Block, layer, 0
                                };
                                validEdges.push_back({pair.first, pair.second, rPrim, 2000.0 - err});
                                continue;
                            }
                        }
                    }
                }
            }
            if (coverGrid && coverGrid->valid() && err <= 24.0) {
                if (tryEmitParallelogram(tmp, pu, pp, pv, pq, tol, toGrid, color, layer,
                                         options.internalSeamBleed * 0.4,
                                         coverGrid, coverZ, coverId)) {
                    validEdges.push_back({pair.first, pair.second, tmp.front(), 1000.0 - err});
                    continue;
                }
            }
            // 4e) Sub-pixel / Cover-Verified 2-Tri -> 1-Tri Wedge/Curve Collapse inside exact matching!
            if (coverGrid && coverGrid->valid()) {
                double const triCapTol = std::min<double>(options.quadTolerance * 0.85, 0.58);
                Pt qp[4] = {pu, pp, pv, pq};
                double bestCap = 1e30;
                Primitive bestTri{};
                bool foundTri = false;
                std::vector<std::array<Pt, 3>> pairTris;
                Pt t1a = merged[static_cast<std::size_t>(tris[static_cast<std::size_t>(pair.first)].a)];
                Pt t1b = merged[static_cast<std::size_t>(tris[static_cast<std::size_t>(pair.first)].b)];
                Pt t1c = merged[static_cast<std::size_t>(tris[static_cast<std::size_t>(pair.first)].c)];
                if (ptCross(t1b - t1a, t1c - t1a) < 0.0) std::swap(t1b, t1c);
                Pt t2a = merged[static_cast<std::size_t>(tris[static_cast<std::size_t>(pair.second)].a)];
                Pt t2b = merged[static_cast<std::size_t>(tris[static_cast<std::size_t>(pair.second)].b)];
                Pt t2c = merged[static_cast<std::size_t>(tris[static_cast<std::size_t>(pair.second)].c)];
                if (ptCross(t2b - t2a, t2c - t2a) < 0.0) std::swap(t2b, t2c);
                pairTris.push_back({t1a, t1b, t1c});
                pairTris.push_back({t2a, t2b, t2c});

                for (int side = 0; side < 4; ++side) {
                    Pt a = qp[side], b = qp[(side + 1) % 4], cc = qp[(side + 2) % 4], d = qp[(side + 3) % 4];
                    Pt d1 = b - a, d2 = cc - d;
                    double den = ptCross(d1, d2);
                    if (std::abs(den) < 1e-5) continue;
                    double t = ptCross(cc - b, d2) / den;
                    double uPar = ptCross(cc - b, d1) / den;
                    if (t <= 1e-4 || uPar <= 1e-4) continue;
                    Pt X = b + d1 * t;
                    if (ptDist(X, b) > 90.0 || ptDist(X, cc) > 90.0) continue;
                    double capArea = 0.5 * ptCross(X - b, cc - b);
                    if (capArea <= 1e-4 || capArea >= bestCap) continue;
                    if (triangleBestSkewAbs(a, X, d) > 73.5) continue;
                    Pt triC0 = a, triC1 = X, triC2 = d;
                    if (ptCross(triC1 - triC0, triC2 - triC0) < 0.0) std::swap(triC1, triC2);
                    if (!coverGrid->convexClusterSafe({triC0, triC1, triC2}, pairTris, coverZ, coverId, triCapTol)) continue;
                    // Bleed edges that border own region / higher-Z cover to prevent sub-pixel diagonal cracks.
                    auto edgeSafeToBleed = [&](Pt u, Pt v) -> bool {
                        Pt dEdge = v - u;
                        double l = std::hypot(dEdge.x, dEdge.y);
                        if (l < 1e-4) return false;
                        Pt outN{dEdge.y / l, -dEdge.x / l};
                        Pt m = (u + v) * 0.5;
                        return coverGrid->pointRawSafe(m + outN * 0.8, coverZ, coverId);
                    };
                    Pt b0 = triC0, b1 = triC1, b2 = triC2;
                    bleedTriangleInternalEdges(
                        b0, b1, b2,
                        edgeSafeToBleed(triC0, triC1),
                        edgeSafeToBleed(triC1, triC2),
                        edgeSafeToBleed(triC2, triC0),
                        options.internalSeamBleed * 0.65);
                    tmp.clear();
                    emitSingleTriangle(tmp, b0, b1, b2, toGrid, color, layer);
                    if (tmp.size() == 1) {
                        bestCap = capArea;
                        bestTri = tmp.front();
                        foundTri = true;
                    }
                }
                if (foundTri) {
                    validEdges.push_back({pair.first, pair.second, bestTri, 500.0 - std::min(bestCap, 400.0)});
                }
            }
        }

        if (!validEdges.empty()) {
            std::size_t const tn = tris.size();
            // Build adjacency of valid merge edges: node -> list of (neighbor, edgeIdx).
            std::vector<std::vector<std::pair<int, int>>> gAdj(tn);
            std::sort(validEdges.begin(), validEdges.end(), [](auto const& a, auto const& b) {
                return a.weight > b.weight;
            });
            for (int ei = 0; ei < static_cast<int>(validEdges.size()); ++ei) {
                int a = validEdges[static_cast<std::size_t>(ei)].t1;
                int b = validEdges[static_cast<std::size_t>(ei)].t2;
                gAdj[static_cast<std::size_t>(a)].push_back({b, ei});
                gAdj[static_cast<std::size_t>(b)].push_back({a, ei});
            }

            std::vector<int> matchNode(tn, -1);
            std::vector<int> matchEdge(tn, -1);
            std::vector<int> deg(tn, 0);
            std::queue<int> leaves;
            for (int u = 0; u < static_cast<int>(tn); ++u) {
                deg[static_cast<std::size_t>(u)] = static_cast<int>(gAdj[static_cast<std::size_t>(u)].size());
                if (deg[static_cast<std::size_t>(u)] == 1) leaves.push(u);
            }

            auto commitMatch = [&](int a, int b, int ei) {
                matchNode[static_cast<std::size_t>(a)] = b;
                matchNode[static_cast<std::size_t>(b)] = a;
                matchEdge[static_cast<std::size_t>(a)] = ei;
                matchEdge[static_cast<std::size_t>(b)] = ei;
                for (auto [nb, _] : gAdj[static_cast<std::size_t>(a)]) {
                    if (matchNode[static_cast<std::size_t>(nb)] < 0 && --deg[static_cast<std::size_t>(nb)] == 1) {
                        leaves.push(nb);
                    }
                }
                for (auto [nb, _] : gAdj[static_cast<std::size_t>(b)]) {
                    if (matchNode[static_cast<std::size_t>(nb)] < 0 && --deg[static_cast<std::size_t>(nb)] == 1) {
                        leaves.push(nb);
                    }
                }
            };

            // Phase 1: Karp-Sipser degree-1 leaf matching (provably optimal on trees/chains!).
            while (!leaves.empty()) {
                int u = leaves.front();
                leaves.pop();
                if (matchNode[static_cast<std::size_t>(u)] >= 0) continue;
                int bestNb = -1, bestEi = -1;
                for (auto [nb, ei] : gAdj[static_cast<std::size_t>(u)]) {
                    if (matchNode[static_cast<std::size_t>(nb)] < 0) {
                        bestNb = nb;
                        bestEi = ei;
                        break;
                    }
                }
                if (bestNb >= 0) commitMatch(u, bestNb, bestEi);
            }

            // Phase 2: Highest-weight greedy matching on remaining cycle/branch nodes (re-triggering leaves).
            for (int ei = 0; ei < static_cast<int>(validEdges.size()); ++ei) {
                int a = validEdges[static_cast<std::size_t>(ei)].t1;
                int b = validEdges[static_cast<std::size_t>(ei)].t2;
                if (matchNode[static_cast<std::size_t>(a)] >= 0 || matchNode[static_cast<std::size_t>(b)] >= 0) continue;
                commitMatch(a, b, ei);
                while (!leaves.empty()) {
                    int u = leaves.front();
                    leaves.pop();
                    if (matchNode[static_cast<std::size_t>(u)] >= 0) continue;
                    for (auto [nb, nei] : gAdj[static_cast<std::size_t>(u)]) {
                        if (matchNode[static_cast<std::size_t>(nb)] < 0) {
                            commitMatch(u, nb, nei);
                            break;
                        }
                    }
                }
            }

            // Phase 3: Augmenting-path DFS to strictly increase cardinality on any remaining cycles!
            std::vector<std::uint8_t> vis(tn, 0);
            auto tryAugment = [&](auto& self, int u, int depth) -> bool {
                if (depth > 24) return false;
                vis[static_cast<std::size_t>(u)] = 1;
                for (auto [v, ei] : gAdj[static_cast<std::size_t>(u)]) {
                    if (vis[static_cast<std::size_t>(v)]) continue;
                    int w = matchNode[static_cast<std::size_t>(v)];
                    if (w < 0) {
                        matchNode[static_cast<std::size_t>(u)] = v;
                        matchNode[static_cast<std::size_t>(v)] = u;
                        matchEdge[static_cast<std::size_t>(u)] = ei;
                        matchEdge[static_cast<std::size_t>(v)] = ei;
                        return true;
                    }
                    vis[static_cast<std::size_t>(v)] = 1;
                    if (!vis[static_cast<std::size_t>(w)] && self(self, w, depth + 1)) {
                        matchNode[static_cast<std::size_t>(u)] = v;
                        matchNode[static_cast<std::size_t>(v)] = u;
                        matchEdge[static_cast<std::size_t>(u)] = ei;
                        matchEdge[static_cast<std::size_t>(v)] = ei;
                        return true;
                    }
                }
                return false;
            };
            for (int u = 0; u < static_cast<int>(tn); ++u) {
                if (matchNode[static_cast<std::size_t>(u)] >= 0 || gAdj[static_cast<std::size_t>(u)].empty()) continue;
                std::fill(vis.begin(), vis.end(), 0);
                tryAugment(tryAugment, u, 0);
            }

            // Commit all matched pairs!
            for (int u = 0; u < static_cast<int>(tn); ++u) {
                int v = matchNode[static_cast<std::size_t>(u)];
                if (v < 0 || u > v) continue;
                int ei = matchEdge[static_cast<std::size_t>(u)];
                if (ei < 0) continue;
                out.push_back(validEdges[static_cast<std::size_t>(ei)].prim);
                consumed[static_cast<std::size_t>(u)] = 1;
                consumed[static_cast<std::size_t>(v)] = 1;
                ++stats.parallelogramsMerged;
            }
        }
    }

    // 5. Emit remaining triangles with safe internal-diagonal bleed (0 seams, 0 outer bloat).
    for (std::size_t ti = 0; ti < tris.size(); ++ti) {
        if (consumed[ti]) continue;
        auto const& t = tris[ti];
        Pt a = merged[static_cast<std::size_t>(t.a)];
        Pt b = merged[static_cast<std::size_t>(t.b)];
        Pt c = merged[static_cast<std::size_t>(t.c)];
        bleedTriangleInternalEdges(a, b, c,
            isInternal(t.a, t.b), isInternal(t.b, t.c), isInternal(t.c, t.a),
            options.internalSeamBleed);
        emitSingleTriangle(out, a, b, c, toGrid, color, layer);
    }
}

// -------------------- Visibility & Perceptual Impact Pruning --------------------

void pruneLowImpactPrimitives(
    ImportPlan& plan,
    SvgOptions const& options,
    SvgStats& stats,
    bool hasBackdrop
) {
    if (!options.pruneMicroObjects || plan.staticObjects.size() <= 1) return;

    // Sort by layer first (matching GD & renderPlanFrame stable_sort order).
    std::stable_sort(plan.staticObjects.begin(), plan.staticObjects.end(),
        [](Primitive const& a, Primitive const& b) { return a.layer < b.layer; });

    int const scale = std::clamp(
        static_cast<int>(std::ceil(1024.0 / std::max(plan.width, plan.height))), 2, 4);
    int const outW = plan.width * scale;
    int const outH = plan.height * scale;
    double const pxToArea1000 =
        (1000.0 / static_cast<double>(std::max(outW, outH))) *
        (1000.0 / static_cast<double>(std::max(outW, outH)));

    std::size_t const palN = plan.palette.size();
    std::vector<OkLab> paletteLab(palN);
    for (std::size_t i = 0; i < palN; ++i) {
        paletteLab[i] = rgbToOkLab(plan.palette[i]);
    }
    std::vector<float> labDist(palN * palN, 0.f);
    for (std::size_t a = 0; a < palN; ++a) {
        for (std::size_t b = a + 1; b < palN; ++b) {
            float d = oklabDistance(paletteLab[a], paletteLab[b]);
            labDist[a * palN + b] = d;
            labDist[b * palN + a] = d;
        }
    }

    struct StripeEntry {
        std::uint32_t objIdx = 0;
        std::uint32_t visPx = 0;
        double colorImpact = 0.0;
        float maxDelta = 0.f;
        std::uint8_t hasEmptyUnder = 0;
        std::vector<std::int32_t> underDeps;
    };

    int const stripeH = 32;
    int const numStripes = (outH + stripeH - 1) / stripeH;

    for (int pass = 0; pass < 5; ++pass) {
        std::size_t const n = plan.staticObjects.size();
        std::vector<ShapeXform> xforms(n);
        std::vector<int> yMin(n, 1);
        std::vector<int> yMax(n, 0);
        std::vector<std::int16_t> colors(n, 0);

        auto buildXform = [&](std::size_t i) {
            auto const& obj = plan.staticObjects[i];
            xforms[i] = xformOf(obj);
            colors[i] = static_cast<std::int16_t>(obj.color);
            auto const box = xformBox(xforms[i], plan.width, plan.height);
            if (box[2] >= box[0] && box[3] >= box[1]) {
                yMin[i] = box[1] * scale;
                yMax[i] = (box[3] + 1) * scale - 1;
            }
        };
        if (n >= 128) {
            parallelFor(n, buildXform);
        } else {
            for (std::size_t i = 0; i < n; ++i) buildXform(i);
        }

        std::vector<std::vector<StripeEntry>> stripeResults(static_cast<std::size_t>(numStripes));
        parallelFor(static_cast<std::size_t>(numStripes), [&](std::size_t s) {
            int const rowBegin = static_cast<int>(s) * stripeH;
            int const rowEnd = std::min(outH, rowBegin + stripeH);
            int const rows = rowEnd - rowBegin;
            std::size_t const stripePixels = static_cast<std::size_t>(rows) * outW;

            std::vector<std::int32_t> owner(stripePixels, -1);
            std::vector<std::int32_t> underOwner(stripePixels, -1);
            std::vector<std::int16_t> underColor(stripePixels, -1);
            std::vector<std::int16_t> topColor(stripePixels, -1);

            for (std::size_t i = 0; i < n; ++i) {
                if (yMax[i] < rowBegin || yMin[i] >= rowEnd) continue;
                std::int16_t const col = colors[i];
                std::int32_t const id = static_cast<std::int32_t>(i);
                forEachSampleInRows(
                    xforms[i], plan.width, plan.height, scale, rowBegin, rowEnd,
                    [&](int x, int y) {
                        std::size_t const idx = static_cast<std::size_t>(y - rowBegin) * outW + x;
                        if (owner[idx] != id) {
                            underOwner[idx] = owner[idx];
                            underColor[idx] = topColor[idx];
                            owner[idx] = id;
                            topColor[idx] = col;
                        }
                        return false;
                    });
            }

            std::vector<int> slot(n, -1);
            auto& out = stripeResults[s];
            out.reserve(std::min<std::size_t>(n, 512));
            for (std::size_t idx = 0; idx < stripePixels; ++idx) {
                int const oi = owner[idx];
                if (oi < 0) continue;
                int sl = slot[static_cast<std::size_t>(oi)];
                if (sl < 0) {
                    sl = static_cast<int>(out.size());
                    slot[static_cast<std::size_t>(oi)] = sl;
                    out.push_back({static_cast<std::uint32_t>(oi), 0, 0.0, 0.f, 0, {}});
                }
                auto& e = out[static_cast<std::size_t>(sl)];
                ++e.visPx;
                int const tc = topColor[idx];
                int const uc = underColor[idx];
                int const uo = underOwner[idx];
                if (uo >= 0 && (e.underDeps.empty() || e.underDeps.back() != uo)) {
                    if (std::find(e.underDeps.begin(), e.underDeps.end(), uo) == e.underDeps.end()) {
                        e.underDeps.push_back(uo);
                    }
                }
                float delta = 1.f;
                if (uc < 0) {
                    e.hasEmptyUnder = 1;
                } else if (uc < static_cast<int>(palN) && tc >= 0 && tc < static_cast<int>(palN)) {
                    delta = labDist[static_cast<std::size_t>(tc) * palN + static_cast<std::size_t>(uc)];
                }
                e.colorImpact += delta;
                if (delta > e.maxDelta) e.maxDelta = delta;
            }
        });

        std::vector<std::size_t> visPx(n, 0);
        std::vector<double> colorImpact(n, 0.0);
        std::vector<float> maxDelta(n, 0.f);
        std::vector<std::uint8_t> hasEmptyUnder(n, 0);
        std::vector<std::vector<std::int32_t>> underDeps(n);
        for (auto const& entries : stripeResults) {
            for (auto const& e : entries) {
                std::size_t const oi = e.objIdx;
                visPx[oi] += e.visPx;
                colorImpact[oi] += e.colorImpact;
                if (e.maxDelta > maxDelta[oi]) maxDelta[oi] = e.maxDelta;
                if (e.hasEmptyUnder) hasEmptyUnder[oi] = 1;
                auto& dst = underDeps[oi];
                for (std::int32_t uo : e.underDeps) {
                    if (std::find(dst.begin(), dst.end(), uo) == dst.end()) dst.push_back(uo);
                }
            }
        }

        // First: if any objects are 100% occluded (visPx == 0), prune ONLY those in this pass!
        // Dropping visPx==0 objects together with maxDelta<0.015 objects above them causes
        // mutual annihilation of overlapping same-color primitives (leaving visible holes!).
        bool anyZeroVis = false;
        for (std::size_t i = 0; i < n; ++i) {
            if (hasBackdrop && i == 0 && plan.staticObjects[i].layer == 0) continue;
            if (visPx[i] == 0) { anyZeroVis = true; break; }
        }

        std::vector<std::uint8_t> drop(n, 0);
        std::vector<std::uint8_t> pinned(n, 0);
        int droppedThisPass = 0;

        if (anyZeroVis) {
            for (std::size_t i = 0; i < n; ++i) {
                if (hasBackdrop && i == 0 && plan.staticObjects[i].layer == 0) continue;
                if (visPx[i] == 0) {
                    drop[i] = 1;
                    ++stats.occludedPruned;
                    ++droppedThisPass;
                }
            }
        } else {
            // Walk TOP-DOWN so whenever we drop a redundant/micro object, we pin every object
            // directly underneath it for this pass (prevents cascading/mutual annihilation!).
            for (std::size_t i = n; i-- > 0;) {
                if (hasBackdrop && i == 0 && plan.staticObjects[i].layer == 0) continue;
                if (pinned[i]) continue;
                bool redundant = (maxDelta[i] < 0.015f);
                bool micro = false;
                if (!redundant) {
                    double area1000 = static_cast<double>(visPx[i]) * pxToArea1000;
                    double impact1000 = colorImpact[i] * pxToArea1000;
                    bool subPixelSpeck = (area1000 < 2.5 && impact1000 < 1.1);
                    bool lowImpactMicro = (area1000 < options.minVisibleArea &&
                                           impact1000 < options.minVisualImpact &&
                                           !(area1000 >= 3.8 && maxDelta[i] > 0.35f));
                    bool coveredSubPixelSliver = (!hasEmptyUnder[i] &&
                                                  area1000 < std::max(11.0, static_cast<double>(options.minVisibleArea) * 1.7) &&
                                                  impact1000 < std::max(2.6, static_cast<double>(options.minVisualImpact) * 1.3) &&
                                                  !(area1000 >= 4.2 && maxDelta[i] > 0.42f));
                    micro = subPixelSpeck || lowImpactMicro || coveredSubPixelSliver;
                }
                if (redundant || micro) {
                    drop[i] = 1;
                    for (std::int32_t uo : underDeps[i]) {
                        if (uo >= 0 && static_cast<std::size_t>(uo) < n) {
                            pinned[static_cast<std::size_t>(uo)] = 1;
                        }
                    }
                    if (redundant) ++stats.occludedPruned;
                    else ++stats.microPruned;
                    ++droppedThisPass;
                }
            }
        }

        if (droppedThisPass == 0) break;
        std::vector<Primitive> kept;
        kept.reserve(n - static_cast<std::size_t>(droppedThisPass));
        for (std::size_t i = 0; i < n; ++i) {
            if (!drop[i]) kept.push_back(plan.staticObjects[i]);
        }
        plan.staticObjects = std::move(kept);
    }
}

void finalizePlanCounts(ImportPlan& plan) {
    plan.blockObjects = 0;
    plan.strokeObjects = 0;
    plan.circleObjects = 0;
    plan.triangleObjects = 0;
    plan.glowObjects = 0;
    plan.stampObjects = 0;
    for (auto const& o : plan.staticObjects) {
        switch (o.kind) {
            case PrimitiveKind::Block: ++plan.blockObjects; break;
            case PrimitiveKind::Stroke: ++plan.strokeObjects; break;
            case PrimitiveKind::Circle: ++plan.circleObjects; break;
            case PrimitiveKind::Triangle:
            case PrimitiveKind::WideTriangle: ++plan.triangleObjects; break;
            case PrimitiveKind::Glow: ++plan.glowObjects; break;
            case PrimitiveKind::Stamp: ++plan.stampObjects; break;
        }
    }
    plan.visualObjects = plan.staticObjects.size();
    plan.triggerObjects = 0;
    plan.totalObjects = plan.visualObjects;
}

// Post-emission lossless 2->1 primitive consolidation: merges collinear/touching same-color
// Blocks and collapses nearby/overlapping same-color primitive pairs into 1 Block/Triangle
// ONLY when verified pixel-for-pixel against the sorted composite buffer (0.00 dB loss).
void consolidatePlanPrimitives(
    ImportPlan& plan,
    SvgOptions const& options,
    SvgStats& stats,
    bool hasBackdrop
) {
    if (!options.mergeParallelograms || plan.staticObjects.size() < 2) return;
    if (plan.width <= 0 || plan.height <= 0) return;

    std::stable_sort(plan.staticObjects.begin(), plan.staticObjects.end(),
        [](Primitive const& a, Primitive const& b) { return a.layer < b.layer; });

    int const maxSide = std::max(plan.width, plan.height);
    int const scale = std::clamp(
        static_cast<int>(std::ceil(768.0 / static_cast<double>(maxSide))), 2, 4);
    int const outW = plan.width * scale;
    int const outH = plan.height * scale;
    std::size_t const totalPx = static_cast<std::size_t>(outW) * static_cast<std::size_t>(outH);
    if (totalPx == 0 || totalPx > 4u * 1024u * 1024u) return;

    auto& objs = plan.staticObjects;
    std::size_t const n = objs.size();
    std::vector<ShapeXform> xforms(n);
    std::vector<std::array<int, 4>> boxes(n);
    for (std::size_t i = 0; i < n; ++i) {
        xforms[i] = xformOf(objs[i]);
        boxes[i] = xformBox(xforms[i], plan.width, plan.height);
    }

    std::vector<std::int32_t> topObj(totalPx, -1);
    std::vector<std::int16_t> topColor(totalPx, -1);
    std::vector<int> visCount(n, 0);
    for (std::size_t i = 0; i < n; ++i) {
        std::int32_t const id = static_cast<std::int32_t>(i);
        std::int16_t const col = static_cast<std::int16_t>(objs[i].color);
        forEachSample(xforms[i], plan.width, plan.height, scale, [&](int x, int y) {
            std::size_t const idx = static_cast<std::size_t>(y) * outW + static_cast<std::size_t>(x);
            std::int32_t const prev = topObj[idx];
            if (prev >= 0 && prev != id) --visCount[static_cast<std::size_t>(prev)];
            if (prev != id) ++visCount[i];
            topObj[idx] = id;
            topColor[idx] = col;
            return false;
        });
    }

    std::vector<std::uint8_t> dead(n, 0);
    std::size_t const startIdx = (hasBackdrop && !objs.empty() && objs[0].layer == 0) ? 1 : 0;

    auto interveningColorConflict = [&](std::size_t i, std::size_t j, std::uint16_t color) -> bool {
        auto const& bj = boxes[j];
        for (std::size_t k = i + 1; k < j; ++k) {
            if (dead[k] || objs[k].color == color) continue;
            auto const& bk = boxes[k];
            if (bk[2] < bj[0] || bk[0] > bj[2] || bk[3] < bj[1] || bk[1] > bj[3]) continue;
            return true;
        }
        return false;
    };

    auto checkCandidateSafe = [&](
        Primitive const& cand,
        std::size_t i,
        std::size_t j,
        std::size_t targetIdx,
        std::uint16_t color
    ) -> bool {
        if (!std::isfinite(cand.x) || !std::isfinite(cand.y) ||
            !std::isfinite(cand.width) || !std::isfinite(cand.height) ||
            !std::isfinite(cand.rotation) || !std::isfinite(cand.skew)) {
            return false;
        }
        if (cand.width <= 0.01f || cand.height <= 0.01f || std::abs(cand.skew) > 73.5f) {
            return false;
        }
        int const expectedOwned = visCount[i] + visCount[j];
        if (expectedOwned <= 0) return false;
        auto const xf = xformOf(cand);
        int coveredOwned = 0;
        bool safe = true;
        std::int32_t const ii = static_cast<std::int32_t>(i);
        std::int32_t const jj = static_cast<std::int32_t>(j);
        std::int32_t const tt = static_cast<std::int32_t>(targetIdx);
        std::int16_t const col = static_cast<std::int16_t>(color);
        forEachSample(xf, plan.width, plan.height, scale, [&](int x, int y) {
            std::size_t const idx = static_cast<std::size_t>(y) * outW + static_cast<std::size_t>(x);
            std::int32_t const owner = topObj[idx];
            if (owner == ii || owner == jj) {
                ++coveredOwned;
                return false;
            }
            if (owner < 0) {
                safe = false;
                return true;
            }
            if (owner > tt || topColor[idx] == col) {
                return false;
            }
            safe = false;
            return true;
        });
        return safe && coveredOwned == expectedOwned;
    };

    auto commitMerge = [&](
        Primitive const& cand,
        std::size_t i,
        std::size_t j,
        std::size_t targetIdx
    ) {
        std::size_t const otherIdx = (targetIdx == j) ? i : j;
        std::int16_t const savedLayer = objs[targetIdx].layer;
        objs[targetIdx] = cand;
        objs[targetIdx].layer = savedLayer;
        xforms[targetIdx] = xformOf(objs[targetIdx]);
        boxes[targetIdx] = xformBox(xforms[targetIdx], plan.width, plan.height);
        dead[otherIdx] = 1;
        visCount[otherIdx] = 0;

        std::int32_t const ii = static_cast<std::int32_t>(i);
        std::int32_t const jj = static_cast<std::int32_t>(j);
        std::int32_t const tt = static_cast<std::int32_t>(targetIdx);
        std::int16_t const col = static_cast<std::int16_t>(objs[targetIdx].color);
        forEachSample(xforms[targetIdx], plan.width, plan.height, scale, [&](int x, int y) {
            std::size_t const idx = static_cast<std::size_t>(y) * outW + static_cast<std::size_t>(x);
            std::int32_t const owner = topObj[idx];
            if (owner == ii || owner == jj || (owner >= 0 && owner < tt)) {
                if (owner != tt) {
                    if (owner >= 0) --visCount[static_cast<std::size_t>(owner)];
                    ++visCount[targetIdx];
                    topObj[idx] = tt;
                    topColor[idx] = col;
                }
            }
            return false;
        });
    };

    auto normDeg360 = [](double deg) {
        double r = std::fmod(deg, 360.0);
        if (r < 0.0) r += 360.0;
        return r;
    };
    auto angDiff180 = [&](double a, double b) {
        double d = std::abs(normDeg360(a - b));
        d = std::min(d, 360.0 - d);
        return std::min(d, std::abs(d - 180.0));
    };

    auto tryFuseBlocks = [&](Primitive const& a, Primitive const& b, Primitive& mergedOut) -> bool {
        if (a.kind != PrimitiveKind::Block || b.kind != PrimitiveKind::Block) return false;
        if (std::abs(a.skew - b.skew) > 0.5f) return false;
        bool const orthogonal = std::abs(a.skew) < 0.25f && std::abs(b.skew) < 0.25f;
        double ax = a.width, ay = a.height, arot = normDeg360(a.rotation);
        double bx = b.width, by = b.height, brot = normDeg360(b.rotation);
        if (orthogonal) {
            while (arot >= 90.0) { arot -= 90.0; std::swap(ax, ay); }
            while (brot >= 90.0) { brot -= 90.0; std::swap(bx, by); }
            if (std::abs(arot - brot) > 0.75 && std::abs(std::abs(arot - brot) - 90.0) > 0.75) return false;
            if (std::abs(std::abs(arot - brot) - 90.0) <= 0.75) {
                std::swap(bx, by);
                brot = arot;
            }
        } else {
            if (angDiff180(arot, brot) > 0.75) return false;
        }
        double const ang = arot * kPiD / 180.0;
        double const skewRad = a.skew * kPiD / 180.0;
        Pt const u{std::cos(ang), std::sin(ang)};
        Pt const v{-std::sin(ang + skewRad), std::cos(ang + skewRad)};
        double const det = ptCross(u, v);
        if (std::abs(det) < 0.2) return false;
        Pt const delta{static_cast<double>(b.x) - a.x, static_cast<double>(b.y) - a.y};
        double const du = ptCross(delta, v) / det;
        double const dv = ptCross(u, delta) / det;

        // Try aligning along U axis (shared V span) or along V axis (shared U span).
        bool aligned = false;
        double cu = 0.0, cv = 0.0, mw = 0.0, mh = 0.0;
        if (std::abs(dv) <= 0.15 && std::abs(ay - by) <= 0.20) {
            double const minU = std::min(-ax * 0.5, du - bx * 0.5);
            double const maxU = std::max(ax * 0.5, du + bx * 0.5);
            double const gap = std::max(du - bx * 0.5 - ax * 0.5, -ax * 0.5 - (du + bx * 0.5));
            if (gap <= 0.15) {
                cu = 0.5 * (minU + maxU);
                cv = 0.5 * dv;
                mw = maxU - minU;
                mh = std::max(ay, by);
                aligned = true;
            }
        }
        if (!aligned && std::abs(du) <= 0.15 && std::abs(ax - bx) <= 0.20) {
            double const minV = std::min(-ay * 0.5, dv - by * 0.5);
            double const maxV = std::max(ay * 0.5, dv + by * 0.5);
            double const gap = std::max(dv - by * 0.5 - ay * 0.5, -ay * 0.5 - (dv + by * 0.5));
            if (gap <= 0.15) {
                cu = 0.5 * du;
                cv = 0.5 * (minV + maxV);
                mw = std::max(ax, bx);
                mh = maxV - minV;
                aligned = true;
            }
        }
        if (!aligned) return false;
        Pt const ctr = Pt{a.x, a.y} + u * cu + v * cv;
        mergedOut = Primitive{
            static_cast<float>(ctr.x),
            static_cast<float>(ctr.y),
            static_cast<float>(mw),
            static_cast<float>(mh),
            static_cast<float>(arot),
            a.color,
            PrimitiveKind::Block,
            a.layer,
            0
        };
        mergedOut.skew = a.skew;
        return true;
    };

    auto primPoints = [](Primitive const& p) -> std::vector<Pt> {
        auto const xf = xformOf(p);
        float const hw = p.width * 0.5f;
        float const hh = p.height * 0.5f;
        std::vector<Pt> pts;
        auto add = [&](float lx, float ly) {
            pts.push_back({
                static_cast<double>(xf.x + lx * xf.cosine - ly * xf.ySine),
                static_cast<double>(xf.y + lx * xf.sine + ly * xf.yCosine)
            });
        };
        if (p.kind == PrimitiveKind::Circle) {
            for (int k = 0; k < 8; ++k) {
                double const a = 2.0 * kPiD * k / 8.0;
                add(static_cast<float>(std::cos(a)) * hw, static_cast<float>(std::sin(a)) * hh);
            }
        } else if (p.kind == PrimitiveKind::Triangle || p.kind == PrimitiveKind::WideTriangle) {
            add(-hw, -hh);
            add(hw, -hh);
            add(-hw, hh);
        } else {
            add(-hw, -hh);
            add(hw, -hh);
            add(hw, hh);
            add(-hw, hh);
        }
        return pts;
    };

    auto primArea = [](Primitive const& p) -> double {
        if (p.kind == PrimitiveKind::Circle) return kPiD * 0.25 * p.width * p.height;
        if (p.kind == PrimitiveKind::Triangle || p.kind == PrimitiveKind::WideTriangle) {
            return 0.5 * p.width * p.height;
        }
        return static_cast<double>(p.width) * p.height * std::abs(std::cos(p.skew * kPiD / 180.0));
    };

    // Group live indices by color.
    std::vector<std::vector<std::size_t>> byColor(plan.palette.size());
    for (std::size_t i = startIdx; i < n; ++i) {
        if (visCount[i] <= 0) { dead[i] = 1; continue; }
        if (objs[i].color < byColor.size()) byColor[objs[i].color].push_back(i);
    }

    bool anyMerged = false;

    // Sub-pass A: Collinear / touching same-color Block fusion.
    for (auto& group : byColor) {
        if (group.size() < 2) continue;
        std::sort(group.begin(), group.end(), [&](std::size_t a, std::size_t b) {
            return boxes[a][0] < boxes[b][0];
        });
        bool changed = true;
        for (int round = 0; round < 4 && changed; ++round) {
            changed = false;
            for (std::size_t ai = 0; ai < group.size(); ++ai) {
                std::size_t const aIdx = group[ai];
                if (dead[aIdx] || objs[aIdx].kind != PrimitiveKind::Block) continue;
                for (std::size_t bi = ai + 1; bi < group.size(); ++bi) {
                    std::size_t const bIdx = group[bi];
                    if (dead[bIdx] || objs[bIdx].kind != PrimitiveKind::Block) continue;
                    if (boxes[bIdx][0] > boxes[aIdx][2] + 2) break;
                    if (boxes[bIdx][1] > boxes[aIdx][3] + 2 || boxes[bIdx][3] < boxes[aIdx][1] - 2) continue;
                    std::size_t const i = std::min(aIdx, bIdx);
                    std::size_t const j = std::max(aIdx, bIdx);
                    Primitive merged{};
                    if (!tryFuseBlocks(objs[i], objs[j], merged)) continue;
                    bool accepted = false;
                    if (checkCandidateSafe(merged, i, j, j, objs[i].color)) {
                        commitMerge(merged, i, j, j);
                        accepted = true;
                    } else if (!interveningColorConflict(i, j, objs[i].color) &&
                               checkCandidateSafe(merged, i, j, i, objs[i].color)) {
                        commitMerge(merged, i, j, i);
                        accepted = true;
                    }
                    if (accepted) {
                        ++stats.parallelogramsMerged;
                        anyMerged = true;
                        changed = true;
                        if (dead[aIdx]) break;
                    }
                }
            }
        }
    }

    // Sub-pass B: Nearby / overlapping same-color 2->1 lossless collapse (1 Block or 1 Triangle).
    for (auto& group : byColor) {
        if (group.size() < 2) continue;
        std::sort(group.begin(), group.end(), [&](std::size_t a, std::size_t b) {
            return boxes[a][0] < boxes[b][0];
        });
        int evals = 0;
        constexpr int kMaxEvalsPerColor = 4000;
        for (std::size_t ai = 0; ai < group.size() && evals < kMaxEvalsPerColor; ++ai) {
            std::size_t const aIdx = group[ai];
            if (dead[aIdx]) continue;
            int triesForA = 0;
            for (std::size_t bi = ai + 1; bi < group.size() && triesForA < 24 && evals < kMaxEvalsPerColor; ++bi) {
                std::size_t const bIdx = group[bi];
                if (dead[bIdx]) continue;
                if (boxes[bIdx][0] > boxes[aIdx][2] + 2) break;
                if (boxes[bIdx][1] > boxes[aIdx][3] + 2 || boxes[bIdx][3] < boxes[aIdx][1] - 2) continue;
                ++triesForA;
                ++evals;
                std::size_t const i = std::min(aIdx, bIdx);
                std::size_t const j = std::max(aIdx, bIdx);
                std::vector<Pt> pts = primPoints(objs[i]);
                auto ptsB = primPoints(objs[j]);
                pts.insert(pts.end(), ptsB.begin(), ptsB.end());
                auto hull = convexHullCCW(std::move(pts));
                if (hull.size() < 3) continue;
                double const refArea = primArea(objs[i]) + primArea(objs[j]);
                std::uint16_t const col = objs[i].color;

                // Try placing at targetIdx = j first, then targetIdx = i if no intervening conflict.
                Primitive bestPrim{};
                std::size_t chosenTarget = j;
                bool ok = fitSingleConvexPrimitive(
                    hull, refArea, true, 0.0, 1.0, col, objs[j].layer,
                    [&](std::vector<Pt> const& corners) {
                        Primitive probe{};
                        if (corners.size() == 3) {
                            std::vector<Primitive> tmp;
                            emitSingleTriangle(tmp, corners[0], corners[1], corners[2], 1.0, col, objs[j].layer);
                            if (tmp.size() != 1) return false;
                            probe = tmp.front();
                        } else if (corners.size() == 4) {
                            std::vector<Primitive> tmp;
                            if (!tryEmitParallelogram(tmp, corners[0], corners[1], corners[2], corners[3],
                                                      1.5, 1.0, col, objs[j].layer)) {
                                return false;
                            }
                            probe = tmp.front();
                        } else {
                            return false;
                        }
                        return checkCandidateSafe(probe, i, j, j, col);
                    },
                    bestPrim);
                if (ok && !checkCandidateSafe(bestPrim, i, j, j, col)) ok = false;

                if (!ok && !interveningColorConflict(i, j, col)) {
                    chosenTarget = i;
                    ok = fitSingleConvexPrimitive(
                        hull, refArea, true, 0.0, 1.0, col, objs[i].layer,
                        [&](std::vector<Pt> const& corners) {
                            Primitive probe{};
                            if (corners.size() == 3) {
                                std::vector<Primitive> tmp;
                                emitSingleTriangle(tmp, corners[0], corners[1], corners[2], 1.0, col, objs[i].layer);
                                if (tmp.size() != 1) return false;
                                probe = tmp.front();
                            } else if (corners.size() == 4) {
                                std::vector<Primitive> tmp;
                                if (!tryEmitParallelogram(tmp, corners[0], corners[1], corners[2], corners[3],
                                                          1.5, 1.0, col, objs[i].layer)) {
                                    return false;
                                }
                                probe = tmp.front();
                            } else {
                                return false;
                            }
                            return checkCandidateSafe(probe, i, j, i, col);
                        },
                        bestPrim);
                    if (ok && !checkCandidateSafe(bestPrim, i, j, i, col)) ok = false;
                }

                if (ok) {
                    commitMerge(bestPrim, i, j, chosenTarget);
                    if (bestPrim.kind == PrimitiveKind::Block) ++stats.parallelogramsMerged;
                    else ++stats.triPairsCollapsed;
                    anyMerged = true;
                    if (dead[aIdx]) break;
                }
            }
        }
    }

    if (anyMerged) {
        std::vector<Primitive> kept;
        kept.reserve(n);
        for (std::size_t i = 0; i < n; ++i) {
            if (!dead[i] && visCount[i] > 0) kept.push_back(objs[i]);
            else if (!dead[i] && visCount[i] <= 0) ++stats.occludedPruned;
        }
        objs = std::move(kept);
    }
}

void mergeEmitStats(SvgStats& dst, SvgStats const& src) {
    dst.ellipsesFitted += src.ellipsesFitted;
    dst.parallelogramsMerged += src.parallelogramsMerged;
    dst.coverVerticesCollapsed += src.coverVerticesCollapsed;
    dst.triPairsCollapsed += src.triPairsCollapsed;
}

// -------------------- Prepared Document (Invariant Across Budget Retries) --------------------

struct PreparedSvgDoc {
    double normW = 0.0;
    double normH = 0.0;
    std::vector<ParsedShape> shapes;
    std::vector<double> shapeAreas;
    QuantizedPalette quant;
    std::vector<OkLab> paletteLab;
    bool isPlanar = false;
    std::vector<std::unordered_map<int, double>> adjLen;
    LayerCoverGrid layeredCoverGrid;
    std::vector<std::int16_t> layeredZ;
    std::vector<BBox> shapeBoxes;
    std::vector<std::uint32_t> shapeVisPx;
    std::vector<std::uint8_t> shapeOccluded;
    std::vector<float> shapeMaxContrast;
};

PreparedSvgDoc prepareSvgDoc(
    ParsedSvgDoc const& rawDoc,
    SvgOptions const& options,
    std::vector<Color> const* forcedPalette = nullptr
) {
    PreparedSvgDoc prep;
    if (rawDoc.shapes.empty() || rawDoc.vbW <= 0.0 || rawDoc.vbH <= 0.0) return prep;

    // Normalize viewBox into [0, normW] x [0, normH] with max(normW, normH) == 1000.0.
    double const maxVb = std::max(rawDoc.vbW, rawDoc.vbH);
    double const toNorm = 1000.0 / maxVb;
    prep.normW = rawDoc.vbW * toNorm;
    prep.normH = rawDoc.vbH * toNorm;

    prep.shapes = rawDoc.shapes;
    prep.shapeAreas.assign(prep.shapes.size(), 0.0);

    auto normalizeOne = [&](std::size_t i) {
        auto& sh = prep.shapes[i];
        for (auto& r : sh.rings) {
            for (auto& s : r) {
                s.p0 = {(s.p0.x - rawDoc.vbX) * toNorm, (s.p0.y - rawDoc.vbY) * toNorm};
                s.p1 = {(s.p1.x - rawDoc.vbX) * toNorm, (s.p1.y - rawDoc.vbY) * toNorm};
                if (s.cubic) {
                    s.c1 = {(s.c1.x - rawDoc.vbX) * toNorm, (s.c1.y - rawDoc.vbY) * toNorm};
                    s.c2 = {(s.c2.x - rawDoc.vbX) * toNorm, (s.c2.y - rawDoc.vbY) * toNorm};
                }
            }
        }
        if (sh.isDirectEllipse) {
            sh.ellipseCenter = {(sh.ellipseCenter.x - rawDoc.vbX) * toNorm,
                                (sh.ellipseCenter.y - rawDoc.vbY) * toNorm};
            sh.ellipseRx *= toNorm;
            sh.ellipseRy *= toNorm;
        }
        if (sh.isDirectRect) {
            for (auto& c : sh.rectCorners) {
                c = {(c.x - rawDoc.vbX) * toNorm, (c.y - rawDoc.vbY) * toNorm};
            }
        }
        prep.shapeAreas[i] = normalizeShapeWinding(sh);
    };
    if (prep.shapes.size() >= 16) {
        parallelFor(prep.shapes.size(), normalizeOne);
    } else {
        for (std::size_t i = 0; i < prep.shapes.size(); ++i) normalizeOne(i);
    }

    // Quantize palette in OkLab (or map straight onto a caller-supplied global palette).
    prep.quant = quantizeShapeColors(prep.shapes, prep.shapeAreas, options, forcedPalette);
    prep.paletteLab.resize(prep.quant.palette.size());
    for (std::size_t i = 0; i < prep.quant.palette.size(); ++i) {
        prep.paletteLab[i] = rgbToOkLab(prep.quant.palette[i]);
    }

    // Detect whether the SVG is a planar partition (shared reversed half-edges).
    std::unordered_map<UndirSegKey, std::vector<int>, UndirSegHash> segOwners;
    std::size_t totalSegs = 0;
    for (int si = 0; si < static_cast<int>(prep.shapes.size()); ++si) {
        for (auto const& r : prep.shapes[static_cast<std::size_t>(si)].rings) {
            for (auto const& s : r) {
                if (segChordLen(s) < 1e-4 && !s.cubic) continue;
                segOwners[undirKeyOf(s)].push_back(si);
                ++totalSegs;
            }
        }
    }
    std::size_t matchedHalfEdges = 0;
    std::size_t tripleHalfEdges = 0;
    for (auto const& [k, owners] : segOwners) {
        if (owners.size() == 2 && owners[0] != owners[1]) matchedHalfEdges += 2;
        else if (owners.size() > 2) tripleHalfEdges += owners.size();
    }
    prep.isPlanar = totalSegs > 0 &&
        (matchedHalfEdges * 2 >= totalSegs) &&
        (tripleHalfEdges * 20 <= totalSegs);

    if (prep.isPlanar) {
        prep.adjLen.resize(prep.shapes.size());
        for (auto const& [k, owners] : segOwners) {
            if (owners.size() == 2 && owners[0] != owners[1]) {
                double dx = static_cast<double>(k.a.p1.x - k.a.p0.x) * 0.01;
                double dy = static_cast<double>(k.a.p1.y - k.a.p0.y) * 0.01;
                double len = std::max(std::hypot(dx, dy), 0.1);
                prep.adjLen[static_cast<std::size_t>(owners[0])][owners[1]] += len;
                prep.adjLen[static_cast<std::size_t>(owners[1])][owners[0]] += len;
            }
        }
    } else if (!prep.shapes.empty()) {
        std::size_t const nShapes = prep.shapes.size();
        prep.shapeBoxes.resize(nShapes);
        prep.layeredZ.assign(nShapes, 1);

        struct LayeredPolys {
            std::vector<std::vector<Pt>> outers;
            std::vector<std::vector<Pt>> holes;
            BBox box{};
            bool hasBox = false;
        };
        std::vector<LayeredPolys> shapePolys(nShapes);
        parallelFor(nShapes, [&](std::size_t i) {
            auto const& sh = prep.shapes[i];
            auto& out = shapePolys[i];
            if (sh.isDirectEllipse) {
                std::vector<Pt> ring;
                ring.reserve(32);
                for (int k = 0; k < 32; ++k) {
                    double a = 2.0 * kPiD * k / 32.0;
                    ring.push_back({sh.ellipseCenter.x + sh.ellipseRx * std::cos(a),
                                    sh.ellipseCenter.y + sh.ellipseRy * std::sin(a)});
                }
                out.box = polyBBox(ring);
                out.hasBox = true;
                out.outers.push_back(std::move(ring));
            } else if (sh.isDirectRect) {
                std::vector<Pt> ring(sh.rectCorners.begin(), sh.rectCorners.end());
                out.box = polyBBox(ring);
                out.hasBox = true;
                out.outers.push_back(std::move(ring));
            } else {
                for (auto const& r : sh.rings) {
                    auto flat = flattenRing(r, 1.5);
                    double a = polygonSignedArea(flat);
                    if (std::abs(a) < 0.5) continue;
                    if (a > 0.0) {
                        BBox bb = polyBBox(flat);
                        if (!out.hasBox) { out.box = bb; out.hasBox = true; }
                        else {
                            out.box.minX = std::min(out.box.minX, bb.minX);
                            out.box.minY = std::min(out.box.minY, bb.minY);
                            out.box.maxX = std::max(out.box.maxX, bb.maxX);
                            out.box.maxY = std::max(out.box.maxY, bb.maxY);
                        }
                        out.outers.push_back(std::move(flat));
                    } else {
                        out.holes.push_back(std::move(flat));
                    }
                }
            }
            prep.shapeBoxes[i] = out.box;
        });

        // Compact Z-layers from exact SVG paint order + bbox overlap graph so complex
        // SVGs (>950 shapes) keep compact Z depths (typically 1..40) instead of saturating at 950.
        for (std::size_t i = 0; i < nShapes; ++i) {
            if (!shapePolys[i].hasBox) continue;
            BBox const& bi = prep.shapeBoxes[i];
            int maxBelow = 0;
            for (std::size_t j = 0; j < i; ++j) {
                if (!shapePolys[j].hasBox) continue;
                BBox const& bj = prep.shapeBoxes[j];
                if (bj.maxX + 1.0 < bi.minX || bj.minX - 1.0 > bi.maxX ||
                    bj.maxY + 1.0 < bi.minY || bj.minY - 1.0 > bi.maxY) {
                    continue;
                }
                if (prep.layeredZ[j] > maxBelow) maxBelow = prep.layeredZ[j];
            }
            prep.layeredZ[i] = static_cast<std::int16_t>(std::min(maxBelow + 1, 940));
        }

        if (nShapes >= 2) {
            prep.layeredCoverGrid.init(prep.normW, prep.normH, 1024, -1);
            std::vector<LayerCoverGrid::RasterItem> items;
            items.reserve(nShapes);
            for (std::size_t i = 0; i < nShapes; ++i) {
                std::int16_t const z = prep.layeredZ[i];
                std::int32_t const id = static_cast<std::int32_t>(i);
                auto const& lp = shapePolys[i];
                auto const* hPtr = lp.holes.empty() ? nullptr : &lp.holes;
                for (auto const& o : lp.outers) {
                    auto item = prep.layeredCoverGrid.makeRasterItem(&o, hPtr, z, id);
                    if (item.y0 <= item.y1) items.push_back(item);
                }
            }
            prep.layeredCoverGrid.rasterizeBatchParallel(items);

            // Count visible pixels per shape & per-shape max boundary OkLab contrast in one sweep.
            prep.shapeVisPx.assign(nShapes, 0);
            prep.shapeOccluded.assign(nShapes, 0);
            prep.shapeMaxContrast.assign(nShapes, 0.35f);
            std::size_t const gw = static_cast<std::size_t>(prep.layeredCoverGrid.w);
            std::size_t const gh = static_cast<std::size_t>(prep.layeredCoverGrid.h);
            auto const& rawId = prep.layeredCoverGrid.rawId;
            std::vector<float> maxDelta(nShapes, 0.f);
            for (std::size_t y = 0; y < gh; ++y) {
                std::size_t const row = y * gw;
                for (std::size_t x = 0; x < gw; ++x) {
                    std::int32_t const id = rawId[row + x];
                    if (id < 0 || static_cast<std::size_t>(id) >= nShapes) continue;
                    ++prep.shapeVisPx[static_cast<std::size_t>(id)];
                    int const colA = prep.quant.shapeColor[static_cast<std::size_t>(id)];
                    if (x + 1 < gw) {
                        std::int32_t const idB = rawId[row + x + 1];
                        if (idB >= 0 && idB != id && static_cast<std::size_t>(idB) < nShapes) {
                            int const colB = prep.quant.shapeColor[static_cast<std::size_t>(idB)];
                            float const d = oklabDistance(
                                prep.paletteLab[static_cast<std::size_t>(colA)],
                                prep.paletteLab[static_cast<std::size_t>(colB)]);
                            if (d > maxDelta[static_cast<std::size_t>(id)]) maxDelta[static_cast<std::size_t>(id)] = d;
                            if (d > maxDelta[static_cast<std::size_t>(idB)]) maxDelta[static_cast<std::size_t>(idB)] = d;
                        }
                    }
                    if (y + 1 < gh) {
                        std::int32_t const idB = rawId[row + gw + x];
                        if (idB >= 0 && idB != id && static_cast<std::size_t>(idB) < nShapes) {
                            int const colB = prep.quant.shapeColor[static_cast<std::size_t>(idB)];
                            float const d = oklabDistance(
                                prep.paletteLab[static_cast<std::size_t>(colA)],
                                prep.paletteLab[static_cast<std::size_t>(colB)]);
                            if (d > maxDelta[static_cast<std::size_t>(id)]) maxDelta[static_cast<std::size_t>(id)] = d;
                            if (d > maxDelta[static_cast<std::size_t>(idB)]) maxDelta[static_cast<std::size_t>(idB)] = d;
                        }
                    }
                }
            }
            for (std::size_t i = 0; i < nShapes; ++i) {
                if (maxDelta[i] > 0.f) prep.shapeMaxContrast[i] = maxDelta[i];
                double const bw = prep.shapeBoxes[i].maxX - prep.shapeBoxes[i].minX;
                double const bh = prep.shapeBoxes[i].maxY - prep.shapeBoxes[i].minY;
                // Only skip genuinely sizable shapes that are 100% occluded (never skip hairline strokes).
                if (prep.shapeVisPx[i] == 0 && prep.shapeAreas[i] >= 120.0 && bw >= 4.0 && bh >= 4.0) {
                    prep.shapeOccluded[i] = 1;
                }
            }
        }
    }

    return prep;
}

// -------------------- Core Build (Single Pass) --------------------

SvgBuildResult buildSvgPlanOnce(PreparedSvgDoc const& prep, SvgOptions const& options) {
    auto const tStart = std::chrono::steady_clock::now();
    SvgBuildResult res;
    if (prep.shapes.empty() || prep.normW <= 0.0 || prep.normH <= 0.0) {
        res.error = tx("SVG vacio o sin geometria rellena", "Empty SVG or no filled geometry");
        return res;
    }

    double const normW = prep.normW;
    double const normH = prep.normH;
    int const dim = std::clamp(options.dimension, 16, 1024);
    int const planW = std::max(1, static_cast<int>(std::lround(normW * dim / 1000.0)));
    int const planH = std::max(1, static_cast<int>(std::lround(normH * dim / 1000.0)));
    double const toGrid = static_cast<double>(planW) / normW;

    auto const& shapes = prep.shapes;
    auto const& shapeAreas = prep.shapeAreas;
    auto const& quant = prep.quant;
    auto const& paletteLab = prep.paletteLab;
    bool const isPlanar = prep.isPlanar;

    res.stats.parsedShapes = static_cast<int>(shapes.size());
    res.stats.uniqueInputColors = quant.uniqueInputColors;
    res.stats.planarPartition = isPlanar;

    ImportPlan& plan = res.plan;
    plan.width = planW;
    plan.height = planH;
    plan.sourceFrames = 1;
    plan.sampledFrames = 1;
    plan.requestedDimension = dim;
    plan.actualDimension = dim;
    plan.sourceColorCount = quant.uniqueInputColors;
    plan.mode = ImportMode::Paint;
    plan.strategy = isPlanar ? "svg-planar" : "svg-layered";
    plan.palette = quant.palette;
    plan.frames.resize(1);
    plan.frames.front().delayMs = 100;

    bool hasBackdrop = false;

    if (isPlanar) {
        // ---- Planar Partition Path: Absorb Micro-Regions -> Fuse Same Color -> Eliminate Covered Holes ----
        std::vector<int> regionColor = quant.shapeColor;
        auto const& adjLen = prep.adjLen;

        // Absorb microscopic/low-impact regions into their dominant neighbor before fusion.
        for (int pass = 0; pass < 3; ++pass) {
            bool any = false;
            for (std::size_t i = 0; i < shapes.size(); ++i) {
                double area = shapeAreas[i];
                if (area >= options.minRegionArea) continue;
                auto const& nbrs = adjLen[i];
                if (nbrs.empty()) continue;
                float maxDelta = 0.f;
                int bestNbrColor = -1;
                double bestScore = -1.0;
                for (auto const& [nj, len] : nbrs) {
                    int nc = regionColor[static_cast<std::size_t>(nj)];
                    float d = oklabDistance(paletteLab[static_cast<std::size_t>(regionColor[i])],
                                            paletteLab[static_cast<std::size_t>(nc)]);
                    maxDelta = std::max(maxDelta, d);
                    double score = len / (0.15 + static_cast<double>(d));
                    if (score > bestScore) {
                        bestScore = score;
                        bestNbrColor = nc;
                    }
                }
                bool absorb = (area < 3.0) ||
                    (area * static_cast<double>(maxDelta) < static_cast<double>(options.minVisualImpact) * 2.2);
                if (absorb && bestNbrColor >= 0 && bestNbrColor != regionColor[i]) {
                    regionColor[i] = bestNbrColor;
                    ++res.stats.absorbedMicroRegions;
                    any = true;
                }
            }
            if (!any) break;
        }

        // Connected components of same-color regions (or 1 per shape if mergeSameColorRegions is false).
        struct UnifiedRegion {
            int color = 0;
            Ring outer;
            std::vector<Ring> holes;
            std::vector<Pt> outerFlat;
            BBox outerBox;
            Pt sample{};
            double outerArea = 0.0;
            bool touchesCanvasBorder = false;
            int depth = 1;
            bool skipped = false;
        };

        std::vector<UnifiedRegion> regions;
        std::vector<std::uint8_t> visited(shapes.size(), 0);

        for (std::size_t seed = 0; seed < shapes.size(); ++seed) {
            if (visited[seed]) continue;
            std::vector<int> comp;
            if (options.mergeSameColorRegions) {
                std::queue<int> q;
                q.push(static_cast<int>(seed));
                visited[seed] = 1;
                int const c = regionColor[seed];
                while (!q.empty()) {
                    int u = q.front();
                    q.pop();
                    comp.push_back(u);
                    for (auto const& [v, len] : adjLen[static_cast<std::size_t>(u)]) {
                        if (!visited[static_cast<std::size_t>(v)] && regionColor[static_cast<std::size_t>(v)] == c) {
                            visited[static_cast<std::size_t>(v)] = 1;
                            q.push(v);
                        }
                    }
                }
            } else {
                visited[seed] = 1;
                comp.push_back(static_cast<int>(seed));
            }

            // Collect directed half-edges and cancel exact opposite pairs inside the component!
            std::unordered_map<DirSegKey, std::vector<Seg>, DirSegHash> pool;
            for (int si : comp) {
                for (auto const& r : shapes[static_cast<std::size_t>(si)].rings) {
                    for (auto const& s : r) {
                        DirSegKey dk = dirKeyOf(s);
                        DirSegKey rk = reverseDirKey(dk);
                        auto it = pool.find(rk);
                        if (it != pool.end() && !it->second.empty()) {
                            it->second.pop_back();
                            if (it->second.empty()) pool.erase(it);
                        } else {
                            pool[dk].push_back(s);
                        }
                    }
                }
            }
            std::vector<Seg> boundary;
            for (auto& [k, vec] : pool) {
                for (auto& s : vec) boundary.push_back(std::move(s));
            }
            auto loops = chainHalfEdges(boundary);

            // Classify chained loops into outer loops (signed area > 0) and hole loops (< 0).
            std::vector<UnifiedRegion> compOuters;
            std::vector<std::pair<Ring, std::vector<Pt>>> compHoles;
            for (auto& lp : loops) {
                auto flat = flattenRing(lp, 1.5);
                double area = polygonSignedArea(flat);
                if (std::abs(area) < 0.5) continue;
                if (area > 0.0) {
                    UnifiedRegion ur;
                    ur.color = regionColor[seed];
                    ur.outer = std::move(lp);
                    ur.outerFlat = std::move(flat);
                    ur.outerBox = polyBBox(ur.outerFlat);
                    ur.sample = interiorSamplePoint(ur.outerFlat);
                    ur.outerArea = area;
                    for (auto const& p : ur.outerFlat) {
                        if (p.x <= 1.0 || p.y <= 1.0 || p.x >= normW - 1.0 || p.y >= normH - 1.0) {
                            ur.touchesCanvasBorder = true;
                            break;
                        }
                    }
                    compOuters.push_back(std::move(ur));
                } else {
                    compHoles.push_back({std::move(lp), std::move(flat)});
                }
            }
            // Assign each hole to the smallest enclosing outer loop of the same component.
            for (auto& [hRing, hFlat] : compHoles) {
                Pt hSample = interiorSamplePoint(hFlat);
                int bestO = -1;
                double bestA = 1e30;
                for (int oi = 0; oi < static_cast<int>(compOuters.size()); ++oi) {
                    auto const& o = compOuters[static_cast<std::size_t>(oi)];
                    if (o.outerArea < bestA && o.outerBox.contains(hSample) &&
                        pointInPolygon(hSample, o.outerFlat)) {
                        bestA = o.outerArea;
                        bestO = oi;
                    }
                }
                if (bestO >= 0) {
                    compOuters[static_cast<std::size_t>(bestO)].holes.push_back(std::move(hRing));
                }
            }
            for (auto& ur : compOuters) regions.push_back(std::move(ur));
        }
        res.stats.mergedRegions = static_cast<int>(regions.size());

        // Find dominant canvas-border color (for Backdrop or AutoBorder removal).
        std::vector<double> borderColorLen(quant.palette.size(), 0.0);
        for (auto const& r : regions) {
            if (!r.touchesCanvasBorder) continue;
            for (auto const& s : r.outer) {
                bool onEdge = (s.p0.x <= 1.0 && s.p1.x <= 1.0) ||
                              (s.p0.y <= 1.0 && s.p1.y <= 1.0) ||
                              (s.p0.x >= normW - 1.0 && s.p1.x >= normW - 1.0) ||
                              (s.p0.y >= normH - 1.0 && s.p1.y >= normH - 1.0);
                if (onEdge) borderColorLen[static_cast<std::size_t>(r.color)] += segChordLen(s);
            }
        }
        int backdropColor = -1;
        double maxBorder = 0.0;
        for (int ci = 0; ci < static_cast<int>(borderColorLen.size()); ++ci) {
            if (borderColorLen[static_cast<std::size_t>(ci)] > maxBorder) {
                maxBorder = borderColorLen[static_cast<std::size_t>(ci)];
                backdropColor = ci;
            }
        }
        if (maxBorder < (normW + normH) * 0.25) backdropColor = -1;

        // If AutoBorder: mark border-touching backdropColor regions as removed.
        std::vector<std::uint8_t> removedByAutoBorder(regions.size(), 0);
        if (options.background == BackgroundMode::AutoBorder && backdropColor >= 0) {
            for (std::size_t i = 0; i < regions.size(); ++i) {
                if (regions[i].color == backdropColor && regions[i].touchesCanvasBorder) {
                    removedByAutoBorder[i] = 1;
                    regions[i].skipped = true;
                }
            }
        }

        // Containment DAG & Covered-Hole Elimination!
        std::vector<std::vector<int>> dag(regions.size());
        std::vector<int> indeg(regions.size(), 0);

        if (options.eliminateCoveredHoles) {
            struct HoleElimOut {
                std::vector<std::uint8_t> keepMask;
                std::vector<int> children;
                int eliminated = 0;
            };
            std::vector<HoleElimOut> elimOuts(regions.size());
            parallelFor(regions.size(), [&](std::size_t i) {
                if (regions[i].skipped || regions[i].holes.empty()) return;
                auto& eo = elimOuts[i];
                eo.keepMask.assign(regions[i].holes.size(), 0);
                for (std::size_t hi = 0; hi < regions[i].holes.size(); ++hi) {
                    auto const& h = regions[i].holes[hi];
                    auto hFlat = flattenRing(h, 1.5);
                    double hArea = std::abs(polygonSignedArea(hFlat));
                    BBox hBox = polyBBox(hFlat);
                    bool containsRemoved = false;
                    std::vector<int> children;
                    for (std::size_t j = 0; j < regions.size(); ++j) {
                        if (j == i || regions[j].outerArea > hArea + 25.0) continue;
                        if (!hBox.contains(regions[j].sample)) continue;
                        if (pointInPolygon(regions[j].sample, hFlat)) {
                            if (removedByAutoBorder[j]) containsRemoved = true;
                            else children.push_back(static_cast<int>(j));
                        }
                    }
                    if (!containsRemoved && !children.empty()) {
                        for (int ch : children) eo.children.push_back(ch);
                        ++eo.eliminated;
                    } else {
                        eo.keepMask[hi] = 1;
                    }
                }
            });
            for (std::size_t i = 0; i < regions.size(); ++i) {
                if (regions[i].skipped || regions[i].holes.empty()) continue;
                auto const& eo = elimOuts[i];
                for (int ch : eo.children) {
                    dag[i].push_back(ch);
                    ++indeg[static_cast<std::size_t>(ch)];
                }
                res.stats.eliminatedHoles += eo.eliminated;
                if (eo.eliminated > 0) {
                    std::vector<Ring> keptHoles;
                    keptHoles.reserve(regions[i].holes.size() - static_cast<std::size_t>(eo.eliminated));
                    for (std::size_t hi = 0; hi < regions[i].holes.size(); ++hi) {
                        if (eo.keepMask[hi]) keptHoles.push_back(std::move(regions[i].holes[hi]));
                    }
                    regions[i].holes = std::move(keptHoles);
                }
            }
        }

        // Also detect stacked-over regions (e.g. OpenVector --layout stacked, where a smaller
        // region like an eye highlight or constellation sits directly inside a larger solid
        // region without a cutout hole): add DAG edge parent -> child so Z-order is exact!
        struct FlatHoleCache {
            std::vector<Pt> pts;
            BBox box;
        };
        std::vector<std::vector<FlatHoleCache>> keptHoleFlats(regions.size());
        parallelFor(regions.size(), [&](std::size_t i) {
            if (regions[i].skipped || regions[i].holes.empty()) return;
            keptHoleFlats[i].reserve(regions[i].holes.size());
            for (auto const& kh : regions[i].holes) {
                auto flat = flattenRing(kh, 1.5);
                BBox box = polyBBox(flat);
                keptHoleFlats[i].push_back({std::move(flat), box});
            }
        });

        std::vector<int> bestParents(regions.size(), -1);
        parallelFor(regions.size(), [&](std::size_t j) {
            if (regions[j].skipped || regions[j].touchesCanvasBorder) return;
            int bestParent = -1;
            double bestArea = 1e30;
            Pt const sample = regions[j].sample;
            double const jArea = regions[j].outerArea;
            for (std::size_t i = 0; i < regions.size(); ++i) {
                if (i == j || regions[i].skipped) continue;
                if (regions[i].outerArea <= jArea + 25.0) continue;
                if (regions[i].outerArea >= bestArea) continue;
                if (!regions[i].outerBox.contains(sample)) continue;
                if (!pointInPolygon(sample, regions[i].outerFlat)) continue;
                bool inKeptHole = false;
                for (auto const& kh : keptHoleFlats[i]) {
                    if (kh.box.contains(sample) && pointInPolygon(sample, kh.pts)) {
                        inKeptHole = true;
                        break;
                    }
                }
                if (inKeptHole) continue;
                bestArea = regions[i].outerArea;
                bestParent = static_cast<int>(i);
            }
            bestParents[j] = bestParent;
        });
        for (std::size_t j = 0; j < regions.size(); ++j) {
            int const bestParent = bestParents[j];
            if (bestParent >= 0) {
                auto& kids = dag[static_cast<std::size_t>(bestParent)];
                if (std::find(kids.begin(), kids.end(), static_cast<int>(j)) == kids.end()) {
                    kids.push_back(static_cast<int>(j));
                    ++indeg[j];
                }
            }
        }

        // Topological sort to compute Z-order depths.
        std::queue<int> topo;
        for (int i = 0; i < static_cast<int>(regions.size()); ++i) {
            if (indeg[static_cast<std::size_t>(i)] == 0) topo.push(i);
        }
        while (!topo.empty()) {
            int u = topo.front();
            topo.pop();
            for (int v : dag[static_cast<std::size_t>(u)]) {
                regions[static_cast<std::size_t>(v)].depth =
                    std::max(regions[static_cast<std::size_t>(v)].depth,
                             regions[static_cast<std::size_t>(u)].depth + 1);
                if (--indeg[static_cast<std::size_t>(v)] == 0) topo.push(v);
            }
        }

        // Emit single full-canvas backdrop Block at layer 0 when Keep + backdropColor found!
        // Only skip depth-1 backdrop-colored regions that actually touch the canvas border
        // (never skip interior white eye highlights / constellations / details!).
        if (options.background == BackgroundMode::Keep && options.useCanvasBackdrop && backdropColor >= 0) {
            hasBackdrop = true;
            plan.staticObjects.push_back({
                static_cast<float>(normW * 0.5 * toGrid),
                static_cast<float>(normH * 0.5 * toGrid),
                static_cast<float>(normW * toGrid),
                static_cast<float>(normH * toGrid),
                0.f,
                static_cast<std::uint16_t>(backdropColor),
                PrimitiveKind::Block,
                0,
                0
            });
            for (auto& r : regions) {
                if (!r.skipped && r.depth == 1 && r.touchesCanvasBorder && r.color == backdropColor) {
                    r.skipped = true;
                    ++res.stats.skippedBackdropRegions;
                }
            }
        }

        // Canonical Shared-Chain Flattening & Simplification across all surviving loops!
        // 1) Collect all unique undirected segments from surviving loops to find junction vertices.
        std::unordered_map<PtKey, std::unordered_set<UndirSegKey, UndirSegHash>, PtKeyHash> vertEdges;
        auto registerRing = [&](Ring const& r) {
            for (auto const& s : r) {
                UndirSegKey uk = undirKeyOf(s);
                vertEdges[quantPt(s.p0)].insert(uk);
                vertEdges[quantPt(s.p1)].insert(uk);
            }
        };
        for (auto const& r : regions) {
            if (r.skipped) continue;
            registerRing(r.outer);
            for (auto const& h : r.holes) registerRing(h);
        }

        auto isJunction = [&](PtKey pk) -> bool {
            auto it = vertEdges.find(pk);
            return it != vertEdges.end() && it->second.size() != 2;
        };
        auto isSharpCorner = [](Seg const& prev, Seg const& next) -> bool {
            double a1 = segEndAngle(prev);
            double a2 = segStartAngle(next);
            double diff = std::abs(std::fmod(a2 - a1 + 3.0 * kPiD, 2.0 * kPiD) - kPiD);
            return diff > (62.0 * kPiD / 180.0);
        };

        // Map each undirected segment to the two region colors on either side so we can
        // apply CONTRAST-ADAPTIVE simplification: crisp tight curves on high-contrast
        // edges (lineart/eyes/silhouette), aggressive savings on soft low-contrast shading!
        std::unordered_map<UndirSegKey, std::vector<int>, UndirSegHash> segColors;
        auto registerSegColors = [&](Ring const& r, int col) {
            for (auto const& s : r) {
                auto& vec = segColors[undirKeyOf(s)];
                if (std::find(vec.begin(), vec.end(), col) == vec.end()) vec.push_back(col);
            }
        };
        for (auto const& r : regions) {
            registerSegColors(r.outer, r.color);
            for (auto const& h : r.holes) registerSegColors(h, r.color);
        }

        auto chainContrast = [&](std::vector<Seg> const& chain, int selfColor) -> float {
            float maxD = 0.f;
            for (auto const& s : chain) {
                auto it = segColors.find(undirKeyOf(s));
                if (it == segColors.end()) continue;
                for (int c : it->second) {
                    if (c == selfColor) continue;
                    maxD = std::max(maxD, oklabDistance(
                        paletteLab[static_cast<std::size_t>(selfColor)],
                        paletteLab[static_cast<std::size_t>(c)]));
                }
            }
            // Border against backdrop or single-sided boundary -> treat as medium-high contrast.
            if (maxD <= 0.f && backdropColor >= 0 && selfColor != backdropColor) {
                maxD = oklabDistance(
                    paletteLab[static_cast<std::size_t>(selfColor)],
                    paletteLab[static_cast<std::size_t>(backdropColor)]);
            }
            return maxD > 0.f ? maxD : 0.35f;
        };

        auto contrastTols = [&](float delta) -> std::pair<double, double> {
            // High contrast (delta >= 0.32): crisp tight tolerance (0.80x).
            // Low contrast shading (delta <= 0.10): 2.1x tolerance & 3.2x area threshold!
            double t = std::clamp((0.32 - static_cast<double>(delta)) / 0.22, 0.0, 1.0);
            double devScale = 0.82 + 1.35 * t;
            double areaScale = 0.75 + 2.45 * t;
            return {options.simplifyTolerance * devScale, options.minTriangleArea * areaScale};
        };

        // Chain cache keyed by canonical sequence of DirSegKeys.
        struct ChainKey {
            std::vector<DirSegKey> segs;
            bool operator==(ChainKey const&) const = default;
        };
        struct ChainKeyHash {
            std::size_t operator()(ChainKey const& ck) const noexcept {
                DirSegHash sh;
                std::size_t h = ck.segs.size();
                for (auto const& s : ck.segs) {
                    h ^= sh(s) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
                }
                return h;
            }
        };

        // Assign real stacked Z-layers across regions so broad base fills sit below
        // medium shadows and thin lineart/highlights sit on top! This unlocks lossless
        // under-layer polygon simplification & 2->1 primitive collapsing at 0.00 dB loss.
        std::vector<double> regionThickness(regions.size(), 0.0);
        for (std::size_t i = 0; i < regions.size(); ++i) {
            double perim = 0.0;
            auto const& flat = regions[i].outerFlat;
            for (std::size_t k = 0; k < flat.size(); ++k) {
                perim += ptDist(flat[k], flat[(k + 1) % flat.size()]);
            }
            regionThickness[i] = regions[i].outerArea / std::max(perim, 1.0);
        }

        // Build region-level adjacency from surviving boundary segments.
        std::unordered_map<UndirSegKey, std::vector<int>, UndirSegHash> regSegOwners;
        auto addRegSegs = [&](Ring const& ring, int regIdx) {
            for (auto const& s : ring) {
                auto& vec = regSegOwners[undirKeyOf(s)];
                if (std::find(vec.begin(), vec.end(), regIdx) == vec.end()) vec.push_back(regIdx);
            }
        };
        for (int i = 0; i < static_cast<int>(regions.size()); ++i) {
            if (regions[static_cast<std::size_t>(i)].skipped) continue;
            addRegSegs(regions[static_cast<std::size_t>(i)].outer, i);
            for (auto const& h : regions[static_cast<std::size_t>(i)].holes) addRegSegs(h, i);
        }
        std::vector<std::unordered_set<int>> regAdj(regions.size());
        for (auto const& [k, owners] : regSegOwners) {
            for (std::size_t a = 0; a < owners.size(); ++a) {
                for (std::size_t b = a + 1; b < owners.size(); ++b) {
                    regAdj[static_cast<std::size_t>(owners[a])].insert(owners[b]);
                    regAdj[static_cast<std::size_t>(owners[b])].insert(owners[a]);
                }
            }
        }
        // Reverse DAG (parents of each region) so hole containment is always strictly honored.
        std::vector<std::vector<int>> dagParents(regions.size());
        for (int u = 0; u < static_cast<int>(dag.size()); ++u) {
            for (int v : dag[static_cast<std::size_t>(u)]) {
                dagParents[static_cast<std::size_t>(v)].push_back(u);
            }
        }

        // Emit order: hole-containment depth ASC, then effective thickness DESC (broad fills bottom, thin lineart top).
        std::vector<std::size_t> emitOrder(regions.size());
        std::iota(emitOrder.begin(), emitOrder.end(), 0);
        std::stable_sort(emitOrder.begin(), emitOrder.end(), [&](std::size_t a, std::size_t b) {
            if (regions[a].depth != regions[b].depth) return regions[a].depth < regions[b].depth;
            if (std::abs(regionThickness[a] - regionThickness[b]) > 0.25) {
                return regionThickness[a] > regionThickness[b];
            }
            return regions[a].outerArea > regions[b].outerArea;
        });

        // Assign strictly unique Z-layers (1..940) whenever active regions fit in the GD Z-order
        // budget! Having unique Z-orders lets lower broad fills expand losslessly across ALL
        // higher regions (even across thin lineart separators), unlocking massive cover collapse.
        std::size_t activeRegions = 0;
        for (std::size_t idx : emitOrder) {
            if (!regions[idx].skipped) ++activeRegions;
        }
        std::vector<std::int16_t> zRank(regions.size(), 0);
        if (activeRegions <= 940) {
            int nextZ = 1;
            for (std::size_t idx : emitOrder) {
                if (regions[idx].skipped) continue;
                zRank[idx] = static_cast<std::int16_t>(nextZ++);
            }
        } else {
            for (std::size_t idx : emitOrder) {
                if (regions[idx].skipped) continue;
                int z = 1;
                for (int p : dagParents[idx]) {
                    if (zRank[static_cast<std::size_t>(p)] > 0) {
                        z = std::max(z, static_cast<int>(zRank[static_cast<std::size_t>(p)]) + 1);
                    }
                }
                for (int nb : regAdj[idx]) {
                    if (zRank[static_cast<std::size_t>(nb)] > 0) {
                        z = std::max(z, static_cast<int>(zRank[static_cast<std::size_t>(nb)]) + 1);
                    }
                }
                zRank[idx] = static_cast<std::int16_t>(std::min(z, 940));
            }
        }

        // Pre-simplify every surviving region's boundary FIRST (flattening & VW simplification
        // of all unique canonical chains and closed loops runs in parallel across all CPU cores!).
        struct UniqueChainJob {
            std::vector<Seg> chain;
            bool reversed = false;
            double devTol = 0.0;
            double areaTol = 0.0;
            double gentle = 0.65;
        };
        struct ClosedLoopJob {
            Ring const* ring = nullptr;
            double devTol = 0.0;
            double areaTol = 0.0;
            std::size_t regIdx = 0;
            int holeIdx = -1;
        };
        struct SplitRingPlan {
            std::size_t regIdx = 0;
            int holeIdx = -1;
            std::vector<std::pair<std::size_t, bool>> parts;
        };

        std::unordered_map<ChainKey, std::size_t, ChainKeyHash> chainIndex;
        std::vector<UniqueChainJob> uniqueChains;
        std::vector<ClosedLoopJob> closedJobs;
        std::vector<SplitRingPlan> ringPlans;

        auto planRing = [&](Ring const& ring, int selfColor, std::size_t regIdx, int holeIdx) {
            std::size_t const m = ring.size();
            if (m == 0) return;
            std::vector<std::size_t> splits;
            for (std::size_t i = 0; i < m; ++i) {
                PtKey pk = quantPt(ring[i].p0);
                if (isJunction(pk) || isSharpCorner(ring[(i + m - 1) % m], ring[i])) {
                    splits.push_back(i);
                }
            }
            if (splits.empty()) {
                float delta = chainContrast(ring, selfColor);
                auto [devTol, areaTol] = contrastTols(delta);
                closedJobs.push_back({&ring, devTol, areaTol, regIdx, holeIdx});
                return;
            }
            SplitRingPlan rp;
            rp.regIdx = regIdx;
            rp.holeIdx = holeIdx;
            std::size_t const sc = splits.size();
            rp.parts.reserve(sc);
            for (std::size_t si = 0; si < sc; ++si) {
                std::size_t from = splits[si];
                std::size_t to = splits[(si + 1) % sc];
                std::vector<Seg> chain;
                std::size_t cur = from;
                do {
                    chain.push_back(ring[cur]);
                    cur = (cur + 1) % m;
                } while (cur != to);

                ChainKey fwd, rev;
                fwd.segs.reserve(chain.size());
                rev.segs.reserve(chain.size());
                for (auto const& s : chain) fwd.segs.push_back(dirKeyOf(s));
                for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
                    rev.segs.push_back(reverseDirKey(dirKeyOf(*it)));
                }
                bool const reversed = (rev.segs < fwd.segs);
                ChainKey const& canon = reversed ? rev : fwd;

                auto it = chainIndex.find(canon);
                std::size_t ci = 0;
                if (it == chainIndex.end()) {
                    float delta = chainContrast(chain, selfColor);
                    auto [devTol, areaTol] = contrastTols(delta);
                    double gentle = delta >= 0.30f ? 0.58 : (delta >= 0.16f ? 0.68 : 0.78);
                    ci = uniqueChains.size();
                    chainIndex.emplace(canon, ci);
                    uniqueChains.push_back({std::move(chain), reversed, devTol, areaTol, gentle});
                } else {
                    ci = it->second;
                }
                rp.parts.push_back({ci, reversed});
            }
            ringPlans.push_back(std::move(rp));
        };

        std::vector<std::vector<Pt>> simplifiedOuters(regions.size());
        std::vector<std::vector<std::vector<Pt>>> simplifiedHoles(regions.size());
        for (std::size_t idx : emitOrder) {
            auto const& r = regions[idx];
            if (r.skipped || zRank[idx] <= 0) continue;
            planRing(r.outer, r.color, idx, -1);
            simplifiedHoles[idx].resize(r.holes.size());
            for (std::size_t hi = 0; hi < r.holes.size(); ++hi) {
                planRing(r.holes[hi], r.color, idx, static_cast<int>(hi));
            }
        }

        std::vector<std::vector<Pt>> chainOutputs(uniqueChains.size());
        double const curveTolSq = options.curveTolerance * options.curveTolerance;
        parallelFor(uniqueChains.size(), [&](std::size_t ci) {
            auto const& job = uniqueChains[ci];
            std::vector<Pt> flat;
            flat.reserve(job.chain.size() * 2 + 1);
            if (!job.reversed) {
                flat.push_back(job.chain.front().p0);
                for (auto const& s : job.chain) {
                    if (!s.cubic) flat.push_back(s.p1);
                    else flattenCubicRec(s.p0, s.c1, s.c2, s.p1, curveTolSq, 0, flat);
                }
            } else {
                flat.push_back(job.chain.back().p1);
                for (auto it = job.chain.rbegin(); it != job.chain.rend(); ++it) {
                    Seg rs = reverseSeg(*it);
                    if (!rs.cubic) flat.push_back(rs.p1);
                    else flattenCubicRec(rs.p0, rs.c1, rs.c2, rs.p1, curveTolSq, 0, flat);
                }
            }
            chainOutputs[ci] = simplifyOpenChainVW(flat, job.devTol, job.areaTol, job.gentle);
        });

        std::vector<std::vector<Pt>> closedOutputs(closedJobs.size());
        parallelFor(closedJobs.size(), [&](std::size_t ji) {
            auto const& job = closedJobs[ji];
            auto flat = flattenRing(*job.ring, options.curveTolerance);
            closedOutputs[ji] = simplifyClosedLoopVW(flat, job.devTol, job.areaTol);
        });

        for (std::size_t ji = 0; ji < closedJobs.size(); ++ji) {
            auto const& job = closedJobs[ji];
            if (job.holeIdx < 0) simplifiedOuters[job.regIdx] = std::move(closedOutputs[ji]);
            else simplifiedHoles[job.regIdx][static_cast<std::size_t>(job.holeIdx)] = std::move(closedOutputs[ji]);
        }
        for (auto const& rp : ringPlans) {
            std::vector<Pt> result;
            for (auto const& [ci, reversed] : rp.parts) {
                auto const& pts = chainOutputs[ci];
                if (!reversed) {
                    for (std::size_t k = 0; k + 1 < pts.size(); ++k) result.push_back(pts[k]);
                } else {
                    for (std::size_t k = pts.size(); k-- > 1;) result.push_back(pts[k]);
                }
            }
            if (rp.holeIdx < 0) simplifiedOuters[rp.regIdx] = std::move(result);
            else simplifiedHoles[rp.regIdx][static_cast<std::size_t>(rp.holeIdx)] = std::move(result);
        }

        LayerCoverGrid coverGrid;
        coverGrid.init(normW, normH, 1024, hasBackdrop ? 0 : -1);
        std::vector<LayerCoverGrid::RasterItem> rasterItems;
        rasterItems.reserve(emitOrder.size());
        for (std::size_t idx : emitOrder) {
            auto const& r = regions[idx];
            if (r.skipped || zRank[idx] <= 0) continue;
            auto const* hPtr = simplifiedHoles[idx].empty() ? nullptr : &simplifiedHoles[idx];
            auto item = coverGrid.makeRasterItem(
                &simplifiedOuters[idx], hPtr, zRank[idx], static_cast<std::int32_t>(idx));
            if (item.y0 <= item.y1) rasterItems.push_back(item);
        }
        coverGrid.rasterizeBatchParallel(rasterItems);

        std::vector<std::vector<Primitive>> perRegionPrims(emitOrder.size());
        std::vector<SvgStats> perRegionStats(emitOrder.size());
        parallelFor(emitOrder.size(), [&](std::size_t k) {
            std::size_t const idx = emitOrder[k];
            auto const& r = regions[idx];
            if (r.skipped) return;
            auto outerHighRes = r.holes.empty() && options.detectEllipses
                ? flattenRing(r.outer, 0.45) : std::vector<Pt>{};
            emitPolygonPrimitives(
                perRegionPrims[k], simplifiedOuters[idx], outerHighRes, simplifiedHoles[idx], toGrid,
                static_cast<std::uint16_t>(r.color),
                zRank[idx],
                options, perRegionStats[k],
                &coverGrid, zRank[idx], static_cast<std::int32_t>(idx)
            );
        });
        for (std::size_t k = 0; k < emitOrder.size(); ++k) {
            auto& vec = perRegionPrims[k];
            plan.staticObjects.insert(
                plan.staticObjects.end(),
                std::make_move_iterator(vec.begin()),
                std::make_move_iterator(vec.end()));
            mergeEmitStats(res.stats, perRegionStats[k]);
        }
    } else {
        // ---- General Layered SVG Path (Figma / Illustrator / Icons / OpenVector Stacked) ----
        res.stats.mergedRegions = static_cast<int>(shapes.size());
        LayerCoverGrid const* cgPtr = prep.layeredCoverGrid.valid() ? &prep.layeredCoverGrid : nullptr;
        bool const hasZInfo = prep.layeredZ.size() == shapes.size();
        bool const hasOccInfo = prep.shapeOccluded.size() == shapes.size();
        bool const hasContrastInfo = prep.shapeMaxContrast.size() == shapes.size();

        // Detect full-canvas backdrop shape at bottom Z-layer (layeredZ == 1).
        std::vector<std::uint8_t> skipShape(shapes.size(), 0);
        int backdropShape = -1;
        if (hasZInfo && prep.shapeBoxes.size() == shapes.size()) {
            double const canvasArea = normW * normH;
            for (std::size_t i = 0; i < shapes.size(); ++i) {
                if (prep.layeredZ[i] != 1) continue;
                auto const& bb = prep.shapeBoxes[i];
                bool const spansCanvas =
                    bb.minX <= 2.0 && bb.minY <= 2.0 &&
                    bb.maxX >= normW - 2.0 && bb.maxY >= normH - 2.0 &&
                    shapeAreas[i] >= canvasArea * 0.96;
                if (spansCanvas) {
                    backdropShape = static_cast<int>(i);
                    break;
                }
            }
        }
        if (backdropShape >= 0) {
            if (options.background == BackgroundMode::AutoBorder) {
                skipShape[static_cast<std::size_t>(backdropShape)] = 1;
                ++res.stats.skippedBackdropRegions;
            } else if (options.useCanvasBackdrop) {
                hasBackdrop = true;
                skipShape[static_cast<std::size_t>(backdropShape)] = 1;
                plan.staticObjects.push_back({
                    static_cast<float>(normW * 0.5 * toGrid),
                    static_cast<float>(normH * 0.5 * toGrid),
                    static_cast<float>(normW * toGrid),
                    static_cast<float>(normH * toGrid),
                    0.f,
                    static_cast<std::uint16_t>(quant.shapeColor[static_cast<std::size_t>(backdropShape)]),
                    PrimitiveKind::Block,
                    0,
                    0
                });
            }
        }

        auto isHoleStrictlyCovered = [&](std::vector<Pt> const& hole, std::int16_t coverZ) -> bool {
            if (!cgPtr || !cgPtr->valid() || hole.size() < 3) return false;
            BBox const hb = polyBBox(hole);
            int const x0 = std::clamp(static_cast<int>(std::floor(hb.minX * cgPtr->toGridX)), 0, cgPtr->w - 1);
            int const x1 = std::clamp(static_cast<int>(std::ceil(hb.maxX * cgPtr->toGridX)), 0, cgPtr->w - 1);
            int const y0 = std::clamp(static_cast<int>(std::floor(hb.minY * cgPtr->toGridY)), 0, cgPtr->h - 1);
            int const y1 = std::clamp(static_cast<int>(std::ceil(hb.maxY * cgPtr->toGridY)), 0, cgPtr->h - 1);
            bool anySample = false;
            for (int gy = y0; gy <= y1; ++gy) {
                double const py = (static_cast<double>(gy) + 0.5) / cgPtr->toGridY;
                std::size_t const row = static_cast<std::size_t>(gy) * static_cast<std::size_t>(cgPtr->w);
                for (int gx = x0; gx <= x1; ++gx) {
                    Pt const p{(static_cast<double>(gx) + 0.5) / cgPtr->toGridX, py};
                    if (!pointInPolygon(p, hole)) continue;
                    anySample = true;
                    if (cgPtr->rawZ[row + static_cast<std::size_t>(gx)] <= coverZ) return false;
                }
            }
            if (!anySample) {
                Pt const s = interiorSamplePoint(hole);
                int const gx = std::clamp(static_cast<int>(std::floor(s.x * cgPtr->toGridX)), 0, cgPtr->w - 1);
                int const gy = std::clamp(static_cast<int>(std::floor(s.y * cgPtr->toGridY)), 0, cgPtr->h - 1);
                return cgPtr->rawZ[static_cast<std::size_t>(gy) * static_cast<std::size_t>(cgPtr->w) + gx] > coverZ;
            }
            return true;
        };

        std::vector<std::vector<Primitive>> perShapePrims(shapes.size());
        std::vector<SvgStats> perShapeStats(shapes.size());
        std::vector<int> perShapeOccluded(shapes.size(), 0);
        parallelFor(shapes.size(), [&](std::size_t i) {
            if (skipShape[i]) return;
            if (hasOccInfo && prep.shapeOccluded[i]) {
                perShapeOccluded[i] = 1;
                return;
            }
            auto const& sh = shapes[i];
            auto& out = perShapePrims[i];
            auto& st = perShapeStats[i];
            std::uint16_t const col = static_cast<std::uint16_t>(quant.shapeColor[i]);
            std::int16_t const layer = hasZInfo
                ? prep.layeredZ[i]
                : static_cast<std::int16_t>(std::min<std::size_t>(i + 1, 940));
            std::int16_t const coverZ = layer;
            std::int32_t const coverId = static_cast<std::int32_t>(i);
            if (sh.isDirectEllipse) {
                out.push_back({
                    static_cast<float>(sh.ellipseCenter.x * toGrid),
                    static_cast<float>(sh.ellipseCenter.y * toGrid),
                    static_cast<float>(sh.ellipseRx * 2.0 * toGrid),
                    static_cast<float>(sh.ellipseRy * 2.0 * toGrid),
                    static_cast<float>(sh.ellipseAngleRad * 180.0 / kPiD),
                    col, PrimitiveKind::Circle, layer, 0
                });
                ++st.ellipsesFitted;
                return;
            }
            if (sh.isDirectRect && tryEmitParallelogram(
                    out, sh.rectCorners[0], sh.rectCorners[1],
                    sh.rectCorners[2], sh.rectCorners[3], options.quadTolerance,
                    toGrid, col, layer)) {
                ++st.parallelogramsMerged;
                return;
            }

            // Gentle contrast-adaptive simplification (tight on lineart/high-contrast, mild savings on soft shading).
            float const delta = hasContrastInfo ? prep.shapeMaxContrast[i] : 0.35f;
            double const tSoft = std::clamp((0.30 - static_cast<double>(delta)) / 0.18, 0.0, 1.0);
            double const devTol = options.simplifyTolerance * (0.82 + 0.46 * tSoft);
            double const areaTol = options.minTriangleArea * (0.78 + 0.90 * tSoft);

            // Classify subpaths into outer rings & holes, dropping holes 100% covered by higher Z.
            std::vector<std::vector<Pt>> outers, outersHi, holes;
            for (auto const& r : sh.rings) {
                auto flat = flattenRing(r, options.curveTolerance);
                auto simp = simplifyClosedLoopVW(flat, devTol, areaTol);
                double a = polygonSignedArea(simp);
                if (std::abs(a) < 0.5) continue;
                if (a > 0.0) {
                    outers.push_back(std::move(simp));
                    outersHi.push_back(std::move(flat));
                } else if (options.eliminateCoveredHoles && isHoleStrictlyCovered(simp, coverZ)) {
                    ++st.eliminatedHoles;
                } else {
                    holes.push_back(std::move(simp));
                }
            }
            if (outers.empty()) return;
            if (outers.size() == 1) {
                emitPolygonPrimitives(out, outers[0], outersHi[0], holes,
                                      toGrid, col, layer, options, st, cgPtr, coverZ, coverId);
            } else {
                std::vector<BBox> boxes;
                std::vector<double> oAreas;
                boxes.reserve(outers.size());
                oAreas.reserve(outers.size());
                for (auto const& o : outers) {
                    boxes.push_back(polyBBox(o));
                    oAreas.push_back(std::abs(polygonSignedArea(o)));
                }
                std::vector<std::vector<std::vector<Pt>>> groupedHoles(outers.size());
                for (auto& h : holes) {
                    Pt hs = interiorSamplePoint(h);
                    int bestO = -1;
                    double bestA = 1e30;
                    for (int oi = 0; oi < static_cast<int>(outers.size()); ++oi) {
                        if (oAreas[static_cast<std::size_t>(oi)] < bestA &&
                            boxes[static_cast<std::size_t>(oi)].contains(hs) &&
                            pointInPolygon(hs, outers[static_cast<std::size_t>(oi)])) {
                            bestA = oAreas[static_cast<std::size_t>(oi)];
                            bestO = oi;
                        }
                    }
                    if (bestO >= 0) groupedHoles[static_cast<std::size_t>(bestO)].push_back(std::move(h));
                }
                for (std::size_t oi = 0; oi < outers.size(); ++oi) {
                    emitPolygonPrimitives(out, outers[oi], outersHi[oi], groupedHoles[oi],
                                          toGrid, col, layer, options, st, cgPtr, coverZ, coverId);
                }
            }
        });
        std::size_t totalOut = plan.staticObjects.size();
        for (auto const& vec : perShapePrims) totalOut += vec.size();
        plan.staticObjects.reserve(totalOut);
        for (std::size_t i = 0; i < shapes.size(); ++i) {
            res.stats.occludedPruned += perShapeOccluded[i];
            res.stats.eliminatedHoles += perShapeStats[i].eliminatedHoles;
            auto& vec = perShapePrims[i];
            plan.staticObjects.insert(
                plan.staticObjects.end(),
                std::make_move_iterator(vec.begin()),
                std::make_move_iterator(vec.end()));
            mergeEmitStats(res.stats, perShapeStats[i]);
        }
    }

    // Post-conversion visibility & perceptual impact pruning (0 occluded, 0 useless micro-objects!).
    pruneLowImpactPrimitives(plan, options, res.stats, hasBackdrop);
    // Post-emission lossless 2->1 primitive consolidation (pixel-verified 0.00 dB loss!).
    consolidatePlanPrimitives(plan, options, res.stats, hasBackdrop);
    finalizePlanCounts(plan);

    auto const tEnd = std::chrono::steady_clock::now();
    res.stats.elapsedMs =
        std::chrono::duration<double, std::milli>(tEnd - tStart).count();
    return res;
}

} // namespace

bool isSvgFile(std::filesystem::path const& path) {
    auto ext = path.extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == ".svg";
}

bool isSvgBytes(std::uint8_t const* data, std::size_t size) {
    if (!data || size < 10) return false;
    std::size_t const probeLen = std::min<std::size_t>(size, 2048);
    std::string_view sv(reinterpret_cast<char const*>(data), probeLen);
    if (sv.find('\0') != std::string_view::npos) return false;
    if (sv.starts_with("\xEF\xBB\xBF")) sv.remove_prefix(3);
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) sv.remove_prefix(1);
    if (sv.empty() || sv.front() != '<') return false;
    std::string lower = toLower(sv);
    return lower.find("<svg") != std::string::npos;
}

bool probeSvgDimensions(std::string_view svgContent, int& width, int& height) {
    width = 0;
    height = 0;

    // Fast path: read viewBox / width / height from the <svg> start tag without parsing every path.
    std::size_t pos = 0;
    double vbW = 0.0, vbH = 0.0;
    bool foundSvgTag = false;
    while (pos < svgContent.size()) {
        std::size_t lt = svgContent.find('<', pos);
        if (lt == std::string_view::npos) break;
        pos = lt + 1;
        if (pos >= svgContent.size()) break;
        if (svgContent.substr(lt, 4) == "<!--") {
            std::size_t endC = svgContent.find("-->", lt + 4);
            pos = (endC == std::string_view::npos) ? svgContent.size() : endC + 3;
            continue;
        }
        if (svgContent[pos] == '?' || svgContent[pos] == '!') {
            std::size_t gt = svgContent.find('>', pos);
            pos = (gt == std::string_view::npos) ? svgContent.size() : gt + 1;
            continue;
        }
        if (svgContent[pos] == '/') {
            std::size_t gt = svgContent.find('>', pos);
            pos = (gt == std::string_view::npos) ? svgContent.size() : gt + 1;
            continue;
        }
        std::size_t nameStart = pos;
        while (pos < svgContent.size() &&
               !std::isspace(static_cast<unsigned char>(svgContent[pos])) &&
               svgContent[pos] != '>' && svgContent[pos] != '/') {
            ++pos;
        }
        std::string tag = toLower(svgContent.substr(nameStart, pos - nameStart));
        if (auto colon = tag.rfind(':'); colon != std::string::npos) {
            tag = tag.substr(colon + 1);
        }
        if (tag != "svg") {
            std::size_t gt = svgContent.find('>', pos);
            pos = (gt == std::string_view::npos) ? svgContent.size() : gt + 1;
            continue;
        }
        foundSvgTag = true;
        std::unordered_map<std::string, std::string> attrs;
        while (pos < svgContent.size()) {
            while (pos < svgContent.size() && std::isspace(static_cast<unsigned char>(svgContent[pos]))) ++pos;
            if (pos >= svgContent.size() || svgContent[pos] == '>') {
                if (pos < svgContent.size()) ++pos;
                break;
            }
            if (svgContent[pos] == '/' && pos + 1 < svgContent.size() && svgContent[pos + 1] == '>') {
                pos += 2;
                break;
            }
            std::size_t kStart = pos;
            while (pos < svgContent.size() &&
                   !std::isspace(static_cast<unsigned char>(svgContent[pos])) &&
                   svgContent[pos] != '=' && svgContent[pos] != '>' && svgContent[pos] != '/') {
                ++pos;
            }
            std::string key = toLower(svgContent.substr(kStart, pos - kStart));
            while (pos < svgContent.size() && std::isspace(static_cast<unsigned char>(svgContent[pos]))) ++pos;
            std::string val;
            if (pos < svgContent.size() && svgContent[pos] == '=') {
                ++pos;
                while (pos < svgContent.size() && std::isspace(static_cast<unsigned char>(svgContent[pos]))) ++pos;
                if (pos < svgContent.size() && (svgContent[pos] == '"' || svgContent[pos] == '\'')) {
                    char q = svgContent[pos++];
                    std::size_t vStart = pos;
                    while (pos < svgContent.size() && svgContent[pos] != q) ++pos;
                    val = std::string(svgContent.substr(vStart, pos - vStart));
                    if (pos < svgContent.size()) ++pos;
                } else {
                    std::size_t vStart = pos;
                    while (pos < svgContent.size() &&
                           !std::isspace(static_cast<unsigned char>(svgContent[pos])) &&
                           svgContent[pos] != '>') ++pos;
                    val = std::string(svgContent.substr(vStart, pos - vStart));
                }
            }
            if (!key.empty()) attrs[key] = std::move(val);
        }
        if (auto vb = attrs.find("viewbox"); vb != attrs.end()) {
            auto nums = parseNumbers(vb->second);
            if (nums.size() >= 4) {
                vbW = nums[2];
                vbH = nums[3];
            }
        }
        if (vbW <= 0.0 && attrs.count("width")) vbW = parseLength(attrs["width"]);
        if (vbH <= 0.0 && attrs.count("height")) vbH = parseLength(attrs["height"]);
        break;
    }

    if (foundSvgTag && vbW > 0.0 && vbH > 0.0) {
        // Confirm at least one drawable shape tag exists without parsing path coordinates.
        bool hasShapeTag = false;
        while (pos < svgContent.size()) {
            std::size_t lt = svgContent.find('<', pos);
            if (lt == std::string_view::npos || lt + 2 >= svgContent.size()) break;
            pos = lt + 1;
            char c = static_cast<char>(std::tolower(static_cast<unsigned char>(svgContent[pos])));
            if (c == 'p' || c == 'r' || c == 'c' || c == 'e') {
                std::size_t end = pos;
                while (end < svgContent.size() && end - pos < 16 &&
                       !std::isspace(static_cast<unsigned char>(svgContent[end])) &&
                       svgContent[end] != '>' && svgContent[end] != '/') {
                    ++end;
                }
                std::string t = toLower(svgContent.substr(pos, end - pos));
                if (t == "path" || t == "rect" || t == "circle" || t == "ellipse" || t == "polygon") {
                    hasShapeTag = true;
                    break;
                }
            }
        }
        if (hasShapeTag) {
            width = std::clamp(static_cast<int>(std::lround(vbW)), 1, 8192);
            height = std::clamp(static_cast<int>(std::lround(vbH)), 1, 8192);
            return true;
        }
    }

    auto doc = parseSvgDocument(svgContent);
    if (doc.shapes.empty() || doc.vbW <= 0.0 || doc.vbH <= 0.0) return false;
    width = std::clamp(static_cast<int>(std::lround(doc.vbW)), 1, 8192);
    height = std::clamp(static_cast<int>(std::lround(doc.vbH)), 1, 8192);
    return true;
}

SvgOptions svgOptionsFromImportOptions(Options const& options) {
    SvgOptions svg;
    svg.dimension = options.autoResolution
        ? 256
        : std::clamp(options.maxDimension, 16, kMaxImportDimension);
    svg.maxColors = std::clamp(options.maxColors, 1, 64);
    svg.objectBudget = std::clamp(options.objectBudget, 100, 50000);
    svg.background = options.background;
    if (options.optimize) {
        svg.minColorDistance = 0.024f;
        svg.curveTolerance = 0.85f;
        svg.simplifyTolerance = 1.35f;
        svg.minTriangleArea = 14.0f;
        svg.quadTolerance = 0.65f;
        svg.ellipseTolerance = 1.40f;
        svg.minRegionArea = 24.0f;
        svg.minVisibleArea = 6.0f;
        svg.minVisualImpact = 2.0f;
    } else {
        svg.minColorDistance = 0.018f;
        svg.curveTolerance = 0.45f;
        svg.simplifyTolerance = 0.70f;
        svg.minTriangleArea = 6.0f;
        svg.quadTolerance = 0.45f;
        svg.ellipseTolerance = 1.15f;
        svg.minRegionArea = 14.0f;
        svg.minVisibleArea = 4.0f;
        svg.minVisualImpact = 1.3f;
    }
    return svg;
}

SvgBuildResult buildSvgPlan(std::string_view svgContent, SvgOptions const& options) {
    auto const tTotalStart = std::chrono::steady_clock::now();
    auto doc = parseSvgDocument(svgContent);
    if (doc.shapes.empty() || doc.vbW <= 0.0 || doc.vbH <= 0.0) {
        SvgBuildResult err;
        err.error = tx("No se encontro geometria rellena valida en el SVG",
                       "No valid filled geometry found in the SVG");
        return err;
    }

    SvgOptions cur = options;
    auto prep = prepareSvgDoc(doc, cur);
    auto best = buildSvgPlanOnce(prep, cur);
    if (!best || cur.objectBudget <= 0 ||
        static_cast<int>(best.plan.totalObjects) <= cur.objectBudget) {
        best.stats.elapsedMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - tTotalStart).count();
        return best;
    }

    // Automatically relax tolerances cleanly to fit objectBudget without collapsing thin lineart!
    for (int attempt = 0; attempt < 8; ++attempt) {
        double ratio = static_cast<double>(best.plan.totalObjects) /
                       static_cast<double>(std::max(cur.objectBudget, 100));
        float factor = static_cast<float>(std::clamp(std::sqrt(ratio) * 1.08, 1.12, 1.65));
        // Cap simplifyTolerance so thin 4px outlines never collapse on themselves;
        // absorb more low-contrast micro-regions & increase area threshold instead!
        cur.curveTolerance = std::min(cur.curveTolerance * factor, 2.2f);
        cur.simplifyTolerance = std::min(cur.simplifyTolerance * factor, 2.4f);
        cur.minTriangleArea *= factor * 1.45f;
        cur.quadTolerance = std::min(cur.quadTolerance * std::min(factor, 1.2f), 0.95f);
        cur.minRegionArea *= factor * 1.45f;
        cur.minVisibleArea *= std::min(factor, 1.35f);
        cur.minVisualImpact *= factor * 1.25f;
        best = buildSvgPlanOnce(prep, cur);
        if (!best || static_cast<int>(best.plan.totalObjects) <= cur.objectBudget) break;
    }
    best.stats.elapsedMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - tTotalStart).count();
    return best;
}

namespace {

constexpr std::size_t kAnimPlaybackTriggerLimit = 512;

SvgBuildResult buildPreparedSvgPlanWithBudget(PreparedSvgDoc const& prep, SvgOptions cur) {
    auto best = buildSvgPlanOnce(prep, cur);
    if (!best || cur.objectBudget <= 0 ||
        static_cast<int>(best.plan.totalObjects) <= cur.objectBudget) {
        return best;
    }
    for (int attempt = 0; attempt < 8; ++attempt) {
        double const ratio = static_cast<double>(best.plan.totalObjects) /
                             static_cast<double>(std::max(cur.objectBudget, 100));
        float const factor = static_cast<float>(std::clamp(std::sqrt(ratio) * 1.08, 1.12, 1.65));
        cur.curveTolerance = std::min(cur.curveTolerance * factor, 2.2f);
        cur.simplifyTolerance = std::min(cur.simplifyTolerance * factor, 2.4f);
        cur.minTriangleArea *= factor * 1.45f;
        cur.quadTolerance = std::min(cur.quadTolerance * std::min(factor, 1.2f), 0.95f);
        cur.minRegionArea *= factor * 1.45f;
        cur.minVisibleArea *= std::min(factor, 1.35f);
        cur.minVisualImpact *= factor * 1.25f;
        best = buildSvgPlanOnce(prep, cur);
        if (!best || static_cast<int>(best.plan.totalObjects) <= cur.objectBudget) break;
    }
    return best;
}

std::vector<Color> buildUnifiedSvgPalette(
    std::vector<ParsedSvgDoc> const& docs,
    std::vector<int> const& refCounts,
    SvgOptions const& options,
    int& uniqueInputColorsOut
) {
    struct PaletteCluster {
        OkLab lab{};
        double weight = 0.0;
    };
    std::unordered_map<std::uint32_t, double> rgbWeights;
    for (std::size_t u = 0; u < docs.size(); ++u) {
        auto const& doc = docs[u];
        double const maxVb = std::max(doc.vbW, doc.vbH);
        double const toNorm = maxVb > 0.0 ? (1000.0 / maxVb) : 1.0;
        double const areaScale = toNorm * toNorm * static_cast<double>(std::max(refCounts[u], 1));
        for (auto const& sh : doc.shapes) {
            double area = 0.0;
            if (sh.isDirectEllipse) {
                area = kPiD * sh.ellipseRx * sh.ellipseRy;
            } else if (sh.isDirectRect) {
                area = std::abs(polygonSignedArea(
                    std::vector<Pt>(sh.rectCorners.begin(), sh.rectCorners.end())));
            } else {
                for (auto const& r : sh.rings) {
                    area += std::abs(polygonSignedArea(flattenRing(r, 2.0)));
                }
            }
            std::uint32_t const key =
                (static_cast<std::uint32_t>(sh.color.r) << 16) |
                (static_cast<std::uint32_t>(sh.color.g) << 8) |
                static_cast<std::uint32_t>(sh.color.b);
            rgbWeights[key] += std::max(1.0, area * areaScale);
        }
    }

    uniqueInputColorsOut = static_cast<int>(rgbWeights.size());
    std::vector<PaletteCluster> clusters;
    clusters.reserve(rgbWeights.size());
    for (auto const& [key, w] : rgbWeights) {
        Color const c{
            static_cast<std::uint8_t>((key >> 16) & 0xFF),
            static_cast<std::uint8_t>((key >> 8) & 0xFF),
            static_cast<std::uint8_t>(key & 0xFF)
        };
        clusters.push_back({rgbToOkLab(c), w});
    }
    if (clusters.empty()) return {};

    std::sort(clusters.begin(), clusters.end(), [](auto const& a, auto const& b) {
        return a.weight > b.weight;
    });

    std::vector<PaletteCluster> compact;
    compact.reserve(clusters.size());
    float const mergeThresh = std::max(options.minColorDistance, 0.015f);
    for (auto const& cl : clusters) {
        int bestIdx = -1;
        float bestDist = mergeThresh;
        for (std::size_t j = 0; j < compact.size(); ++j) {
            float const d = oklabDistance(cl.lab, compact[j].lab);
            if (d < bestDist) {
                bestDist = d;
                bestIdx = static_cast<int>(j);
            }
        }
        if (bestIdx >= 0) {
            auto& dst = compact[static_cast<std::size_t>(bestIdx)];
            double const total = dst.weight + cl.weight;
            double const ratio = total > 0.0 ? (cl.weight / total) : 0.5;
            dst.lab = {
                static_cast<float>(dst.lab.L * (1.0 - ratio) + cl.lab.L * ratio),
                static_cast<float>(dst.lab.a * (1.0 - ratio) + cl.lab.a * ratio),
                static_cast<float>(dst.lab.b * (1.0 - ratio) + cl.lab.b * ratio)
            };
            dst.weight = total;
        } else {
            compact.push_back(cl);
        }
    }
    clusters = std::move(compact);

    std::size_t const maxColors = static_cast<std::size_t>(std::clamp(options.maxColors, 1, 64));
    while (clusters.size() > maxColors) {
        std::size_t bestA = 0;
        std::size_t bestB = 1;
        float bestDist = std::numeric_limits<float>::max();
        for (std::size_t a = 0; a < clusters.size(); ++a) {
            for (std::size_t b = a + 1; b < clusters.size(); ++b) {
                float const d = oklabDistance(clusters[a].lab, clusters[b].lab);
                if (d < bestDist) {
                    bestDist = d;
                    bestA = a;
                    bestB = b;
                }
            }
        }
        double const total = clusters[bestA].weight + clusters[bestB].weight;
        double const ratio = total > 0.0 ? (clusters[bestB].weight / total) : 0.5;
        clusters[bestA].lab = {
            static_cast<float>(clusters[bestA].lab.L * (1.0 - ratio) + clusters[bestB].lab.L * ratio),
            static_cast<float>(clusters[bestA].lab.a * (1.0 - ratio) + clusters[bestB].lab.a * ratio),
            static_cast<float>(clusters[bestA].lab.b * (1.0 - ratio) + clusters[bestB].lab.b * ratio)
        };
        clusters[bestA].weight = total;
        clusters.erase(clusters.begin() + static_cast<std::ptrdiff_t>(bestB));
    }

    std::vector<Color> palette;
    palette.reserve(clusters.size());
    for (auto const& cl : clusters) palette.push_back(oklabToRgb(cl.lab));
    return palette;
}

float wrapAngleDeg(float deg, float period) {
    float r = std::fmod(deg, period);
    if (r < 0.f) r += period;
    if (r >= period - 1e-4f || r < 1e-4f) r = 0.f;
    return r;
}

float angleDiffPeriodic(float a, float b, float period) {
    float d = std::fmod(std::abs(a - b), period);
    return std::min(d, period - d);
}

Primitive canonicalizePrimitive(Primitive p) {
    p.rotation = wrapAngleDeg(p.rotation, 360.f);
    if (p.kind == PrimitiveKind::Block && std::abs(p.skew) < 0.1f) {
        while (p.rotation >= 90.f - 1e-3f) {
            p.rotation -= 90.f;
            std::swap(p.width, p.height);
        }
        p.rotation = wrapAngleDeg(p.rotation, 90.f);
        p.skew = 0.f;
    } else if (p.kind == PrimitiveKind::Circle) {
        if (std::abs(p.width - p.height) < 0.15f) {
            p.rotation = 0.f;
        } else {
            p.rotation = wrapAngleDeg(p.rotation, 180.f);
        }
    }
    return p;
}

bool primitivesMatchTolerant(
    Primitive const& a,
    Primitive const& b,
    float posTol = 0.35f,
    float sizeTol = 0.45f,
    float angTol = 1.5f
) {
    if (a.kind != b.kind || a.color != b.color) return false;
    if (std::abs(a.x - b.x) > posTol || std::abs(a.y - b.y) > posTol) return false;
    if (std::abs(a.width - b.width) > sizeTol || std::abs(a.height - b.height) > sizeTol) return false;
    if (std::abs(a.skew - b.skew) > angTol) return false;
    float const period = (a.kind == PrimitiveKind::Block && std::abs(a.skew) < 0.1f &&
                          std::abs(a.width - a.height) < sizeTol)
        ? 90.f
        : (a.kind == PrimitiveKind::Circle ? 180.f : 360.f);
    return angleDiffPeriodic(a.rotation, b.rotation, period) <= angTol;
}

bool primitivesMatchForMotion(Primitive const& a, Primitive const& b) {
    if (a.kind != b.kind || a.color != b.color) return false;
    if (std::abs(a.width - b.width) > 0.55f || std::abs(a.height - b.height) > 0.55f) return false;
    if (std::abs(a.skew - b.skew) > 2.0f) return false;
    float const period = (a.kind == PrimitiveKind::Block && std::abs(a.skew) < 0.1f &&
                          std::abs(a.width - a.height) < 0.55f)
        ? 90.f
        : (a.kind == PrimitiveKind::Circle ? 180.f : 360.f);
    return angleDiffPeriodic(a.rotation, b.rotation, period) <= 2.0f;
}

struct AnimTimelineEntry {
    int delayMs = 100;
    std::size_t uniqueIdx = 0;
};

int maskPopcount(std::vector<std::uint64_t> const& mask) {
    int count = 0;
    for (std::uint64_t word : mask) {
        while (word) {
            word &= (word - 1);
            ++count;
        }
    }
    return count;
}

bool maskAllSet(std::vector<std::uint64_t> const& mask, int frameCount) {
    return maskPopcount(mask) >= frameCount;
}

std::size_t trackAlphaTransitionCount(
    std::vector<std::uint64_t> const& mask,
    int frameCount,
    bool loop
) {
    if (frameCount <= 1) return 0;
    std::size_t count = 0;
    if (!visibleAt(mask, 0)) ++count;
    std::size_t const first = loop ? 0 : 1;
    for (int f = static_cast<int>(first); f < frameCount; ++f) {
        int const prev = f == 0 ? frameCount - 1 : f - 1;
        if (visibleAt(mask, f) != visibleAt(mask, prev)) ++count;
    }
    return count;
}

void setMaskBit(std::vector<std::uint64_t>& mask, int frame) {
    std::size_t const w = static_cast<std::size_t>(frame / 64);
    if (w < mask.size()) mask[w] |= (std::uint64_t{1} << (frame % 64));
}

void clearMaskBit(std::vector<std::uint64_t>& mask, int frame) {
    std::size_t const w = static_cast<std::size_t>(frame / 64);
    if (w < mask.size()) mask[w] &= ~(std::uint64_t{1} << (frame % 64));
}

// 5-Stage Cross-Frame Object Reuse Engine:
//   A) Canonicalization & tolerant layer-independent matching
//   B) Occlusion-aware static & temporal persistence lifting
//   C) Rigid-body & global-pan motion track discovery (snap=true)
//   D) Multi-frame VisibilityTrack sharing + trigger-aware coalescing
//   E) Exact trigger & primitive accounting matching GifObjectEmitter::prepareImport
ImportPlan assembleAnimatedSvgPlan(
    std::vector<SvgBuildResult> const& perUnique,
    std::vector<AnimTimelineEntry> const& timeline,
    std::vector<Color> const& globalPalette,
    int planW,
    int planH,
    int dim,
    int sourceFrameCount,
    int uniqueInputColors,
    bool loop,
    bool enableMotion
) {
    std::size_t const uniqueCount = perUnique.size();
    std::size_t const frameCount = timeline.size();
    int const frameCountI = static_cast<int>(frameCount);
    std::size_t const words = (frameCount + 63) / 64;

    ImportPlan plan;
    plan.width = planW;
    plan.height = planH;
    plan.sourceFrames = std::max(sourceFrameCount, frameCountI);
    plan.sampledFrames = frameCountI;
    plan.requestedDimension = dim;
    plan.actualDimension = dim;
    plan.sourceColorCount = uniqueInputColors;
    plan.mode = ImportMode::Paint;
    plan.palette = globalPalette;
    plan.frames.resize(frameCount);
    for (std::size_t f = 0; f < frameCount; ++f) {
        plan.frames[f].delayMs = timeline[f].delayMs;
    }

    // Canonicalize & normalize each unique frame's primitives (sorted by layer).
    std::vector<std::vector<Primitive>> uPrims(uniqueCount);
    std::vector<std::vector<std::array<int, 4>>> uBoxes(uniqueCount);
    for (std::size_t u = 0; u < uniqueCount; ++u) {
        auto const& src = perUnique[u].plan.staticObjects;
        uPrims[u].reserve(src.size());
        for (auto const& o : src) uPrims[u].push_back(canonicalizePrimitive(o));
        std::stable_sort(uPrims[u].begin(), uPrims[u].end(),
            [](Primitive const& a, Primitive const& b) { return a.layer < b.layer; });
        uBoxes[u].resize(uPrims[u].size());
        for (std::size_t i = 0; i < uPrims[u].size(); ++i) {
            uBoxes[u][i] = xformBox(xformOf(uPrims[u][i]), planW, planH);
        }
    }

    // Rasterize each unique frame once for exact Z-order & occlusion safety checks.
    int evalScale = std::clamp(
        static_cast<int>(std::ceil(256.0 / static_cast<double>(std::max(planW, planH)))), 1, 4);
    while (evalScale > 1 &&
           static_cast<std::size_t>(planW) * evalScale * planH * evalScale > 512u * 512u) {
        --evalScale;
    }
    int const evalW = planW * evalScale;
    int const evalH = planH * evalScale;
    std::size_t const evalPx = static_cast<std::size_t>(evalW) * static_cast<std::size_t>(evalH);
    bool const canEvalRaster = evalPx > 0 && evalPx <= 512u * 512u;

    struct FrameRaster {
        std::vector<std::int16_t> topColor;
        std::vector<std::int16_t> topLayer;
    };
    std::vector<FrameRaster> uRaster(uniqueCount);
    if (canEvalRaster) {
        parallelFor(uniqueCount, [&](std::size_t u) {
            auto& fr = uRaster[u];
            fr.topColor.assign(evalPx, -1);
            fr.topLayer.assign(evalPx, -32768);
            for (auto const& o : uPrims[u]) {
                auto const xf = xformOf(o);
                std::int16_t const col = static_cast<std::int16_t>(o.color);
                forEachSample(xf, planW, planH, evalScale, [&](int x, int y) {
                    std::size_t const idx = static_cast<std::size_t>(y) * evalW + static_cast<std::size_t>(x);
                    fr.topColor[idx] = col;
                    fr.topLayer[idx] = o.layer;
                    return false;
                });
            }
        });
    }

    // Returns true iff there is no overlapping different-color primitive in unique frame u
    // whose layer lies strictly between min(oldL, newL) and max(oldL, newL).
    auto layerChangeSafe = [&](
        std::size_t u,
        std::size_t idx,
        std::int16_t oldL,
        std::int16_t newL
    ) -> bool {
        if (oldL == newL) return true;
        std::int16_t const lo = std::min(oldL, newL);
        std::int16_t const hi = std::max(oldL, newL);
        auto const& b = uBoxes[u][idx];
        std::uint16_t const col = uPrims[u][idx].color;
        for (std::size_t k = 0; k < uPrims[u].size(); ++k) {
            if (k == idx) continue;
            auto const& other = uPrims[u][k];
            if (other.color == col) continue;
            if (other.layer < lo || other.layer > hi) continue;
            auto const& bk = uBoxes[u][k];
            if (bk[2] < b[0] || bk[0] > b[2] || bk[3] < b[1] || bk[1] > b[3]) continue;
            return false;
        }
        return true;
    };

    // ---- Stage A: Canonicalization & Tolerant Layer-Independent Matching ----
    struct SpatialKey {
        int kind = 0;
        std::uint16_t color = 0;
        int gx = 0;
        int gy = 0;
        bool operator==(SpatialKey const&) const = default;
    };
    struct SpatialKeyHash {
        std::size_t operator()(SpatialKey const& k) const noexcept {
            std::size_t h = static_cast<std::size_t>(k.kind) * 2654435761u;
            h ^= static_cast<std::size_t>(k.color) * 40503u + (h << 6) + (h >> 2);
            h ^= static_cast<std::size_t>(k.gx) * 73856093u;
            h ^= static_cast<std::size_t>(k.gy) * 19349663u;
            return h;
        }
    };

    std::vector<std::unordered_map<SpatialKey, std::vector<std::size_t>, SpatialKeyHash>> uGrid(uniqueCount);
    for (std::size_t u = 0; u < uniqueCount; ++u) {
        uGrid[u].reserve(uPrims[u].size());
        for (std::size_t i = 0; i < uPrims[u].size(); ++i) {
            auto const& p = uPrims[u][i];
            uGrid[u][{static_cast<int>(p.kind), p.color,
                      static_cast<int>(std::floor(p.x)),
                      static_cast<int>(std::floor(p.y))}].push_back(i);
        }
    }

    struct ReuseGroup {
        Primitive rep{};
        std::vector<std::pair<std::size_t, std::size_t>> members; // (u, idx)
        std::vector<std::uint8_t> presentUnique;
        std::vector<std::uint64_t> frameMask;
        bool isStatic = false;
    };

    std::vector<std::vector<std::uint8_t>> matched(uniqueCount);
    for (std::size_t u = 0; u < uniqueCount; ++u) matched[u].assign(uPrims[u].size(), 0);
    std::vector<ReuseGroup> groups;

    for (std::size_t seedU = 0; seedU < uniqueCount; ++seedU) {
        for (std::size_t si = 0; si < uPrims[seedU].size(); ++si) {
            if (matched[seedU][si]) continue;
            matched[seedU][si] = 1;
            ReuseGroup g;
            g.rep = uPrims[seedU][si];
            g.members.push_back({seedU, si});
            g.presentUnique.assign(uniqueCount, 0);
            g.presentUnique[seedU] = 1;

            int const gx = static_cast<int>(std::floor(g.rep.x));
            int const gy = static_cast<int>(std::floor(g.rep.y));
            for (std::size_t u = seedU + 1; u < uniqueCount; ++u) {
                std::size_t bestIdx = uPrims[u].size();
                float bestScore = std::numeric_limits<float>::max();
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        auto it = uGrid[u].find({static_cast<int>(g.rep.kind), g.rep.color, gx + dx, gy + dy});
                        if (it == uGrid[u].end()) continue;
                        for (std::size_t ci : it->second) {
                            if (matched[u][ci]) continue;
                            auto const& cand = uPrims[u][ci];
                            if (!primitivesMatchTolerant(g.rep, cand)) continue;
                            float const score =
                                std::abs(g.rep.x - cand.x) + std::abs(g.rep.y - cand.y) +
                                std::abs(g.rep.width - cand.width) + std::abs(g.rep.height - cand.height) +
                                (g.rep.layer != cand.layer ? 0.5f : 0.f);
                            if (score < bestScore) {
                                bestScore = score;
                                bestIdx = ci;
                            }
                        }
                    }
                }
                if (bestIdx < uPrims[u].size()) {
                    // Verify assigning g.rep.layer is Z-order safe on frame u.
                    if (uPrims[u][bestIdx].layer == g.rep.layer ||
                        layerChangeSafe(u, bestIdx, uPrims[u][bestIdx].layer, g.rep.layer)) {
                        matched[u][bestIdx] = 1;
                        g.members.push_back({u, bestIdx});
                        g.presentUnique[u] = 1;
                    }
                }
            }
            groups.push_back(std::move(g));
        }
    }

    // ---- Stage B: Occlusion-Aware Static & Temporal Lifting ----
    // Returns -32768 if NOT safely occluded; otherwise returns the maximum safe layer
    // (either p.layer if already strictly covered, or minCoverLayer - 1 if lowering
    // p.layer keeps it strictly underneath the occluder).
    auto occludedSafeLayerInUnique = [&](Primitive const& p, std::size_t u) -> std::int16_t {
        if (!canEvalRaster) return -32768;
        auto const& fr = uRaster[u];
        auto const xf = xformOf(p);
        std::int16_t const col = static_cast<std::int16_t>(p.color);
        bool anyCovered = false;
        std::int16_t minCoverLayer = 32767;
        bool safe = true;
        forEachSample(xf, planW, planH, evalScale, [&](int x, int y) {
            anyCovered = true;
            std::size_t const idx = static_cast<std::size_t>(y) * evalW + static_cast<std::size_t>(x);
            if (fr.topColor[idx] == col) return false;
            if (fr.topColor[idx] < 0) {
                safe = false;
                return true;
            }
            if (fr.topLayer[idx] < minCoverLayer) minCoverLayer = fr.topLayer[idx];
            return false;
        });
        if (!anyCovered || !safe) return -32768;
        if (minCoverLayer == 32767) return p.layer; // 100% covered by same color
        if (minCoverLayer > p.layer) return p.layer;
        return static_cast<std::int16_t>(minCoverLayer - 1);
    };

    for (auto& g : groups) {
        std::int16_t requiredMaxLayer = g.rep.layer;
        std::vector<std::size_t> candidateOccluded;
        for (std::size_t u = 0; u < uniqueCount; ++u) {
            if (g.presentUnique[u]) continue;
            std::int16_t const safeL = occludedSafeLayerInUnique(g.rep, u);
            if (safeL == -32768) continue;
            if (safeL < requiredMaxLayer) requiredMaxLayer = safeL;
            candidateOccluded.push_back(u);
        }
        if (!candidateOccluded.empty()) {
            std::int16_t const newLayer = std::min(g.rep.layer, requiredMaxLayer);
            bool canLower = (newLayer == g.rep.layer);
            if (!canLower && newLayer >= 1) {
                canLower = true;
                for (auto const& [mu, midx] : g.members) {
                    if (!layerChangeSafe(mu, midx, uPrims[mu][midx].layer, newLayer)) {
                        canLower = false;
                        break;
                    }
                }
            }
            if (canLower) {
                g.rep.layer = newLayer;
                for (std::size_t u : candidateOccluded) g.presentUnique[u] = 1;
            } else {
                // Fall back to keeping only frames strictly occluded at the original layer.
                for (std::size_t u : candidateOccluded) {
                    if (occludedSafeLayerInUnique(g.rep, u) >= g.rep.layer) g.presentUnique[u] = 1;
                }
            }
        }
        g.frameMask.assign(words, 0);
        for (std::size_t f = 0; f < frameCount; ++f) {
            if (g.presentUnique[timeline[f].uniqueIdx]) setMaskBit(g.frameMask, static_cast<int>(f));
        }
        if (maskAllSet(g.frameMask, frameCountI)) {
            g.isStatic = true;
            plan.staticObjects.push_back(g.rep);
        }
    }

    // ---- Stage C: Rigid-Body & Global-Pan Motion Track Discovery ----
    // Map each non-static group's occurrences onto timeline frames so motion tracks
    // can claim exact (frame, groupIdx) instances without double-drawing anything.
    struct FrameInst {
        std::size_t groupIdx = 0;
        Primitive prim{};
        bool claimed = false;
    };
    std::vector<std::vector<FrameInst>> fInsts(frameCount);
    for (std::size_t gi = 0; gi < groups.size(); ++gi) {
        auto const& g = groups[gi];
        if (g.isStatic) continue;
        for (std::size_t f = 0; f < frameCount; ++f) {
            if (visibleAt(g.frameMask, static_cast<int>(f))) {
                fInsts[f].push_back({gi, g.rep, false});
            }
        }
    }

    if (enableMotion && frameCount >= 3 && uniqueCount >= 2) {
        float const maxDisp = static_cast<float>(std::max(planW, planH)) * 0.45f;
        auto findPairMatch = [&](
            std::size_t fNext,
            Primitive const& a,
            float predX,
            float predY,
            float tol,
            std::vector<std::uint8_t> const& tempUsed
        ) -> std::size_t {
            std::size_t best = fInsts[fNext].size();
            float bestD = tol * tol;
            for (std::size_t bi = 0; bi < fInsts[fNext].size(); ++bi) {
                if (fInsts[fNext][bi].claimed || tempUsed[bi]) continue;
                auto const& b = fInsts[fNext][bi].prim;
                if (!primitivesMatchForMotion(a, b)) continue;
                float const dx = b.x - predX;
                float const dy = b.y - predY;
                float const d2 = dx * dx + dy * dy;
                if (d2 <= bestD) {
                    bestD = d2;
                    best = bi;
                }
            }
            return best;
        };

        struct MotionCand {
            int fStart = 0;
            int fEnd = 0;
            std::vector<std::vector<std::size_t>> memberInstAtStep; // [step][member] -> index in fInsts[fStart+step]
            std::vector<std::pair<float, float>> offsets;           // relative to fStart
            std::int64_t netSavings = 0;
            std::size_t triggerCost = 0;
            MotionTrack track;
        };
        std::vector<MotionCand> cands;

        // Discover coherent translation vectors between consecutive frames.
        for (std::size_t f = 0; f + 2 < frameCount; ++f) {
            if (timeline[f].uniqueIdx == timeline[f + 1].uniqueIdx) continue;
            auto const& cur = fInsts[f];
            auto const& nxt = fInsts[f + 1];
            if (cur.empty() || nxt.empty()) continue;

            // Vote (dx, dy) in 0.5-unit quantized bins.
            std::unordered_map<std::uint64_t, int> bins;
            auto binKey = [](int bx, int by) -> std::uint64_t {
                return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(bx)) << 32) |
                       static_cast<std::uint32_t>(by);
            };
            for (std::size_t ai = 0; ai < cur.size(); ++ai) {
                auto const& a = cur[ai].prim;
                for (std::size_t bi = 0; bi < nxt.size(); ++bi) {
                    auto const& b = nxt[bi].prim;
                    if (!primitivesMatchForMotion(a, b)) continue;
                    float const dx = b.x - a.x;
                    float const dy = b.y - a.y;
                    float const dist = std::hypot(dx, dy);
                    if (dist < 0.4f || dist > maxDisp) continue;
                    int const bx = static_cast<int>(std::lround(dx * 2.f));
                    int const by = static_cast<int>(std::lround(dy * 2.f));
                    for (int oy = -1; oy <= 1; ++oy) {
                        for (int ox = -1; ox <= 1; ++ox) {
                            ++bins[binKey(bx + ox, by + oy)];
                        }
                    }
                }
            }
            if (bins.empty()) continue;
            std::vector<std::pair<int, std::pair<float, float>>> topVecs;
            for (auto const& [k, votes] : bins) {
                if (votes < 2) continue;
                int const bx = static_cast<int>(static_cast<std::uint32_t>(k >> 32));
                int const by = static_cast<int>(static_cast<std::uint32_t>(k & 0xffffffffu));
                topVecs.push_back({votes, {bx * 0.5f, by * 0.5f}});
            }
            if (topVecs.empty()) continue;
            std::sort(topVecs.begin(), topVecs.end(),
                [](auto const& a, auto const& b) { return a.first > b.first; });
            if (topVecs.size() > 6) topVecs.resize(6);

            for (auto const& [votes, vec] : topVecs) {
                // Gather members in frame f that match frame f+1 at translation vec.
                std::vector<std::uint8_t> usedNext(nxt.size(), 0);
                std::vector<std::size_t> step0, step1;
                std::vector<float> dxs, dys;
                for (std::size_t ai = 0; ai < cur.size(); ++ai) {
                    auto const& a = cur[ai].prim;
                    std::size_t const bi = findPairMatch(f + 1, a, a.x + vec.first, a.y + vec.second, 0.60f, usedNext);
                    if (bi >= nxt.size()) continue;
                    usedNext[bi] = 1;
                    step0.push_back(ai);
                    step1.push_back(bi);
                    dxs.push_back(nxt[bi].prim.x - a.x);
                    dys.push_back(nxt[bi].prim.y - a.y);
                }
                if (step0.size() < 2) continue;
                std::nth_element(dxs.begin(), dxs.begin() + dxs.size() / 2, dxs.end());
                std::nth_element(dys.begin(), dys.begin() + dys.size() / 2, dys.end());
                float const medDx = dxs[dxs.size() / 2];
                float const medDy = dys[dys.size() / 2];
                if (std::hypot(medDx, medDy) < 0.4f) continue;

                // Filter to members tightly agreeing with median displacement.
                std::vector<std::size_t> active0, active1;
                for (std::size_t m = 0; m < step0.size(); ++m) {
                    float const dx = nxt[step1[m]].prim.x - cur[step0[m]].prim.x;
                    float const dy = nxt[step1[m]].prim.y - cur[step0[m]].prim.y;
                    if (std::hypot(dx - medDx, dy - medDy) <= 0.55f) {
                        active0.push_back(step0[m]);
                        active1.push_back(step1[m]);
                    }
                }
                if (active0.size() < 2) continue;

                MotionCand mc;
                mc.fStart = static_cast<int>(f);
                mc.fEnd = static_cast<int>(f + 1);
                mc.memberInstAtStep.push_back(active0);
                mc.memberInstAtStep.push_back(active1);
                mc.offsets.push_back({0.f, 0.f});
                mc.offsets.push_back({medDx, medDy});

                // Chain forward through f+2, f+3, ...
                float lastDx = medDx, lastDy = medDy;
                float cumX = medDx, cumY = medDy;
                for (std::size_t nf = f + 2; nf < frameCount; ++nf) {
                    std::size_t const prevF = nf - 1;
                    auto const& prevMembers = mc.memberInstAtStep.back();
                    std::size_t const mCount = prevMembers.size();
                    std::vector<std::uint8_t> usedNf(fInsts[nf].size(), 0);
                    float stepDx = 0.f, stepDy = 0.f;
                    bool foundVec = false;

                    // Try predicted velocity first, then stationary (held frame), then local search via anchor.
                    std::vector<std::pair<float, float>> trialVecs{{lastDx, lastDy}, {0.f, 0.f}};
                    auto const& anchor = fInsts[prevF][prevMembers.front()].prim;
                    for (std::size_t bi = 0; bi < fInsts[nf].size() && trialVecs.size() < 8; ++bi) {
                        auto const& b = fInsts[nf][bi].prim;
                        if (!primitivesMatchForMotion(anchor, b)) continue;
                        float const tx = b.x - anchor.x;
                        float const ty = b.y - anchor.y;
                        if (std::hypot(tx, ty) <= maxDisp) trialVecs.push_back({tx, ty});
                    }

                    std::vector<std::size_t> bestSurviveIdx;
                    std::vector<std::size_t> bestNext;
                    float bestMedDx = 0.f, bestMedDy = 0.f;
                    for (auto const& tv : trialVecs) {
                        std::fill(usedNf.begin(), usedNf.end(), 0);
                        std::vector<std::size_t> sIdx, nIdx;
                        std::vector<float> cdx, cdy;
                        for (std::size_t m = 0; m < mCount; ++m) {
                            auto const& ap = fInsts[prevF][prevMembers[m]].prim;
                            std::size_t const bi = findPairMatch(nf, ap, ap.x + tv.first, ap.y + tv.second, 0.60f, usedNf);
                            if (bi >= fInsts[nf].size()) continue;
                            usedNf[bi] = 1;
                            sIdx.push_back(m);
                            nIdx.push_back(bi);
                            cdx.push_back(fInsts[nf][bi].prim.x - ap.x);
                            cdy.push_back(fInsts[nf][bi].prim.y - ap.y);
                        }
                        if (sIdx.size() <= bestSurviveIdx.size() || sIdx.size() < 2) continue;
                        if (sIdx.size() * 4 < mCount * 3) continue; // require >= 75% survival
                        std::nth_element(cdx.begin(), cdx.begin() + cdx.size() / 2, cdx.end());
                        std::nth_element(cdy.begin(), cdy.begin() + cdy.size() / 2, cdy.end());
                        float const mdx = cdx[cdx.size() / 2];
                        float const mdy = cdy[cdy.size() / 2];
                        std::vector<std::size_t> filtS, filtN;
                        for (std::size_t k = 0; k < sIdx.size(); ++k) {
                            auto const& ap = fInsts[prevF][prevMembers[sIdx[k]]].prim;
                            auto const& bp = fInsts[nf][nIdx[k]].prim;
                            if (std::hypot((bp.x - ap.x) - mdx, (bp.y - ap.y) - mdy) <= 0.55f) {
                                filtS.push_back(sIdx[k]);
                                filtN.push_back(nIdx[k]);
                            }
                        }
                        if (filtS.size() > bestSurviveIdx.size() && filtS.size() >= 2 &&
                            filtS.size() * 4 >= mCount * 3) {
                            bestSurviveIdx = std::move(filtS);
                            bestNext = std::move(filtN);
                            bestMedDx = mdx;
                            bestMedDy = mdy;
                            stepDx = mdx;
                            stepDy = mdy;
                            foundVec = true;
                        }
                    }
                    if (!foundVec) break;

                    // Keep only surviving members across all previous steps so there are no missing parts.
                    if (bestSurviveIdx.size() < mCount) {
                        for (auto& prevRow : mc.memberInstAtStep) {
                            std::vector<std::size_t> trimmed;
                            trimmed.reserve(bestSurviveIdx.size());
                            for (std::size_t s : bestSurviveIdx) trimmed.push_back(prevRow[s]);
                            prevRow = std::move(trimmed);
                        }
                    }
                    mc.memberInstAtStep.push_back(std::move(bestNext));
                    cumX += stepDx;
                    cumY += stepDy;
                    mc.offsets.push_back({cumX, cumY});
                    if (std::hypot(stepDx, stepDy) >= 0.25f) {
                        lastDx = stepDx;
                        lastDy = stepDy;
                    }
                    mc.fEnd = static_cast<int>(nf);
                    (void)bestMedDx;
                    (void)bestMedDy;
                }

                int const spanLen = mc.fEnd - mc.fStart + 1;
                std::size_t const kObjs = mc.memberInstAtStep.front().size();
                if (spanLen < 3 || kObjs < 2) continue;

                // Build candidate MotionTrack (snap = true, normalized at fStart offset 0,0).
                MotionTrack tr;
                tr.snap = true;
                tr.mask.assign(words, 0);
                tr.objects.reserve(kObjs);
                for (std::size_t idx0 : mc.memberInstAtStep.front()) {
                    tr.objects.push_back(cur[idx0].prim);
                }
                tr.keys.reserve(static_cast<std::size_t>(spanLen));
                for (int s = 0; s < spanLen; ++s) {
                    int const ff = mc.fStart + s;
                    setMaskBit(tr.mask, ff);
                    tr.keys.push_back({ff, mc.offsets[static_cast<std::size_t>(s)].first,
                                           mc.offsets[static_cast<std::size_t>(s)].second});
                }
                std::size_t const mCost = motionMoveCount({tr}, frameCountI, loop);
                std::size_t const aCost = trackAlphaTransitionCount(tr.mask, frameCountI, loop);
                std::size_t const tCost = mCost + aCost;
                std::int64_t const saved = static_cast<std::int64_t>(kObjs) * (spanLen - 1);
                if (saved <= static_cast<std::int64_t>(tCost) + 2) continue;

                mc.netSavings = saved - static_cast<std::int64_t>(tCost);
                mc.triggerCost = tCost;
                mc.track = std::move(tr);
                cands.push_back(std::move(mc));
            }
        }

        // Accept best non-overlapping MotionTracks within trigger & group limits.
        std::sort(cands.begin(), cands.end(), [](auto const& a, auto const& b) {
            if (a.netSavings != b.netSavings) return a.netSavings > b.netSavings;
            return a.triggerCost < b.triggerCost;
        });

        std::size_t const baseSpawns = 1 + (loop ? frameCount : (frameCount - 1));
        std::size_t usedTriggers = baseSpawns;
        for (auto& mc : cands) {
            if (plan.motionTracks.size() >= 32) break;
            if (usedTriggers + mc.triggerCost > kAnimPlaybackTriggerLimit) continue;
            bool overlap = false;
            int const spanLen = mc.fEnd - mc.fStart + 1;
            for (int s = 0; s < spanLen && !overlap; ++s) {
                std::size_t const ff = static_cast<std::size_t>(mc.fStart + s);
                for (std::size_t instIdx : mc.memberInstAtStep[static_cast<std::size_t>(s)]) {
                    if (fInsts[ff][instIdx].claimed) { overlap = true; break; }
                }
            }
            if (overlap) continue;
            for (int s = 0; s < spanLen; ++s) {
                std::size_t const ff = static_cast<std::size_t>(mc.fStart + s);
                for (std::size_t instIdx : mc.memberInstAtStep[static_cast<std::size_t>(s)]) {
                    fInsts[ff][instIdx].claimed = true;
                }
            }
            usedTriggers += mc.triggerCost;
            plan.motionTracks.push_back(std::move(mc.track));
        }
    }

    // ---- Stage D: Multi-Frame VisibilityTrack Sharing + Trigger-Aware Coalescing ----
    // Rebuild remaining frame masks per ReuseGroup excluding instances claimed by motionTracks.
    std::vector<std::vector<std::uint64_t>> remMask(groups.size(), std::vector<std::uint64_t>(words, 0));
    std::vector<std::uint8_t> hasRem(groups.size(), 0);
    for (std::size_t f = 0; f < frameCount; ++f) {
        for (auto const& inst : fInsts[f]) {
            if (inst.claimed) continue;
            setMaskBit(remMask[inst.groupIdx], static_cast<int>(f));
            hasRem[inst.groupIdx] = 1;
        }
    }

    std::map<std::vector<std::uint64_t>, std::vector<Primitive>> byMask;
    for (std::size_t gi = 0; gi < groups.size(); ++gi) {
        if (!hasRem[gi]) continue;
        byMask[remMask[gi]].push_back(groups[gi].rep);
    }

    // Precompute canonical unique-frame masks (frames sharing the same uniqueIdx).
    std::vector<std::vector<std::uint64_t>> uniqueMasks(uniqueCount, std::vector<std::uint64_t>(words, 0));
    for (std::size_t f = 0; f < frameCount; ++f) {
        setMaskBit(uniqueMasks[timeline[f].uniqueIdx], static_cast<int>(f));
    }

    auto distinctUniqueCount = [&](std::vector<std::uint64_t> const& mask) -> int {
        std::vector<std::uint8_t> seen(uniqueCount, 0);
        int cnt = 0;
        for (std::size_t f = 0; f < frameCount; ++f) {
            if (!visibleAt(mask, static_cast<int>(f))) continue;
            std::size_t const u = timeline[f].uniqueIdx;
            if (!seen[u]) { seen[u] = 1; ++cnt; }
        }
        return cnt;
    };

    struct SharedCand {
        std::vector<std::uint64_t> mask;
        std::vector<Primitive> objects;
        std::size_t alphaCost = 0;
        std::int64_t netSavings = 0;
    };
    std::map<std::vector<std::uint64_t>, std::vector<Primitive>> baseTracks;
    std::vector<SharedCand> sharedCands;
    for (auto& [mask, objs] : byMask) {
        if (objs.empty()) continue;
        int const uSpan = distinctUniqueCount(mask);
        if (uSpan <= 1) {
            auto& dst = baseTracks[mask];
            dst.insert(dst.end(), objs.begin(), objs.end());
        } else {
            std::size_t const aCost = trackAlphaTransitionCount(mask, frameCountI, loop);
            std::int64_t const visSaved =
                static_cast<std::int64_t>(uSpan - 1) * static_cast<std::int64_t>(objs.size());
            sharedCands.push_back({mask, std::move(objs), aCost, visSaved - static_cast<std::int64_t>(aCost)});
        }
    }

    // Reserve triggers for base spawns, motion tracks, and base unique-frame tracks.
    std::size_t usedTriggers = 1 + (loop ? frameCount : (frameCount - 1)) +
        motionTriggerCount(plan.motionTracks, frameCountI, loop);
    for (auto const& [mask, objs] : baseTracks) {
        usedTriggers += trackAlphaTransitionCount(mask, frameCountI, loop);
    }

    std::sort(sharedCands.begin(), sharedCands.end(), [](auto const& a, auto const& b) {
        double const ra = static_cast<double>(a.netSavings) / static_cast<double>(std::max<std::size_t>(a.alphaCost, 1));
        double const rb = static_cast<double>(b.netSavings) / static_cast<double>(std::max<std::size_t>(b.alphaCost, 1));
        if (std::abs(ra - rb) > 1e-6) return ra > rb;
        return a.netSavings > b.netSavings;
    });

    for (auto& sc : sharedCands) {
        // Keep shared multi-frame track when it pays off (tie-break favors fewer visual objects)
        // and fits comfortably within GD's playback trigger limit.
        bool const fits = usedTriggers + sc.alphaCost <= kAnimPlaybackTriggerLimit;
        if (sc.netSavings >= 0 && fits) {
            usedTriggers += sc.alphaCost;
            plan.tracks.push_back({std::move(sc.mask), std::move(sc.objects)});
        } else {
            // Demote into per-unique-frame base tracks.
            for (std::size_t u = 0; u < uniqueCount; ++u) {
                bool anyOnU = false;
                for (std::size_t f = 0; f < frameCount; ++f) {
                    if (timeline[f].uniqueIdx == u && visibleAt(sc.mask, static_cast<int>(f))) {
                        anyOnU = true;
                        break;
                    }
                }
                if (!anyOnU) continue;
                auto& dst = baseTracks[uniqueMasks[u]];
                dst.insert(dst.end(), sc.objects.begin(), sc.objects.end());
            }
        }
    }
    for (auto& [mask, objs] : baseTracks) {
        if (!objs.empty()) plan.tracks.push_back({mask, std::move(objs)});
    }

    // ---- Stage E: Exact Trigger & Primitive Accounting ----
    auto tally = [&](std::vector<Primitive> const& objs) {
        for (auto const& o : objs) {
            switch (o.kind) {
                case PrimitiveKind::Block: ++plan.blockObjects; break;
                case PrimitiveKind::Stroke: ++plan.strokeObjects; break;
                case PrimitiveKind::Circle: ++plan.circleObjects; break;
                case PrimitiveKind::Triangle:
                case PrimitiveKind::WideTriangle: ++plan.triangleObjects; break;
                case PrimitiveKind::Glow: ++plan.glowObjects; break;
                case PrimitiveKind::Stamp: ++plan.stampObjects; break;
            }
        }
        plan.visualObjects += objs.size();
    };
    plan.blockObjects = 0;
    plan.strokeObjects = 0;
    plan.circleObjects = 0;
    plan.triangleObjects = 0;
    plan.glowObjects = 0;
    plan.stampObjects = 0;
    plan.visualObjects = 0;
    tally(plan.staticObjects);
    for (auto const& track : plan.tracks) tally(track.objects);
    for (auto const& track : plan.motionTracks) tally(track.objects);

    plan.moveTriggers = motionMoveCount(plan.motionTracks, frameCountI, loop);
    std::size_t triggers = 0;
    if (plan.frames.size() > 1 && (!plan.tracks.empty() || !plan.motionTracks.empty())) {
        for (auto const& track : plan.tracks) {
            if (!visibleAt(track.mask, 0)) ++triggers;
        }
        for (auto const& track : plan.motionTracks) {
            if (!visibleAt(track.mask, 0)) ++triggers;
        }
        ++triggers;
        std::size_t const firstTransition = loop ? 0 : 1;
        for (std::size_t f = firstTransition; f < plan.frames.size(); ++f) {
            std::size_t const prev = f == 0 ? plan.frames.size() - 1 : f - 1;
            for (auto const& track : plan.tracks) {
                if (visibleAt(track.mask, static_cast<int>(f)) !=
                    visibleAt(track.mask, static_cast<int>(prev))) {
                    ++triggers;
                }
            }
            for (auto const& track : plan.motionTracks) {
                if (visibleAt(track.mask, static_cast<int>(f)) !=
                    visibleAt(track.mask, static_cast<int>(prev))) {
                    ++triggers;
                }
            }
            bool const hasNext = f + 1 < plan.frames.size();
            if (hasNext || loop) ++triggers;
        }
        triggers += plan.moveTriggers;
    }
    plan.triggerObjects = triggers;
    plan.totalObjects = plan.visualObjects + plan.triggerObjects;
    plan.strategy = plan.motionTracks.empty() ? "svg-anim" : "svg-anim+move";
    return plan;
}

} // namespace

SvgBuildResult buildAnimatedSvgPlan(
    std::vector<SvgFrame> const& svgFrames,
    SvgOptions const& options,
    bool loop,
    int sourceFrameCount,
    SvgAnimProgressCallback progress,
    std::atomic<bool> const* cancelled,
    bool enableMotion
) {
    auto const tTotalStart = std::chrono::steady_clock::now();
    SvgBuildResult res;
    if (svgFrames.empty()) {
        res.error = tx("No hay frames SVG para convertir.", "No SVG frames to convert.");
        return res;
    }

    // 1. Exact SVG string deduplication + consecutive duplicate frame coalescing.
    std::vector<std::string const*> uniqueSvgs;
    std::vector<std::size_t> rawFrameToUnique(svgFrames.size(), 0);
    std::unordered_map<std::string_view, std::size_t> dedupMap;
    dedupMap.reserve(svgFrames.size());
    for (std::size_t f = 0; f < svgFrames.size(); ++f) {
        std::string_view sv(svgFrames[f].svgContent);
        auto it = dedupMap.find(sv);
        if (it != dedupMap.end()) {
            rawFrameToUnique[f] = it->second;
        } else {
            std::size_t const u = uniqueSvgs.size();
            dedupMap.emplace(sv, u);
            uniqueSvgs.push_back(&svgFrames[f].svgContent);
            rawFrameToUnique[f] = u;
        }
    }

    std::vector<AnimTimelineEntry> timeline;
    timeline.reserve(svgFrames.size());
    for (std::size_t f = 0; f < svgFrames.size(); ++f) {
        int const d = std::max(svgFrames[f].delayMs, 10);
        std::size_t const u = rawFrameToUnique[f];
        if (!timeline.empty() && timeline.back().uniqueIdx == u) {
            long long const sum = static_cast<long long>(timeline.back().delayMs) + d;
            timeline.back().delayMs = static_cast<int>(
                std::min<long long>(sum, std::numeric_limits<int>::max()));
        } else {
            timeline.push_back({d, u});
        }
    }

    std::size_t const frameCount = timeline.size();
    std::size_t const uniqueCount = uniqueSvgs.size();
    if (frameCount == 1 || uniqueCount == 1) {
        res = buildSvgPlan(*uniqueSvgs.front(), options);
        if (res) {
            if (res.plan.frames.empty()) res.plan.frames.resize(1);
            long long totalMs = 0;
            for (auto const& tf : timeline) totalMs += tf.delayMs;
            res.plan.frames.front().delayMs = static_cast<int>(
                std::min<long long>(std::max<long long>(totalMs, 10), std::numeric_limits<int>::max()));
            res.plan.sourceFrames = std::max(sourceFrameCount, static_cast<int>(svgFrames.size()));
            res.plan.sampledFrames = 1;
        }
        if (progress) progress(static_cast<int>(svgFrames.size()), static_cast<int>(svgFrames.size()));
        res.stats.elapsedMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - tTotalStart).count();
        return res;
    }

    std::vector<int> uniqueRefCount(uniqueCount, 0);
    for (auto const& tf : timeline) ++uniqueRefCount[tf.uniqueIdx];

    if (progress) progress(0, static_cast<int>(frameCount));

    // 2. Parse all unique SVG documents in parallel.
    std::vector<ParsedSvgDoc> parsedDocs(uniqueCount);
    std::atomic<bool> aborted{false};
    parallelFor(uniqueCount, [&](std::size_t u) {
        if (aborted.load(std::memory_order_relaxed)) return;
        if (cancelled && cancelled->load(std::memory_order_relaxed)) {
            aborted.store(true, std::memory_order_relaxed);
            return;
        }
        parsedDocs[u] = parseSvgDocument(*uniqueSvgs[u]);
    });
    if (aborted.load(std::memory_order_relaxed) ||
        (cancelled && cancelled->load(std::memory_order_relaxed))) {
        res.error = tx("Conversion SVG cancelada.", "SVG conversion cancelled.");
        return res;
    }
    for (std::size_t u = 0; u < uniqueCount; ++u) {
        if (parsedDocs[u].shapes.empty() || parsedDocs[u].vbW <= 0.0 || parsedDocs[u].vbH <= 0.0) {
            res.error = tx("Un frame SVG no contiene geometria valida.",
                           "An SVG frame contains no valid geometry.");
            return res;
        }
    }

    // 3. Build ONE global unified OkLab palette BEFORE per-frame geometry simplification.
    int uniqueInputColors = 0;
    auto globalPalette = buildUnifiedSvgPalette(parsedDocs, uniqueRefCount, options, uniqueInputColors);
    if (globalPalette.empty()) {
        res.error = tx("Los frames SVG no generaron colores validos.",
                       "SVG frames generated no valid colors.");
        return res;
    }

    // 4. Prepare every unique document once against the shared global palette.
    std::vector<PreparedSvgDoc> prepDocs(uniqueCount);
    parallelFor(uniqueCount, [&](std::size_t u) {
        if (aborted.load(std::memory_order_relaxed)) return;
        if (cancelled && cancelled->load(std::memory_order_relaxed)) {
            aborted.store(true, std::memory_order_relaxed);
            return;
        }
        prepDocs[u] = prepareSvgDoc(parsedDocs[u], options, &globalPalette);
    });
    if (aborted.load(std::memory_order_relaxed) ||
        (cancelled && cancelled->load(std::memory_order_relaxed))) {
        res.error = tx("Conversion SVG cancelada.", "SVG conversion cancelled.");
        return res;
    }

    // 5. Optimistic per-frame build + 5-stage reuse + post-reuse tightening retries.
    int const dim = std::clamp(options.dimension, 16, 1024);
    SvgOptions frameOpts = options;
    if (options.objectBudget > 0) {
        int const initBudget = std::clamp(
            static_cast<int>(std::lround(
                static_cast<double>(options.objectBudget) /
                std::max(1.0, std::sqrt(static_cast<double>(uniqueCount))))),
            64, options.objectBudget);
        frameOpts.objectBudget = initBudget;
    }

    SvgBuildResult bestRes;
    bool hasBest = false;
    for (int retry = 0; retry < 4; ++retry) {
        std::vector<SvgBuildResult> perUnique(uniqueCount);
        std::atomic<int> doneFrames{0};
        std::mutex progressMutex;

        parallelFor(uniqueCount, [&](std::size_t u) {
            if (aborted.load(std::memory_order_relaxed)) return;
            if (cancelled && cancelled->load(std::memory_order_relaxed)) {
                aborted.store(true, std::memory_order_relaxed);
                return;
            }
            perUnique[u] = buildPreparedSvgPlanWithBudget(prepDocs[u], frameOpts);
            if (cancelled && cancelled->load(std::memory_order_relaxed)) {
                aborted.store(true, std::memory_order_relaxed);
                return;
            }
            if (retry == 0 && progress) {
                int const done = doneFrames.fetch_add(
                    uniqueRefCount[u], std::memory_order_relaxed) + uniqueRefCount[u];
                std::lock_guard lock(progressMutex);
                progress(std::min(done, static_cast<int>(frameCount)), static_cast<int>(frameCount));
            }
        });
        if (aborted.load(std::memory_order_relaxed) ||
            (cancelled && cancelled->load(std::memory_order_relaxed))) {
            res.error = tx("Conversion SVG cancelada.", "SVG conversion cancelled.");
            return res;
        }
        for (std::size_t u = 0; u < uniqueCount; ++u) {
            if (!perUnique[u]) {
                res.error = perUnique[u].error.empty()
                    ? tx("Un frame SVG no contiene geometria valida.",
                         "An SVG frame contains no valid geometry.")
                    : perUnique[u].error;
                return res;
            }
        }

        int const planW = perUnique.front().plan.width;
        int const planH = perUnique.front().plan.height;
        for (std::size_t u = 1; u < uniqueCount; ++u) {
            auto& fp = perUnique[u].plan;
            if (fp.width == planW && fp.height == planH) continue;
            if (fp.width <= 0 || fp.height <= 0) continue;
            float const sx = static_cast<float>(planW) / static_cast<float>(fp.width);
            float const sy = static_cast<float>(planH) / static_cast<float>(fp.height);
            for (auto& obj : fp.staticObjects) {
                obj.x *= sx;
                obj.y *= sy;
                obj.width *= sx;
                obj.height *= sy;
            }
        }

        SvgBuildResult candidate;
        candidate.plan = assembleAnimatedSvgPlan(
            perUnique, timeline, globalPalette, planW, planH, dim,
            std::max(sourceFrameCount, static_cast<int>(svgFrames.size())),
            uniqueInputColors, loop, enableMotion);
        for (std::size_t u = 0; u < uniqueCount; ++u) {
            candidate.stats.parsedShapes += perUnique[u].stats.parsedShapes;
            candidate.stats.mergedRegions += perUnique[u].stats.mergedRegions;
            candidate.stats.occludedPruned += perUnique[u].stats.occludedPruned;
            candidate.stats.microPruned += perUnique[u].stats.microPruned;
            candidate.stats.eliminatedHoles += perUnique[u].stats.eliminatedHoles;
            mergeEmitStats(candidate.stats, perUnique[u].stats);
        }
        candidate.stats.uniqueInputColors = uniqueInputColors;

        bool const fitsBudget = options.objectBudget <= 0 ||
            candidate.plan.totalObjects <= static_cast<std::size_t>(options.objectBudget);
        bool const fitsTriggers = candidate.plan.triggerObjects <= kAnimPlaybackTriggerLimit;
        if (!hasBest || candidate.plan.totalObjects < bestRes.plan.totalObjects) {
            bestRes = std::move(candidate);
            hasBest = true;
        }
        if ((fitsBudget && fitsTriggers) || options.objectBudget <= 0) break;

        double const ratio = static_cast<double>(options.objectBudget) /
            static_cast<double>(std::max<std::size_t>(bestRes.plan.totalObjects, 1));
        float const shrink = static_cast<float>(std::clamp(std::sqrt(ratio) * 0.90, 0.45, 0.85));
        frameOpts.objectBudget = std::max(24, static_cast<int>(std::floor(frameOpts.objectBudget * shrink)));
        frameOpts.minTriangleArea *= 1.35f;
        frameOpts.minRegionArea *= 1.35f;
        frameOpts.minVisualImpact *= 1.25f;
    }

    bestRes.stats.elapsedMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - tTotalStart).count();
    return bestRes;
}

SvgBuildResult buildSvgPlanFromFile(
    std::filesystem::path const& path,
    SvgOptions const& options
) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        SvgBuildResult err;
        err.error = std::string(tx("No se pudo abrir el archivo SVG: ", "Could not open SVG file: ")) + path.string();
        return err;
    }
    std::ostringstream ss;
    ss << file.rdbuf();
    return buildSvgPlan(ss.str(), options);
}

} // namespace paimon::gifimport
