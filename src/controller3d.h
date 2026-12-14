#pragma once

#include "pad.h"

#include <SDL.h>
#include <cstddef>
#include <memory>

class Controller3D {
public:
    Controller3D();
    ~Controller3D();
    Controller3D(const Controller3D&) = delete;
    Controller3D& operator=(const Controller3D&) = delete;

    // An opaque background lets the scaled copy skip per-pixel blending; the model must then
    // be drawn over a plain area of that color.
    bool load(SDL_Renderer* renderer, const char* assetDirectory, SDL_Color background = {0, 0, 0, 0});
    // Call every frame, even when the model is not drawn, so gyro integration stays continuous.
    void update(const PadState& pad);
    // Makes the current physical orientation the new neutral pose.
    void recenter();
    // Lights the model's lightbar with the color the app last sent to the controller. Until a color
    // is set the lightbar shows the controller's default player color; with no controller it is off.
    void setLight(SDL_Color color);
    void clearLight();
    // Current attitude of the model in degrees, relative to the last recenter. Pitch is positive
    // nose up, yaw positive turning left, roll positive right side down.
    void angles(float& pitch, float& yaw, float& roll) const;
    // How much of each axis has been swept since the last recenter, 0 to 1 (15 degree steps:
    // pitch over -90..90, yaw and roll over the full turn).
    void coverage(float& pitch, float& yaw, float& roll) const;
    // Writes the average time of each render phase since the last call (for the heartbeat log) and resets it.
    void timingReport(char* buffer, std::size_t size);
    void draw(SDL_Renderer* renderer, const PadState& pad, int x, int y, int width, int height);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
