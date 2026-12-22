#include "simulation.hpp"

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <objidl.h>  // GDI+ requires COM stream and imaging declarations.
#include <gdiplus.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

using namespace Gdiplus;

namespace {

constexpr wchar_t kWindowClass[] = L"GAXLT.GalaxyLab.Window";
constexpr UINT_PTR kFrameTimer = 1;
constexpr double kFixedStep = 1.0 / 120.0;
constexpr std::size_t kTrailCapacity = 12;
const Color kBackground(255, 6, 9, 19);
const Color kText(255, 231, 237, 249);
const Color kMuted(255, 125, 139, 164);
const std::array<Color, 4> kStarColors = {
    Color(255, 133, 184, 255),
    Color(255, 145, 229, 255),
    Color(255, 183, 151, 255),
    Color(255, 255, 211, 155)
};

struct Trail {
    std::array<gaxlt::Vec2, kTrailCapacity> points{};
    std::size_t next = 0;
    std::size_t count = 0;

    void push(gaxlt::Vec2 point) noexcept {
        points[next] = point;
        next = (next + 1) % points.size();
        count = std::min(count + 1, points.size());
    }

    void clear() noexcept {
        next = 0;
        count = 0;
    }

    gaxlt::Vec2 at(std::size_t offset) const noexcept {
        const std::size_t first = (next + points.size() - count) % points.size();
        return points[(first + offset) % points.size()];
    }
};

struct Layout {
    RectF play;
    RectF speed;
    RectF addStars;
    RectF reset;
    RectF panel;
    REAL panelLeft = 0;
    REAL scale = 1;
    PointF center;
};

struct App {
    HWND window = nullptr;
    HDC backBuffer = nullptr;
    HBITMAP backBitmap = nullptr;
    HGDIOBJ originalBitmap = nullptr;
    int backWidth = 0;
    int backHeight = 0;
    HDC backgroundBuffer = nullptr;
    HBITMAP backgroundBitmap = nullptr;
    HGDIOBJ backgroundOriginal = nullptr;
    int backgroundWidth = 0;
    int backgroundHeight = 0;
    gaxlt::Simulation simulation;
    gaxlt::Statistics stats;
    std::vector<Trail> trails;
    std::chrono::steady_clock::time_point previousFrame =
        std::chrono::steady_clock::now();
    double accumulator = 0.0;
    double speed = 1.0;
    double zoom = 1.0;
    PointF pan{};
    PointF dragOrigin{};
    PointF previousMouse{};
    bool paused = false;
    bool showTrails = true;
    bool dragging = false;
    bool dragged = false;
    unsigned seedOffset = 0;
    int width = 1440;
    int height = 920;
    double statsTimer = 0.0;
    double energyTimer = 0.0;
    Layout layout;

