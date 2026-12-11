#include "controller3d.h"

#include "log.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {
// The model is drawn behind the whole interface and its image covers the whole 1920 x 1080
// screen, so a grip may pass behind the title, hints or panels but is never cut by a frame. Only
// the area the model actually occupies is cleared, smoothed, scaled and uploaded each frame.
constexpr int ImageWidth = 1250;
constexpr int ImageHeight = 704;
// The rasterized image is scaled to this size with bilinear filtering before it is uploaded, so
// the renderer copies it 1:1 instead of stretching it with nearest-neighbour sampling (which
// duplicates some rows and columns and makes edges look jagged). Matches the Live tab's view.
constexpr int OutputWidth = 1920;
constexpr int OutputHeight = 1080;
constexpr float Pi = 3.14159265358979323846f;

// Half-open pixel rectangle of the raster image.
struct Box {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool empty() const { return x1 <= x0 || y1 <= y0; }
};
Box unite(Box a, Box b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    return {std::min(a.x0, b.x0), std::min(a.y0, b.y0), std::max(a.x1, b.x1), std::max(a.y1, b.y1)};
}

struct Vec3 {
    float x = 0, y = 0, z = 0;
};

struct Quaternion {
    float w = 1, x = 0, y = 0, z = 0;
};

Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
Vec3 normalized(Vec3 v) {
    const float length = std::sqrt(dot(v, v));
    return length > 1e-6f ? v * (1.0f / length) : Vec3{};
}

Quaternion normalizeQuaternion(Quaternion q) {
    const float length = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
    return length > 1e-6f ? Quaternion{q.w / length, q.x / length, q.y / length, q.z / length}
                          : Quaternion{};
}

Quaternion multiply(Quaternion a, Quaternion b) {
    return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
            a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}

Quaternion conjugate(Quaternion q) { return {q.w, -q.x, -q.y, -q.z}; }

Vec3 rotate(Quaternion q, Vec3 v) {
    const Vec3 axis{q.x, q.y, q.z};
    const Vec3 twiceCross = cross(axis, v) * 2.0f;
    return v + twiceCross * q.w + cross(axis, twiceCross);
}

Quaternion fromTo(Vec3 from, Vec3 to) {
    from = normalized(from);
    to = normalized(to);
    const float cosine = std::clamp(dot(from, to), -1.0f, 1.0f);
    if (cosine < -0.9999f) {
        Vec3 axis = normalized(cross(from, {1, 0, 0}));
        if (dot(axis, axis) < 1e-6f) axis = normalized(cross(from, {0, 1, 0}));
        return {0, axis.x, axis.y, axis.z};
    }
    const Vec3 axis = cross(from, to);
    return normalizeQuaternion({1.0f + cosine, axis.x, axis.y, axis.z});
}

Quaternion fromAngularVelocity(Vec3 angular, float seconds) {
    const float speed = std::sqrt(dot(angular, angular));
    if (speed < 1e-6f) return {};
    const float halfAngle = speed * seconds * 0.5f;
    const float scale = std::sin(halfAngle) / speed;
    return {std::cos(halfAngle), angular.x * scale, angular.y * scale, angular.z * scale};
}

Vec3 sensorToModel(Vec3 value) {
    // DS4 sensor axes: X across the grips (pitch), Y up through the face (yaw) and Z along the shell
    // toward the player (roll). The model uses the same axes, so nothing to convert. Treating Z as
    // "up" instead swapped yaw and roll.
    return value;
}

struct Mesh {
    std::string name;
    std::vector<Vec3> vertices;
    std::vector<std::array<int, 3>> triangles;
    // Smoothed normal at each triangle corner, in model space (see computeNormals).
    std::vector<std::array<Vec3, 3>> normals;
    // Face buttons: centre and radius of the cap across x and z, for drawing its symbol.
    float capX = 0, capZ = 0, capRadius = 1;
    Vec3 position{};
    float stickMax = 0.436332f;
    float triggerMax = 0.575959f;
    bool loaded = false;
};

struct ScreenPoint {
    float x = 0, y = 0, depth = 0;
};

Uint32 pack(SDL_PixelFormat* format, Uint8 r, Uint8 g, Uint8 b, Uint8 alpha = 255) {
    return SDL_MapRGBA(format, r, g, b, alpha);
}

bool loadObj(const std::string& path, Mesh& mesh) {
    std::ifstream file(path);
    if (!file) return false;
    std::string line;
    while (std::getline(file, line)) {
        std::istringstream row(line);
        std::string kind;
        row >> kind;
        if (kind == "v") {
            Vec3 v;
            if (row >> v.x >> v.y >> v.z) mesh.vertices.push_back(v);
        } else if (kind == "f") {
            std::vector<int> face;
            std::string item;
            while (row >> item) {
                const auto slash = item.find('/');
                const auto index = item.substr(0, slash);
                if (index.empty()) continue;
                try { face.push_back(std::stoi(index) - 1); } catch (...) { face.clear(); break; }
            }
            for (std::size_t i = 1; i + 1 < face.size(); ++i)
                mesh.triangles.push_back({face[0], face[i], face[i + 1]});
        }
    }
    mesh.loaded = !mesh.vertices.empty() && !mesh.triangles.empty();
    return mesh.loaded;
}

// Smooth shading normals. Corners average the normals of the faces around the same position
// (positions are welded, so split vertices at UV seams still blend), but only faces within
// ~50 degrees of the corner's own face, so real edges stay sharp. Face windings in the model
// are not consistent, so neighbour normals are flipped to agree before averaging.
void computeNormals(Mesh& mesh) {
    std::map<std::array<long long, 3>, int> weld;
    std::vector<int> canonical(mesh.vertices.size());
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
        const Vec3 v = mesh.vertices[i];
        const std::array<long long, 3> key{std::llround(v.x * 1e5), std::llround(v.y * 1e5), std::llround(v.z * 1e5)};
        canonical[i] = weld.emplace(key, static_cast<int>(i)).first->second;
    }
    std::vector<Vec3> faceNormal(mesh.triangles.size());
    std::vector<float> faceArea(mesh.triangles.size());
    std::vector<std::vector<int>> facesAt(mesh.vertices.size());
    for (std::size_t t = 0; t < mesh.triangles.size(); ++t) {
        const auto& tri = mesh.triangles[t];
        const Vec3 n = cross(mesh.vertices[tri[1]] - mesh.vertices[tri[0]], mesh.vertices[tri[2]] - mesh.vertices[tri[0]]);
        faceArea[t] = std::sqrt(dot(n, n));
        faceNormal[t] = normalized(n);
        for (int corner : tri) facesAt[canonical[corner]].push_back(static_cast<int>(t));
    }
    constexpr float SmoothCosine = 0.64f;  // About 50 degrees.
    mesh.normals.resize(mesh.triangles.size());
    for (std::size_t t = 0; t < mesh.triangles.size(); ++t) {
        for (int k = 0; k < 3; ++k) {
            Vec3 sum{};
            for (int f : facesAt[canonical[mesh.triangles[t][k]]]) {
                Vec3 n = faceNormal[f];
                float d = dot(n, faceNormal[t]);
                if (d < 0) {
                    n = n * -1.0f;
                    d = -d;
                }
                if (d >= SmoothCosine) sum = sum + n * faceArea[f];
            }
            const Vec3 smooth = normalized(sum);
            mesh.normals[t][k] = dot(smooth, smooth) > 0.5f ? smooth : faceNormal[t];
        }
    }
}

