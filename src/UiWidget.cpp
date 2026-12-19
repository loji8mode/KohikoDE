#include "UiWidget.h"
#include "UiWindow.h"

#include <algorithm>

namespace Kohiko
{

Widget* Widget::AddChild(std::unique_ptr<Widget> child)
{
    Widget* raw = child.get();
    m_children.push_back(std::move(child));
    return raw;
}

std::unique_ptr<Widget> Widget::ReleaseChild(Widget* child)
{
    for (auto it = m_children.begin(); it != m_children.end(); ++it)
    {
        if (it->get() == child)
        {
            std::unique_ptr<Widget> released = std::move(*it);
            m_children.erase(it);
            return released;
        }
    }
    return nullptr;
}

void Widget::Draw(UiWindow& window)
{
    DrawChildren(window);
}

void Widget::DrawChildren(UiWindow& window)
{
    for (auto& child : m_children)
    {
        if (child->visible)
            child->Draw(window);
    }
}

// --- Label ---------------------------------------------------------------

void Label::Draw(UiWindow& window)
{
    std::uint32_t c = color != 0 ? color : window.Theme().foreground;
    if (role == Role::Body || align != Align::Left) window.DrawTextClipped(bounds, text, c, align);
    else window.DrawStyled(bounds, text, c, role == Role::Title ? UiWindow::TextStyle::Title
        : role == Role::Heading ? UiWindow::TextStyle::Heading : UiWindow::TextStyle::Secondary);
    DrawChildren(window);
}

// --- Separator -------------------------------------------------------------

void Separator::Draw(UiWindow& window)
{
    window.FillRect(bounds, window.Theme().border);
    DrawChildren(window);
}

// --- ClickableContainer -----------------------------------------------------

void ClickableContainer::Draw(UiWindow& window)
{
    const UiTheme& theme = window.Theme();
    window.FillRoundedRect(bounds,
                           selected              ? theme.surfaceActive
                           : window.Hover(*this) ? theme.surfaceHover
                                                 : theme.surface,
                           8);
    DrawChildren(window);
}

void ClickableContainer::OnRelease(Point p)
{
    if (onClick && bounds.Contains(p))
        onClick();
}

// --- SectionHeader -----------------------------------------------------------

void SectionHeader::Draw(UiWindow& window)
{
    window.DrawStyled(bounds, text, window.Theme().foreground, UiWindow::TextStyle::Heading);
    DrawChildren(window);
}

// --- Button ------------------------------------------------------------------

void Button::Draw(UiWindow& window)
{
    const UiTheme& theme = window.Theme();

    const bool hovered = enabled && window.Hover(*this);
    unsigned bg = primary ? theme.accent : theme.surfaceHover;
    if (!enabled) bg = theme.surface;
    else if (m_pressed) bg = primary ? UiTheme::Mix(bg, theme.background, 19) : theme.surfaceActive;
    else if (hovered) bg = UiTheme::Mix(bg, theme.foreground, 13);
    if (enabled && tone == Tone::Danger && !primary) bg = UiTheme::Mix(bg, theme.danger, 16);
    if (window.Focused(*this)) window.FillRoundedRect(bounds, theme.accent, 8);
    Rect inner = window.Focused(*this) ? bounds.Shrunk(2) : bounds;
    window.FillRoundedRect(inner, bg, 7);

    const unsigned fg = !enabled ? theme.muted : primary ? theme.accentForeground
        : tone == Tone::Accent ? theme.accent : tone == Tone::Danger ? theme.danger : theme.foreground;
    if (!iconName.empty())
        window.DrawIcon({bounds.x + (bounds.width - 20) / 2, bounds.y + (bounds.height - 20) / 2, 20, 20}, iconName);
    else window.DrawTextClipped(bounds, label, fg, Label::Align::Center);
    DrawChildren(window);
}

void Button::OnPress(Point)
{
    m_pressed = true;
}

void Button::OnRelease(Point p)
{
    bool wasInside = bounds.Contains(p);
    m_pressed = false;

    if (wasInside && enabled && onClick)
        onClick();
}

// --- IconButton ------------------------------------------------------------------

void IconButton::Draw(UiWindow& window)
{
    const UiTheme& theme = window.Theme();

    std::uint32_t bg = enabled && window.Hover(*this) ? theme.surfaceHover : theme.surface;
    if (enabled && m_pressed)
        bg = theme.surfaceActive;

    window.FillRoundedRect(bounds, bg, 8);
    if (window.Focused(*this)) window.DrawBorder(bounds, theme.accent);
    if (enabled)
        window.DrawIcon(bounds.Shrunk(8), iconName);
    else
        window.DrawTextClipped(bounds, "–", theme.muted, Label::Align::Center);

    DrawChildren(window);
}

void IconButton::OnPress(Point)
{
    m_pressed = true;
}

void IconButton::OnRelease(Point p)
{
    bool wasInside = bounds.Contains(p);
    m_pressed = false;

    if (wasInside && enabled && onClick)
        onClick();
}

// --- ToggleSwitch --------------------------------------------------------------

void ToggleSwitch::Draw(UiWindow& window)
{
    const UiTheme& theme = window.Theme();

    std::uint32_t trackColor = value ? theme.accent : theme.surfaceActive;
    if (!enabled)
        trackColor = theme.surface;

    if (window.Focused(*this))
        window.DrawBorder({bounds.x - 2, bounds.y - 2, bounds.width + 4, bounds.height + 4}, theme.accent);
    window.FillRoundedRect(bounds, trackColor, bounds.height / 2);

    int knobDiameter = bounds.height - 6;
    int knobX = value ? bounds.Right() - knobDiameter - 3 : bounds.x + 3;
    Rect knob{ knobX, bounds.y + 3, knobDiameter, knobDiameter };
    window.FillRoundedRect(knob, enabled ? (value ? theme.accentForeground : theme.foreground) : theme.border,
                           knobDiameter / 2);

    DrawChildren(window);
}

void ToggleSwitch::OnRelease(Point p)
{
    if (!enabled || !bounds.Contains(p))
        return;

    value = !value;
    if (onChange)
        onChange(value);
}

// --- Slider --------------------------------------------------------------------

void Slider::Draw(UiWindow& window)
{
    const UiTheme& theme = window.Theme();

    Rect track = bounds;
    track.y = bounds.y + bounds.height / 2 - 2;
    track.height = 4;

    window.FillRoundedRect(track, theme.surfaceActive, 3);

    float fraction = maxValue > 0.0f ? std::clamp(value / maxValue, 0.0f, 1.0f) : 0.0f;
    Rect fill = track;
    fill.width = static_cast<int>(track.width * fraction);
    if (fill.width > 0)
        window.FillRoundedRect(fill, theme.accent, 3);

    int knobDiameter = std::min(13, bounds.height);
    int knobX = bounds.x + static_cast<int>((bounds.width - knobDiameter) * fraction);
    Rect knob{ knobX, bounds.y + (bounds.height - knobDiameter) / 2, knobDiameter, knobDiameter };
    window.FillRoundedRect(knob, theme.accent, knobDiameter / 2);
    if (window.Focused(*this)) window.DrawBorder(bounds, theme.accent);

    DrawChildren(window);
}

void Slider::SetFromX(int x)
{
    float fraction = bounds.width > 0
        ? std::clamp(static_cast<float>(x - bounds.x) / static_cast<float>(bounds.width), 0.0f, 1.0f)
        : 0.0f;

    value = fraction * maxValue;
    if (onChange)
        onChange(value);
}

void Slider::OnPress(Point p)
{
    SetFromX(p.x);
}

void Slider::OnMotion(Point p, bool pressed)
{
    if (pressed)
        SetFromX(p.x);
}

void Slider::OnRelease(Point p)
{
    SetFromX(p.x);
    if (onCommit)
        onCommit(value);
}

// --- IconView ------------------------------------------------------------------

void IconView::Draw(UiWindow& window)
{
    window.DrawIcon(bounds, name);
    DrawChildren(window);
}

// --- Badge -----------------------------------------------------------------------

int Badge::MeasureWidth(UiWindow& window, const std::string& text)
{
    return window.TextWidth(text) + 20;
}

void Badge::Draw(UiWindow& window)
{
    const UiTheme& theme = window.Theme();

    std::uint32_t background = theme.surfaceActive;
    std::uint32_t foreground = theme.foreground;

    switch (tone)
    {
        case Tone::Accent:  background = theme.accent;  foreground = theme.accentForeground; break;
        case Tone::Positive: background = theme.success;  foreground = theme.accentForeground; break;
        case Tone::Danger:  background = theme.danger;   foreground = theme.accentForeground; break;
        case Tone::Neutral: default: break;
    }

    window.FillRoundedRect(bounds, background, bounds.height / 2);
    window.DrawTextClipped(bounds, text, foreground, Label::Align::Center);

    DrawChildren(window);
}

// --- Card ------------------------------------------------------------------------

void Card::Draw(UiWindow& window)
{
    const UiTheme& theme = window.Theme();
    window.FillRoundedRect(bounds, theme.surface, 8);
    DrawChildren(window);
}

// --- TextField -------------------------------------------------------------------

void TextField::Draw(UiWindow& window)
{
    const UiTheme& theme = window.Theme();

    if (focused) window.FillRoundedRect(bounds, theme.accent, 8);
    window.FillRoundedRect(focused ? bounds.Shrunk(1) : bounds, theme.field, 7);

    if (!iconName.empty()) window.DrawIcon({bounds.x + 11, bounds.y + (bounds.height - 18) / 2, 18, 18}, iconName);
    Rect rect{TextStart(), bounds.y + 2, std::max(1, bounds.Right() - TextStart() - 10), bounds.height - 4};
    if (!focused)
        window.DrawTextClipped(rect, text.empty() ? placeholder : text,
                               text.empty() ? theme.muted : theme.foreground, Label::Align::Left);
    else
    {
        auto layout = editor.Measure(text, window.GetFont(), rect.x, rect.width);
        window.SetClip(rect);
        if (layout.right > layout.left)
            window.FillRect({layout.left, rect.y + 3, layout.right - layout.left, rect.height - 6},
                            theme.surfaceActive);
        window.DrawText(layout.x, rect.y + (rect.height - window.TextHeight()) / 2 + window.TextAscent(), text,
                        theme.foreground);
        window.FillRect({layout.cursor, rect.y + 4, 2, rect.height - 8}, theme.accent);
        window.ClearClip();
    }
    DrawChildren(window);
}

// --- MakePageHeader ------------------------------------------------------------

std::unique_ptr<Widget> MakePageHeader(
    const Rect& bounds,
    const std::string& title,
    const std::string& subtitle,
    std::unique_ptr<Widget> trailing,
    int trailingWidth)
{
    auto header = std::make_unique<Widget>();
    header->bounds = bounds;

    int textRight = subtitle.empty() && !trailing ? bounds.width : bounds.width - (trailing ? trailingWidth + 20 : 0);

    auto titleLabel = std::make_unique<Label>();
    titleLabel->text = title;
    titleLabel->role = Label::Role::Title;
    titleLabel->bounds = { bounds.x, bounds.y, textRight, subtitle.empty() ? bounds.height : bounds.height / 2 + 4 };
    header->AddChild(std::move(titleLabel));

    if (!subtitle.empty())
    {
        auto subtitleLabel = std::make_unique<Label>();
        subtitleLabel->text = subtitle;
        subtitleLabel->role = Label::Role::Secondary;
        subtitleLabel->color = UiTheme::Default().muted;
        subtitleLabel->bounds = { bounds.x, bounds.y + bounds.height / 2 + 2, textRight, bounds.height / 2 };
        header->AddChild(std::move(subtitleLabel));
    }

    if (trailing)
    {
        trailing->bounds = {
            bounds.Right() - trailingWidth,
            bounds.y + (bounds.height - trailing->bounds.height) / 2,
            trailingWidth,
            trailing->bounds.height > 0 ? trailing->bounds.height : bounds.height
        };
        header->AddChild(std::move(trailing));
    }

    return header;
}

// --- MakeSettingsRow -------------------------------------------------------------

Widget* MakeSettingsRow(
    Widget& parent,
    const Rect& bounds,
    const std::string& label,
    std::unique_ptr<Widget> control,
    int controlWidth)
{
    auto labelWidget = std::make_unique<Label>();
    labelWidget->text = label;
    labelWidget->bounds = { bounds.x, bounds.y, bounds.width - controlWidth - 16, bounds.height };
    parent.AddChild(std::move(labelWidget));

    int controlHeight = control->bounds.height > 0 ? control->bounds.height : bounds.height;
    control->bounds = {
        bounds.Right() - controlWidth,
        bounds.y + (bounds.height - controlHeight) / 2,
        controlWidth,
        controlHeight
    };

    return parent.AddChild(std::move(control));
}

// --- MakeDetailRow -----------------------------------------------------------------

std::unique_ptr<Widget> MakeDetailRow(
    const Rect& bounds,
    const std::string& label,
    const std::string& value,
    std::uint32_t valueColor)
{
    auto row = std::make_unique<Widget>();
    row->bounds = bounds;

    auto labelWidget = std::make_unique<Label>();
    labelWidget->text = label;
    labelWidget->color = UiTheme::Default().muted;
    labelWidget->bounds = { bounds.x, bounds.y, bounds.width / 2, bounds.height };
    row->AddChild(std::move(labelWidget));

    auto valueWidget = std::make_unique<Label>();
    valueWidget->text = value;
    valueWidget->color = valueColor;
    valueWidget->align = Label::Align::Right;
    valueWidget->bounds = { bounds.x + bounds.width / 2, bounds.y, bounds.width / 2, bounds.height };
    row->AddChild(std::move(valueWidget));

    return row;
}

}