    App() {
        stats = simulation.statistics();
        trails.resize(simulation.bodies().size());
    }
};

Color withAlpha(Color color, BYTE alpha) {
    return Color(alpha, color.GetR(), color.GetG(), color.GetB());
}

void fillRoundRect(Graphics& graphics, const RectF& rect, REAL radius,
                   Color color) {
    GraphicsPath path;
    const REAL diameter = radius * 2.0f;
    path.AddArc(rect.X, rect.Y, diameter, diameter, 180.0f, 90.0f);
    path.AddArc(rect.GetRight() - diameter, rect.Y, diameter, diameter,
                270.0f, 90.0f);
    path.AddArc(rect.GetRight() - diameter, rect.GetBottom() - diameter,
                diameter, diameter, 0.0f, 90.0f);
    path.AddArc(rect.X, rect.GetBottom() - diameter, diameter, diameter,
                90.0f, 90.0f);
    path.CloseFigure();
    SolidBrush brush(color);
    graphics.FillPath(&brush, &path);
}

void strokeRoundRect(Graphics& graphics, const RectF& rect, REAL radius,
                     Color color, REAL width = 1.0f) {
    GraphicsPath path;
    const REAL diameter = radius * 2.0f;
    path.AddArc(rect.X, rect.Y, diameter, diameter, 180.0f, 90.0f);
    path.AddArc(rect.GetRight() - diameter, rect.Y, diameter, diameter,
                270.0f, 90.0f);
    path.AddArc(rect.GetRight() - diameter, rect.GetBottom() - diameter,
                diameter, diameter, 0.0f, 90.0f);
    path.AddArc(rect.X, rect.GetBottom() - diameter, diameter, diameter,
                90.0f, 90.0f);
    path.CloseFigure();
    Pen pen(color, width);
    graphics.DrawPath(&pen, &path);
}

struct FontCacheEntry {
    int sizeHundredths = 0;
    int style = 0;
    Font* font = nullptr;
};

std::vector<FontCacheEntry> gFontCache;

Font* cachedFont(REAL size, FontStyle style) {
    const int sizeKey = static_cast<int>(std::lround(size * 100.0f));
    const int styleKey = static_cast<int>(style);
    for (const FontCacheEntry& entry : gFontCache) {
        if (entry.sizeHundredths == sizeKey && entry.style == styleKey) {
            return entry.font;
        }
    }
    auto* font = new Font(L"Segoe UI",
                          static_cast<REAL>(sizeKey) / 100.0f,
                          style, UnitPixel);
    gFontCache.push_back({sizeKey, styleKey, font});
    return font;
}

void clearFontCache() {
    for (FontCacheEntry& entry : gFontCache) {
        delete entry.font;
        entry.font = nullptr;
    }
    gFontCache.clear();
}

void drawText(Graphics& graphics, const std::wstring& text, REAL x, REAL y,
              REAL width, REAL height, REAL size, Color color,
              FontStyle style = FontStyleRegular,
              StringAlignment alignment = StringAlignmentNear) {
    Font* font = cachedFont(size, style);
    if (font == nullptr) {
        return;
    }
    SolidBrush brush(color);
    StringFormat format;
    format.SetAlignment(alignment);
    format.SetLineAlignment(StringAlignmentCenter);
    format.SetTrimming(StringTrimmingEllipsisCharacter);
    format.SetFormatFlags(StringFormatFlagsNoWrap);
    graphics.DrawString(text.c_str(), static_cast<INT>(text.size()), font,
                        RectF(x, y, width, height), &format, &brush);
}

void drawDot(Graphics& graphics, REAL x, REAL y, REAL radius, Color color) {
    SolidBrush brush(color);
    graphics.FillEllipse(&brush, x - radius, y - radius, radius * 2.0f,
                         radius * 2.0f);
}

void drawBackground(Graphics& graphics, int width, int height) {
    SolidBrush backdrop(kBackground);
    graphics.FillRectangle(&backdrop, 0, 0, width, height);

    GraphicsPath leftCloud;
    leftCloud.AddEllipse(-width * 0.15f, height * 0.16f,
                         width * 0.72f, height * 0.75f);
    PathGradientBrush leftGlow(&leftCloud);
    leftGlow.SetCenterColor(Color(24, 54, 77, 165));
    Color leftRim(0, 20, 34, 77);
    INT count = 1;
    leftGlow.SetSurroundColors(&leftRim, &count);
    graphics.FillPath(&leftGlow, &leftCloud);

    GraphicsPath upperCloud;
    upperCloud.AddEllipse(width * 0.31f, -height * 0.54f,
                          width * 0.64f, height * 0.80f);
    PathGradientBrush upperGlow(&upperCloud);
    upperGlow.SetCenterColor(Color(18, 111, 74, 173));
    Color upperRim(0, 15, 24, 59);
    upperGlow.SetSurroundColors(&upperRim, &count);
    graphics.FillPath(&upperGlow, &upperCloud);

    // Stable, deterministic pinprick stars keep the background atmospheric
    // without spending time on random generation every frame.
    for (int i = 0; i < 152; ++i) {
        const double seed = static_cast<double>(i);
        const REAL x = static_cast<REAL>(
            std::fmod(seed * 127.17 + 41.3, 997.0) / 997.0 * width);
        const REAL y = static_cast<REAL>(
            std::fmod(seed * 311.73 + 19.7, 991.0) / 991.0 * height);
        const BYTE alpha = static_cast<BYTE>(50 + (i * 37) % 115);
        const REAL radius = i % 13 == 0 ? 1.2f : 0.65f;
        drawDot(graphics, x, y, radius, Color(alpha, 165, 190, 226));
    }

    LinearGradientBrush topFade(
        RectF(0, 0, static_cast<REAL>(width), 132.0f),
        Color(235, 7, 11, 22), Color(0, 7, 11, 22), LinearGradientModeVertical);
    graphics.FillRectangle(&topFade, 0, 0, width, 132);
}

Layout makeLayout(const App& app) {
    Layout result;
    const REAL w = static_cast<REAL>(app.width);
    const REAL h = static_cast<REAL>(app.height);
    const REAL panelWidth = w < 1100.0f ? 280.0f : 314.0f;
    result.panelLeft = w - panelWidth - 18.0f;
    result.panel = RectF(result.panelLeft, 92.0f, panelWidth, h - 112.0f);
    result.play = RectF(28.0f, 22.0f, 122.0f, 42.0f);
    result.speed = RectF(160.0f, 22.0f, 112.0f, 42.0f);
    result.addStars = RectF(result.panelLeft + 20.0f,
                            h - 128.0f, (panelWidth - 52.0f) * 0.56f, 44.0f);
    result.reset = RectF(result.panelLeft + 28.0f +
                             (panelWidth - 52.0f) * 0.56f,
                         h - 128.0f, (panelWidth - 52.0f) * 0.44f, 44.0f);

    const REAL canvasWidth = std::max(380.0f, result.panelLeft - 26.0f);
    result.center = PointF(canvasWidth * 0.50f, h * 0.535f);
    result.scale = std::min(canvasWidth * 0.44f, h * 0.43f) / 112.0f;
    result.scale *= static_cast<REAL>(app.zoom);
    result.center.X += app.pan.X;
    result.center.Y += app.pan.Y;
    return result;
}

PointF toScreen(const App& app, gaxlt::Vec2 point) {
    return PointF(app.layout.center.X + static_cast<REAL>(point.x) * app.layout.scale,
                  app.layout.center.Y + static_cast<REAL>(point.y) * app.layout.scale);
}

gaxlt::Vec2 toWorld(const App& app, PointF point) {
    return {
        (point.X - app.layout.center.X) / app.layout.scale,
        (point.Y - app.layout.center.Y) / app.layout.scale
    };
}

void drawGuides(Graphics& graphics, const App& app) {
    const PointF center = app.layout.center;
    const REAL baseRadius = static_cast<REAL>(app.layout.scale * 112.0);
    Pen ringPen(Color(20, 150, 180, 225), 1.0f);
    ringPen.SetDashStyle(DashStyleDash);
    for (int ring = 1; ring <= 4; ++ring) {
        const REAL radius = baseRadius * static_cast<REAL>(ring) * 0.25f;
        graphics.DrawEllipse(&ringPen, center.X - radius, center.Y - radius,
                             radius * 2.0f, radius * 2.0f);
    }

    Pen crossPen(Color(25, 164, 186, 221), 1.0f);
    crossPen.SetDashStyle(DashStyleDot);
    graphics.DrawLine(&crossPen, center.X - baseRadius * 1.12f, center.Y,
                      center.X + baseRadius * 1.12f, center.Y);
    graphics.DrawLine(&crossPen, center.X, center.Y - baseRadius * 1.12f,
                      center.X, center.Y + baseRadius * 1.12f);
}

void recordTrails(App& app) {
    const auto& bodies = app.simulation.bodies();
    if (app.trails.size() != bodies.size()) {
        app.trails.resize(bodies.size());
    }
    if (!app.showTrails) {
        return;
    }
    for (std::size_t i = 1; i < bodies.size(); i += 8) {
        app.trails[i].push(bodies[i].position);
    }
}

void drawTrails(Graphics& graphics, const App& app) {
    if (!app.showTrails) {
        return;
    }
    const auto& bodies = app.simulation.bodies();
    const std::size_t limit = std::min(app.trails.size(), bodies.size());
    const std::size_t samples = std::max<std::size_t>(1, bodies.size() / 900);
    const std::size_t trailStride = std::max<std::size_t>(
        8, ((samples + 7) / 8) * 8);
    Pen trailPen(Color(255, 255, 255, 255), 1.0f);
    for (std::size_t i = 1; i < limit; i += trailStride) {
        const Trail& trail = app.trails[i];
        if (trail.count < 2) {
            continue;
        }
        const Color base = kStarColors[bodies[i].color % kStarColors.size()];
        for (std::size_t segment = 1; segment < trail.count; ++segment) {
            const PointF from = toScreen(app, trail.at(segment - 1));
            const PointF to = toScreen(app, trail.at(segment));
            const BYTE alpha = static_cast<BYTE>(
                10 + 52 * segment / trail.count);
            trailPen.SetColor(withAlpha(base, alpha));
            trailPen.SetWidth(segment + 1 == trail.count ? 1.15f : 0.75f);
            graphics.DrawLine(&trailPen, from, to);
        }
    }
}

void drawGalaxy(Graphics& graphics, const App& app) {
    drawGuides(graphics, app);
    drawTrails(graphics, app);

    SolidBrush glow(Color(28, 91, 150, 255));
    SolidBrush star(Color(255, 220, 232, 255));
    const auto& bodies = app.simulation.bodies();
    const std::size_t particleStride =
        std::max<std::size_t>(1, (bodies.size() + 4999) / 5000);
    for (std::size_t i = 1; i < bodies.size(); i += particleStride) {
        const gaxlt::Body& body = bodies[i];
        const PointF screen = toScreen(app, body.position);
        if (screen.X < -8.0f || screen.Y < -8.0f ||
            screen.X > static_cast<REAL>(app.width) + 8.0f ||
            screen.Y > static_cast<REAL>(app.height) + 8.0f) {
            continue;
        }
        const Color color = kStarColors[body.color % kStarColors.size()];
        const REAL radius = static_cast<REAL>(
            std::clamp(0.63 + std::sqrt(body.luminosity) * 0.46, 0.7, 2.9));
        if (body.luminosity > 1.55) {
            glow.SetColor(withAlpha(color, 27));
            graphics.FillEllipse(&glow, screen.X - radius * 3.1f,
                                 screen.Y - radius * 3.1f,
                                 radius * 6.2f, radius * 6.2f);
        }
        star.SetColor(withAlpha(color, body.luminosity > 1.0 ? 245 : 204));
        graphics.FillEllipse(&star, screen.X - radius, screen.Y - radius,
                             radius * 2.0f, radius * 2.0f);
    }

    const gaxlt::Body& core = bodies.front();
    const PointF center = toScreen(app, core.position);
    for (int layer = 4; layer >= 1; --layer) {
        const REAL radius = static_cast<REAL>(layer * 8.0 * app.zoom);
        SolidBrush halo(Color(static_cast<BYTE>(8 + layer * 4), 112, 156, 255));
        graphics.FillEllipse(&halo, center.X - radius, center.Y - radius,
                             radius * 2.0f, radius * 2.0f);
    }
    Pen accretion(Color(215, 255, 194, 135), 1.2f);
    graphics.DrawEllipse(&accretion, center.X - 13.0f, center.Y - 5.5f,
                         26.0f, 11.0f);
    Pen accretionSoft(Color(83, 156, 184, 255), 1.0f);
    graphics.DrawEllipse(&accretionSoft, center.X - 18.0f, center.Y - 7.0f,
                         36.0f, 14.0f);
    SolidBrush black(Color(255, 6, 8, 15));
    graphics.FillEllipse(&black, center.X - 5.2f, center.Y - 5.2f,
                         10.4f, 10.4f);
    drawDot(graphics, center.X - 7.0f, center.Y - 4.0f, 1.2f,
            Color(255, 255, 230, 189));
}

std::wstring number(std::size_t value) {
    const std::wstring raw = std::to_wstring(value);
    std::wstring formatted;
    formatted.reserve(raw.size() + raw.size() / 3);
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (i != 0 && (raw.size() - i) % 3 == 0) {
            formatted.push_back(L',');
        }
        formatted.push_back(raw[i]);
    }
    return formatted;
}