// Rounds the tips of the grips. The original model has a few corners there that show up as points
// in the outline. Every vertex of both shells near a tip is pulled toward the average of the
// shell vertices around it (any mesh, any connectivity, so the seam between the two shells moves
// together), with a step back (Taubin) so the tip does not shrink. The effect fades out away
// from the tips.
void roundGrips(std::vector<Mesh*> shells, int iterations, float radius) {
    std::vector<Vec3*> points;
    for (Mesh* mesh : shells)
        for (Vec3& v : mesh->vertices) points.push_back(&v);
    // Strength 1 at the tips (z beyond 0.5 and |x| beyond 0.6), 0 well before them.
    auto weight = [](const Vec3& v) {
        const float along = std::clamp((v.z - 0.30f) / 0.25f, 0.0f, 1.0f);
        const float out = std::clamp((std::abs(v.x) - 0.45f) / 0.2f, 0.0f, 1.0f);
        return along * out;
    };
    std::vector<float> w(points.size());
    std::vector<std::size_t> active;
    for (std::size_t i = 0; i < points.size(); ++i) {
        w[i] = weight(*points[i]);
        if (w[i] > 0) active.push_back(i);
    }
    const float r2 = radius * radius;
    auto pass = [&](float factor) {
        std::vector<Vec3> next(active.size());
        for (std::size_t a = 0; a < active.size(); ++a) {
            const Vec3 p = *points[active[a]];
            Vec3 sum{};
            float total = 0;
            for (const Vec3* q : points) {
                const Vec3 d = *q - p;
                const float d2 = dot(d, d);
                if (d2 > r2) continue;
                const float k = 1.0f - d2 / r2;
                sum = sum + *q * k;
                total += k;
            }
            next[a] = total > 0 ? p + (sum * (1.0f / total) - p) * (factor * w[active[a]]) : p;
        }
        for (std::size_t a = 0; a < active.size(); ++a) *points[active[a]] = next[a];
    };
    for (int i = 0; i < iterations; ++i) {
        pass(0.6f);
        pass(-0.63f);
    }
}

// Splits every triangle in four and pushes the new edge midpoints onto the surface that the
// smooth normals describe (Phong tessellation): each endpoint's tangent plane pulls the midpoint
// toward it. Curved parts such as the grips get rounder outlines, while edges whose normals
// disagree strongly (real creases) are left straight. Normals are recomputed afterwards.
void subdivide(Mesh& mesh, float strength) {
    computeNormals(mesh);
    std::map<std::array<long long, 3>, int> weld;
    std::vector<int> canonical(mesh.vertices.size());
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
        const Vec3 v = mesh.vertices[i];
        const std::array<long long, 3> key{std::llround(v.x * 1e5), std::llround(v.y * 1e5), std::llround(v.z * 1e5)};
        canonical[i] = weld.emplace(key, static_cast<int>(i)).first->second;
    }
    std::vector<Vec3> vertexNormal(mesh.vertices.size());
    for (std::size_t t = 0; t < mesh.triangles.size(); ++t)
        for (int k = 0; k < 3; ++k) vertexNormal[canonical[mesh.triangles[t][k]]] = mesh.normals[t][k];

    std::map<std::pair<int, int>, int> midpoints;
    auto midpoint = [&](int a, int b) {
        const int ca = canonical[a], cb = canonical[b];
        const auto key = std::make_pair(std::min(ca, cb), std::max(ca, cb));
        const auto found = midpoints.find(key);
        if (found != midpoints.end()) return found->second;
        const Vec3 pa = mesh.vertices[ca], pb = mesh.vertices[cb];
        const Vec3 na = vertexNormal[ca], nb = vertexNormal[cb];
        const Vec3 m = (pa + pb) * 0.5f;
        Vec3 position = m;
        if (std::abs(dot(na, nb)) > 0.7f) {
            const Vec3 qa = m - na * dot(m - pa, na);
            const Vec3 qb = m - nb * dot(m - pb, nb);
            position = m + ((qa + qb) * 0.5f - m) * strength;
        }
        mesh.vertices.push_back(position);
        const int index = static_cast<int>(mesh.vertices.size()) - 1;
        midpoints.emplace(key, index);
        return index;
    };
    std::vector<std::array<int, 3>> refined;
    refined.reserve(mesh.triangles.size() * 4);
    for (const auto& tri : mesh.triangles) {
        const int ab = midpoint(tri[0], tri[1]), bc = midpoint(tri[1], tri[2]), ca = midpoint(tri[2], tri[0]);
        refined.push_back({tri[0], ab, ca});
        refined.push_back({ab, tri[1], bc});
        refined.push_back({ca, bc, tri[2]});
        refined.push_back({ab, bc, ca});
    }
    mesh.triangles = std::move(refined);
}

enum class Symbol { None, Cross, Circle, Square, Triangle };

Symbol symbolFor(const std::string& name) {
    if (name == "a_button.obj") return Symbol::Cross;
    if (name == "b_button.obj") return Symbol::Circle;
    if (name == "x_button.obj") return Symbol::Square;
    if (name == "y_button.obj") return Symbol::Triangle;
    return Symbol::None;
}

std::array<float, 3> symbolColor(Symbol symbol) {
    switch (symbol) {
        case Symbol::Cross: return {120, 178, 255};
        case Symbol::Circle: return {255, 96, 116};
        case Symbol::Square: return {244, 136, 214};
        case Symbol::Triangle: return {70, 226, 176};
        default: return {0, 0, 0};
    }
}

// Coverage (0 to 1) of a symbol's stroke at cap coordinates (u, v), which run from -1 to 1
// across the cap with +v toward the top of the controller (the model's -z). `pixel` is one screen pixel in
// those units, so stroke edges are anti-aliased.
float symbolCoverage(Symbol symbol, float u, float v, float pixel) {
    auto stroke = [&](float distance, float half) {
        return std::clamp((half - std::abs(distance)) / pixel + 0.5f, 0.0f, 1.0f);
    };
    auto inside = [&](float distance) { return std::clamp(-distance / pixel + 0.5f, 0.0f, 1.0f); };
    switch (symbol) {
        case Symbol::Circle: return stroke(std::sqrt(u * u + v * v) - 0.40f, 0.085f);
        case Symbol::Square: return stroke(std::max(std::abs(u), std::abs(v)) - 0.34f, 0.08f);
        case Symbol::Cross: {
            const float diagonal = std::min(std::abs(u - v), std::abs(u + v)) * 0.70710678f;
            return stroke(diagonal, 0.085f) * inside(std::max(std::abs(u), std::abs(v)) - 0.40f);
        }
        case Symbol::Triangle: {
            // Equilateral triangle pointing up; inradius 0.23, nudged down to look centred.
            const float y = v + 0.05f;
            const float edge = std::max({-y, 0.8660254f * u + 0.5f * y, -0.8660254f * u + 0.5f * y});
            return stroke(edge - 0.23f, 0.08f);
        }
        default: return 0;
    }
}

