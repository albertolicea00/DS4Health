#include "controller3d.h"

#include "log.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {
constexpr int ImageWidth = 800;
constexpr int ImageHeight = 500;
constexpr float Pi = 3.14159265358979323846f;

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
    // DS4 sensor axes are X across the grips, Y along the shell and Z through the face.
    return {value.x, value.z, -value.y};
}

struct Mesh {
    std::string name;
    std::vector<Vec3> vertices;
    std::vector<std::array<int, 3>> triangles;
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

std::array<Uint8, 3> baseColor(const std::string& name) {
    if (name == "top_shell.obj") return {44, 54, 68};
    if (name == "bottom_shell.obj") return {22, 29, 39};
    if (name == "x_button.obj") return {174, 150, 228}; // Square
    if (name == "a_button.obj") return {94, 184, 245};  // Cross
    if (name == "b_button.obj") return {239, 118, 151}; // Circle
    if (name == "y_button.obj") return {97, 219, 170};  // Triangle
    if (name == "dpad_up.obj" || name == "dpad_down.obj" ||
        name == "dpad_left.obj" || name == "dpad_right.obj") return {188, 202, 216};
    if (name == "touchpad.obj") return {65, 77, 92};
    if (name == "guide_button.obj") return {120, 160, 205};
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
        const float a = pull * mesh.triggerMax;
        pose.kind = PartPose::Trigger;
        pose.cosA = std::cos(a);
        pose.sinA = std::sin(a);
        pose.offset.y += pull * 0.008f;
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
            pose.offset.z -= (std::clamp(ny, 0.0f, 1.0f) - 0.5f) * 0.24f;
        }
    }
    if (buttonPressed(pad, mesh.name)) pose.offset.y -= 0.012f;
    pose.offset = pose.offset + mesh.position;
    return pose;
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