std::wstring decimal(double value, int precision = 1) {
    std::wostringstream stream;
    stream << std::fixed << std::setprecision(precision) << value;
    return stream.str();
}

std::wstring speedLabel(double speed) {
    return decimal(speed, speed < 1.0 ? 1 : 0) + L"x";
}

void drawMetric(Graphics& graphics, REAL x, REAL y, REAL width,
                const std::wstring& label, const std::wstring& value,
                Color accent) {
    drawText(graphics, label, x, y, width, 15.0f, 10.5f, kMuted,
             FontStyleBold);
    drawText(graphics, value, x, y + 18.0f, width, 34.0f, 25.0f, kText,
             FontStyleRegular);
    fillRoundRect(graphics, RectF(x, y + 57.0f, 25.0f, 2.0f), 1.0f, accent);
}

void drawPanel(Graphics& graphics, App& app) {
    const RectF& panel = app.layout.panel;
    fillRoundRect(graphics, panel, 19.0f, Color(231, 13, 18, 31));
    strokeRoundRect(graphics, panel, 19.0f, Color(34, 151, 172, 212));

    const REAL left = panel.X + 23.0f;
    const REAL innerWidth = panel.Width - 46.0f;
    const REAL top = panel.Y + 23.0f;
    drawDot(graphics, left + 4.0f, top + 7.0f, 3.2f,
            app.paused ? Color(255, 255, 187, 104)
                       : Color(255, 97, 225, 183));
    drawText(graphics, app.paused ? L"SIMULATION PAUSED" : L"LIVE SIMULATION",
             left + 15.0f, top - 2.0f, innerWidth - 15.0f, 19.0f,
             10.5f, app.paused ? Color(255, 255, 192, 117)
                               : Color(255, 138, 230, 195),
             FontStyleBold);
    drawText(graphics, L"Galactic system", left, top + 25.0f, innerWidth,
             35.0f, 24.0f, kText, FontStyleRegular);
    drawText(graphics, L"Isolated spiral | 2D gravity", left, top + 61.0f,
             innerWidth, 20.0f, 12.0f, kMuted);

    Pen divider(Color(32, 147, 166, 198), 1.0f);
    graphics.DrawLine(&divider, left, top + 101.0f,
                      left + innerWidth, top + 101.0f);

    const REAL columnGap = 16.0f;
    const REAL columnWidth = (innerWidth - columnGap) * 0.5f;
    const REAL metricTop = top + 110.0f;
    drawMetric(graphics, left, metricTop, columnWidth, L"STAR PARTICLES",
               number(app.stats.starCount), Color(255, 111, 171, 255));
    drawMetric(graphics, left + columnWidth + columnGap, metricTop,
               columnWidth, L"SYSTEM AGE",
               decimal(app.stats.age, 1) + L" s",
               Color(255, 169, 135, 255));
    drawMetric(graphics, left, metricTop + 82.0f, columnWidth,
               L"MEAN ORBIT", decimal(app.stats.meanRadius, 1) + L" u",
               Color(255, 87, 221, 227));
    drawMetric(graphics, left + columnWidth + columnGap, metricTop + 82.0f,
               columnWidth, L"MEAN SPEED",
               decimal(app.stats.meanSpeed, 2) + L" u/s",
               Color(255, 255, 193, 125));

    const REAL energyTop = metricTop + 168.0f;
    graphics.DrawLine(&divider, left, energyTop, left + innerWidth, energyTop);
    drawText(graphics, L"INTEGRATION HEALTH", left, energyTop + 14.0f,
             innerWidth, 16.0f, 10.5f, kMuted, FontStyleBold);
    const double drift = std::abs(app.stats.energyDriftPercent);
    const Color energyColor = drift < 1.0 ? Color(255, 103, 219, 177)
                              : drift < 5.0 ? Color(255, 255, 194, 116)
                                            : Color(255, 255, 123, 130);
    drawText(graphics, L"ENERGY DRIFT", left, energyTop + 40.0f,
             innerWidth * 0.62f, 22.0f, 11.0f, kMuted, FontStyleBold);
    drawText(graphics, decimal(app.stats.energyDriftPercent, 2) + L"%",
             left + innerWidth * 0.55f, energyTop + 37.0f,
             innerWidth * 0.45f, 27.0f, 17.0f, energyColor,
             FontStyleBold, StringAlignmentFar);
    fillRoundRect(graphics, RectF(left, energyTop + 71.0f, innerWidth, 4.0f),
                  2.0f, Color(255, 34, 43, 62));
    const REAL health = static_cast<REAL>(
        std::clamp(1.0 - drift / 8.0, 0.04, 1.0));
    fillRoundRect(graphics, RectF(left, energyTop + 71.0f,
                                  innerWidth * health, 4.0f),
                  2.0f, energyColor);
    drawText(graphics, L"Symplectic leapfrog | softened gravity",
             left, energyTop + 84.0f, innerWidth, 19.0f, 10.5f, kMuted);

    const REAL controlsTop = app.layout.addStars.Y - 50.0f;
    graphics.DrawLine(&divider, left, controlsTop, left + innerWidth, controlsTop);
    drawText(graphics, L"FIELD CONTROLS", left, controlsTop + 12.0f,
             innerWidth, 16.0f, 10.5f, kMuted, FontStyleBold);

    fillRoundRect(graphics, app.layout.addStars, 11.0f,
                  Color(255, 63, 99, 177));
    drawText(graphics, L"+  ADD 128 STARS", app.layout.addStars.X,
             app.layout.addStars.Y, app.layout.addStars.Width,
             app.layout.addStars.Height, 11.0f, Color(255, 245, 248, 255),
             FontStyleBold, StringAlignmentCenter);
    fillRoundRect(graphics, app.layout.reset, 11.0f,
                  Color(255, 25, 33, 50));
    strokeRoundRect(graphics, app.layout.reset, 11.0f,
                    Color(45, 150, 170, 205));
    drawText(graphics, L"RESET", app.layout.reset.X, app.layout.reset.Y,
             app.layout.reset.Width, app.layout.reset.Height,
             11.0f, kText, FontStyleBold, StringAlignmentCenter);

    const REAL hintY = app.layout.addStars.Y + 51.0f;
    drawText(graphics, L"Drag to pan   |   Scroll to zoom",
             left, hintY, innerWidth, 17.0f, 10.5f, kMuted);
    drawText(graphics, L"Click the field to seed a new star",
             left, hintY + 19.0f, innerWidth, 17.0f, 10.5f, kMuted);
}