// Lighting at a vertex split into a diffuse factor and an additive part (highlight and rim),
// so a face button can apply them to a per-pixel color (cap or symbol).
struct Light {
    float diffuse, r, g, b, u, v;
};

void drawSymbolTriangle(std::vector<Uint32>& pixels, std::vector<float>& depth, ScreenPoint a, ScreenPoint b,
                        ScreenPoint c, Light la, Light lb, Light lc, std::array<float, 3> cap, Symbol symbol,
                        std::array<float, 3> ink, float pixel) {
    const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (std::abs(area) < 0.01f) return;
    const int minX = std::max(0, static_cast<int>(std::floor(std::min({a.x, b.x, c.x}))));
    const int maxX = std::min(ImageWidth - 1, static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}))));
    const int minY = std::max(0, static_cast<int>(std::floor(std::min({a.y, b.y, c.y}))));
    const int maxY = std::min(ImageHeight - 1, static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}))));
    const float inverse = 1.0f / area;
    for (int y = minY; y <= maxY; ++y) {
        for (int x = minX; x <= maxX; ++x) {
            const float px = x + 0.5f, py = y + 0.5f;
            const float wa = ((b.x - px) * (c.y - py) - (b.y - py) * (c.x - px)) * inverse;
            const float wb = ((c.x - px) * (a.y - py) - (c.y - py) * (a.x - px)) * inverse;
            const float wc = 1.0f - wa - wb;
            if (wa < 0 || wb < 0 || wc < 0) continue;
            const float z = wa * a.depth + wb * b.depth + wc * c.depth;
            const auto index = static_cast<std::size_t>(y) * ImageWidth + x;
            if (z <= depth[index]) continue;
            depth[index] = z;
            auto mix = [&](float va, float vb, float vc) { return wa * va + wb * vb + wc * vc; };
            const float coverage = symbolCoverage(symbol, mix(la.u, lb.u, lc.u), mix(la.v, lb.v, lc.v), pixel);
            const float diffuse = mix(la.diffuse, lb.diffuse, lc.diffuse);
            const float add[3] = {mix(la.r, lb.r, lc.r), mix(la.g, lb.g, lc.g), mix(la.b, lb.b, lc.b)};
            Uint32 out = 0xFF000000u;
            for (int k = 0; k < 3; ++k) {
                const float albedo = cap[k] + (ink[k] - cap[k]) * coverage;
                const auto value = static_cast<Uint32>(std::clamp(albedo * diffuse + add[k], 0.0f, 255.0f));
                out |= value << (16 - 8 * k);
            }
            pixels[index] = out;
        }
    }
}

// Surface finish per part: how glossy it looks.
struct Finish {
    float specular;
    float shininess;  // Power of two, applied by repeated squaring.
};

Finish finishFor(const std::string& name) {
    // Highlights are computed per vertex and interpolated, so a sharp one (high exponent) shows the
    // triangles of the mesh. Low exponents give wide, smooth highlights instead.
    if (name == "touchpad.obj") return {0.10f, 8};
    if (name == "top_shell.obj" || name == "bottom_shell.obj" || name == "extra.obj") return {0.26f, 8};
    if (name == "left_cap.obj" || name == "right_cap.obj") return {0.08f, 4};
    if (name.rfind("dpad_", 0) == 0) return {0.22f, 8};
    return {0.40f, 16};  // Buttons, rings, triggers, bumpers.
}

std::array<Uint8, 3> baseColor(const std::string& name, bool whiteShell) {
    // Two looks, picked at random when the app starts: a dark front shell over a lighter back shell
    // (only the tips of the grips show the back from above), or an all-white controller.
    if (whiteShell) {
        if (name == "top_shell.obj") return {226, 229, 234};
        if (name == "bottom_shell.obj") return {196, 200, 208};
        if (name == "touchpad.obj") return {170, 176, 186};
        if (name == "dpad_up.obj" || name == "dpad_down.obj" || name == "dpad_left.obj" || name == "dpad_right.obj")
            return {150, 156, 166};
    }
    if (name == "top_shell.obj") return {22, 29, 39};
    if (name == "bottom_shell.obj") return {44, 54, 68};
    // Face button caps are dark like the real controller; their symbols carry the color.
    if (name == "x_button.obj" || name == "a_button.obj" || name == "b_button.obj" || name == "y_button.obj")
        return {34, 39, 47};
    if (name == "dpad_up.obj" || name == "dpad_down.obj" ||
        name == "dpad_left.obj" || name == "dpad_right.obj") return {34, 40, 50};
    if (name == "touchpad.obj") return {40, 48, 60};
    if (name == "guide_button.obj") return {14, 16, 22};  // The PS button is black.
    if (name == "left_ring.obj" || name == "right_ring.obj") return {105, 129, 151};
    if (name == "touch_point1.obj") return {85, 233, 185};
    if (name == "touch_point2.obj") return {95, 190, 255};
    return {81, 96, 115};
}

bool buttonPressed(const PadState& pad, const std::string& name) {
    if (name == "x_button.obj") return held(pad, Square);
    if (name == "a_button.obj") return held(pad, Cross);
    if (name == "b_button.obj") return held(pad, Circle);
    if (name == "y_button.obj") return held(pad, Triangle);
    if (name == "dpad_up.obj") return held(pad, Up);
    if (name == "dpad_down.obj") return held(pad, Down);
    if (name == "dpad_left.obj") return held(pad, Left);
    if (name == "dpad_right.obj") return held(pad, Right);
    if (name == "left_bumper.obj") return held(pad, L1);
    if (name == "right_bumper.obj") return held(pad, R1);
    if (name == "start_button.obj") return held(pad, Options);
    if (name == "back_button.obj") return held(pad, Share);
    if (name == "guide_button.obj") return held(pad, PS);
    if (name == "left_stick.obj" || name == "left_cap.obj" || name == "left_ring.obj") return held(pad, L3);
    if (name == "right_stick.obj" || name == "right_cap.obj" || name == "right_ring.obj") return held(pad, R3);
    if (name == "touchpad.obj") return held(pad, TouchClick);
    return false;
}

// Per-part pose for one frame: computed once per mesh instead of once per vertex.
struct PartPose {
    enum Kind { Rigid, Stick, Trigger } kind = Rigid;
    float cosA = 1, sinA = 0, cosB = 1, sinB = 0;
    Vec3 offset{};  // Applied after the local rotation, together with the mesh position.
};

