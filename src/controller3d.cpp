#include "controller3d.h"

#include "log.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <functional>
#include <mutex>
#include <cstdlib>
#include <cstring>
#include <map>
#include <sstream>
#include <string>
#include <thread>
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
    // Texture coordinates at each triangle corner (v down, like image rows) and the texture the
    // part is painted with (index into Impl::textures, -1 for a flat color).
    std::vector<std::array<std::array<float, 2>, 3>> uvs;
    int texture = -1;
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
    std::vector<std::array<float, 2>> texcoords;
    std::string line;
    while (std::getline(file, line)) {
        std::istringstream row(line);
        std::string kind;
        row >> kind;
        if (kind == "v") {
            Vec3 v;
            if (row >> v.x >> v.y >> v.z) mesh.vertices.push_back(v);
        } else if (kind == "vt") {
            float u, v;
            if (row >> u >> v) texcoords.push_back({u, 1.0f - v});  // OBJ has v up; image rows go down.
        } else if (kind == "f") {
            std::vector<std::pair<int, int>> face;  // Position and texture coordinate index.
            std::string item;
            while (row >> item) {
                const auto slash = item.find('/');
                const auto index = item.substr(0, slash);
                if (index.empty()) continue;
                int texture = -1;
                if (slash != std::string::npos) {
                    const auto second = item.substr(slash + 1, item.find('/', slash + 1) - slash - 1);
                    if (!second.empty()) {
                        try { texture = std::stoi(second) - 1; } catch (...) { texture = -1; }
                    }
                }
                try { face.emplace_back(std::stoi(index) - 1, texture); } catch (...) { face.clear(); break; }
            }
            auto coordinate = [&](int index) {
                return index >= 0 && index < static_cast<int>(texcoords.size()) ? texcoords[index] : std::array<float, 2>{0, 0};
            };
            for (std::size_t i = 1; i + 1 < face.size(); ++i) {
                mesh.triangles.push_back({face[0].first, face[i].first, face[i + 1].first});
                mesh.uvs.push_back({coordinate(face[0].second), coordinate(face[i].second), coordinate(face[i + 1].second)});
            }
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

// Lighting at a vertex split into a diffuse factor and an additive part (highlight and rim),
// so a textured part can apply them to a per-pixel albedo. u and v are the texture coordinates.
struct Light {
    float diffuse, r, g, b, u, v;
};

// A color texture of the model with its mip levels (each half the size of the one before). Texels
// are ARGB; the alpha channel is not opacity but how much the texel shines with the lightbar color
// (the lightbar window painted on the back shell).
struct TextureLevel {
    int w = 0, h = 0;  // Powers of two, so coordinates wrap with a mask.
    std::vector<Uint32> texels;
};
struct Texture {
    std::vector<TextureLevel> levels;
    bool ready() const { return !levels.empty(); }
};

// The model's textures are very dark (the Blender render brightens them with its exposure), so
// they are lifted with a curve that keeps the bright symbols from clipping.
constexpr float TextureLift = 0.95f;
constexpr int MipLevels = 4;

bool loadTexture(const std::string& path, Texture& texture, bool lightMask) {
    SDL_Surface* raw = SDL_LoadBMP(path.c_str());
    if (!raw) return false;
    SDL_Surface* image = SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_ARGB8888, 0);
    SDL_FreeSurface(raw);
    if (!image) return false;
    const int w = image->w, h = image->h;
    if (w < (1 << MipLevels) || h < (1 << MipLevels) || (w & (w - 1)) != 0 || (h & (h - 1)) != 0) {
        SDL_FreeSurface(image);
        return false;
    }
    Uint8 lift[256];
    for (int i = 0; i < 256; ++i) lift[i] = static_cast<Uint8>(std::lround(255.0f * std::pow(i / 255.0f, TextureLift)));
    TextureLevel base;
    base.w = w;
    base.h = h;
    base.texels.resize(static_cast<std::size_t>(w) * h);
    for (int y = 0; y < h; ++y) {
        const Uint32* row = reinterpret_cast<const Uint32*>(static_cast<const Uint8*>(image->pixels) + static_cast<std::size_t>(y) * image->pitch);
        for (int x = 0; x < w; ++x) {
            const int r = (row[x] >> 16) & 0xFF, g = (row[x] >> 8) & 0xFF, b = row[x] & 0xFF;
            // The lightbar window is the only strongly blue area of the housing texture.
            const float mask = lightMask ? std::clamp((b - std::max(r, g) - 20) / 30.0f, 0.0f, 1.0f) : 0.0f;
            base.texels[static_cast<std::size_t>(y) * w + x] =
                (static_cast<Uint32>(mask * 255.0f) << 24) | (static_cast<Uint32>(lift[r]) << 16) |
                (static_cast<Uint32>(lift[g]) << 8) | lift[b];
        }
    }
    SDL_FreeSurface(image);
    texture.levels.clear();
    texture.levels.push_back(std::move(base));
    for (int level = 1; level < MipLevels; ++level) {
        const TextureLevel& from = texture.levels.back();
        TextureLevel to;
        to.w = from.w / 2;
        to.h = from.h / 2;
        to.texels.resize(static_cast<std::size_t>(to.w) * to.h);
        for (int y = 0; y < to.h; ++y) {
            for (int x = 0; x < to.w; ++x) {
                const Uint32 c[4] = {from.texels[static_cast<std::size_t>(2 * y) * from.w + 2 * x],
                                     from.texels[static_cast<std::size_t>(2 * y) * from.w + 2 * x + 1],
                                     from.texels[static_cast<std::size_t>(2 * y + 1) * from.w + 2 * x],
                                     from.texels[static_cast<std::size_t>(2 * y + 1) * from.w + 2 * x + 1]};
                Uint32 out = 0;
                for (int shift : {0, 8, 16, 24}) out |= (((c[0] >> shift & 0xFF) + (c[1] >> shift & 0xFF) + (c[2] >> shift & 0xFF) + (c[3] >> shift & 0xFF) + 2) >> 2) << shift;
                to.texels[static_cast<std::size_t>(y) * to.w + x] = out;
            }
        }
        texture.levels.push_back(std::move(to));
    }
    return true;
}

// Fills a triangle sampling the texture bilinearly. The mip level is chosen once per triangle so a
// texel is about one pixel, which keeps fine print from shimmering and the work per pixel low.
void drawTexturedTriangle(std::vector<Uint32>& pixels, std::vector<float>& depth, ScreenPoint a, ScreenPoint b,
                          ScreenPoint c, Light la, Light lb, Light lc, const Texture& texture,
                          const float emission[3], float boost, int rowMin, int rowMax) {
    const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (std::abs(area) < 0.01f) return;
    const int minX = std::max(0, static_cast<int>(std::floor(std::min({a.x, b.x, c.x}))));
    const int maxX = std::min(ImageWidth - 1, static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}))));
    const int minY = std::max({0, rowMin, static_cast<int>(std::floor(std::min({a.y, b.y, c.y})))});
    const int maxY = std::min({ImageHeight - 1, rowMax, static_cast<int>(std::ceil(std::max({a.y, b.y, c.y})))});
    if (minX > maxX || minY > maxY) return;

    const TextureLevel& top = texture.levels[0];
    const float du1 = (lb.u - la.u) * top.w, dv1 = (lb.v - la.v) * top.h;
    const float du2 = (lc.u - la.u) * top.w, dv2 = (lc.v - la.v) * top.h;
    const float texelArea = std::abs(du1 * dv2 - dv1 * du2);
    int mip = 0;
    if (texelArea > 0.0f) {
        const float lod = 0.5f * std::log2(texelArea / std::abs(area));
        mip = std::clamp(static_cast<int>(lod + 0.5f), 0, static_cast<int>(texture.levels.size()) - 1);
    }
    const TextureLevel& level = texture.levels[mip];
    const int maskX = level.w - 1, maskY = level.h - 1;
    const Uint32* texels = level.texels.data();
    const float ua = la.u * level.w - 0.5f, ub = lb.u * level.w - 0.5f, uc = lc.u * level.w - 0.5f;
    const float va = la.v * level.h - 0.5f, vb = lb.v * level.h - 0.5f, vc = lc.v * level.h - 0.5f;

    const float inverse = 1.0f / area;
    const float stepA = (b.y - c.y) * inverse;
    const float stepB = (c.y - a.y) * inverse;
    auto stepOf = [&](float x, float y, float z) { return stepA * (x - z) + stepB * (y - z); };
    const float stepZ = stepOf(a.depth, b.depth, c.depth);
    const float stepD = stepOf(la.diffuse, lb.diffuse, lc.diffuse);
    const float stepR = stepOf(la.r, lb.r, lc.r), stepG = stepOf(la.g, lb.g, lc.g), stepBl = stepOf(la.b, lb.b, lc.b);
    const float stepU = stepOf(ua, ub, uc), stepV = stepOf(va, vb, vc);
    constexpr float Wrap = 8192.0f;  // A multiple of every texture size, so negative coordinates wrap.
    for (int y = minY; y <= maxY; ++y) {
        const float py = y + 0.5f;
        const float baseA = (b.x * (c.y - py) - (b.y - py) * c.x) * inverse;
        const float baseB = (c.x * (a.y - py) - (c.y - py) * a.x) * inverse;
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
        auto at = [&](float va_, float vb_, float vc_) { return vc_ + wa * (va_ - vc_) + wb * (vb_ - vc_); };
        float z = at(a.depth, b.depth, c.depth);
        float diffuse = at(la.diffuse, lb.diffuse, lc.diffuse);
        float addR = at(la.r, lb.r, lc.r), addG = at(la.g, lb.g, lc.g), addB = at(la.b, lb.b, lc.b);
        float u = at(ua, ub, uc), v = at(va, vb, vc);
        auto index = static_cast<std::size_t>(y) * ImageWidth + x0;
        for (int x = x0; x <= x1; ++x, wa += stepA, wb += stepB, z += stepZ, diffuse += stepD, addR += stepR,
                                  addG += stepG, addB += stepBl, u += stepU, v += stepV, ++index) {
            if (wa < 0 || wb < 0 || 1.0f - wa - wb < 0) continue;
            if (z <= depth[index]) continue;
            depth[index] = z;
            const float fu = u + Wrap, fv = v + Wrap;
            const int iu = static_cast<int>(fu), iv = static_cast<int>(fv);
            const float tx = fu - iu, ty = fv - iv;
            const int xa = iu & maskX, xb = (iu + 1) & maskX, ya = iv & maskY, yb = (iv + 1) & maskY;
            const Uint32 t00 = texels[static_cast<std::size_t>(ya) * level.w + xa], t10 = texels[static_cast<std::size_t>(ya) * level.w + xb];
            const Uint32 t01 = texels[static_cast<std::size_t>(yb) * level.w + xa], t11 = texels[static_cast<std::size_t>(yb) * level.w + xb];
            const float w00 = (1.0f - tx) * (1.0f - ty), w10 = tx * (1.0f - ty), w01 = (1.0f - tx) * ty, w11 = tx * ty;
            auto blend = [&](int shift) {
                return ((t00 >> shift) & 0xFF) * w00 + ((t10 >> shift) & 0xFF) * w10 +
                       ((t01 >> shift) & 0xFF) * w01 + ((t11 >> shift) & 0xFF) * w11;
            };
            const float shine = blend(24) * (1.0f / 255.0f);
            const float lit[3] = {blend(16) * diffuse + addR + boost, blend(8) * diffuse + addG + boost,
                                  blend(0) * diffuse + addB + boost};
            Uint32 out = 0xFF000000u;
            for (int k = 0; k < 3; ++k) {
                const auto value = static_cast<Uint32>(std::clamp(lit[k] + (emission[k] - lit[k]) * shine, 0.0f, 255.0f));
                out |= value << (16 - 8 * k);
            }
            pixels[index] = out;
        }
    }
}