void drawTopBar(Graphics& graphics, const App& app) {
    LinearGradientBrush bar(RectF(0, 0, static_cast<REAL>(app.width), 87.0f),
                            Color(239, 7, 11, 22), Color(215, 7, 11, 22),
                            LinearGradientModeVertical);
    graphics.FillRectangle(&bar, 0, 0, app.width, 87);

    const RectF logo(27.0f, 27.0f, 31.0f, 31.0f);
    fillRoundRect(graphics, logo, 10.0f, Color(255, 36, 48, 79));
    strokeRoundRect(graphics, logo, 10.0f, Color(130, 129, 164, 255));
    drawDot(graphics, logo.X + 15.5f, logo.Y + 15.5f, 4.0f,
            Color(255, 128, 183, 255));
    drawText(graphics, L"GAXLT", 68.0f, 19.0f, 85.0f, 24.0f,
             17.0f, kText, FontStyleBold);
    drawText(graphics, L"GRAVITY LAB", 69.0f, 43.0f, 95.0f, 16.0f,
             9.0f, kMuted, FontStyleBold);

    fillRoundRect(graphics, app.layout.play, 12.0f,
                  app.paused ? Color(255, 43, 65, 112)
                             : Color(255, 25, 33, 50));
    strokeRoundRect(graphics, app.layout.play, 12.0f,
                    app.paused ? Color(130, 123, 162, 255)
                               : Color(42, 150, 170, 205));
    const std::wstring playLabel = app.paused ? L">   RESUME" : L"||   PAUSE";
    drawText(graphics, playLabel, app.layout.play.X, app.layout.play.Y,
             app.layout.play.Width, app.layout.play.Height,
             11.0f, kText, FontStyleBold, StringAlignmentCenter);

    fillRoundRect(graphics, app.layout.speed, 12.0f, Color(255, 20, 27, 43));
    strokeRoundRect(graphics, app.layout.speed, 12.0f,
                    Color(35, 150, 170, 205));
    drawText(graphics, L"SPEED  " + speedLabel(app.speed),
             app.layout.speed.X, app.layout.speed.Y,
             app.layout.speed.Width, app.layout.speed.Height,
             11.0f, Color(255, 198, 211, 237),
             FontStyleBold, StringAlignmentCenter);

    const REAL statusX = app.layout.speed.GetRight() + 23.0f;
    drawDot(graphics, statusX, 42.0f, 3.5f,
            app.paused ? Color(255, 255, 190, 112)
                       : Color(255, 106, 226, 181));
    drawText(graphics, app.paused ? L"READY TO RESUME" : L"GRAVITY ONLINE",
             statusX + 11.0f, 32.0f, 150.0f, 20.0f,
             10.0f, kMuted, FontStyleBold);

    if (app.width >= 1100) {
        const REAL right = app.layout.panelLeft - 28.0f;
        drawText(graphics, L"N-BODY ORBITAL SIMULATION", right - 218.0f,
                 31.0f, 218.0f, 18.0f, 9.5f,
                 Color(255, 128, 147, 175), FontStyleBold,
                 StringAlignmentFar);
    }
}

