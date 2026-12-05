#include "ui.h"

#include "log.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace {
constexpr float Pi = 3.14159265358979323846f;

// Opaque colors skip blending: the software renderer then fills with plain stores, which
// is many times faster than its per-pixel blend path.
void useColor(SDL_Renderer* renderer, SDL_Color c) {
    SDL_SetRenderDrawBlendMode(renderer, c.a == 255 ? SDL_BLENDMODE_NONE : SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, c.r, c.g, c.b, c.a);
}

std::uint64_t cacheKey(int x, int y, const TextStyle& s) {
    const auto ux = static_cast<std::uint64_t>(std::clamp(x + 4096, 0, 16383));
    const auto uy = static_cast<std::uint64_t>(std::clamp(y + 4096, 0, 16383));
    const auto size = static_cast<std::uint64_t>(std::clamp(s.size, 0, 1023));
    const auto spacing = static_cast<std::uint64_t>(std::clamp(static_cast<int>(s.spacing * 10.0f), 0, 255));
    return (ux << 46) | (uy << 32) | (size << 20) | (static_cast<std::uint64_t>(s.bold) << 19) |
           (spacing << 8) | static_cast<std::uint64_t>(s.align);
}
}

std::vector<std::string> utf8Characters(const std::string& value) {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < value.size();) {
        const auto c = static_cast<unsigned char>(value[i]);
        const std::size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
        out.push_back(value.substr(i, n));
        i += n;
    }
    return out;
}

