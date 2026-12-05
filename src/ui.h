#pragma once

#include <SDL.h>
#include <SDL_ttf.h>

#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

// Theme colors. Semi-transparent panel colors from the design are pre-blended over the
// background so the software renderer draws them as solid fills.
namespace theme {
inline constexpr SDL_Color Background{10, 17, 26, 255};
inline constexpr SDL_Color Panel{13, 21, 32, 255};
inline constexpr SDL_Color PanelLine{33, 49, 65, 255};
inline constexpr SDL_Color Line{43, 62, 80, 255};
inline constexpr SDL_Color Track{24, 38, 56, 255};
inline constexpr SDL_Color White{235, 245, 251, 255};
inline constexpr SDL_Color Muted{162, 184, 202, 255};
inline constexpr SDL_Color Dim{94, 116, 136, 255};
inline constexpr SDL_Color Mint{85, 233, 185, 255};
inline constexpr SDL_Color Blue{95, 190, 255, 255};
inline constexpr SDL_Color Amber{255, 203, 122, 255};
inline constexpr SDL_Color Pink{255, 129, 155, 255};
inline constexpr SDL_Color Red{255, 92, 92, 255};
inline constexpr SDL_Color Purple{217, 169, 250, 255};
inline constexpr SDL_Color TileOk{20, 42, 47, 255};
inline constexpr SDL_Color TileOkLine{31, 107, 87, 255};
inline constexpr SDL_Color TilePending{12, 19, 29, 255};
inline constexpr SDL_Color TabActive{19, 38, 44, 255};
inline constexpr SDL_Color Covered{31, 107, 87, 255};
inline constexpr SDL_Color Uncovered{28, 45, 66, 255};
inline constexpr SDL_Color Paper{235, 245, 251, 255};
}

inline SDL_Color withAlpha(SDL_Color c, Uint8 a) { return {c.r, c.g, c.b, a}; }

enum class Align { Left, Center, Right };

struct TextStyle {
    int size = 20;
    SDL_Color color = theme::White;
    bool bold = false;
    float spacing = 0;  // Extra pixels between characters (CSS letter-spacing).
    Align align = Align::Left;
    Uint8 alpha = 255;
};

struct Pt {
    float x = 0, y = 0;
};

class Screen {
public:
    explicit Screen(SDL_Renderer* renderer);
    ~Screen();
    Screen(const Screen&) = delete;
    Screen& operator=(const Screen&) = delete;

    bool load(const char* fontPath);
    SDL_Renderer* renderer() const { return renderer_; }

    void fill(int x, int y, int w, int h, SDL_Color c);
    void frame(int x, int y, int w, int h, SDL_Color c);  // 1 px outline
    void hline(int x1, int x2, int y, SDL_Color c);
    void vline(int x, int y1, int y2, SDL_Color c);
    void line(Pt a, Pt b, float width, SDL_Color c, bool roundCaps = false);
    void polyline(const std::vector<Pt>& points, float width, SDL_Color c, bool closed);
    void polygon(const std::vector<Pt>& points, SDL_Color c);
    void disc(float cx, float cy, float r, SDL_Color c);
    void ring(float cx, float cy, float r, float width, SDL_Color c);
    void dashedRing(float cx, float cy, float r, float width, float dash, float gap, SDL_Color c);
    void dashedFrame(int x, int y, int w, int h, SDL_Color c);

    // Draws cached text; x is the left edge, center or right edge depending on align.
    // Returns the rendered width.
    int text(int x, int y, const std::string& value, const TextStyle& style);
    int measure(const std::string& value, int size, bool bold = false, float spacing = 0);
    int fontHeight(int size, bool bold = false);
    // Word-wraps to width with a fixed line height. Returns the total height.
    int paragraph(int x, int y, int width, const std::string& value, const TextStyle& style, int lineHeight);
    std::vector<std::string> wrap(const std::string& value, int width, int size, bool bold = false, float spacing = 0);
    // Shortens text with "..." so it fits in width.
    std::string fit(const std::string& value, int width, int size, bool bold = false, float spacing = 0);

private:
    struct Entry {
        std::string value;
        SDL_Texture* texture = nullptr;
        SDL_Color tint{0, 0, 0, 0};
        int w = 0;
        int h = 0;
    };
    TTF_Font* font(int size, bool bold);
    // Renders text already colored, with tint.a as its opacity.
    SDL_Surface* renderSurface(TTF_Font* font, const std::string& value, float spacing, SDL_Color tint);

    SDL_Renderer* renderer_;
    std::string fontPath_;
    std::map<int, TTF_Font*> fonts_;
    std::unordered_map<std::uint64_t, Entry> cache_;
};

// Decodes UTF-8 into code points (used for per-character spacing).
std::vector<std::string> utf8Characters(const std::string& value);
std::string upper(std::string value);