void drawBottomBar(Graphics& graphics, const App& app) {
    const REAL y = static_cast<REAL>(app.height) - 28.0f;
    drawText(graphics, L"BARNES-HUT TREE", 28.0f, y, 132.0f, 16.0f,
             9.5f, Color(255, 141, 158, 184), FontStyleBold);
    drawDot(graphics, 167.0f, y + 8.0f, 1.5f, Color(255, 73, 91, 123));
    drawText(graphics, L"O(N log N)", 180.0f, y, 100.0f, 16.0f,
             9.5f, Color(255, 141, 158, 184));
    drawDot(graphics, 286.0f, y + 8.0f, 1.5f, Color(255, 73, 91, 123));
    drawText(graphics, app.showTrails ? L"ORBIT TRAILS ON" : L"ORBIT TRAILS OFF",
             299.0f, y, 120.0f, 16.0f, 9.5f,
             Color(255, 141, 158, 184));
    drawText(graphics, L"SPACE  PAUSE     T  TRAILS     R  RESET",
             static_cast<REAL>(app.width) - 405.0f, y, 380.0f, 16.0f,
             9.0f, Color(255, 110, 125, 150), FontStyleBold,
             StringAlignmentFar);
}

void render(App& app, HDC deviceContext) {
    if (app.backgroundBuffer != nullptr) {
        BitBlt(deviceContext, 0, 0, app.width, app.height,
               app.backgroundBuffer, 0, 0, SRCCOPY);
    }

    Graphics graphics(deviceContext);
    graphics.SetSmoothingMode(SmoothingModeAntiAlias);
    graphics.SetPixelOffsetMode(PixelOffsetModeHighSpeed);
    graphics.SetCompositingQuality(CompositingQualityHighSpeed);
    app.layout = makeLayout(app);

    if (app.backgroundBuffer == nullptr) {
        drawBackground(graphics, app.width, app.height);
    }
    drawGalaxy(graphics, app);
    drawPanel(graphics, app);
    drawTopBar(graphics, app);
    drawBottomBar(graphics, app);
}