// Which texture paints a part: 0 the housing (shells, touchpad), 1 the controls, -1 none (the
// lightbar emits its own light and the touch points are drawn by the app).
int textureFor(const std::string& name) {
    if (name == "top_shell.obj" || name == "bottom_shell.obj" || name == "touchpad.obj") return 0;
    if (name == "extra.obj" || name == "extra_top.obj" || name.rfind("touch_point", 0) == 0) return -1;
    return 1;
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
    if (name == "top_shell.obj" || name == "bottom_shell.obj" || name == "extra.obj") return {0.45f, 16};
    if (name == "details.obj") return {0.10f, 8};
    if (name.rfind("dpad_", 0) == 0) return {0.22f, 8};
    return {0.55f, 32};  // Buttons, sticks, triggers, bumpers.
}

// Flat color for parts without a texture: the touch points, and any part whose texture failed to load.
std::array<Uint8, 3> baseColor(const std::string& name) {
    if (name == "touch_point1.obj") return {85, 233, 185};
    if (name == "touch_point2.obj") return {95, 190, 255};
    return {40, 44, 52};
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
    if (name == "left_stick.obj") return held(pad, L3);
    if (name == "right_stick.obj") return held(pad, R3);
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
    const bool leftStick = mesh.name == "left_stick.obj";
    const bool rightStick = mesh.name == "right_stick.obj";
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
    // The lightbar sits in its window on the back of the shell and is not seen from above. A second
    // copy (extra_top) is brought out to the top edge, so the light also shows from the front.
    if (mesh.name == "extra_top.obj") pose.offset = pose.offset + Vec3{0.0f, 0.17f, -0.045f};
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
                  ScreenPoint c, Shade ca, Shade cb, Shade cc, int rowMin, int rowMax) {
    const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (std::abs(area) < 0.01f) return;
    const int minX = std::max(0, static_cast<int>(std::floor(std::min({a.x, b.x, c.x}))));
    const int maxX = std::min(ImageWidth - 1, static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}))));
    const int minY = std::max({0, rowMin, static_cast<int>(std::floor(std::min({a.y, b.y, c.y})))});
    const int maxY = std::min({ImageHeight - 1, rowMax, static_cast<int>(std::ceil(std::max({a.y, b.y, c.y})))});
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

