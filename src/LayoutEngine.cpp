#include "LayoutEngine.h"

#include "BSPLeaf.h"
#include "BSPSplit.h"
#include "ManagedWindow.h"

#include <algorithm>

namespace Kohiko
{

LayoutEngine::LayoutEngine()
{
}

void LayoutEngine::Apply(
    BSPNode* root,
    const Rect& area,
    const Params& params)
{
    if (!root)
        return;

    bool single = CountLeaves(root) <= 1;

    int outerGap = (single && params.smartGaps) ? 0 : params.outerGap;
    int innerGap = (single && params.smartGaps) ? 0 : params.innerGap;
    int border   = (single && params.smartBorders) ? 0 : params.borderWidth;

    Rect tilingArea = area.Shrunk(outerGap);

    Calculate(root, tilingArea, innerGap, border, area);
}

void LayoutEngine::Calculate(
    BSPNode* node,
    const Rect& area,
    int innerGap,
    int borderWidth,
    const Rect& bounds)
{
    // The slot rect: contiguous, gap-free, used for hit-testing and
    // directional neighbor search.
    if (!node->HasVisibleLeaf())
        return;
    node->SetGeometry(area);

    if (node->IsLeaf())
    {
        auto* leaf = static_cast<BSPLeaf*>(node);
        ManagedWindow* window = leaf->Window();

        if (window)
        {
            Rect content = area;
            content.width  = std::max(1, area.width  - borderWidth * 2);
            content.height = std::max(1, area.height - borderWidth * 2);

            // Defensive final clamp - see the comment on Calculate()'s
            // declaration for why this exists on top of already-
            // consistent subdivision math.
            content = content.ClampedTo(bounds, borderWidth);

            window->SetGeometry(content);
            window->SetBorderWidth(borderWidth);
        }

        return;
    }

    auto* split = static_cast<BSPSplit*>(node);

    Rect first;
    Rect second;
    if (!split->Left()->HasVisibleLeaf() || !split->Right()->HasVisibleLeaf())
    {
        Calculate(split->Left()->HasVisibleLeaf() ? split->Left() : split->Right(),
                  area, innerGap, borderWidth, bounds);
        return;
    }
    split->Subdivide(area, innerGap, first, second);

    Calculate(split->Left(),  first,  innerGap, borderWidth, bounds);
    Calculate(split->Right(), second, innerGap, borderWidth, bounds);
}

int LayoutEngine::CountLeaves(BSPNode* node) const
{
    if (!node)
        return 0;

    int count;
    if (node->IsLeaf())
    {
        auto* window = static_cast<BSPLeaf*>(node)->Window();
        count = window && !window->Hints().minimized ? 1 : 0;
    }
    else
    {
        auto* split = static_cast<BSPSplit*>(node);
        count = CountLeaves(split->Left()) + CountLeaves(split->Right());
    }
    node->SetHasVisibleLeaf(count != 0);
    return count;
}

}