void releaseBackBuffer(App& app) {
    if (app.backBuffer != nullptr && app.originalBitmap != nullptr) {
        SelectObject(app.backBuffer, app.originalBitmap);
    }
    if (app.backBitmap != nullptr) {
        DeleteObject(app.backBitmap);
    }
    if (app.backBuffer != nullptr) {
        DeleteDC(app.backBuffer);
    }
    app.backBuffer = nullptr;
    app.backBitmap = nullptr;
    app.originalBitmap = nullptr;
    app.backWidth = 0;
    app.backHeight = 0;
}

void releaseBackgroundBuffer(App& app) {
    if (app.backgroundBuffer != nullptr &&
        app.backgroundOriginal != nullptr) {
        SelectObject(app.backgroundBuffer, app.backgroundOriginal);
    }
    if (app.backgroundBitmap != nullptr) {
        DeleteObject(app.backgroundBitmap);
    }
    if (app.backgroundBuffer != nullptr) {
        DeleteDC(app.backgroundBuffer);
    }
    app.backgroundBuffer = nullptr;
    app.backgroundBitmap = nullptr;
    app.backgroundOriginal = nullptr;
    app.backgroundWidth = 0;
    app.backgroundHeight = 0;
}

void ensureBackgroundBuffer(App& app, HDC reference) {
    if (app.backgroundBuffer != nullptr &&
        app.backgroundWidth == app.width &&
        app.backgroundHeight == app.height) {
        return;
    }

    releaseBackgroundBuffer(app);
    app.backgroundBuffer = CreateCompatibleDC(reference);
    if (app.backgroundBuffer == nullptr) {
        return;
    }
    app.backgroundBitmap = CreateCompatibleBitmap(
        reference, app.width, app.height);
    if (app.backgroundBitmap == nullptr) {
        DeleteDC(app.backgroundBuffer);
        app.backgroundBuffer = nullptr;
        return;
    }

    app.backgroundOriginal = SelectObject(
        app.backgroundBuffer, app.backgroundBitmap);
    app.backgroundWidth = app.width;
    app.backgroundHeight = app.height;

    Graphics backgroundGraphics(app.backgroundBuffer);
    backgroundGraphics.SetSmoothingMode(SmoothingModeAntiAlias);
    backgroundGraphics.SetPixelOffsetMode(PixelOffsetModeHighSpeed);
    backgroundGraphics.SetCompositingQuality(CompositingQualityHighSpeed);
    drawBackground(backgroundGraphics, app.width, app.height);
}

void ensureBackBuffer(App& app, HDC reference) {
    if (app.backBuffer != nullptr && app.backWidth == app.width &&
        app.backHeight == app.height) {
        return;
    }
    releaseBackBuffer(app);
    app.backBuffer = CreateCompatibleDC(reference);
    if (app.backBuffer == nullptr) {
        return;
    }
    app.backBitmap = CreateCompatibleBitmap(reference, app.width, app.height);
    if (app.backBitmap == nullptr) {
        DeleteDC(app.backBuffer);
        app.backBuffer = nullptr;
        return;
    }
    app.originalBitmap = SelectObject(app.backBuffer, app.backBitmap);
    app.backWidth = app.width;
    app.backHeight = app.height;
}

void resetGalaxy(App& app) {
    gaxlt::Settings settings = app.simulation.settings();
    settings.seed += 0x9E3779B9u + ++app.seedOffset;
    app.simulation.reset(settings);
    app.trails.assign(app.simulation.bodies().size(), Trail{});
    app.accumulator = 0.0;
    app.statsTimer = 0.0;
    app.energyTimer = 0.0;
    app.stats = app.simulation.statistics();
}

