#pragma once

#include <algorithm>
#include <cmath>
#include <span>

namespace Kohiko
{
struct ClockContrast
{
    unsigned ink = 0xffffff;
    bool shadow = false;

    static double Luminance(double r, double g, double b)
    {
        auto linear = [](double s) { return s <= .04045 ? s / 12.92 : std::pow((s + .055) / 1.055, 2.4); };
        return .2126 * linear(r) + .7152 * linear(g) + .0722 * linear(b);
    }

    static ClockContrast Choose(std::span<const double> samples)
    {
        if (samples.empty()) return {};
        unsigned dark = 0, light = 0;
        double black = 0, white = 0;
        for (const auto l : samples)
        {
            const double againstBlack = (l + .05) / .05, againstWhite = 1.05 / (l + .05);
            dark += againstBlack < 4.5;
            light += againstWhite < 4.5;
            black += std::min(againstBlack, 7.0);
            white += std::min(againstWhite, 7.0);
        }
        const bool darkInk = dark == light ? black > white : dark < light;
        const unsigned weak = darkInk ? dark : light;
        return {darkInk ? 0u : 0xffffffu, weak * 10 >= samples.size()};
    }
};
}
