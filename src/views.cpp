#include "views.h"

#include "qr.h"
#include "report.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>

namespace {
// Layout of the 1920 × 1080 canvas, taken from the approved HTML design.
constexpr int PageLeft = 64;
constexpr int PageRight = 1856;
constexpr int Top = 159;
constexpr int ContentHeight = 820;
constexpr float Pi = 3.14159265358979323846f;
constexpr float HeadSpacing = 19 * 0.08f;
constexpr float NavSpacing = 21 * 0.08f;

struct Box {
    int x, y, w, h;
};

std::string format(const char* pattern, ...) {
    char buffer[256];
    va_list args;
    va_start(args, pattern);
    std::vsnprintf(buffer, sizeof(buffer), pattern, args);
    va_end(args);
    return buffer;
}

TextStyle style(int size, SDL_Color color, bool bold = false, Align align = Align::Left, float spacing = 0, Uint8 alpha = 255) {
    TextStyle s;
    s.size = size;
    s.color = color;
    s.bold = bold;
    s.align = align;
    s.spacing = spacing;
    s.alpha = alpha;
    return s;
}

// Periodic on/off used by the REC dot and the terminal cursor (CSS steps(1) blink).
bool blinkOn(Uint32 now, Uint32 period) { return now % period < period / 2; }

// ---------- Shared building blocks ----------

int headHeight(Screen& ui) { return 24 + ui.fontHeight(19); }

// Panel with a terminal-style title bar. Returns the y of the body's top edge.
// opacity below 255 lets whatever was drawn behind (the 3D controller) show through the card.
int panel(Screen& ui, Box b, const std::string& title, Uint8 opacity = 255) {
    ui.fill(b.x, b.y, b.w, b.h, opacity == 255 ? theme::Panel : withAlpha(theme::Panel, opacity));
    if (opacity == 255) {
        ui.frame(b.x, b.y, b.w, b.h, theme::PanelLine);
    } else {
        // Translucent cards (Live inputs) are open at the bottom, so the model shows through.
        ui.hline(b.x, b.x + b.w - 1, b.y, theme::PanelLine);
        ui.vline(b.x, b.y, b.y + b.h - 1, theme::PanelLine);
        ui.vline(b.x + b.w - 1, b.y, b.y + b.h - 1, theme::PanelLine);
    }
    const int hh = headHeight(ui);
    ui.text(b.x + 19, b.y + 13, upper(title), style(19, theme::Muted, false, Align::Left, HeadSpacing));
    ui.hline(b.x + 1, b.x + b.w - 2, b.y + 1 + hh, theme::PanelLine);
    return b.y + 2 + hh;
}

void headRight(Screen& ui, Box b, const std::string& value, SDL_Color color) {
    ui.text(b.x + b.w - 19, b.y + 13, upper(value), style(19, color, false, Align::Right, HeadSpacing));
}

int headCenter(Screen& ui, Box b) { return b.y + 1 + headHeight(ui) / 2; }

int pill(Screen& ui, int x, int centerY, const std::string& label, SDL_Color color, int size = 17, int padX = 10,
         int padY = 3, Align align = Align::Right) {
    const float spacing = size * 0.08f;
    const int w = ui.measure(label, size, true, spacing) + 2 * padX + 2;
    const int h = ui.fontHeight(size, true) + 2 * padY + 2;
    const int left = align == Align::Right ? x - w : x;
    const int top = centerY - h / 2;
    ui.frame(left, top, w, h, color);
    ui.text(left + 1 + padX, top + 1 + padY, label, style(size, color, true, Align::Left, spacing));
    return w;
}

int metric(Screen& ui, int x, int y, int w, const std::string& label, const std::string& value, SDL_Color color,
           int size = 20, int pad = 10) {
    ui.text(x, y + pad, label, style(size, theme::Muted));
    ui.text(x + w, y + pad, value, style(size, color, true, Align::Right));
    const int h = pad + ui.fontHeight(size) + pad;
    ui.hline(x, x + w - 1, y + h, theme::PanelLine);
    return h + 1;
}

int subhead(Screen& ui, int x, int y, const std::string& title, SDL_Color color, int padTop, int padBottom) {
    ui.text(x, y + padTop, upper(title), style(16, color, false, Align::Left, 1.6f));
    return padTop + ui.fontHeight(16) + padBottom;
}

SDL_Color severity(Status s, SDL_Color normal = theme::White) {
    switch (s) {
        case Status::Warn: return theme::Amber;
        case Status::Fail: return theme::Pink;
        case Status::Pending: return theme::Muted;
        default: return normal;
    }
}

// ---------- Header, tabs and footer ----------

constexpr const char* TabNames[TabCount] = {"Live", "Device test", "Report", "About"};

struct NavLayout {
    int x = 0, y = 0, h = 0;
    std::array<int, TabCount> left{};
    std::array<int, TabCount> width{};
    int total = 0;
};

std::string tabLabel(int i, int) { return upper(TabNames[i]); }

NavLayout navLayout(Screen& ui, int active) {
    NavLayout n;
    n.y = 40 + ui.fontHeight(21) + 10;
    n.h = 14 + ui.fontHeight(21) + 14 + 2;
    int sum = 0;
    for (int i = 0; i < TabCount; ++i) {
        n.width[i] = ui.measure(tabLabel(i, active), 21, false, NavSpacing) + 52;
        sum += n.width[i];
    }
    n.total = 2 + sum + (TabCount - 1);
    n.x = PageRight - n.total;
    int x = n.x + 1;
    for (int i = 0; i < TabCount; ++i) {
        n.left[i] = x;
        x += n.width[i] + 1;
    }
    return n;
}

// ---------- Controls hints ----------
// Shortcuts are drawn as the buttons on the pad: labelled keys (Options, L1, R1) and the
// face buttons as icons, followed by what they do.

enum class Key { Chip, Square, Triangle, Circle, Plus, Slash };

struct Token {
    Key key;
    const char* text = "";
};

struct Hint {
    std::vector<Token> tokens;
    const char* action;
};

constexpr int KeySize = 30;

// Draws (or only measures) one token centered on cy and returns the width it uses.
int drawToken(Screen& ui, int x, int cy, const Token& token, bool draw) {
    const int top = cy - KeySize / 2;
    const float r = KeySize / 2.0f;
    const float cx = x + r;
    const float fy = static_cast<float>(cy);
    switch (token.key) {
        case Key::Chip: {
            const int w = ui.measure(token.text, 18, true) + 22;
            if (draw) {
                ui.fill(x, top, w, KeySize, theme::Track);
                ui.frame(x, top, w, KeySize, theme::Line);
                ui.text(x + w / 2, cy - ui.fontHeight(18, true) / 2, token.text,
                        style(18, theme::White, true, Align::Center));
            }
            return w;
        }
        case Key::Plus:
        case Key::Slash: {
            const char* mark = token.key == Key::Plus ? "+" : "/";
            if (draw) ui.text(x + 8, cy - ui.fontHeight(21) / 2, mark, style(21, theme::Dim));
            return ui.measure(mark, 21) + 16;
        }
        default: break;
    }
    if (draw) {
        ui.disc(cx, fy, r, theme::Track);
        ui.ring(cx, fy, r, 1.2f, theme::Line);
        if (token.key == Key::Circle) {
            ui.ring(cx, fy, 6.5f, 2.6f, theme::Red);
        } else if (token.key == Key::Square) {
            ui.polyline({{cx - 6, fy - 6}, {cx + 6, fy - 6}, {cx + 6, fy + 6}, {cx - 6, fy + 6}}, 2.6f, theme::Pink, true);
        } else {
            ui.polyline({{cx, fy - 7.5f}, {cx + 7.5f, fy + 5.5f}, {cx - 7.5f, fy + 5.5f}}, 2.6f, theme::Mint, true);
        }
    }
    return KeySize;
}

int drawHint(Screen& ui, int x, int cy, const Hint& hint, bool draw) {
    const int start = x;
    for (const Token& token : hint.tokens) {
        const bool glue = token.key == Key::Plus || token.key == Key::Slash;
        x += drawToken(ui, x, cy, token, draw) + (glue ? 0 : 6);
    }
    x += 6;
    if (draw) ui.text(x, cy - ui.fontHeight(21) / 2, hint.action, style(21, theme::Muted));
    x += ui.measure(hint.action, 21);
    return x - start;
}

#if defined(DS4_PS4) || defined(DS4_PS4_HINTS)
const Token OptionsKey{Key::Chip, "Options"};
const Token L1Key{Key::Chip, "L1"};
const Token R1Key{Key::Chip, "R1"};
const Token PlusKey{Key::Plus};
const Token SlashKey{Key::Slash};
const std::vector<Hint>& topHints() {
    static const std::vector<Hint> hints{{{OptionsKey, PlusKey, L1Key, SlashKey, R1Key}, "Switch tab"}};
    return hints;
}
const Hint& exitHint() {
    static const Hint hint{{OptionsKey, PlusKey, {Key::Circle}}, "Exit"};
    return hint;
}
const std::vector<Hint>& bottomHints() {
    static const std::vector<Hint> hints{{{L1Key, PlusKey, R1Key}, "Lightbar, rumble & sound"},
                                         {{{Key::Chip, "L3"}, PlusKey, {Key::Chip, "R3"}}, "Recenter 3D"}};
    return hints;
}
#else
const std::vector<Hint>& topHints() {
    static const std::vector<Hint> hints{{{{Key::Chip, "Left"}, {Key::Slash}, {Key::Chip, "Right"}}, "Switch tab"}};
    return hints;
}
const Hint& exitHint() {
    static const Hint hint{{{Key::Chip, "Esc"}}, "Exit"};
    return hint;
}
const std::vector<Hint>& bottomHints() {
    static const std::vector<Hint> hints{{{{Key::Chip, "Space"}}, "Lightbar, rumble & sound"},
                                         {{{Key::Chip, "C"}}, "Recenter 3D"}};
    return hints;
}
#endif

constexpr int HintGap = 40;

// Draws a row of hints starting at x (or only measures it) and returns its width.
int drawHintRow(Screen& ui, int x, int cy, const std::vector<Hint>& hints, bool draw) {
    const int start = x;
    for (const Hint& hint : hints) x += drawHint(ui, x, cy, hint, draw) + HintGap;
    return x - start - HintGap;
}

// Always-visible shortcuts on one line above the tabs, right-aligned.
void topControls(Screen& ui) {
    const auto& hints = topHints();
    const int cy = 40 + ui.fontHeight(21) / 2;
    drawHintRow(ui, PageRight - drawHintRow(ui, 0, cy, hints, false), cy, hints, true);
}

void header(Screen& ui, const ViewState& v) {
    // CSS line-height: 1 on the title box; center the font's taller line box inside it.
    ui.text(PageLeft, 40 - (ui.fontHeight(62, true) - 62) / 2, "DS4Health", style(62, theme::White, true));
    const SDL_Color accent = v.pad.connected ? theme::Mint : theme::Amber;
    const int statusY = 40 + 62 + 10;
    const int fh = ui.fontHeight(21);
    const float breathe = 0.675f + 0.325f * std::cos(2 * Pi * static_cast<float>(v.now % 2400) / 2400.0f);
    ui.disc(PageLeft + 5, statusY + fh / 2.0f, 5, withAlpha(accent, static_cast<Uint8>(255 * breathe)));
    ui.text(PageLeft + 20, statusY,
            v.pad.connected ? format("Controller connected · Slot %d", v.pad.slot) : "Waiting for controller",
            style(21, accent));

    const NavLayout n = navLayout(ui, v.tab);
    topControls(ui);
    ui.fill(n.x, n.y, n.total, n.h + 2, theme::Panel);
    ui.frame(n.x, n.y, n.total, n.h + 2, theme::PanelLine);
    for (int i = 0; i < TabCount; ++i) {
        const bool active = i == v.tab;
        if (i > 0) ui.vline(n.left[i] - 1, n.y + 1, n.y + n.h, theme::PanelLine);
        if (active) {
            ui.fill(n.left[i], n.y + 1, n.width[i], n.h, theme::TabActive);
            ui.fill(n.left[i], n.y + 1 + n.h - 2, n.width[i], 2, theme::Mint);
        }
        ui.text(n.left[i] + 26, n.y + 1 + 14, tabLabel(i, v.tab),
                style(21, active ? theme::Mint : theme::Muted, false, Align::Left, NavSpacing));
    }
}

void footer(Screen& ui) {
    const int cy = CanvasHeight - 34 - ui.fontHeight(21) / 2;
    drawHintRow(ui, PageLeft, cy, bottomHints(), true);
    // Bottom-right corner, on every screen: Exit.
    // Options + Triangle (next controller, see main.cpp) is deliberately not shown here: the PS4
    // ties each controller to a signed-in user, and the system asks which user a newly connected
    // controller belongs to, so in practice the app only ever sees one pad. The shortcut stays
    // active for the rare case of two users each holding a controller; it is documented in the README.
    const Hint& exit = exitHint();
    drawHint(ui, PageRight - drawHint(ui, 0, cy, exit, false), cy, exit, true);
}

std::array<std::string, 3> angleTexts(const ViewState& v);

// ---------- Live ----------

void live(Screen& ui, const ViewState& v) {
    const Box b{PageRight - 540, Top, 540, ContentHeight};
    int bodyTop = panel(ui, b, "Live inputs", 150);
    // REC indicator: blinking red dot.
    const int recRight = b.x + b.w - 19;
    const int recWidth = ui.measure("REC", 19, false, HeadSpacing);
    ui.text(recRight, b.y + 13, "REC", style(19, theme::Red, false, Align::Right, HeadSpacing));
    if (blinkOn(v.now, 1200)) ui.disc(recRight - recWidth - 8 - 5, headCenter(ui, b), 5, theme::Red);

    // Pitch, yaw and roll across the top of the card, above the input log.
    const auto angles = angleTexts(v);
    static constexpr const char* angleNames[3] = {"Pitch", "Yaw", "Roll"};
    const int stripTop = bodyTop + 12;
    const int stripH = 12 + ui.fontHeight(17) + 4 + ui.fontHeight(30, true) + 12;
    const int columnW = (b.w - 38) / 3;
    for (int i = 0; i < 3; ++i) {
        const int cx = b.x + 19 + i * columnW;
        ui.text(cx, stripTop + 6, upper(angleNames[i]), style(17, theme::Muted, false, Align::Left, HeadSpacing));
        ui.text(cx, stripTop + 6 + ui.fontHeight(17) + 4, angles[i],
                style(30, v.pad.connected ? theme::White : theme::Muted, true));
    }
    bodyTop = stripTop + stripH + 1;

    constexpr int LineHeight = 34;
    const int x0 = b.x + 19;
    const int offset = (LineHeight - ui.fontHeight(20)) / 2;
    const int timeWidth = ui.measure("00:00.000", 20);
    const int keyX = x0 + timeWidth + 16;
    const int valueX = keyX + 150 + 16;
    const auto& allLines = v.log.lines();
    // Only the newest lines that fit above the prompt.
    const int room = std::max(0, (b.y + b.h - 1 - 12 - (bodyTop + 12)) / LineHeight - 1);
    const int first = std::max(0, static_cast<int>(allLines.size()) - room);
    const int count = static_cast<int>(allLines.size()) - first;
    int y = b.y + b.h - 1 - 12 - LineHeight * (count + 1);
    for (int i = 0; i < count; ++i, y += LineHeight) {
        const auto& line = allLines[static_cast<std::size_t>(first + i)];
        const auto alpha = static_cast<Uint8>(255 * (0.25f + 0.75f * (i + 1) / count));
        ui.text(x0, y + offset, formatClock(line.at), style(20, theme::Dim, false, Align::Left, 0, alpha));
        ui.text(keyX, y + offset, line.key, style(20, line.keyColor, false, Align::Left, 0, alpha));
        ui.text(valueX, y + offset, ui.fit(line.value, b.x + b.w - 19 - valueX, 20),
                style(20, line.valueColor, false, Align::Left, 0, alpha));
    }
    const int promptWidth = ui.text(x0, y + offset, ">", style(20, theme::Dim));
    if (blinkOn(v.now, 1000)) ui.fill(x0 + promptWidth + 16, y + (LineHeight - 22) / 2, 12, 22, theme::Mint);
}

// ---------- Device test ----------

void stickPlot(Screen& ui, const ViewState& v, int i, int x, int y, SDL_Color accent) {
    const auto& s = v.test.stick(i);
    const float scale = 260.0f / 340.0f;
    const float cx = x + 130.0f, cy = y + 130.0f;
    const float radius = 140.0f * scale;
    ui.dashedRing(cx, cy, radius, 2 * scale, 6 * scale, 6 * scale, theme::Line);
    if (s.restMeasured) {
        const float r = std::max(3.0f, v.test.rest(i) * 1.15f * radius);
        ui.disc(cx, cy, r, withAlpha(accent, 38));
        ui.ring(cx, cy, r, 1.5f * scale, accent);
    }
    ui.hline(static_cast<int>(cx - 160 * scale), static_cast<int>(cx + 160 * scale), static_cast<int>(cy), theme::Line);
    ui.vline(static_cast<int>(cx), static_cast<int>(cy - 160 * scale), static_cast<int>(cy + 160 * scale), theme::Line);

    // Edge trace: consecutive measured bins are joined; gaps stay open until traced.
    std::vector<Pt> run;
    const int bins = HealthTest::AngleBins;
    int start = 0;
    while (start < bins && s.radius[start] > 0) ++start;  // Begin after a gap so runs do not split.
    const bool complete = start == bins;
    if (complete) start = 0;
    for (int k = 0; k <= bins; ++k) {
        const int bin = (start + k) % bins;
        const float r = s.radius[bin];
        if (r > 0 && k < bins) {
            const float a = (bin + 0.5f) / bins * 2 * Pi - Pi;
            run.push_back({cx + r * radius * std::cos(a), cy + r * radius * std::sin(a)});
        } else if (!run.empty()) {
            if (run.size() == 1) ui.disc(run[0].x, run[0].y, 1.5f, theme::Mint);
            else ui.polyline(run, 3 * scale, theme::Mint, complete);
            run.clear();
        }
    }
    if (s.restMeasured) ui.disc(cx + s.restX * radius, cy + s.restY * radius, 7 * scale, accent);
    if (v.pad.connected) {
        const float px = std::clamp((v.pad.sticks[i].x - 128) / 127.0f, -1.0f, 1.0f);
        const float py = std::clamp((v.pad.sticks[i].y - 128) / 127.0f, -1.0f, 1.0f);
        ui.disc(cx + px * radius, cy + py * radius, 4, theme::White);
    }
}

void stickPanel(Screen& ui, const ViewState& v, int i, Box b) {
    const int bodyTop = panel(ui, b, i == 0 ? "Left stick" : "Right stick");
    const Status status = v.test.stickStatus(i);
    pill(ui, b.x + b.w - 19, headCenter(ui, b), v.test.stickLabel(i), statusColor(status));

    const int bx = b.x + 19, by = bodyTop + 18;
    const int bw = b.w - 38, bh = b.y + b.h - 19 - by;
    const Status drift = v.test.driftStatus(i);
    const SDL_Color accent = drift == Status::Warn ? theme::Amber : drift == Status::Fail ? theme::Pink : theme::Mint;
    stickPlot(ui, v, i, bx, by + (bh - 260) / 2, accent);

    const int mx = bx + 260 + 32, mw = bw - 292;
    const int rowHeight = 21 + ui.fontHeight(20);
    int y = by + (bh - rowHeight * 4) / 2;
    const auto& s = v.test.stick(i);
    const SDL_Color driftColor = severity(drift);
    y += metric(ui, mx, y, mw, "Rest offset", s.restMeasured ? format("%.3f", v.test.rest(i)) : "—", driftColor);
    y += metric(ui, mx, y, mw, "Deadzone", s.restMeasured ? format("%d%%", v.test.deadzone(i)) : "—", driftColor);
    const Status circ = v.test.circularityStatus(i);
    y += metric(ui, mx, y, mw, "Circularity err",
                circ == Status::Pending ? format("%d%% traced", v.test.traceCoverage(i)) : format("%.1f%%", v.test.circularityError(i)),
                severity(circ));
    metric(ui, mx, y, mw, "Reach X / Y", format("%d / %d%%", v.test.reachX(i), v.test.reachY(i)), severity(v.test.reachStatus(i)));
}

void triggerPanel(Screen& ui, const ViewState& v, Box b) {
    const int bodyTop = panel(ui, b, "Triggers");
    headRight(ui, b, "press fully, release", theme::Muted);
    const int bx = b.x + 19, by = bodyTop + 18;
    const int bw = b.w - 38, bh = b.y + b.h - 19 - by;
    const int rowH = 40;
    const int barH = 34;
    const int noteH = ui.fontHeight(18);
    int y = by + (bh - (rowH * 2 + 18 * 2 + noteH)) / 2;
    std::string note = "Press each trigger fully, then release";
    bool allPass = true;
    for (int i = 0; i < 2; ++i, y += rowH + 18) {
        const auto& t = v.test.trigger(i);
        const Status status = v.test.triggerStatus(i);
        allPass &= status == Status::Pass;
        const int cy = y + rowH / 2;
        const int textY = cy - ui.fontHeight(22) / 2;
        ui.text(bx, cy - ui.fontHeight(22, true) / 2, i == 0 ? "L2" : "R2", style(22, theme::White, true));
        const int pillWidth = pill(ui, bx + bw, cy, v.test.triggerLabel(i), statusColor(status));
        const int rangeX = bx + bw - pillWidth - 18 - 120;
        ui.text(rangeX, textY, t.seen ? format("%d – %d", t.min, t.max) : "—", style(22, t.seen ? theme::White : theme::Muted));
        const int barX = bx + 44 + 18;
        const int barW = rangeX - 18 - barX;
        ui.fill(barX, cy - barH / 2, barW, barH, theme::Track);
        ui.fill(barX, cy - barH / 2, barW * t.max / 255, barH, theme::Mint);
        if (v.pad.connected) ui.fill(barX + barW * v.pad.triggers[i] / 255 - 1, cy - barH / 2, 3, barH, theme::White);
        if (status == Status::Warn) {
            note = t.max < 250 ? format("%s does not reach full press (%d%%)", i == 0 ? "L2" : "R2", t.max * 100 / 255)
                               : format("%s does not return to zero", i == 0 ? "L2" : "R2");
        }
    }
    if (allPass) note = "Both triggers cover their full range";
    ui.text(bx, y, note, style(18, theme::Muted));
}

void touchPanel(Screen& ui, const ViewState& v, Box b) {
    const int bodyTop = panel(ui, b, "Touchpad");
    const Status status = v.test.touchStatus();
    const int coverage = v.test.touchCoverage();
    if (status == Status::NotAvailable) headRight(ui, b, "no touchpad", theme::Muted);
    else if (coverage == 0) headRight(ui, b, "not tested", theme::Muted);
    else headRight(ui, b, format("%d%% covered", coverage), coverage >= 90 ? theme::Mint : theme::Amber);

    const int bx = b.x + 19, by = bodyTop + 18;
    const int bw = b.w - 38, bh = b.y + b.h - 19 - by;
    const int gx = bx, gy = by + (bh - 160) / 2;
    const float cw = (320.0f - 15 * 3) / 16, ch = (160.0f - 7 * 3) / 8;
    for (int r = 0; r < HealthTest::TouchRows; ++r) {
        for (int c = 0; c < HealthTest::TouchColumns; ++c) {
            const int x0 = gx + static_cast<int>(std::lround(c * (cw + 3)));
            const int y0 = gy + static_cast<int>(std::lround(r * (ch + 3)));
            const int x1 = gx + static_cast<int>(std::lround(c * (cw + 3) + cw));
            const int y1 = gy + static_cast<int>(std::lround(r * (ch + 3) + ch));
            ui.fill(x0, y0, x1 - x0, y1 - y0, v.test.touchCell(c, r) ? theme::Covered : theme::Uncovered);
        }
    }
    for (const auto& f : v.pad.fingers) {
        if (!v.pad.connected || !f.active) continue;
        float nx = f.x, ny = f.y;
#ifdef DS4_PS4
        if (v.pad.touchWidth > 1 && v.pad.touchHeight > 1) {
            nx /= static_cast<float>(v.pad.touchWidth - 1);
            ny /= static_cast<float>(v.pad.touchHeight - 1);
        }
#endif
        ui.disc(gx + std::clamp(nx, 0.0f, 1.0f) * 320, gy + std::clamp(ny, 0.0f, 1.0f) * 160, 6, theme::White);
    }

    const int tx = bx + 320 + 28, tw = bw - 348;
    const std::string text = "Slide a finger over the whole surface. Dark cells never registered.";
    const int lineH = ui.fontHeight(18);
    const int lines = static_cast<int>(ui.wrap(text, tw, 18).size());
    const int blockH = lines * lineH + 12 + ui.fontHeight(20);
    int y = by + (bh - blockH) / 2;
    y += ui.paragraph(tx, y, tw, text, style(18, theme::Muted), lineH) + 12;
    const int w = ui.text(tx, y, "Invalid samples: ", style(20, theme::White));
    ui.text(tx + w, y, std::to_string(v.test.invalidTouch()), style(20, v.test.invalidTouch() ? theme::Amber : theme::Mint, true));
}

void buttonIcon(Screen& ui, Button b, float cx, float cy, SDL_Color content) {
    const float x = cx - 15, y = cy - 15;
    auto p = [&](float px, float py) { return Pt{x + px, y + py}; };
    switch (b) {
        case Cross:
            ui.line(p(7, 7), p(23, 23), 3, theme::Blue, true);
            ui.line(p(23, 7), p(7, 23), 3, theme::Blue, true);
            return;
        case Circle: ui.ring(cx, cy, 10, 3, theme::Pink); return;
        case Square: ui.polyline({p(6, 6), p(24, 6), p(24, 24), p(6, 24)}, 3, theme::Purple, true); return;
        case Triangle: ui.polyline({p(15, 5), p(25, 23), p(5, 23)}, 3, theme::Mint, true); return;
        case Up: case Right: case Down: case Left: {
            const float angle = (b == Up ? 0 : b == Right ? 90 : b == Down ? 180 : 270) * Pi / 180.0f;
            const Pt base[3] = {{15, 6}, {24, 18}, {6, 18}};
            std::vector<Pt> pts;
            for (const auto& q : base) {
                const float dx = q.x - 15, dy = q.y - 15;
                pts.push_back(p(15 + dx * std::cos(angle) - dy * std::sin(angle), 15 + dx * std::sin(angle) + dy * std::cos(angle)));
            }
            ui.polygon(pts, content);
            return;
        }
        case TouchClick: ui.polyline({p(3, 8), p(27, 8), p(27, 22), p(3, 22)}, 2.5f, content, true); return;
        default: break;
    }
}

void buttonsPanel(Screen& ui, const ViewState& v, Box b) {
    const int bodyTop = panel(ui, b, "Buttons");
    const std::uint32_t available = v.test.available();
    int readable = 0, pressed = 0;
    for (int i = 0; i < ButtonCount; ++i) {
        if (!(available & (1u << i))) continue;
        ++readable;
        pressed += (v.test.verified() & (1u << i)) != 0;
    }
    headRight(ui, b, format("%d / %d", pressed, readable), pressed && pressed == readable ? theme::Mint : pressed ? theme::Mint : theme::Muted);

    const int bx = b.x + 19, bw = b.w - 38;
    const int y = bodyTop + 14;
    // Four rows of tiles share whatever height the card has (36 to 48 px each, 8 px apart).
    const int tileH = std::clamp((b.y + b.h - 1 - 14 - y - 3 * 8) / 4, 36, 48);

    static constexpr Button order[16] = {Cross, Circle, Square, Triangle, Up, Down, Left, Right,
                                         L1, R1, L3, R3, Options, TouchClick, Share, PS};
    const int tileW = (bw - 24) / 4;
    for (int k = 0; k < 16; ++k) {
        const Button button = order[k];
        const int tx = bx + (k % 4) * (tileW + 8), ty = y + (k / 4) * (tileH + 8);
        const bool known = v.test.connectedOnce();
        const bool readableButton = !known || (available & (1u << button));
        const bool ok = (v.test.verified() & (1u << button)) != 0;
        SDL_Color content = theme::White;
        if (!readableButton) {
            content = theme::Muted;
            ui.dashedFrame(tx, ty, tileW, tileH, theme::PanelLine);
        } else if (ok) {
            content = theme::Mint;
            ui.fill(tx, ty, tileW, tileH, theme::TileOk);
            ui.frame(tx, ty, tileW, tileH, theme::TileOkLine);
        } else {
            ui.fill(tx, ty, tileW, tileH, theme::TilePending);
            ui.frame(tx, ty, tileW, tileH, theme::PanelLine);
        }
        if (readableButton && v.pad.connected && held(v.pad, button)) ui.frame(tx + 1, ty + 1, tileW - 2, tileH - 2, content);
        const bool icon = button <= Right || button == TouchClick;
        if (icon && readableButton) {
            buttonIcon(ui, button, tx + tileW / 2.0f, ty + tileH / 2.0f, content);
        } else {
            const char* label = button == TouchClick ? "Touch" : buttonName(button);
            ui.text(tx + tileW / 2, ty + tileH / 2 - ui.fontHeight(17, true) / 2, label, style(17, content, true, Align::Center));
        }
    }
}

constexpr const char* OutputNote = "Confirm the outputs on the controller";

int outputHeight(Screen& ui) {
    const int noteLines = static_cast<int>(ui.wrap(OutputNote, 440 - 38, 17).size());
    return 2 + headHeight(ui) + 18 + 3 * ui.fontHeight(21) + 3 * 12 + noteLines * ui.fontHeight(17) + 18;
}

void outputPanel(Screen& ui, const ViewState& v, Box b) {
    const int bodyTop = panel(ui, b, "Output test");
#ifdef DS4_PS4
    headRight(ui, b, "L1 + R1", theme::Muted);
#else
    headRight(ui, b, "Space", theme::Muted);
#endif
    const int bx = b.x + 19, bw = b.w - 38;
    int y = bodyTop + 18;
    const int fh = ui.fontHeight(21);
    auto result = [&](Output o, const std::string& sent) -> std::pair<std::string, SDL_Color> {
        switch (o) {
            case Output::Accepted: return {sent, theme::Mint};
            case Output::Failed: return {"Failed", theme::Pink};
            case Output::Unavailable: return {"Unavailable", theme::Muted};
            default: return {"Not tested", theme::Muted};
        }
    };
    static constexpr SDL_Color lights[4] = {{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {255, 255, 255, 255}};
    if (v.output.lightIndex >= 0) ui.fill(bx, y + (fh - 20) / 2, 20, 20, lights[v.output.lightIndex % 4]);
    else ui.frame(bx, y + (fh - 20) / 2, 20, 20, theme::PanelLine);
    ui.text(bx + 32, y, "Lightbar", style(21, theme::White));
    auto led = result(v.output.led, std::string("Sent · ") + lightColorName(v.output.lightIndex));
    ui.text(bx + bw, y, led.first, style(21, led.second, true, Align::Right));
    y += fh + 12;
    ui.text(bx, y, "Rumble", style(21, theme::White));
    auto rumble = result(v.output.rumble, "Sent");
    ui.text(bx + bw, y, rumble.first, style(21, rumble.second, true, Align::Right));
    y += fh + 12;
    ui.text(bx, y, "Speaker", style(21, theme::White));
    auto speaker = result(v.output.speaker, "Sent · Minuet");
    ui.text(bx + bw, y, speaker.first, style(21, speaker.second, true, Align::Right));
    y += fh + 12;
    ui.paragraph(bx, y, bw, OutputNote, style(17, theme::Muted), ui.fontHeight(17));
}

// Pitch, yaw and roll of the model, in degrees from the last recenter.
std::array<std::string, 3> angleTexts(const ViewState& v) {
    float pitch = 0, yaw = 0, roll = 0;
    v.model.angles(pitch, yaw, roll);
    // Anything that rounds to zero shows as plain 0.0, not +0.0 or -0.0.
    const auto text = [](float degrees) { return std::fabs(degrees) < 0.05f ? std::string("0.0°") : format("%+.1f°", degrees); };
    return {text(pitch), text(yaw), text(roll)};
}

void orientationPanel(Screen& ui, const ViewState& v, Box b) {
    const int bodyTop = panel(ui, b, "Orientation");
#ifdef DS4_PS4
    headRight(ui, b, "L3 + R3", theme::Muted);
#else
    headRight(ui, b, "C", theme::Muted);
#endif
    const int bx = b.x + 19, bw = b.w - 38;
    const auto values = angleTexts(v);
    static constexpr const char* names[3] = {"Pitch", "Yaw", "Roll"};
    const int rowH = 9 + ui.fontHeight(26) + 9;
    int y = bodyTop + 12;
    for (int i = 0; i < 3; ++i) {
        ui.text(bx, y + 9 + (ui.fontHeight(26) - ui.fontHeight(21)) / 2, names[i], style(21, theme::Muted));
        ui.text(bx + bw, y + 9, values[i], style(26, v.pad.connected ? theme::White : theme::Muted, true, Align::Right));
        ui.hline(bx, bx + bw - 1, y + rowH, theme::PanelLine);
        y += rowH + 1;
    }
    // Hint: how much of the full turn each axis has covered since the last recenter.
    float cover[3] = {0, 0, 0};
    v.model.coverage(cover[0], cover[1], cover[2]);
    const bool done = cover[0] >= 0.9f && cover[1] >= 0.9f && cover[2] >= 0.9f;
    if (done) {
        ui.text(bx, y + 8, "Pitch, yaw and roll fully covered", style(17, theme::Mint));
    } else {
        ui.text(bx, y + 8, format("Covered  Pitch %d%%  Yaw %d%%  Roll %d%%", static_cast<int>(cover[0] * 100),
                                  static_cast<int>(cover[1] * 100), static_cast<int>(cover[2] * 100)),
                style(17, theme::Muted));
    }
}

void deviceTest(Screen& ui, const ViewState& v) {
    const int columnW = PageRight - 440 - 24 - PageLeft;
    const int panelW = (columnW - 24) / 2;
    const int bottomH = 260;
    const int stickH = ContentHeight - 24 - bottomH;
    stickPanel(ui, v, 0, {PageLeft, Top, panelW, stickH});
    stickPanel(ui, v, 1, {PageLeft + panelW + 24, Top, panelW, stickH});
    triggerPanel(ui, v, {PageLeft, Top + stickH + 24, panelW, bottomH});
    touchPanel(ui, v, {PageLeft + panelW + 24, Top + stickH + 24, panelW, bottomH});
    // Right column: Output test on top, Buttons below it, and the orientation card as tall as the
    // trigger and touchpad cards beside it, bottoms aligned.
    const int outH = outputHeight(ui);
    const int buttonsH = ContentHeight - bottomH - outH - 2 * 24;
    outputPanel(ui, v, {PageRight - 440, Top, 440, outH});
    buttonsPanel(ui, v, {PageRight - 440, Top + outH + 24, 440, buttonsH});
    orientationPanel(ui, v, {PageRight - 440, Top + ContentHeight - bottomH, 440, bottomH});
}

// ---------- Report ----------

void report(Screen& ui, const ViewState& v) {
    // Device information: the controller and the console each get their own card, stacked in the
    // first column. Row padding shrinks if both lists would not fit the column.
    const auto controller = controllerRows(v.pad);
    const auto console = v.system.console();
    const int gap = 24;
    const int fh19 = ui.fontHeight(19);
    const int chrome = 2 + headHeight(ui) + 8 + 14;  // title bar, top and bottom breathing room
    const int rowCount = static_cast<int>(controller.size() + console.size());
    int rowPad = 7;
    while (rowPad > 3 && 2 * chrome + gap + rowCount * (2 * rowPad + fh19 + 1) > ContentHeight) --rowPad;
    const int infoRowH = 2 * rowPad + fh19 + 1;
    const int controllerH = chrome + static_cast<int>(controller.size()) * infoRowH;
    const int consoleH = ContentHeight - controllerH - gap;

    const Box controllerBox{PageLeft, Top, 440, controllerH};
    int y = panel(ui, controllerBox, "Controller") + 8;
    headRight(ui, controllerBox, v.pad.connected ? format("slot %d", v.pad.slot) : "no pad", theme::Muted);
    const int ix = PageLeft + 19, iw = 440 - 38;
    for (const auto& row : controller) y += metric(ui, ix, y, iw, row.label, row.value, row.color, 19, rowPad);

    const Box consoleBox{PageLeft, Top + controllerH + gap, 440, consoleH};
    y = panel(ui, consoleBox, "Console") + 8;
    for (const auto& row : console) y += metric(ui, ix, y, iw, row.label, row.value, row.color, 19, rowPad);

    // Result
    const Box result{PageLeft + 440 + 24, Top, 440, ContentHeight};
    y = panel(ui, result, "Result") + 18;
    headRight(ui, result, formatDuration(v.now - v.test.startedAt()), theme::Muted);
    const int rx = result.x + 19, rw = result.w - 38;
    int titleSize = 44;
    while (titleSize > 28 && ui.measure(v.result.title, titleSize, true) > rw) titleSize -= 2;
    ui.text(rx, y + (ui.fontHeight(44, true) - ui.fontHeight(titleSize, true)) / 2, v.result.title,
            style(titleSize, v.result.color, true));
    y += ui.fontHeight(44, true) + 20;
    ui.paragraph(rx, y, rw, v.result.summary, style(22, theme::White), ui.fontHeight(22));
    const int fh = ui.fontHeight(19);
    int by = result.y + result.h - 19 - fh * 2 - 10;
    const std::string saved = v.saved == SaveState::Saved    ? std::string("> saved ") + ReportPath
                              : v.saved == SaveState::Failed ? std::string("> save failed: ") + ReportPath
                                                             : std::string("> not saved yet");
    ui.text(rx, by, saved, style(19, v.saved == SaveState::Failed ? theme::Pink : theme::Muted));
    by += fh + 10;
#ifdef DS4_PS4
    const int w = ui.text(rx, by, "Options + Cross", style(19, theme::White, true));
#else
    const int w = ui.text(rx, by, "R", style(19, theme::White, true));
#endif
    ui.text(rx + w, by, " Restart test", style(19, theme::Muted));

    // Checks
    const Box checks{result.x + result.w + 24, Top, PageRight - (result.x + result.w + 24), ContentHeight};
    y = panel(ui, checks, "Checks") + 18;
    headRight(ui, checks, std::to_string(v.checks.size()), theme::Muted);
    const int cx = checks.x + 19;
    const int columns[4] = {cx, cx + 140, cx + 140 + 250, cx + 140 + 250 + 115};
    const char* headings[4] = {"Area", "Check", "Result", "Detail"};
    for (int c = 0; c < 4; ++c) ui.text(columns[c] + 12, y, upper(headings[c]), style(17, theme::Muted, false, Align::Left, 17 * 0.06f));
    y += ui.fontHeight(17) + 12;
    const int rowW = checks.w - 38;
    const int rowH = 20 + std::max(ui.fontHeight(20), ui.fontHeight(16, true) + 6);
    for (const auto& c : v.checks) {
        ui.hline(cx, cx + rowW - 1, y, theme::PanelLine);
        const int cy = y + 1 + rowH / 2;
        const int ty = cy - ui.fontHeight(20) / 2;
        ui.text(columns[0] + 12, ty, c.area, style(20, theme::Muted));
        ui.text(columns[1] + 12, ty, ui.fit(c.check, columns[2] - columns[1] - 12, 20), style(20, theme::White));
        pill(ui, columns[2] + 12, cy, statusLabel(c.status), statusColor(c.status), 16, 10, 2, Align::Left);
        ui.text(columns[3] + 12, ty, ui.fit(c.detail, cx + rowW - columns[3] - 12, 20),
                style(20, c.status == Status::Warn ? theme::Amber : c.status == Status::Fail ? theme::Pink : theme::Muted));
        y += rowH + 1;
    }
}

// ---------- About ----------

void about(Screen& ui, const ViewState& v) {
    const Box main{PageLeft, Top, 1168, ContentHeight};
    const int bodyTop = panel(ui, main, "About");
#ifdef DS4_VERSION
    headRight(ui, main, std::string("v") + DS4_VERSION, theme::Muted);
#endif
    const int lx = main.x + 1 + 40;
    int y = bodyTop + 40;
    ui.fill(lx, y, 222, 222, theme::PanelLine);
    if (v.icon) {
        const SDL_Rect target{lx + 1, y + 1, 220, 220};
        SDL_RenderCopy(ui.renderer(), v.icon, nullptr, &target);
    }
    y += 222 + 20;
    ui.text(lx, y - (ui.fontHeight(48) - 48) / 2, "DS4Health", style(48, theme::White));
    y += 48 + 10;
    ui.text(lx, y, "Version " + appVersion(), style(20, theme::Muted));
    y += ui.fontHeight(20) + 20;
    y += ui.paragraph(lx, y, 440,
                      "PS4 homebrew app for testing DualShock 4 controllers. Watch every input live, measure stick "
                      "drift and circularity, check trigger range and touchpad coverage, verify every button and "
                      "test the lightbar and rumble.",
                      style(21, theme::White), 32) + 20;
    ui.paragraph(lx, y, 440,
                 "Designed and tested for DualShock 4. DualSense and other controllers may work partially but are "
                 "not supported.",
                 style(18, theme::Muted), 27);

    const int qx = lx + 440 + 48;
    y = bodyTop + 40;
    ui.fill(qx, y, 380, 380, theme::Paper);
    constexpr int Module = 10;
    const int origin = (380 - QrSize * Module) / 2;
    for (int r = 0; r < QrSize; ++r) {
        for (int c = 0; c < QrSize; ++c) {
            if (QrRows[r][c] == '#') ui.fill(qx + origin + c * Module, y + origin + r * Module, Module, Module, theme::Background);
        }
    }
    y += 380 + 24;
    y += subhead(ui, qx, y, "Source code", theme::Mint, 0, 0) + 12;
    ui.text(qx, y, "github.com/albertolicea00/DS4Health", style(26, theme::White));
    y += ui.fontHeight(26) + 12;
    ui.text(qx, y, "Scan to open on your phone · issues and releases", style(19, theme::Muted));
    y += ui.fontHeight(19) + 20;
    const int w = ui.text(qx, y, "by ", style(21, theme::Muted));
    ui.text(qx + w, y, "albertolicea00", style(21, theme::White));

    const Box credits{main.x + main.w + 24, Top, PageRight - (main.x + main.w + 24), ContentHeight};
    y = panel(ui, credits, "Credits & licenses") + 6;
    const int cx = credits.x + 19, cw = credits.w - 38;
    y += subhead(ui, cx, y, "App", theme::Mint, 16, 4);
    y += metric(ui, cx, y, cw, "DS4Health", "MIT License", theme::White);
    y += subhead(ui, cx, y, "Assets", theme::Amber, 16, 4);
    y += metric(ui, cx, y, cw, "3D model", "albertolicea00 · CC BY 4.0", theme::White);
    y += metric(ui, cx, y, cw, "Made from", "larf's model · CC BY 4.0", theme::White);
    y += metric(ui, cx, y, cw, "Model changes", "Textured, split into parts", theme::Muted);
    y += metric(ui, cx, y, cw, "Share Tech Mono", "SIL OFL 1.1", theme::White);
    y += subhead(ui, cx, y, "Built with", theme::Blue, 16, 4);
    y += metric(ui, cx, y, cw, "OpenOrbis PS4 Toolchain", "GPL-3.0", theme::White);
    y += metric(ui, cx, y, cw, "SDL2 / SDL2_ttf", "zlib", theme::White);
    y += metric(ui, cx, y, cw, "FreeType", "FTL", theme::White);
#ifdef DS4_PS4
    const char* where = "Full attribution and license texts are installed with the package under /app0/assets.";
#else
    const char* where = "Full attribution and license texts are in the assets folder.";
#endif
    ui.paragraph(cx, y + 18, cw, where, style(17, theme::Muted), 26);
}
}

int tabAt(Screen& ui, int activeTab, int x, int y) {
    const NavLayout n = navLayout(ui, activeTab);
    if (y < n.y || y > n.y + n.h + 1) return -1;
    for (int i = 0; i < TabCount; ++i) {
        if (x >= n.left[i] && x < n.left[i] + n.width[i]) return i;
    }
    return -1;
}

void drawFrame(Screen& ui, const ViewState& v) {
    ui.fill(0, 0, CanvasWidth, CanvasHeight, theme::Background);
    // The 3D controller goes first, over the background only: whatever it overlaps (title, hints,
    // panels) is drawn on top of it.
    if (v.tab == TabLive) v.model.draw(ui.renderer(), v.pad, 0, 0, CanvasWidth, CanvasHeight);
    header(ui, v);
    switch (v.tab) {
        case TabLive: live(ui, v); break;
        case TabDevice: deviceTest(ui, v); break;
        case TabReport: report(ui, v); break;
        case TabAbout: about(ui, v); break;
        default: break;
    }
    footer(ui);
}