void drawTriangle(std::vector<Uint32>& pixels, std::vector<float>& depth,
                  SDL_PixelFormat* format, ScreenPoint a, ScreenPoint b, ScreenPoint c,
                  std::array<Uint8, 3> color, float intensity) {
    const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (std::abs(area) < 0.01f) return;
    const int minX = std::max(0, static_cast<int>(std::floor(std::min({a.x, b.x, c.x}))));
    const int maxX = std::min(ImageWidth - 1, static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}))));
    const int minY = std::max(0, static_cast<int>(std::floor(std::min({a.y, b.y, c.y}))));
    const int maxY = std::min(ImageHeight - 1, static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}))));
    if (minX > maxX || minY > maxY) return;
    const Uint8 r = static_cast<Uint8>(std::min(255.0f, color[0] * intensity));
    const Uint8 g = static_cast<Uint8>(std::min(255.0f, color[1] * intensity));
    const Uint8 blue = static_cast<Uint8>(std::min(255.0f, color[2] * intensity));
    const Uint32 pixel = pack(format, r, g, blue);
    const float inverse = 1.0f / area;
    // Barycentric weights are linear in x along a row: w(px) = base + step * px.
    const float stepA = (b.y - c.y) * inverse;
    const float stepB = (c.y - a.y) * inverse;
    const float stepZ = stepA * (a.depth - c.depth) + stepB * (b.depth - c.depth);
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
        float z = c.depth + wa * (a.depth - c.depth) + wb * (b.depth - c.depth);
        auto index = static_cast<std::size_t>(y) * ImageWidth + x0;
        for (int x = x0; x <= x1; ++x, wa += stepA, wb += stepB, z += stepZ, ++index) {
            if (wa < 0 || wb < 0 || 1.0f - wa - wb < 0) continue;
            if (z <= depth[index]) continue;
            depth[index] = z;
            pixels[index] = pixel;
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
    SDL_Color background{0, 0, 0, 0};
    std::string assetDirectory;
    bool ready = false;
    bool hasLastInput = false;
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
            constexpr float HalfSqrt2 = 0.70710678118f;
            const Quaternion sensorToModelRotation{HalfSqrt2, -HalfSqrt2, 0, 0};
            orientation = normalizeQuaternion(multiply(
                multiply(sensorToModelRotation, sensorDelta), conjugate(sensorToModelRotation)));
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

    bool render(const PadState& pad) {
        if (!ready) return false;
        bool changed = !hasLastInput || pad.connected != lastInput.connected || pad.buttons != lastInput.buttons ||
                       pad.touchWidth != lastInput.touchWidth || pad.touchHeight != lastInput.touchHeight;
        for (int i = 0; i < 2 && !changed; ++i) {
            changed = pad.sticks[i].x != lastInput.sticks[i].x || pad.sticks[i].y != lastInput.sticks[i].y ||
                      pad.triggers[i] != lastInput.triggers[i] || pad.fingers[i].active != lastInput.fingers[i].active ||
                      pad.fingers[i].x != lastInput.fingers[i].x || pad.fingers[i].y != lastInput.fingers[i].y;
        }
        changed = changed || std::abs(orientation.w - lastRenderedOrientation.w) > 2e-4f ||
                  std::abs(orientation.x - lastRenderedOrientation.x) > 2e-4f ||
                  std::abs(orientation.y - lastRenderedOrientation.y) > 2e-4f ||
                  std::abs(orientation.z - lastRenderedOrientation.z) > 2e-4f;
        if (!changed) return true;
        lastInput = pad;
        lastRenderedOrientation = orientation;
        hasLastInput = true;
        const Uint32 clear = pack(format, background.r, background.g, background.b, background.a);
        std::fill(pixels.begin(), pixels.end(), clear);
        std::fill(depth.begin(), depth.end(), -1.0e9f);

        const Vec3 cameraDirection = normalized({0.0f, 0.94f, 0.34f});
        const Vec3 screenUp = normalized({0.0f, 0.34f, -0.94f});
        constexpr float cameraDistance = 2.5f;
        constexpr float focal = 925.0f;
        const Vec3 light = normalized({-0.3f, 0.9f, 0.9f});

        for (const auto& mesh : meshes) {
            if (!mesh.loaded) continue;
            const bool touch1 = mesh.name == "touch_point1.obj" && pad.fingers[0].active;
            const bool touch2 = mesh.name == "touch_point2.obj" && pad.fingers[1].active;
            if ((mesh.name == "touch_point1.obj" && !touch1) || (mesh.name == "touch_point2.obj" && !touch2)) continue;
            const auto base = baseColor(mesh.name);
            const bool pressed = pad.connected && buttonPressed(pad, mesh.name);
            auto color = base;
            if (pressed) {
                for (auto& c : color) c = static_cast<Uint8>(std::min(255, c + 60));
            }
            // Transform and project each vertex once, then rasterize the triangles.
            const PartPose pose = poseFor(mesh, pad);
            world.resize(mesh.vertices.size());
            projected.resize(mesh.vertices.size());
            for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
                const Vec3 p = transformed(pose, mesh.vertices[i], orientation);
                const float z = dot(p, cameraDirection);
                const float s = focal / std::max(0.5f, cameraDistance - z);
                world[i] = p;
                projected[i] = {ImageWidth * 0.5f + p.x * s, ImageHeight * 0.5f - dot(p, screenUp) * s, z};
            }
            for (const auto& triangle : mesh.triangles) {
                const Vec3& p0 = world[triangle[0]];
                const Vec3 normal = normalized(cross(world[triangle[1]] - p0, world[triangle[2]] - p0));
                const float illumination = 0.35f + 0.65f * std::abs(dot(normal, light));
                drawTriangle(pixels, depth, format, projected[triangle[0]], projected[triangle[1]],
                             projected[triangle[2]], color, illumination);
            }
        }
        return SDL_UpdateTexture(texture, nullptr, pixels.data(), ImageWidth * static_cast<int>(sizeof(Uint32))) == 0;
    }
};

Controller3D::Controller3D() : impl(new Impl) {}
Controller3D::~Controller3D() = default;

bool Controller3D::load(SDL_Renderer* renderer, const char* assetDirectory, SDL_Color background) {
    impl->background = background;
    impl->assetDirectory = assetDirectory;
    impl->format = SDL_AllocFormat(SDL_PIXELFORMAT_ARGB8888);
    impl->texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
                                      ImageWidth, ImageHeight);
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
        impl->meshes.push_back(std::move(mesh));
    }
    if (impl->meshes.empty()) {
        ds4Log("no 3D controller meshes loaded from %s", assetDirectory);
        return false;
    }
    impl->pixels.resize(static_cast<std::size_t>(ImageWidth) * ImageHeight);
    impl->depth.resize(static_cast<std::size_t>(ImageWidth) * ImageHeight);
    impl->ready = true;
    ds4Log("3D controller loaded: %d meshes from %s", static_cast<int>(impl->meshes.size()), assetDirectory);
    return true;
}

void Controller3D::update(const PadState& pad) { impl->updateOrientation(pad); }

void Controller3D::recenter() {
    impl->orientation = {};
    impl->hasGravityReference = false;
    impl->hasAttitudeReference = false;
}

void Controller3D::draw(SDL_Renderer* renderer, const PadState& pad, int x, int y, int width, int height) {
    if (!impl->render(pad)) return;
    const SDL_Rect target{x, y, width, height};
    SDL_RenderCopy(renderer, impl->texture, nullptr, &target);
}
