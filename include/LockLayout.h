#pragma once

#include "Types.h"

#include <algorithm>

namespace Kohiko
{
struct LockLayout
{
    Rect logo, clock, date, caption, field;

    static LockLayout Centered(const Rect& output, int logoSize, int clockHeight, int dateHeight, int captionHeight)
    {
        LockLayout layout;
        const int fieldHeight = std::min(50, std::max(1, output.height / 4));
        const int fieldWidth = std::max(1, std::min(308, output.width - 28));
        const int clockGap = clockHeight && dateHeight ? 3 : 0;
        const int captionGap = clockHeight || dateHeight ? 18 : 0;
        const int logoGap = logoSize ? 14 : 0;
        const int captionFieldGap = 8;
        const int height = logoSize + logoGap + clockHeight + clockGap + dateHeight + captionGap +
                           captionHeight + captionFieldGap + fieldHeight;
        int y = output.y + std::max(0, (output.height - height) / 2);
        layout.logo = {output.CenterX() - logoSize / 2, y, logoSize, logoSize};
        y += logoSize + logoGap;
        layout.clock = {output.x, y, output.width, clockHeight};
        y += clockHeight + clockGap;
        layout.date = {output.x, y, output.width, dateHeight};
        y += dateHeight + captionGap;
        layout.caption = {output.x, y, output.width, captionHeight};
        y += captionHeight + captionFieldGap;
        layout.field = {output.CenterX() - fieldWidth / 2, y, fieldWidth, fieldHeight};
        return layout;
    }
};
}