PartPose poseFor(const Mesh& mesh, const PadState& pad) {
    PartPose pose;
    const bool leftStick = mesh.name == "left_stick.obj" || mesh.name == "left_cap.obj" || mesh.name == "left_ring.obj";
    const bool rightStick = mesh.name == "right_stick.obj" || mesh.name == "right_cap.obj" || mesh.name == "right_ring.obj";
    if (leftStick || rightStick) {
        const int i = leftStick ? 0 : 1;
        const float nx = std::clamp((pad.sticks[i].x - 128) / 127.0f, -1.0f, 1.0f);
        const float ny = std::clamp((pad.sticks[i].y - 128) / 127.0f, -1.0f, 1.0f);
        const float ax = ny * mesh.stickMax;
        const float az = -nx * mesh.stickMax;
        pose.kind = PartPose::Stick;
        pose.cosA = std::cos(ax);
        pose.sinA = std::sin(ax);
        pose.cosB = std::cos(az);
        pose.sinB = std::sin(az);
    } else if (mesh.name == "left_trigger.obj" || mesh.name == "right_trigger.obj") {
        const int i = mesh.name == "left_trigger.obj" ? 0 : 1;
        const float pull = pad.connected ? pad.triggers[i] / 255.0f : 0.0f;
        const float a = -pull * mesh.triggerMax;  // Negative: the trigger swings back, not forward.
        pose.kind = PartPose::Trigger;
        pose.cosA = std::cos(a);
        pose.sinA = std::sin(a);
        pose.offset.y -= pull * 0.008f;
    } else if (mesh.name == "touch_point1.obj" || mesh.name == "touch_point2.obj") {
        const int i = mesh.name == "touch_point1.obj" ? 0 : 1;
        if (pad.fingers[i].active) {
            float nx = pad.fingers[i].x;
            float ny = pad.fingers[i].y;
#ifdef DS4_PS4
            if (pad.touchWidth > 1 && pad.touchHeight > 1) {
                nx /= static_cast<float>(pad.touchWidth - 1);
                ny /= static_cast<float>(pad.touchHeight - 1);
            }
#endif
            pose.offset.x += (std::clamp(nx, 0.0f, 1.0f) - 0.5f) * 0.59f;
            pose.offset.z += (std::clamp(ny, 0.0f, 1.0f) - 0.5f) * 0.24f;  // Screen-up is -z, so finger up (small y) moves up.
        }
    }
    // The touchpad sits almost flush with the shell, so sinking it would make it vanish; it only lights up.
    if (buttonPressed(pad, mesh.name) && mesh.name != "touchpad.obj") pose.offset.y -= 0.012f;
    // The lightbar sits under the shell's lip and would never be seen from above; bring it out to the
    // top edge, where the real one shines.
    if (mesh.name == "extra.obj") pose.offset = pose.offset + Vec3{0.0f, 0.17f, -0.045f};
    pose.offset = pose.offset + mesh.position;
    return pose;
}

Vec3 localRotation(const PartPose& pose, Vec3 p) {
    if (pose.kind == PartPose::Stick) {
        const float y = p.y * pose.cosA - p.z * pose.sinA;
        const float z = p.y * pose.sinA + p.z * pose.cosA;
        const float xRotated = p.x * pose.cosB - y * pose.sinB;
        p.y = p.x * pose.sinB + y * pose.cosB;
        p.x = xRotated;
        p.z = z;
    } else if (pose.kind == PartPose::Trigger) {
        const float y = p.y * pose.cosA - p.z * pose.sinA;
        p.z = p.y * pose.sinA + p.z * pose.cosA;
        p.y = y;
    }
    return p;
}

Vec3 transformed(const PartPose& pose, Vec3 p, Quaternion orientation) {
    if (pose.kind == PartPose::Stick) {
        const float y = p.y * pose.cosA - p.z * pose.sinA;
        const float z = p.y * pose.sinA + p.z * pose.cosA;
        const float xRotated = p.x * pose.cosB - y * pose.sinB;
        p.y = p.x * pose.sinB + y * pose.cosB;
        p.x = xRotated;
        p.z = z;
    } else if (pose.kind == PartPose::Trigger) {
        const float y = p.y * pose.cosA - p.z * pose.sinA;
        p.z = p.y * pose.sinA + p.z * pose.cosA;
        p.y = y;
    }
    return rotate(orientation, p + pose.offset);
}

struct Shade {
    float r, g, b;
};

void drawTriangle(std::vector<Uint32>& pixels, std::vector<float>& depth, ScreenPoint a, ScreenPoint b,
                  ScreenPoint c, Shade ca, Shade cb, Shade cc) {
    const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (std::abs(area) < 0.01f) return;
    const int minX = std::max(0, static_cast<int>(std::floor(std::min({a.x, b.x, c.x}))));
    const int maxX = std::min(ImageWidth - 1, static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}))));
    const int minY = std::max(0, static_cast<int>(std::floor(std::min({a.y, b.y, c.y}))));
    const int maxY = std::min(ImageHeight - 1, static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}))));
    if (minX > maxX || minY > maxY) return;
    const float inverse = 1.0f / area;
    // Barycentric weights are linear in x along a row: w(px) = base + step * px. Depth and
    // color are interpolated the same way.
    const float stepA = (b.y - c.y) * inverse;
    const float stepB = (c.y - a.y) * inverse;
    auto stepOf = [&](float va, float vb, float vc) { return stepA * (va - vc) + stepB * (vb - vc); };
    const float stepZ = stepOf(a.depth, b.depth, c.depth);
    const float stepR = stepOf(ca.r, cb.r, cc.r);
    const float stepG = stepOf(ca.g, cb.g, cc.g);
    const float stepBl = stepOf(ca.b, cb.b, cc.b);
    for (int y = minY; y <= maxY; ++y) {
        const float py = y + 0.5f;
        const float baseA = (b.x * (c.y - py) - (b.y - py) * c.x) * inverse;
        const float baseB = (c.x * (a.y - py) - (c.y - py) * a.x) * inverse;
        // Intersect the three half-lines w >= 0 to get this row's span. The span is padded by
        // one pixel on each side, and the per-pixel test below still decides the edges.
        float lo = minX + 0.5f, hi = maxX + 0.5f;
        auto clip = [&](float base, float step) {
            if (std::abs(step) < 1e-12f) {
                if (base < 0) hi = lo - 1;
                return;
            }
            const float root = -base / step;
            if (step > 0) lo = std::max(lo, root);
            else hi = std::min(hi, root);
        };
        clip(baseA, stepA);
        clip(baseB, stepB);
        clip(1.0f - baseA - baseB, -stepA - stepB);
        if (hi < lo) continue;
        const int x0 = std::max(minX, static_cast<int>(std::floor(lo - 0.5f)) - 1);
        const int x1 = std::min(maxX, static_cast<int>(std::ceil(hi - 0.5f)) + 1);
        const float px = x0 + 0.5f;
        float wa = baseA + stepA * px;
        float wb = baseB + stepB * px;
        auto at = [&](float va, float vb, float vc) { return vc + wa * (va - vc) + wb * (vb - vc); };
        float z = at(a.depth, b.depth, c.depth);
        float r = at(ca.r, cb.r, cc.r);
        float g = at(ca.g, cb.g, cc.g);
        float bl = at(ca.b, cb.b, cc.b);
        auto index = static_cast<std::size_t>(y) * ImageWidth + x0;
        for (int x = x0; x <= x1;
             ++x, wa += stepA, wb += stepB, z += stepZ, r += stepR, g += stepG, bl += stepBl, ++index) {
            if (wa < 0 || wb < 0 || 1.0f - wa - wb < 0) continue;
            if (z <= depth[index]) continue;
            depth[index] = z;
            const auto channel = [](float v) { return static_cast<Uint32>(std::clamp(v, 0.0f, 255.0f)); };
            pixels[index] = 0xFF000000u | (channel(r) << 16) | (channel(g) << 8) | channel(bl);
        }
    }
}
}