// A few worker threads that share out the rasterizing, smoothing and scaling of one frame. run()
// hands the task numbers 0..count-1 to the workers and to the calling thread, and returns when all
// are done. Without workers (or if threads cannot be created) everything runs on the caller.
class WorkerPool {
public:
    explicit WorkerPool(int workers) {
        for (int i = 0; i < workers; ++i) {
            try {
                threads.emplace_back([this] { loop(); });
            } catch (...) {
                break;
            }
        }
    }
    ~WorkerPool() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            stop = true;
        }
        wake.notify_all();
        for (auto& thread : threads) thread.join();
    }
    WorkerPool(const WorkerPool&) = delete;
    WorkerPool& operator=(const WorkerPool&) = delete;
    int size() const { return static_cast<int>(threads.size()); }

    void run(int count, const std::function<void(int)>& task) {
        if (count <= 0) return;
        if (threads.empty() || count == 1) {
            for (int i = 0; i < count; ++i) task(i);
            return;
        }
        {
            std::lock_guard<std::mutex> lock(mutex);
            job = &task;
            total = count;
            next.store(0);
            active = static_cast<int>(threads.size());
            ++generation;
        }
        wake.notify_all();
        drain();
        std::unique_lock<std::mutex> lock(mutex);
        finished.wait(lock, [this] { return active == 0; });
        job = nullptr;
    }

