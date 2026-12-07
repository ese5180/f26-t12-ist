// Isometric projection for the map: x and y on the floor at 30 degrees to
// the screen's horizontal, z straight up, lengths along every axis drawn
// alike. The view turns in quarter turns only (so it stays isometric), zooms
// and pans.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

namespace ist::gui {

struct P2 {
    double x = 0, y = 0;
};

struct IsoView {
    int quarter = 0;        // quarter turns about z, 0..3
    double scale = 80.0;    // pixels per metre
    P2 origin{0, 0};        // screen position of the world origin

    static constexpr double COS30 = 0.86602540378443864676;
    static constexpr double SIN30 = 0.5;

    // World (metres, z up) -> screen (pixels, y down).
    P2 to_screen(double x, double y, double z) const {
        P2 u = unit(x, y, z);
        return {origin.x + scale * u.x, origin.y + scale * u.y};
    }
    P2 to_screen(const std::array<double, 3>& p) const { return to_screen(p[0], p[1], p[2]); }

    // Screen -> world on the plane z = h.
    std::array<double, 3> to_floor(P2 s, double h = 0.0) const {
        double u = (s.x - origin.x) / scale;
        double v = -(s.y - origin.y) / scale - h;  // (x' + y') * SIN30
        double a = u / COS30, b = v / SIN30;        // x' - y', x' + y'
        double xr = (a + b) / 2, yr = (b - a) / 2;
        // undo the quarter turns
        double x = xr, y = yr;
        for (int i = 0; i < quarter % 4; ++i) {
            double t = x;
            x = -y;
            y = t;
        }
        return {x, y, h};
    }

    void rotate(int quarters) { quarter = ((quarter + quarters) % 4 + 4) % 4; }

    // Zoom by `factor` keeping the screen point `at` where it is.
    void zoom(double factor, P2 at) {
        double ns = std::clamp(scale * factor, 2.0, 5000.0);
        double f = ns / scale;
        origin = {at.x - (at.x - origin.x) * f, at.y - (at.y - origin.y) * f};
        scale = ns;
    }

    // Scale and origin so that every point fits the box (with a margin).
    void fit(const std::vector<std::array<double, 3>>& pts, P2 box_min, P2 box_max, double margin = 40.0) {
        if (pts.empty()) return;
        double lo_x = std::numeric_limits<double>::max(), lo_y = lo_x, hi_x = -lo_x, hi_y = -lo_x;
        for (auto& p : pts) {
            P2 u = unit(p[0], p[1], p[2]);
            lo_x = std::min(lo_x, u.x);
            hi_x = std::max(hi_x, u.x);
            lo_y = std::min(lo_y, u.y);
            hi_y = std::max(hi_y, u.y);
        }
        double w = std::max(box_max.x - box_min.x - 2 * margin, 10.0);
        double h = std::max(box_max.y - box_min.y - 2 * margin, 10.0);
        double sw = std::max(hi_x - lo_x, 0.5), sh = std::max(hi_y - lo_y, 0.5);
        scale = std::clamp(std::min(w / sw, h / sh), 2.0, 5000.0);
        double cx = (lo_x + hi_x) / 2, cy = (lo_y + hi_y) / 2;
        origin = {(box_min.x + box_max.x) / 2 - scale * cx, (box_min.y + box_max.y) / 2 - scale * cy};
    }

    // Depth for drawing order: larger is nearer the viewer.
    double depth(double x, double y, double z) const {
        auto [xr, yr] = turned(x, y);
        return -(xr + yr) + z * 1e-3;
    }

    // The screen direction of a world axis (unit length in metres).
    P2 axis(int i) const {
        P2 a = unit(i == 0, i == 1, i == 2), o = unit(0, 0, 0);
        return {a.x - o.x, a.y - o.y};
    }

private:
    std::pair<double, double> turned(double x, double y) const {
        for (int i = 0; i < quarter % 4; ++i) {
            double t = x;
            x = y;
            y = -t;
        }
        return {x, y};
    }
    // Screen offset of a world point at scale 1, y down.
    P2 unit(double x, double y, double z) const {
        auto [xr, yr] = turned(x, y);
        return {(xr - yr) * COS30, -((xr + yr) * SIN30 + z)};
    }
};

// A grid step of 1, 2 or 5 times a power of ten that gives about `lines`
// lines over `span` metres.
inline double nice_step(double span, double lines = 10) {
    double raw = std::max(span, 1e-3) / lines;
    double p = std::pow(10.0, std::floor(std::log10(raw)));
    for (double m : {1.0, 2.0, 5.0, 10.0})
        if (raw <= m * p) return m * p;
    return 10 * p;
}

}  // namespace ist::gui