struct Controller3D::Impl {
    SDL_Texture* texture = nullptr;
    SDL_PixelFormat* format = nullptr;
    std::vector<Mesh> meshes;
    std::vector<Uint32> pixels;
    std::vector<float> depth;
    std::vector<Vec3> world;
    std::vector<ScreenPoint> projected;
    std::vector<Uint32> smoothed;
    Box drawn{0, 0, ImageWidth, ImageHeight};  // Area written last frame (everything, until the first).
    std::vector<Uint32> scaled;
    std::vector<Uint32> widened;  // Source rows already scaled to the output width.
    std::vector<std::pair<int, int>> columns, rows;  // Source index and 8-bit weight per output pixel.
    SDL_Color background{0, 0, 0, 0};
    std::string assetDirectory;
    bool ready = false;
    bool hasLastInput = false;
    bool customLight = false;
    bool whiteShell = false;  // Chosen once, in load().
    std::array<bool, 12> pitchSeen{};
    std::array<bool, 24> yawSeen{};
    std::array<bool, 24> rollSeen{};
    SDL_Color lightColor{0, 0, 0, 255};
    bool lightDirty = true;
    PadState lastInput{};
    bool wasConnected = false;
    bool hasGravityReference = false;
    bool hasAttitudeReference = false;
    Vec3 gravityReference{};
    Uint64 lastMotionCounter = 0;
    Quaternion orientation{};
    Quaternion attitudeReference{};
    Quaternion lastRenderedOrientation{};

    ~Impl() {
        if (texture) SDL_DestroyTexture(texture);
        if (format) SDL_FreeFormat(format);
    }

    void updateOrientation(const PadState& pad) {
        ds4LogChanged("3d orientation source", "%s",
                      !pad.connected ? "none (disconnected)"
                      : pad.attitudeValid ? "attitude quaternion"
                      : pad.gyro && pad.reportRate > 0 ? "gyro, buffered reports"
                      : pad.gyro ? "gyro, one sample per frame"
                      : pad.accel ? "gravity only"
                                  : "none (no motion data)");
        const Uint64 now = SDL_GetPerformanceCounter();
        if (!pad.connected) {
            if (wasConnected) {
                orientation = {};
                hasGravityReference = false;
                hasAttitudeReference = false;
            }
            wasConnected = false;
            lastMotionCounter = now;
            return;
        }
        if (!wasConnected) {
            orientation = {};
            hasGravityReference = false;
            hasAttitudeReference = false;
            wasConnected = true;
        }

        if (pad.attitudeValid) {
            const Quaternion attitude = normalizeQuaternion(
                {pad.attitude[3], pad.attitude[0], pad.attitude[1], pad.attitude[2]});
            if (!hasAttitudeReference) {
                attitudeReference = attitude;
                hasAttitudeReference = true;
            }
            const Quaternion sensorDelta = multiply(attitude, conjugate(attitudeReference));
            // The attitude uses the same axes as the model (x right, y up, z toward the player), so the
            // delta applies as it is. An earlier extra 90 degree turn about x swapped yaw and roll:
            // tilting the pad sideways spun the model about the vertical axis.
            orientation = normalizeQuaternion(sensorDelta);
            lastMotionCounter = SDL_GetPerformanceCounter();
            return;
        }

        float seconds = 0.0f;
        const Uint64 frequency = SDL_GetPerformanceFrequency();
        if (lastMotionCounter && now > lastMotionCounter && frequency) {
            seconds = std::clamp(static_cast<float>(now - lastMotionCounter) /
                                     static_cast<float>(frequency),
                                 0.0f, 0.25f);
        }
        lastMotionCounter = now;

        Vec3 gravity{};
        const Vec3 acceleration = sensorToModel({pad.acceleration[0], pad.acceleration[1], pad.acceleration[2]});
        const float accelerationMagnitude = std::sqrt(dot(acceleration, acceleration));
        const bool gravityValid = pad.accel && std::isfinite(accelerationMagnitude) &&
                                  accelerationMagnitude >= 5.0f && accelerationMagnitude <= 15.0f;
        if (gravityValid) {
            gravity = acceleration * (1.0f / accelerationMagnitude);
            if (!hasGravityReference) {
                gravityReference = gravity;
                hasGravityReference = true;
            }
        }

        auto integrate = [&](const std::array<float, 3>& sample, float duration) {
            Vec3 angular = sensorToModel({sample[0], sample[1], sample[2]});
            for (float* axis : {&angular.x, &angular.y, &angular.z}) {
                if (std::abs(*axis) < 0.025f) *axis = 0.0f;
            }
            orientation = normalizeQuaternion(multiply(orientation, fromAngularVelocity(angular, duration)));
        };
        if (pad.gyro && pad.motionSampleCount > 0) {
            // Every buffered report, so slow frames do not lose rotation.
            seconds = 0.0f;
            for (int i = 0; i < pad.motionSampleCount; ++i) {
                integrate(pad.motionSamples[i].angular, pad.motionSamples[i].seconds);
                seconds += pad.motionSamples[i].seconds;
            }
        } else if (pad.gyro && seconds > 0.0f) {
            integrate(pad.angular, seconds);
        }
        if (pad.gyro && seconds > 0.0f) {

            if (gravityValid && hasGravityReference) {
                const Quaternion correction = fromTo(rotate(orientation, gravity), gravityReference);
                const float blend = 1.0f - std::exp(-seconds * 2.0f);
                const Quaternion partial{1.0f + (correction.w - 1.0f) * blend,
                                          correction.x * blend, correction.y * blend, correction.z * blend};
                orientation = normalizeQuaternion(multiply(partial, orientation));
            }
        } else if (gravityValid && hasGravityReference) {
            orientation = fromTo(gravity, gravityReference);
        }
    }

    // Cheap anti-aliasing: on silhouettes and part boundaries (a depth jump) and on material
    // boundaries (a brightness jump, e.g. a flush touchpad or button edge) the pixel is blended
    // with its four neighbours, softening the stair steps.
    void smoothEdges(const Box& win) {
        smoothed.resize(pixels.size());
        for (int y = win.y0; y < win.y1; ++y) {
            const std::size_t row = static_cast<std::size_t>(y) * ImageWidth;
            std::copy(pixels.begin() + row + win.x0, pixels.begin() + row + win.x1, smoothed.begin() + row + win.x0);
        }
        constexpr float Jump = 0.02f;
        constexpr int Contrast = 14;  // Brightness difference (0-255) that counts as an edge.
        auto luma = [](Uint32 c) {
            return static_cast<int>((((c >> 16) & 0xFF) * 2 + ((c >> 8) & 0xFF) * 5 + (c & 0xFF)) >> 3);
        };
        for (int y = std::max(1, win.y0); y < std::min(ImageHeight - 1, win.y1); ++y) {
            for (int x = std::max(1, win.x0); x < std::min(ImageWidth - 1, win.x1); ++x) {
                const std::size_t i = static_cast<std::size_t>(y) * ImageWidth + x;
                const float d = depth[i];
                const bool depthEdge = std::abs(d - depth[i - 1]) >= Jump || std::abs(d - depth[i + 1]) >= Jump ||
                                       std::abs(d - depth[i - ImageWidth]) >= Jump ||
                                       std::abs(d - depth[i + ImageWidth]) >= Jump;
                if (!depthEdge) {
                    const int l = luma(pixels[i]);
                    if (std::abs(l - luma(pixels[i - 1])) < Contrast && std::abs(l - luma(pixels[i + 1])) < Contrast &&
                        std::abs(l - luma(pixels[i - ImageWidth])) < Contrast &&
                        std::abs(l - luma(pixels[i + ImageWidth])) < Contrast)
                        continue;
                }
                const Uint32 around[9] = {pixels[i], pixels[i - 1], pixels[i + 1], pixels[i - ImageWidth],
                                          pixels[i + ImageWidth], pixels[i - ImageWidth - 1], pixels[i - ImageWidth + 1],
                                          pixels[i + ImageWidth - 1], pixels[i + ImageWidth + 1]};
                static constexpr Uint32 weights[9] = {4, 2, 2, 2, 2, 1, 1, 1, 1};
                Uint32 r = 0, g = 0, b = 0;
                for (int k = 0; k < 9; ++k) {
                    r += ((around[k] >> 16) & 0xFF) * weights[k];
                    g += ((around[k] >> 8) & 0xFF) * weights[k];
                    b += (around[k] & 0xFF) * weights[k];
                }
                smoothed[i] = 0xFF000000u | ((r / 16) << 16) | ((g / 16) << 8) | (b / 16);
            }
        }
        for (int y = win.y0; y < win.y1; ++y) {
            const std::size_t row = static_cast<std::size_t>(y) * ImageWidth;
            std::copy(smoothed.begin() + row + win.x0, smoothed.begin() + row + win.x1, pixels.begin() + row + win.x0);
        }
    }