private:
    void drain() {
        for (;;) {
            const int i = next.fetch_add(1);
            if (i >= total) break;
            (*job)(i);
        }
    }
    void loop() {
        unsigned seen = 0;
        for (;;) {
            {
                std::unique_lock<std::mutex> lock(mutex);
                wake.wait(lock, [&] { return stop || generation != seen; });
                if (stop) return;
                seen = generation;
            }
            drain();
            std::lock_guard<std::mutex> lock(mutex);
            if (--active == 0) finished.notify_one();
        }
    }

    std::vector<std::thread> threads;
    std::mutex mutex;
    std::condition_variable wake, finished;
    const std::function<void(int)>* job = nullptr;
    std::atomic<int> next{0};
    int total = 0;
    int active = 0;
    unsigned generation = 0;
    bool stop = false;
};

// The main thread works too, so one fewer worker than cores; at most five workers.
int workerCount() {
#ifdef DS4_PS4
    // The console's libc reports a single core, although a game can use six of the eight.
    return 5;
#else
    if (const char* forced = std::getenv("DS4_THREADS")) return std::clamp(std::atoi(forced) - 1, 0, 15);  // preview only
    const unsigned cores = std::thread::hardware_concurrency();
    const int workers = cores == 0 ? 3 : static_cast<int>(cores) - 1;
    return std::clamp(workers, 0, 5);
#endif
}