void updateFrame(App& app) {
    const auto now = std::chrono::steady_clock::now();
    const double elapsed = std::chrono::duration<double>(
        now - app.previousFrame).count();
    app.previousFrame = now;
    const double safeElapsed = std::clamp(elapsed, 0.0, 0.05);

    if (!app.paused) {
        app.accumulator += safeElapsed * app.speed;
        int steps = 0;
        while (app.accumulator >= kFixedStep && steps < 8) {
            app.simulation.step(kFixedStep);
            app.accumulator -= kFixedStep;
            ++steps;
        }
        if (steps == 8 && app.accumulator > kFixedStep * 8.0) {
            app.accumulator = kFixedStep * 8.0;
        }
        if (steps > 0) {
            recordTrails(app);
        }
        app.statsTimer += safeElapsed;
        app.energyTimer += safeElapsed;
        if (app.statsTimer >= 0.25) {
            const double lastEnergyDrift = app.stats.energyDriftPercent;
            app.stats = app.simulation.statistics(false);
            app.stats.energyDriftPercent = lastEnergyDrift;
            app.statsTimer = 0.0;
        }
        // Energy is a tree-wide diagnostic. Refresh it less often than the
        // inexpensive particle metrics so it does not steal time from frames.
        if (app.energyTimer >= 1.25) {
            app.stats.energyDriftPercent =
                app.simulation.statistics(true).energyDriftPercent;
            app.energyTimer = 0.0;
        }
    }
    InvalidateRect(app.window, nullptr, FALSE);
}

bool contains(const RectF& rect, PointF point) {
    return point.X >= rect.X && point.X <= rect.GetRight() &&
           point.Y >= rect.Y && point.Y <= rect.GetBottom();
}

void cycleSpeed(App& app) {
    constexpr std::array<double, 4> speeds{0.5, 1.0, 2.0, 4.0};
    const auto found = std::find(speeds.begin(), speeds.end(), app.speed);
    app.speed = found == speeds.end() || std::next(found) == speeds.end()
        ? speeds.front()
        : *std::next(found);
}