    // Bilinear scale from the raster size to the output size, in 8-bit fixed point.
    // Scales only the part of the image in win; returns the output rectangle it wrote.
    SDL_Rect upscale(const Box& win) {
        if (columns.empty()) {
            auto table = [](int out, int in, std::vector<std::pair<int, int>>& entries) {
                entries.resize(out);
                for (int o = 0; o < out; ++o) {
                    const float source = std::clamp((o + 0.5f) * in / out - 0.5f, 0.0f, in - 1.0f);
                    const int first = std::min(static_cast<int>(source), in - 2);
                    entries[o] = {first, static_cast<int>((source - first) * 256.0f)};
                }
            };
            table(OutputWidth, ImageWidth, columns);
            table(OutputHeight, ImageHeight, rows);
            scaled.resize(static_cast<std::size_t>(OutputWidth) * OutputHeight);
        }
        auto lerp = [](Uint32 a, Uint32 b, Uint32 f) {
            const Uint32 rb = (((a & 0xFF00FFu) * (256 - f) + (b & 0xFF00FFu) * f) >> 8) & 0xFF00FFu;
            const Uint32 g = (((a & 0x00FF00u) * (256 - f) + (b & 0x00FF00u) * f) >> 8) & 0x00FF00u;
            return 0xFF000000u | rb | g;
        };
        const auto outLow = [](int v, int in, int out) { return std::max(0, v * out / in - 2); };
        const auto outHigh = [](int v, int in, int out, int limit) { return std::min(limit, (v * out + in - 1) / in + 2); };
        const int ox0 = outLow(win.x0, ImageWidth, OutputWidth), ox1 = outHigh(win.x1, ImageWidth, OutputWidth, OutputWidth);
        const int oy0 = outLow(win.y0, ImageHeight, OutputHeight), oy1 = outHigh(win.y1, ImageHeight, OutputHeight, OutputHeight);
        const SDL_Rect result{ox0, oy0, ox1 - ox0, oy1 - oy0};
        if (result.w <= 0 || result.h <= 0) return result;
        // Two passes: each source row is widened once, then output rows blend two widened rows.
        widened.resize(static_cast<std::size_t>(OutputWidth) * ImageHeight);
        const int sy0 = rows[oy0].first, sy1 = std::min(ImageHeight - 1, rows[oy1 - 1].first + 1);
        for (int y = sy0; y <= sy1; ++y) {
            const Uint32* in = pixels.data() + static_cast<std::size_t>(y) * ImageWidth;
            Uint32* out = widened.data() + static_cast<std::size_t>(y) * OutputWidth;
            for (int x = ox0; x < ox1; ++x) {
                const auto [sx, fx] = columns[x];
                out[x] = lerp(in[sx], in[sx + 1], fx);
            }
        }
        for (int y = oy0; y < oy1; ++y) {
            const auto [sy, fy] = rows[y];
            const Uint32* top = widened.data() + static_cast<std::size_t>(sy) * OutputWidth;
            const Uint32* bottom = top + OutputWidth;
            Uint32* out = scaled.data() + static_cast<std::size_t>(y) * OutputWidth;
            for (int x = ox0; x < ox1; ++x) out[x] = lerp(top[x], bottom[x], fy);
        }
        return result;
    }