std::string upper(std::string value) {
    for (auto& c : value) {
        if (static_cast<unsigned char>(c) < 0x80) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return value;
}

Screen::Screen(SDL_Renderer* renderer) : renderer_(renderer) {
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
}

Screen::~Screen() {
    for (auto& item : cache_) if (item.second.texture) SDL_DestroyTexture(item.second.texture);
    for (auto& item : fonts_) if (item.second) TTF_CloseFont(item.second);
}

bool Screen::load(const char* fontPath) {
    fontPath_ = fontPath;
    return font(20, false) != nullptr;
}

TTF_Font* Screen::font(int size, bool bold) {
    const int key = size * 2 + (bold ? 1 : 0);
    const auto found = fonts_.find(key);
    if (found != fonts_.end()) return found->second;
    TTF_Font* f = TTF_OpenFont(fontPath_.c_str(), size);
    if (!f) {
        ds4Log("TTF_OpenFont %s size %d failed: %s", fontPath_.c_str(), size, TTF_GetError());
    } else if (bold) {
        // The bundled font has one weight; SDL_ttf synthesizes bold like the browser does.
        TTF_SetFontStyle(f, TTF_STYLE_BOLD);
    }
    fonts_[key] = f;
    return f;
}

int Screen::fontHeight(int size, bool bold) {
    TTF_Font* f = font(size, bold);
    return f ? TTF_FontHeight(f) : size;
}

int Screen::measure(const std::string& value, int size, bool bold, float spacing) {
    TTF_Font* f = font(size, bold);
    if (!f || value.empty()) return 0;
    int w = 0, h = 0;
    TTF_SizeUTF8(f, value.c_str(), &w, &h);
    if (spacing > 0) w += static_cast<int>(std::lround(spacing * (utf8Characters(value).size() - 1)));
    return w;
}

static SDL_Surface* renderWhite(TTF_Font* f, const std::string& value, float spacing) {
    constexpr SDL_Color white{255, 255, 255, 255};
    if (spacing <= 0) return TTF_RenderUTF8_Blended(f, value.c_str(), white);
    const auto characters = utf8Characters(value);
    std::vector<SDL_Surface*> glyphs;
    std::vector<int> advances;
    int width = 0;
    for (const auto& ch : characters) {
        int w = 0, h = 0;
        TTF_SizeUTF8(f, ch.c_str(), &w, &h);
        SDL_Surface* glyph = ch == " " ? nullptr : TTF_RenderUTF8_Blended(f, ch.c_str(), white);
        glyphs.push_back(glyph);
        advances.push_back(w);
        width += w;
    }
    width += static_cast<int>(std::lround(spacing * (characters.size() - 1)));
    const int height = TTF_FontHeight(f);
    SDL_Surface* out = SDL_CreateRGBSurfaceWithFormat(0, std::max(1, width), std::max(1, height), 32,
                                                      SDL_PIXELFORMAT_ARGB8888);
    if (out) {
        SDL_FillRect(out, nullptr, SDL_MapRGBA(out->format, 255, 255, 255, 0));
        float x = 0;
        for (std::size_t i = 0; i < glyphs.size(); ++i) {
            if (glyphs[i]) {
                SDL_SetSurfaceBlendMode(glyphs[i], SDL_BLENDMODE_NONE);
                SDL_Rect target{static_cast<int>(std::lround(x)), 0, glyphs[i]->w, glyphs[i]->h};
                SDL_BlitSurface(glyphs[i], nullptr, out, &target);
            }
            x += advances[i] + spacing;
        }
    }
    for (auto* glyph : glyphs) if (glyph) SDL_FreeSurface(glyph);
    return out;
}

SDL_Surface* Screen::renderSurface(TTF_Font* f, const std::string& value, float spacing, SDL_Color tint) {
    SDL_Surface* white = renderWhite(f, value, spacing);
    if (!white) return nullptr;
    SDL_Surface* out = white->format->format == SDL_PIXELFORMAT_ARGB8888
                           ? white
                           : SDL_ConvertSurfaceFormat(white, SDL_PIXELFORMAT_ARGB8888, 0);
    if (out != white) SDL_FreeSurface(white);
    if (!out) return nullptr;
    // Keep each pixel's coverage, replace the color and scale coverage by the opacity.
    const Uint32 rgb = (static_cast<Uint32>(tint.r) << 16) | (static_cast<Uint32>(tint.g) << 8) | tint.b;
    if (SDL_LockSurface(out) == 0) {
        for (int y = 0; y < out->h; ++y) {
            auto* row = reinterpret_cast<Uint32*>(static_cast<Uint8*>(out->pixels) + y * out->pitch);
            for (int x = 0; x < out->w; ++x) {
                const Uint32 coverage = row[x] >> 24;
                const Uint32 alpha = tint.a == 255 ? coverage : (coverage * tint.a + 127) / 255;
                row[x] = (alpha << 24) | rgb;
            }
        }
        SDL_UnlockSurface(out);
    }
    return out;
}

int Screen::text(int x, int y, const std::string& value, const TextStyle& style) {
    if (value.empty()) return 0;
    TTF_Font* f = font(style.size, style.bold);
    if (!f) return 0;
    if (cache_.size() > 1500) {
        for (auto& item : cache_) if (item.second.texture) SDL_DestroyTexture(item.second.texture);
        cache_.clear();
    }
    Entry& entry = cache_[cacheKey(x, y, style)];
    const SDL_Color tint{style.color.r, style.color.g, style.color.b, style.alpha};
    if (!entry.texture || entry.value != value || entry.tint.r != tint.r || entry.tint.g != tint.g ||
        entry.tint.b != tint.b || entry.tint.a != tint.a) {
        if (entry.texture) SDL_DestroyTexture(entry.texture);
        entry.texture = nullptr;
        if (SDL_Surface* surface = renderSurface(f, value, style.spacing, tint)) {
            entry.texture = SDL_CreateTextureFromSurface(renderer_, surface);
            if (entry.texture) SDL_SetTextureBlendMode(entry.texture, SDL_BLENDMODE_BLEND);
            entry.w = surface->w;
            entry.h = surface->h;
            SDL_FreeSurface(surface);
        }
        entry.value = value;
        entry.tint = tint;
    }
    if (!entry.texture) return 0;
    int left = x;
    if (style.align == Align::Center) left = x - entry.w / 2;
    if (style.align == Align::Right) left = x - entry.w;
    const SDL_Rect target{left, y, entry.w, entry.h};
    // Color and opacity are baked into the pixels: without color or alpha modulation the
    // software renderer uses its fast per-pixel-alpha blitter (about 10x faster).
    SDL_RenderCopy(renderer_, entry.texture, nullptr, &target);
    return entry.w;
}

std::vector<std::string> Screen::wrap(const std::string& value, int width, int size, bool bold, float spacing) {
    std::vector<std::string> lines;
    std::string current;
    std::size_t start = 0;
    while (start <= value.size()) {
        std::size_t end = value.find(' ', start);
        if (end == std::string::npos) end = value.size();
        const std::string word = value.substr(start, end - start);
        if (!word.empty()) {
            const std::string candidate = current.empty() ? word : current + " " + word;
            if (!current.empty() && measure(candidate, size, bold, spacing) > width) {
                lines.push_back(current);
                current = word;
            } else {
                current = candidate;
            }
        }
        start = end + 1;
    }
    if (!current.empty()) lines.push_back(current);
    return lines;
}

std::string Screen::fit(const std::string& value, int width, int size, bool bold, float spacing) {
    if (measure(value, size, bold, spacing) <= width) return value;
    auto characters = utf8Characters(value);
    while (!characters.empty()) {
        characters.pop_back();
        std::string candidate;
        for (const auto& c : characters) candidate += c;
        candidate += "...";
        if (measure(candidate, size, bold, spacing) <= width) return candidate;
    }
    return "";
}

int Screen::paragraph(int x, int y, int width, const std::string& value, const TextStyle& style, int lineHeight) {
    const auto lines = wrap(value, width, style.size, style.bold, style.spacing);
    const int offset = (lineHeight - fontHeight(style.size, style.bold)) / 2;
    for (std::size_t i = 0; i < lines.size(); ++i)
        text(x, y + static_cast<int>(i) * lineHeight + offset, lines[i], style);
    return static_cast<int>(lines.size()) * lineHeight;
}

void Screen::fill(int x, int y, int w, int h, SDL_Color c) {
    if (w <= 0 || h <= 0) return;
    const SDL_Rect rect{x, y, w, h};
    useColor(renderer_, c);
    SDL_RenderFillRect(renderer_, &rect);
}

void Screen::frame(int x, int y, int w, int h, SDL_Color c) {
    const SDL_Rect rect{x, y, w, h};
    useColor(renderer_, c);
    SDL_RenderDrawRect(renderer_, &rect);
}

void Screen::hline(int x1, int x2, int y, SDL_Color c) {
    useColor(renderer_, c);
    SDL_RenderDrawLine(renderer_, x1, y, x2, y);
}

void Screen::vline(int x, int y1, int y2, SDL_Color c) {
    useColor(renderer_, c);
    SDL_RenderDrawLine(renderer_, x, y1, x, y2);
}

void Screen::polygon(const std::vector<Pt>& points, SDL_Color c) {
    if (points.size() < 3) return;
    float minY = points[0].y, maxY = points[0].y;
    for (const auto& p : points) {
        minY = std::min(minY, p.y);
        maxY = std::max(maxY, p.y);
    }
    useColor(renderer_, c);
    std::vector<float> xs;
    for (int y = static_cast<int>(std::ceil(minY - 0.5f)); y <= static_cast<int>(std::floor(maxY - 0.5f)); ++y) {
        const float sy = y + 0.5f;
        xs.clear();
        for (std::size_t i = 0; i < points.size(); ++i) {
            const Pt a = points[i];
            const Pt b = points[(i + 1) % points.size()];
            if ((a.y <= sy && b.y > sy) || (b.y <= sy && a.y > sy))
                xs.push_back(a.x + (sy - a.y) / (b.y - a.y) * (b.x - a.x));
        }
        std::sort(xs.begin(), xs.end());
        for (std::size_t i = 0; i + 1 < xs.size(); i += 2) {
            const int x0 = static_cast<int>(std::ceil(xs[i] - 0.5f));
            const int x1 = static_cast<int>(std::floor(xs[i + 1] - 0.5f));
            if (x1 >= x0) SDL_RenderDrawLine(renderer_, x0, y, x1, y);
        }
    }
}

void Screen::line(Pt a, Pt b, float width, SDL_Color c, bool roundCaps) {
    const float dx = b.x - a.x, dy = b.y - a.y;
    const float length = std::sqrt(dx * dx + dy * dy);
    if (width <= 1.25f) {
        useColor(renderer_, c);
        SDL_RenderDrawLine(renderer_, static_cast<int>(std::lround(a.x)), static_cast<int>(std::lround(a.y)),
                           static_cast<int>(std::lround(b.x)), static_cast<int>(std::lround(b.y)));
        return;
    }
    if (length > 0.01f) {
        const float nx = -dy / length * width * 0.5f;
        const float ny = dx / length * width * 0.5f;
        polygon({{a.x + nx, a.y + ny}, {b.x + nx, b.y + ny}, {b.x - nx, b.y - ny}, {a.x - nx, a.y - ny}}, c);
    }
    if (roundCaps || length <= 0.01f) {
        disc(a.x, a.y, width * 0.5f, c);
        disc(b.x, b.y, width * 0.5f, c);
    }
}

void Screen::polyline(const std::vector<Pt>& points, float width, SDL_Color c, bool closed) {
    if (points.size() < 2) return;
    const std::size_t segments = closed ? points.size() : points.size() - 1;
    for (std::size_t i = 0; i < segments; ++i) line(points[i], points[(i + 1) % points.size()], width, c, false);
    // Round joins keep corners solid without overdraw artifacts on opaque colors.
    if (width > 1.25f) for (const auto& p : points) disc(p.x, p.y, width * 0.5f, c);
}

void Screen::disc(float cx, float cy, float r, SDL_Color c) {
    if (r <= 0) return;
    useColor(renderer_, c);
    for (int y = static_cast<int>(std::ceil(cy - r - 0.5f)); y <= static_cast<int>(std::floor(cy + r - 0.5f)); ++y) {
        const float sy = y + 0.5f - cy;
        if (std::abs(sy) > r) continue;
        const float dx = std::sqrt(r * r - sy * sy);
        const int x0 = static_cast<int>(std::ceil(cx - dx - 0.5f));
        const int x1 = static_cast<int>(std::floor(cx + dx - 0.5f));
        if (x1 >= x0) SDL_RenderDrawLine(renderer_, x0, y, x1, y);
    }
}

void Screen::ring(float cx, float cy, float r, float width, SDL_Color c) {
    const float outer = r + width * 0.5f;
    const float inner = std::max(0.0f, r - width * 0.5f);
    useColor(renderer_, c);
    for (int y = static_cast<int>(std::ceil(cy - outer - 0.5f)); y <= static_cast<int>(std::floor(cy + outer - 0.5f)); ++y) {
        const float sy = y + 0.5f - cy;
        if (std::abs(sy) > outer) continue;
        const float dxo = std::sqrt(outer * outer - sy * sy);
        const int x0 = static_cast<int>(std::ceil(cx - dxo - 0.5f));
        const int x1 = static_cast<int>(std::floor(cx + dxo - 0.5f));
        if (std::abs(sy) < inner) {
            const float dxi = std::sqrt(inner * inner - sy * sy);
            const int i0 = static_cast<int>(std::ceil(cx - dxi - 0.5f));
            const int i1 = static_cast<int>(std::floor(cx + dxi - 0.5f));
            if (i0 - 1 >= x0) SDL_RenderDrawLine(renderer_, x0, y, i0 - 1, y);
            if (x1 >= i1 + 1) SDL_RenderDrawLine(renderer_, i1 + 1, y, x1, y);
        } else if (x1 >= x0) {
            SDL_RenderDrawLine(renderer_, x0, y, x1, y);
        }
    }
}

void Screen::dashedRing(float cx, float cy, float r, float width, float dash, float gap, SDL_Color c) {
    if (r <= 0) return;
    const float period = dash + gap;
    const int count = std::max(1, static_cast<int>(2 * Pi * r / period));
    const float step = 2 * Pi / count;
    const float dashAngle = step * dash / period;
    for (int i = 0; i < count; ++i) {
        const float a0 = i * step, a1 = a0 + dashAngle;
        line({cx + r * std::cos(a0), cy + r * std::sin(a0)}, {cx + r * std::cos(a1), cy + r * std::sin(a1)}, width, c);
    }
}

void Screen::dashedFrame(int x, int y, int w, int h, SDL_Color c) {
    useColor(renderer_, c);
    for (int i = 0; i < w; i += 8) {
        const int e = std::min(i + 3, w - 1);
        SDL_RenderDrawLine(renderer_, x + i, y, x + e, y);
        SDL_RenderDrawLine(renderer_, x + i, y + h - 1, x + e, y + h - 1);
    }
    for (int i = 0; i < h; i += 8) {
        const int e = std::min(i + 3, h - 1);
        SDL_RenderDrawLine(renderer_, x, y + i, x, y + e);
        SDL_RenderDrawLine(renderer_, x + w - 1, y + i, x + w - 1, y + e);
    }
}