LRESULT CALLBACK windowProcedure(HWND window, UINT message,
                                 WPARAM wParam, LPARAM lParam) {
    App* app = reinterpret_cast<App*>(
        GetWindowLongPtrW(window, GWLP_USERDATA));

    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        app = static_cast<App*>(create->lpCreateParams);
        app->window = window;
        SetWindowLongPtrW(window, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(app));
    }

    if (app == nullptr) {
        return DefWindowProcW(window, message, wParam, lParam);
    }

    switch (message) {
    case WM_SIZE:
        app->width = std::max(1, static_cast<int>(LOWORD(lParam)));
        app->height = std::max(1, static_cast<int>(HIWORD(lParam)));
        app->layout = makeLayout(*app);
        return 0;

    case WM_TIMER:
        if (wParam == kFrameTimer) {
            updateFrame(*app);
        }
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC deviceContext = BeginPaint(window, &paint);
        ensureBackBuffer(*app, deviceContext);
        if (app->backBuffer != nullptr) {
            ensureBackgroundBuffer(*app, app->backBuffer);
            render(*app, app->backBuffer);
            BitBlt(deviceContext, 0, 0, app->width, app->height,
                   app->backBuffer, 0, 0, SRCCOPY);
        } else {
            ensureBackgroundBuffer(*app, deviceContext);
            render(*app, deviceContext);
        }
        EndPaint(window, &paint);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_LBUTTONDOWN: {
        const PointF mouse(
            static_cast<REAL>(GET_X_LPARAM(lParam)),
            static_cast<REAL>(GET_Y_LPARAM(lParam)));
        app->layout = makeLayout(*app);
        if (contains(app->layout.play, mouse)) {
            app->paused = !app->paused;
            app->previousFrame = std::chrono::steady_clock::now();
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        }
        if (contains(app->layout.speed, mouse)) {
            cycleSpeed(*app);
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        }
        if (contains(app->layout.addStars, mouse)) {
            app->simulation.addStars(128);
            app->trails.resize(app->simulation.bodies().size());
            app->stats = app->simulation.statistics();
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        }
        if (contains(app->layout.reset, mouse)) {
            resetGalaxy(*app);
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        }
        if (mouse.X >= app->layout.panelLeft || mouse.Y < 82.0f ||
            mouse.Y > static_cast<REAL>(app->height) - 38.0f) {
            return 0;
        }
        app->dragging = true;
        app->dragged = false;
        app->dragOrigin = mouse;
        app->previousMouse = mouse;
        SetCapture(window);
        return 0;
    }

    case WM_MOUSEMOVE:
        if (app->dragging && (wParam & MK_LBUTTON) != 0) {
            const PointF mouse(
                static_cast<REAL>(GET_X_LPARAM(lParam)),
                static_cast<REAL>(GET_Y_LPARAM(lParam)));
            const REAL dx = mouse.X - app->previousMouse.X;
            const REAL dy = mouse.Y - app->previousMouse.Y;
            if (std::abs(mouse.X - app->dragOrigin.X) +
                    std::abs(mouse.Y - app->dragOrigin.Y) > 3.0f) {
                app->dragged = true;
            }
            app->pan.X += dx;
            app->pan.Y += dy;
            app->previousMouse = mouse;
            InvalidateRect(window, nullptr, FALSE);
        }
        return 0;

    case WM_LBUTTONUP:
        if (app->dragging) {
            const PointF mouse(
                static_cast<REAL>(GET_X_LPARAM(lParam)),
                static_cast<REAL>(GET_Y_LPARAM(lParam)));
            app->dragging = false;
            ReleaseCapture();
            if (!app->dragged && mouse.X < app->layout.panelLeft &&
                mouse.Y >= 82.0f &&
                mouse.Y < static_cast<REAL>(app->height) - 36.0f) {
                app->layout = makeLayout(*app);
                app->simulation.addStarAt(toWorld(*app, mouse));
                app->trails.resize(app->simulation.bodies().size());
                app->stats = app->simulation.statistics();
            }
        }
        InvalidateRect(window, nullptr, FALSE);
        return 0;

    case WM_MOUSEWHEEL: {
        POINT cursor{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(window, &cursor);
        app->layout = makeLayout(*app);
        const PointF mouse(static_cast<REAL>(cursor.x),
                           static_cast<REAL>(cursor.y));
        const gaxlt::Vec2 anchor = toWorld(*app, mouse);
        const double direction = GET_WHEEL_DELTA_WPARAM(wParam) > 0 ? 1.12 : 1.0 / 1.12;
        app->zoom = std::clamp(app->zoom * direction, 0.48, 3.5);
        app->layout = makeLayout(*app);
        const REAL desiredX = (mouse.X - (app->layout.center.X - app->pan.X)) /
                              app->layout.scale -
                              static_cast<REAL>(anchor.x);
        const REAL desiredY = (mouse.Y - (app->layout.center.Y - app->pan.Y)) /
                              app->layout.scale -
                              static_cast<REAL>(anchor.y);
        app->pan.X = desiredX * app->layout.scale;
        app->pan.Y = desiredY * app->layout.scale;
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    }

    case WM_KEYDOWN:
        if (wParam == VK_SPACE) {
            app->paused = !app->paused;
            app->previousFrame = std::chrono::steady_clock::now();
        } else if (wParam == 'R') {
            resetGalaxy(*app);
        } else if (wParam == 'T') {
            app->showTrails = !app->showTrails;
            if (!app->showTrails) {
                for (Trail& trail : app->trails) {
                    trail.clear();
                }
            }
        } else if (wParam == VK_ADD || wParam == VK_OEM_PLUS) {
            app->zoom = std::min(3.5, app->zoom * 1.12);
        } else if (wParam == VK_SUBTRACT || wParam == VK_OEM_MINUS) {
            app->zoom = std::max(0.48, app->zoom / 1.12);
        } else {
            return DefWindowProcW(window, message, wParam, lParam);
        }
        InvalidateRect(window, nullptr, FALSE);
        return 0;

    case WM_GETMINMAXINFO: {
        auto* limits = reinterpret_cast<MINMAXINFO*>(lParam);
        limits->ptMinTrackSize.x = 1020;
        limits->ptMinTrackSize.y = 720;
        return 0;
    }

    case WM_DESTROY:
        KillTimer(window, kFrameTimer);
        releaseBackgroundBuffer(*app);
        releaseBackBuffer(*app);
        PostQuitMessage(0);
        return 0;

    default:
        return DefWindowProcW(window, message, wParam, lParam);
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand) {
    GdiplusStartupInput gdiplusInput;
    ULONG_PTR gdiplusToken = 0;
    if (GdiplusStartup(&gdiplusToken, &gdiplusInput, nullptr) != Ok) {
        MessageBoxW(nullptr, L"GDI+ could not be initialized.",
                    L"GAXLT", MB_OK | MB_ICONERROR);
        return 1;
    }

    App app;
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc = windowProcedure;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = nullptr;
    windowClass.lpszClassName = kWindowClass;
    if (RegisterClassExW(&windowClass) == 0) {
        clearFontCache();
        GdiplusShutdown(gdiplusToken);
        return 1;
    }

    HWND window = CreateWindowExW(
        0, kWindowClass, L"GAXLT - Galactic Gravity Lab",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1440, 920,
        nullptr, nullptr, instance, &app);
    if (window == nullptr) {
        clearFontCache();
        GdiplusShutdown(gdiplusToken);
        return 1;
    }

    ShowWindow(window, showCommand);
    UpdateWindow(window);
    SetTimer(window, kFrameTimer, 16, nullptr);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    clearFontCache();
    GdiplusShutdown(gdiplusToken);
    return static_cast<int>(message.wParam);
}

#else

#include <iomanip>
#include <iostream>

int main() {
    gaxlt::Simulation simulation;
    for (int i = 0; i < 120; ++i) {
        simulation.step(1.0 / 120.0);
    }
    const gaxlt::Statistics stats = simulation.statistics();
    std::cout << "GAXLT galaxy simulation\n"
              << "Stars: " << stats.starCount << '\n'
              << "Age: " << std::fixed << std::setprecision(2)
              << stats.age << " simulation seconds\n"
              << "Mean orbital radius: " << stats.meanRadius << '\n'
              << "Energy drift: " << stats.energyDriftPercent << "%\n";
}

#endif