struct Controller3D::Impl {
    SDL_Texture* texture = nullptr;
    SDL_PixelFormat* format = nullptr;
    std::vector<Mesh> meshes;
    std::vector<Uint32> pixels;
    std::vector<float> depth;
    // One part of the current frame, ready to rasterize: projected vertices and lit corners.
    struct Prepared {
        const Mesh* mesh = nullptr;
        bool textured = false;
        int texture = -1;
        float emission[3] = {0, 0, 0};
        float boost = 0;
        std::vector<Vec3> world;
        std::vector<ScreenPoint> projected;
        std::vector<std::array<int, 2>> triangleRows;  // First and last image row each triangle can touch.
        std::vector<std::array<Light, 3>> lights;   // Textured parts.
        std::vector<std::array<Shade, 3>> shades;   // Flat-colored parts and the lightbar.
    };
    std::vector<Prepared> prepared;
    WorkerPool pool{workerCount()};
    // Time spent in each phase since the last timingReport, in milliseconds.
    double msPrepare = 0, msRaster = 0, msSmooth = 0, msScale = 0, msUpload = 0;
    int renders = 0;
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
    Texture textures[2];  // Housing and controls.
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

    // Runs fn(begin, end) over [first, last) split in chunks of at least `grain` items on the workers.
    void forItems(int first, int last, int grain, const std::function<void(int, int)>& fn) {
        const int count = last - first;
        if (count <= 0) return;
        const int chunks = std::max(1, std::min(count / std::max(1, grain), (pool.size() + 1) * 4));
        pool.run(chunks, [&](int c) {
            fn(first + static_cast<int>(static_cast<long long>(count) * c / chunks),
               first + static_cast<int>(static_cast<long long>(count) * (c + 1) / chunks));
        });
    }