    bool render(const PadState& pad) {
        if (!ready) return false;
        bool changed = !hasLastInput || pad.connected != lastInput.connected || pad.buttons != lastInput.buttons ||
                       pad.touchWidth != lastInput.touchWidth || pad.touchHeight != lastInput.touchHeight;
        for (int i = 0; i < 2 && !changed; ++i) {
            changed = pad.sticks[i].x != lastInput.sticks[i].x || pad.sticks[i].y != lastInput.sticks[i].y ||
                      pad.triggers[i] != lastInput.triggers[i] || pad.fingers[i].active != lastInput.fingers[i].active ||
                      pad.fingers[i].x != lastInput.fingers[i].x || pad.fingers[i].y != lastInput.fingers[i].y;
        }
        changed = changed || lightDirty ||
                  std::abs(orientation.w - lastRenderedOrientation.w) > 2e-4f ||
                  std::abs(orientation.x - lastRenderedOrientation.x) > 2e-4f ||
                  std::abs(orientation.y - lastRenderedOrientation.y) > 2e-4f ||
                  std::abs(orientation.z - lastRenderedOrientation.z) > 2e-4f;
        if (!changed) return true;
        lastInput = pad;
        lightDirty = false;
        lastRenderedOrientation = orientation;
        hasLastInput = true;
        const Uint32 clear = pack(format, background.r, background.g, background.b, background.a);
        // Everything outside last frame's area is still clear; only that area needs clearing.
        for (int y = drawn.y0; y < drawn.y1; ++y) {
            const std::size_t row = static_cast<std::size_t>(y) * ImageWidth;
            std::fill(pixels.begin() + row + drawn.x0, pixels.begin() + row + drawn.x1, clear);
            std::fill(depth.begin() + row + drawn.x0, depth.begin() + row + drawn.x1, -1.0e9f);
        }
        float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
        // Lightbar color: what the app sent, else the default player color of the slot; off with no pad.
        SDL_Color bar{0, 0, 0, 255};
        if (customLight) bar = lightColor;
        else if (pad.connected) {
            static constexpr SDL_Color defaults[4] = {{30, 90, 255, 255}, {255, 40, 40, 255}, {40, 255, 90, 255}, {255, 90, 210, 255}};
            bar = defaults[(std::max(1, pad.slot) - 1) % 4];
        }
        const bool barLit = bar.r || bar.g || bar.b;

        const Vec3 cameraDirection = normalized({0.0f, 0.94f, 0.34f});
        const Vec3 screenUp = normalized({0.0f, 0.34f, -0.94f});
        constexpr float cameraDistance = 2.5f;
        // The image now covers the whole screen at 1.536 canvas pixels per image pixel. These keep
        // the model the size it had and centered at canvas (678, 497).
        constexpr float focal = 0.95f * 925.0f;
        constexpr float centerShiftX = 184.0f;
        constexpr float centerShift = 28.0f;
        const Vec3 camera = cameraDirection * cameraDistance;
        // Studio lighting: a key light from the upper left, a cool fill from the right and a
        // rim term on surfaces turning away from the viewer.
        const Vec3 keyLight = normalized({-0.45f, 0.8f, 0.55f});
        const Vec3 fillLight = normalized({0.7f, 0.45f, -0.25f});

        for (const auto& mesh : meshes) {
            if (!mesh.loaded) continue;
            const bool touch1 = mesh.name == "touch_point1.obj" && pad.fingers[0].active;
            const bool touch2 = mesh.name == "touch_point2.obj" && pad.fingers[1].active;
            if ((mesh.name == "touch_point1.obj" && !touch1) || (mesh.name == "touch_point2.obj" && !touch2)) continue;
            const auto base = baseColor(mesh.name, whiteShell);
            const bool pressed = pad.connected && buttonPressed(pad, mesh.name);
            auto color = base;
            if (pressed) {
                for (auto& c : color) c = static_cast<Uint8>(std::min(255, c + 60));
            }
            const Finish finish = finishFor(mesh.name);
            // Transform and project each vertex once, then rasterize the triangles.
            const PartPose pose = poseFor(mesh, pad);
            world.resize(mesh.vertices.size());
            projected.resize(mesh.vertices.size());
            for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
                const Vec3 p = transformed(pose, mesh.vertices[i], orientation);
                const float z = dot(p, cameraDirection);
                const float s = focal / std::max(0.5f, cameraDistance - z);
                world[i] = p;
                projected[i] = {ImageWidth * 0.5f - centerShiftX + p.x * s, ImageHeight * 0.5f - centerShift - dot(p, screenUp) * s, z};
                minX = std::min(minX, projected[i].x);
                maxX = std::max(maxX, projected[i].x);
                minY = std::min(minY, projected[i].y);
                maxY = std::max(maxY, projected[i].y);
            }
            auto light = [&](Vec3 p, Vec3 modelNormal) {
                Vec3 n = rotate(orientation, localRotation(pose, modelNormal));
                const Vec3 view = normalized(camera - p);
                float facing = dot(n, view);
                if (facing < 0) {  // Two-sided: light the side that faces the camera.
                    n = n * -1.0f;
                    facing = -facing;
                }
                const float key = std::max(0.0f, dot(n, keyLight));
                const float fill = std::max(0.0f, dot(n, fillLight));
                float highlight = std::max(0.0f, dot(n, normalized(keyLight + view)));
                for (float power = 1; power < finish.shininess; power *= 2) highlight *= highlight;
                const float edge = 1.0f - facing;
                const float rim = edge * edge * edge;
                const float diffuse = 0.24f + 0.78f * key + 0.22f * fill;
                const float glow = 255.0f * finish.specular * highlight;
                return Light{diffuse, glow + 70.0f * rim, glow + 95.0f * rim, glow + 125.0f * rim, 0, 0};
            };
            const bool isBar = mesh.name == "extra.obj";
            auto shade = [&](Vec3 p, Vec3 modelNormal) {
                // The lightbar emits its own light instead of being lit by the scene.
                if (isBar) return Shade{barLit ? bar.r * 1.0f : 18.0f, barLit ? bar.g * 1.0f : 20.0f, barLit ? bar.b * 1.0f : 26.0f};
                const Light l = light(p, modelNormal);
                return Shade{color[0] * l.diffuse + l.r, color[1] * l.diffuse + l.g, color[2] * l.diffuse + l.b};
            };
            const Symbol symbol = symbolFor(mesh.name);
            if (symbol != Symbol::None) {
                // Pressing lights the symbol up and lifts the cap slightly.
                std::array<float, 3> ink = symbolColor(symbol);
                std::array<float, 3> cap{static_cast<float>(base[0]), static_cast<float>(base[1]),
                                         static_cast<float>(base[2])};
                if (pressed) {
                    for (auto& c : ink) c = std::min(255.0f, c * 1.25f + 40.0f);
                    for (auto& c : cap) c += 22.0f;
                }
                // Size of one screen pixel in cap units, from the cap's projected radius.
                const float pixel = (cameraDistance - dot(rotate(orientation, mesh.position), cameraDirection)) /
                                    (mesh.capRadius * focal);
                for (std::size_t t = 0; t < mesh.triangles.size(); ++t) {
                    const auto& triangle = mesh.triangles[t];
                    Light corner[3];
                    for (int k = 0; k < 3; ++k) {
                        const Vec3 local = mesh.vertices[triangle[k]];
                        corner[k] = light(world[triangle[k]], mesh.normals[t][k]);
                        corner[k].u = (local.x - mesh.capX) / mesh.capRadius;
                        corner[k].v = (mesh.capZ - local.z) / mesh.capRadius;  // Model +z points down.
                    }
                    drawSymbolTriangle(pixels, depth, projected[triangle[0]], projected[triangle[1]],
                                       projected[triangle[2]], corner[0], corner[1], corner[2], cap, symbol, ink, pixel);
                }
                continue;
            }
            for (std::size_t t = 0; t < mesh.triangles.size(); ++t) {
                const auto& triangle = mesh.triangles[t];
                const auto& normals = mesh.normals[t];
                drawTriangle(pixels, depth, projected[triangle[0]], projected[triangle[1]], projected[triangle[2]],
                             shade(world[triangle[0]], normals[0]), shade(world[triangle[1]], normals[1]),
                             shade(world[triangle[2]], normals[2]));
            }
        }
        Box now{};
        if (maxX >= minX && maxY >= minY) {
            now = {std::max(0, static_cast<int>(std::floor(minX)) - 3), std::max(0, static_cast<int>(std::floor(minY)) - 3),
                   std::min(ImageWidth, static_cast<int>(std::ceil(maxX)) + 4),
                   std::min(ImageHeight, static_cast<int>(std::ceil(maxY)) + 4)};
        }
        const Box window = unite(now, drawn);
        drawn = now;
        if (window.empty()) return true;
        smoothEdges(window);
        const SDL_Rect area = upscale(window);
        if (area.w <= 0 || area.h <= 0) return true;
        const Uint32* origin = scaled.data() + static_cast<std::size_t>(area.y) * OutputWidth + area.x;
        return SDL_UpdateTexture(texture, &area, origin, OutputWidth * static_cast<int>(sizeof(Uint32))) == 0;
    }
};

Controller3D::Controller3D() : impl(new Impl) {}
Controller3D::~Controller3D() = default;

