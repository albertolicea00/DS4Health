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

    bool load(SDL_Renderer* renderer, const char* assetDirectory);
    void draw(SDL_Renderer* renderer, const PadState& pad, int x, int y, int width, int height);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
