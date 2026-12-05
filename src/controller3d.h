#pragma once

#include "pad.h"

#include <SDL.h>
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
    void draw(SDL_Renderer* renderer, const PadState& pad, int x, int y, int width, int height);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