bool Controller3D::load(SDL_Renderer* renderer, const char* assetDirectory, SDL_Color background) {
    impl->background = background;
    impl->assetDirectory = assetDirectory;
    // Dark or white, at random: mix the high-resolution timer with the clock and keep one bit.
    Uint64 seed = SDL_GetPerformanceCounter() ^ (static_cast<Uint64>(SDL_GetTicks()) << 17) ^
                  (static_cast<Uint64>(std::time(nullptr)) * 0x9E3779B97F4A7C15ull);
    seed ^= seed >> 33;
    seed *= 0xFF51AFD7ED558CCDull;
    seed ^= seed >> 29;
    impl->whiteShell = (seed & 1) != 0;
#ifndef DS4_PS4
    if (const char* look = std::getenv("DS4_SHELL")) impl->whiteShell = std::strcmp(look, "white") == 0;  // preview only
#endif
    ds4Log("3D controller look: %s shell", impl->whiteShell ? "white" : "dark");
    impl->format = SDL_AllocFormat(SDL_PIXELFORMAT_ARGB8888);
    impl->texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
                                      OutputWidth, OutputHeight);
    if (!impl->format || !impl->texture) {
        ds4Log("3D controller texture setup failed: %s", SDL_GetError());
        return false;
    }
    SDL_SetTextureBlendMode(impl->texture, background.a == 255 ? SDL_BLENDMODE_NONE : SDL_BLENDMODE_BLEND);
    constexpr const char* files[] = {
        "top_shell.obj", "bottom_shell.obj", "extra.obj", "left_trigger.obj", "right_trigger.obj",
        "left_stick.obj", "right_stick.obj", "left_ring.obj", "right_ring.obj", "a_button.obj",
        "b_button.obj", "x_button.obj", "y_button.obj", "back_button.obj", "guide_button.obj",
        "start_button.obj", "left_cap.obj", "right_cap.obj", "left_bumper.obj", "right_bumper.obj",
        "dpad_up.obj", "dpad_down.obj", "dpad_left.obj", "dpad_right.obj", "touchpad.obj",
        "touch_point1.obj", "touch_point2.obj"
    };
    std::ifstream info(impl->assetDirectory + "/info.txt");
    std::vector<Mesh> metadata;
    std::string name;
    while (info >> name) {
        Mesh mesh;
        mesh.name = name;
        float values[16]{};
        bool complete = true;
        for (float& value : values) if (!(info >> value)) { complete = false; break; }
        if (!complete) break;
        mesh.position = {values[0], values[1], values[2]};
        mesh.triggerMax = values[12];
        mesh.stickMax = values[13];
        metadata.push_back(mesh);
    }
    for (const char* file : files) {
        Mesh mesh;
        mesh.name = file;
        for (const auto& data : metadata) if (data.name == mesh.name) {
            mesh.position = data.position;
            mesh.triggerMax = data.triggerMax;
            mesh.stickMax = data.stickMax;
            break;
        }
        if (!loadObj(impl->assetDirectory + "/" + file, mesh)) {
            ds4Log("3D controller mesh missing or invalid: %s", file);
            continue;
        }
        computeNormals(mesh);
        if (symbolFor(mesh.name) != Symbol::None) {
            float minX = mesh.vertices[0].x, maxX = minX, minZ = mesh.vertices[0].z, maxZ = minZ;
            for (const auto& v : mesh.vertices) {
                minX = std::min(minX, v.x);
                maxX = std::max(maxX, v.x);
                minZ = std::min(minZ, v.z);
                maxZ = std::max(maxZ, v.z);
            }
            mesh.capX = (minX + maxX) * 0.5f;
            mesh.capZ = (minZ + maxZ) * 0.5f;
            mesh.capRadius = std::max(1e-4f, std::max(maxX - minX, maxZ - minZ) * 0.5f);
        }
        impl->meshes.push_back(std::move(mesh));
    }
    // Rounder grips on the two big curved parts (the model is low-poly there): round the tips, then
    // split the triangles so the outline follows the curve.
    {
        std::vector<Mesh*> shells;
        for (Mesh& mesh : impl->meshes)
            if (mesh.name == "top_shell.obj" || mesh.name == "bottom_shell.obj") shells.push_back(&mesh);
        if (!shells.empty()) roundGrips(shells, 30, 0.13f);
        for (Mesh* mesh : shells) {
            subdivide(*mesh, 0.5f);
            computeNormals(*mesh);
        }
    }
    if (impl->meshes.empty()) {
        ds4Log("no 3D controller meshes loaded from %s", assetDirectory);
        return false;
    }
    impl->pixels.resize(static_cast<std::size_t>(ImageWidth) * ImageHeight);
    impl->depth.resize(static_cast<std::size_t>(ImageWidth) * ImageHeight);
    impl->smoothed.resize(static_cast<std::size_t>(ImageWidth) * ImageHeight);
    impl->ready = true;
    ds4Log("3D controller loaded: %d meshes from %s", static_cast<int>(impl->meshes.size()), assetDirectory);
    return true;
}

void Controller3D::update(const PadState& pad) {
    impl->updateOrientation(pad);
    if (!pad.connected) return;
    float pitch, yaw, roll;
    angles(pitch, yaw, roll);
    auto mark = [](auto& seen, float degrees, float low, float step) {
        const int bins = static_cast<int>(seen.size());
        const int index = static_cast<int>(std::floor((degrees - low) / step));
        seen[static_cast<std::size_t>(std::clamp(index, 0, bins - 1))] = true;
    };
    mark(impl->pitchSeen, pitch, -90.0f, 15.0f);
    mark(impl->yawSeen, yaw, -180.0f, 15.0f);
    mark(impl->rollSeen, roll, -180.0f, 15.0f);
}

void Controller3D::coverage(float& pitch, float& yaw, float& roll) const {
    auto share = [](const auto& seen) {
        return static_cast<float>(std::count(seen.begin(), seen.end(), true)) / static_cast<float>(seen.size());
    };
    pitch = share(impl->pitchSeen);
    yaw = share(impl->yawSeen);
    roll = share(impl->rollSeen);
}

void Controller3D::angles(float& pitch, float& yaw, float& roll) const {
    const Quaternion& q = impl->orientation;
    // Rotation matrix entries of R = Ry(yaw) * Rx(pitch) * Rz(roll).
    const float m02 = 2 * (q.x * q.z + q.w * q.y), m22 = 1 - 2 * (q.x * q.x + q.y * q.y);
    const float m10 = 2 * (q.x * q.y + q.w * q.z), m11 = 1 - 2 * (q.x * q.x + q.z * q.z);
    const float m12 = 2 * (q.y * q.z - q.w * q.x);
    constexpr float Degrees = 180.0f / Pi;
    pitch = std::asin(std::clamp(-m12, -1.0f, 1.0f)) * Degrees;
    yaw = std::atan2(m02, m22) * Degrees;
    roll = -std::atan2(m10, m11) * Degrees;
}

void Controller3D::setLight(SDL_Color color) {
    impl->customLight = true;
    impl->lightColor = color;
    impl->lightDirty = true;
}

void Controller3D::clearLight() {
    impl->customLight = false;
    impl->lightDirty = true;
}

void Controller3D::recenter() {
    impl->pitchSeen.fill(false);
    impl->yawSeen.fill(false);
    impl->rollSeen.fill(false);
    impl->orientation = {};
    impl->hasGravityReference = false;
    impl->hasAttitudeReference = false;
}

void Controller3D::draw(SDL_Renderer* renderer, const PadState& pad, int x, int y, int width, int height) {
    if (!impl->render(pad)) return;
    const SDL_Rect target{x, y, width, height};
    SDL_RenderCopy(renderer, impl->texture, nullptr, &target);
}