    // Cheap anti-aliasing: on silhouettes and part boundaries (a depth jump) and on material
    // boundaries (a brightness jump, e.g. a flush touchpad or button edge) the pixel is blended
    // with its four neighbours, softening the stair steps. Rows are independent, so they are
    // shared out between the workers.
    void smoothEdges(const Box& win) {
        smoothed.resize(pixels.size());
        constexpr float Jump = 0.02f;
        constexpr int Contrast = 14;  // Brightness difference (0-255) that counts as an edge.
        auto luma = [](Uint32 c) {
            return static_cast<int>((((c >> 16) & 0xFF) * 2 + ((c >> 8) & 0xFF) * 5 + (c & 0xFF)) >> 3);
        };
        forItems(win.y0, win.y1, 16, [&](int rowBegin, int rowEnd) {
            for (int y = rowBegin; y < rowEnd; ++y) {
                const std::size_t row = static_cast<std::size_t>(y) * ImageWidth;
                std::copy(pixels.begin() + row + win.x0, pixels.begin() + row + win.x1, smoothed.begin() + row + win.x0);
                if (y < 1 || y >= ImageHeight - 1) continue;
                for (int x = std::max(1, win.x0); x < std::min(ImageWidth - 1, win.x1); ++x) {
                    const std::size_t i = row + x;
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
        });
        // Second pass: every row has read its neighbours' original pixels by now.
        forItems(win.y0, win.y1, 32, [&](int rowBegin, int rowEnd) {
            for (int y = rowBegin; y < rowEnd; ++y) {
                const std::size_t row = static_cast<std::size_t>(y) * ImageWidth;
                std::copy(smoothed.begin() + row + win.x0, smoothed.begin() + row + win.x1, pixels.begin() + row + win.x0);
            }
        });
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
        forItems(sy0, sy1 + 1, 8, [&](int rowBegin, int rowEnd) {
            for (int y = rowBegin; y < rowEnd; ++y) {
                const Uint32* in = pixels.data() + static_cast<std::size_t>(y) * ImageWidth;
                Uint32* out = widened.data() + static_cast<std::size_t>(y) * OutputWidth;
                for (int x = ox0; x < ox1; ++x) {
                    const auto [sx, fx] = columns[x];
                    out[x] = lerp(in[sx], in[sx + 1], fx);
                }
            }
        });
        forItems(oy0, oy1, 16, [&](int rowBegin, int rowEnd) {
            for (int y = rowBegin; y < rowEnd; ++y) {
                const auto [sy, fy] = rows[y];
                const Uint32* top = widened.data() + static_cast<std::size_t>(sy) * OutputWidth;
                const Uint32* bottom = top + OutputWidth;
                Uint32* out = scaled.data() + static_cast<std::size_t>(y) * OutputWidth;
                for (int x = ox0; x < ox1; ++x) out[x] = lerp(top[x], bottom[x], fy);
            }
        });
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
        const Uint64 tick = SDL_GetPerformanceFrequency();
        Uint64 mark = SDL_GetPerformanceCounter();
        auto lap = [&](double& total) {
            const Uint64 nowTicks = SDL_GetPerformanceCounter();
            total += static_cast<double>(nowTicks - mark) * 1000.0 / static_cast<double>(tick);
            mark = nowTicks;
        };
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

        // Phase 1: transform, project and light every part (in parallel inside each part).
        prepared.resize(meshes.size());
        std::size_t used = 0;
        for (const auto& mesh : meshes) {
            if (!mesh.loaded) continue;
            const bool touch1 = mesh.name == "touch_point1.obj" && pad.fingers[0].active;
            const bool touch2 = mesh.name == "touch_point2.obj" && pad.fingers[1].active;
            if ((mesh.name == "touch_point1.obj" && !touch1) || (mesh.name == "touch_point2.obj" && !touch2)) continue;
            Prepared& part = prepared[used++];
            part.mesh = &mesh;
            const auto base = baseColor(mesh.name);
            const bool pressed = pad.connected && buttonPressed(pad, mesh.name);
            auto color = base;
            if (pressed) {
                for (auto& c : color) c = static_cast<Uint8>(std::min(255, c + 60));
            }
            const Finish finish = finishFor(mesh.name);
            const PartPose pose = poseFor(mesh, pad);
            part.world.resize(mesh.vertices.size());
            part.projected.resize(mesh.vertices.size());
            forItems(0, static_cast<int>(mesh.vertices.size()), 1024, [&](int begin, int end) {
                for (int i = begin; i < end; ++i) {
                    const Vec3 p = transformed(pose, mesh.vertices[i], orientation);
                    const float z = dot(p, cameraDirection);
                    const float s = focal / std::max(0.5f, cameraDistance - z);
                    part.world[i] = p;
                    part.projected[i] = {ImageWidth * 0.5f - centerShiftX + p.x * s, ImageHeight * 0.5f - centerShift - dot(p, screenUp) * s, z};
                }
            });
            for (const ScreenPoint& point : part.projected) {
                minX = std::min(minX, point.x);
                maxX = std::max(maxX, point.x);
                minY = std::min(minY, point.y);
                maxY = std::max(maxY, point.y);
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
            const bool isBar = mesh.name == "extra.obj" || mesh.name == "extra_top.obj";
            const int triangles = static_cast<int>(mesh.triangles.size());
            part.triangleRows.resize(mesh.triangles.size());
            forItems(0, triangles, 1024, [&](int begin, int end) {
                for (int t = begin; t < end; ++t) {
                    const auto& tri = mesh.triangles[t];
                    const float y0 = std::min({part.projected[tri[0]].y, part.projected[tri[1]].y, part.projected[tri[2]].y});
                    const float y1 = std::max({part.projected[tri[0]].y, part.projected[tri[1]].y, part.projected[tri[2]].y});
                    part.triangleRows[t] = {static_cast<int>(std::floor(y0)), static_cast<int>(std::ceil(y1))};
                }
            });
            part.textured = mesh.texture >= 0 && textures[mesh.texture].ready();
            part.texture = mesh.texture;
            if (part.textured) {
                part.emission[0] = barLit ? bar.r * 1.0f : 18.0f;
                part.emission[1] = barLit ? bar.g * 1.0f : 20.0f;
                part.emission[2] = barLit ? bar.b * 1.0f : 26.0f;
                part.boost = pressed ? 26.0f : 0.0f;  // Pressing a button lights it up a little.
                part.lights.resize(mesh.triangles.size());
                forItems(0, triangles, 512, [&](int begin, int end) {
                    for (int t = begin; t < end; ++t) {
                        for (int k = 0; k < 3; ++k) {
                            Light l = light(part.world[mesh.triangles[t][k]], mesh.normals[t][k]);
                            l.u = mesh.uvs[t][k][0];
                            l.v = mesh.uvs[t][k][1];
                            part.lights[t][k] = l;
                        }
                    }
                });
            } else {
                part.shades.resize(mesh.triangles.size());
                forItems(0, triangles, 512, [&](int begin, int end) {
                    for (int t = begin; t < end; ++t) {
                        for (int k = 0; k < 3; ++k) {
                            if (isBar) {
                                // The lightbar emits its own light instead of being lit by the scene.
                                part.shades[t][k] = Shade{barLit ? bar.r * 1.0f : 18.0f, barLit ? bar.g * 1.0f : 20.0f,
                                                          barLit ? bar.b * 1.0f : 26.0f};
                            } else {
                                const Light l = light(part.world[mesh.triangles[t][k]], mesh.normals[t][k]);
                                part.shades[t][k] = Shade{color[0] * l.diffuse + l.r, color[1] * l.diffuse + l.g,
                                                          color[2] * l.diffuse + l.b};
                            }
                        }
                    }
                });
            }
        }
        Box now{};
        if (maxX >= minX && maxY >= minY) {
            now = {std::max(0, static_cast<int>(std::floor(minX)) - 3), std::max(0, static_cast<int>(std::floor(minY)) - 3),
                   std::min(ImageWidth, static_cast<int>(std::ceil(maxX)) + 4),
                   std::min(ImageHeight, static_cast<int>(std::ceil(maxY)) + 4)};
        }
        lap(msPrepare);

        // Phase 2: rasterize in horizontal bands, one task per band, so no two threads share a pixel.
        if (!now.empty()) {
            const int height = now.y1 - now.y0;
            const int bands = std::max(1, std::min(height / 8, (pool.size() + 1) * 6));
            pool.run(bands, [&](int band) {
                const int rowMin = now.y0 + static_cast<int>(static_cast<long long>(height) * band / bands);
                const int rowMax = now.y0 + static_cast<int>(static_cast<long long>(height) * (band + 1) / bands) - 1;
                for (std::size_t i = 0; i < used; ++i) {
                    const Prepared& part = prepared[i];
                    const Mesh& mesh = *part.mesh;
                    for (std::size_t t = 0; t < mesh.triangles.size(); ++t) {
                        const auto& rowsOfTriangle = part.triangleRows[t];
                        if (rowsOfTriangle[1] < rowMin || rowsOfTriangle[0] > rowMax) continue;  // Not in this band.
                        const auto& triangle = mesh.triangles[t];
                        if (part.textured) {
                            const auto& l = part.lights[t];
                            drawTexturedTriangle(pixels, depth, part.projected[triangle[0]], part.projected[triangle[1]],
                                                 part.projected[triangle[2]], l[0], l[1], l[2], textures[part.texture],
                                                 part.emission, part.boost, rowMin, rowMax);
                        } else {
                            const auto& c = part.shades[t];
                            drawTriangle(pixels, depth, part.projected[triangle[0]], part.projected[triangle[1]],
                                         part.projected[triangle[2]], c[0], c[1], c[2], rowMin, rowMax);
                        }
                    }
                }
            });
        }
        lap(msRaster);
        const Box window = unite(now, drawn);
        drawn = now;
        if (window.empty()) return true;
        smoothEdges(window);
        lap(msSmooth);
        const SDL_Rect area = upscale(window);
        lap(msScale);
        if (area.w <= 0 || area.h <= 0) return true;
        const Uint32* origin = scaled.data() + static_cast<std::size_t>(area.y) * OutputWidth + area.x;
        const bool uploaded = SDL_UpdateTexture(texture, &area, origin, OutputWidth * static_cast<int>(sizeof(Uint32))) == 0;
        lap(msUpload);
        ++renders;
        return uploaded;
    }
};

Controller3D::Controller3D() : impl(new Impl) {}
Controller3D::~Controller3D() = default;

bool Controller3D::load(SDL_Renderer* renderer, const char* assetDirectory, SDL_Color background) {
    impl->background = background;
    impl->assetDirectory = assetDirectory;
    if (!loadTexture(impl->assetDirectory + "/housing.bmp", impl->textures[0], true))
        ds4Log("3D controller housing texture missing or invalid; using flat colors");
    if (!loadTexture(impl->assetDirectory + "/controls.bmp", impl->textures[1], false))
        ds4Log("3D controller controls texture missing or invalid; using flat colors");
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
        "left_stick.obj", "right_stick.obj", "a_button.obj", "b_button.obj", "x_button.obj",
        "y_button.obj", "back_button.obj", "guide_button.obj", "start_button.obj", "left_bumper.obj",
        "right_bumper.obj", "dpad_up.obj", "dpad_down.obj", "dpad_left.obj", "dpad_right.obj",
        "touchpad.obj", "details.obj", "touch_point1.obj", "touch_point2.obj"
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
        mesh.texture = textureFor(mesh.name);
        if (mesh.name == "extra.obj") {
            Mesh top = mesh;  // Second lightbar, moved to the top edge at draw time.
            top.name = "extra_top.obj";
            impl->meshes.push_back(std::move(top));
        }
        impl->meshes.push_back(std::move(mesh));
    }
    if (impl->meshes.empty()) {
        ds4Log("no 3D controller meshes loaded from %s", assetDirectory);
        return false;
    }
    impl->pixels.resize(static_cast<std::size_t>(ImageWidth) * ImageHeight);
    impl->depth.resize(static_cast<std::size_t>(ImageWidth) * ImageHeight);
    impl->smoothed.resize(static_cast<std::size_t>(ImageWidth) * ImageHeight);
    impl->ready = true;
    ds4Log("3D controller loaded: %d meshes from %s, %d render threads", static_cast<int>(impl->meshes.size()), assetDirectory,
           impl->pool.size() + 1);
    return true;
}

void Controller3D::timingReport(char* buffer, std::size_t size) {
    Impl& m = *impl;
    const int n = std::max(1, m.renders);
    std::snprintf(buffer, size, "%d renders, %d threads; per render: prepare %.1f raster %.1f smooth %.1f scale %.1f upload %.1f ms",
                  m.renders, m.pool.size() + 1, m.msPrepare / n, m.msRaster / n, m.msSmooth / n, m.msScale / n, m.msUpload / n);
    m.msPrepare = m.msRaster = m.msSmooth = m.msScale = m.msUpload = 0;
    m.renders = 0;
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
