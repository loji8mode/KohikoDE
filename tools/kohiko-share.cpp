#include "ScreenCapture.h"
#include "SettingsDialogs.h"
#include "UiWindow.h"

#include <X11/Xatom.h>
#include <X11/keysym.h>

#include <cstdlib>
#include <iostream>
#include <optional>
#include <string_view>

namespace
{
using namespace Kohiko;

constexpr char usage[] =
    "Usage: kohiko-share [--fps 30|60] [--list | --monitor NAME | --window XID | --workspace N]\n"
    "With no source argument, choose a monitor, window or workspace in the picker.\n"
    "For a monitor or workspace, keep the preview on a different output.\n";

std::string KindName(CaptureSource::Kind kind)
{
    switch (kind)
    {
    case CaptureSource::Kind::Monitor: return "Monitor";
    case CaptureSource::Kind::Window: return "Window";
    case CaptureSource::Kind::Workspace: return "Workspace";
    }
    return {};
}

int Preview(ScreenCapture& capture, const CaptureSource& source, int fps)
{
    class Frame : public Widget
    {
    public:
        ScreenCapture& capture;
        std::string title;

        Frame(ScreenCapture& capture, const CaptureSource& source)
            : capture(capture), title(source.kind == CaptureSource::Kind::Workspace ? source.label :
                                     KindName(source.kind) + " · " + source.label) {}

        void Draw(UiWindow& window) override
        {
            const auto& theme = window.Theme();
            const Rect image{12, 50, std::max(1, window.Width() - 24), std::max(1, window.Height() - 62)};
            window.DrawStyled({14, 8, std::max(1, window.Width() - 182), 33}, title, theme.foreground,
                              UiWindow::TextStyle::Heading);
            window.FillRoundedRect(image, theme.surface, 8);
            if (capture.HasFrame())
                capture.Paint(window.PaintContext(), image.Shrunk(1));
            else
                window.DrawTextClipped(image.Shrunk(10), capture.Message(), theme.foreground, Label::Align::Center);
            Widget::Draw(window);
        }
    };

    UiWindow window;
    if (!window.Create("Kohiko Share", "kohiko-share", 780, 490))
        return 1;
    auto* display = window.GetDisplay();
    const unsigned long marker = 1;
    XChangeProperty(display, window.GetWindow(), XInternAtom(display, "_KOHIKO_SHARE_PREVIEW", False),
                    XA_CARDINAL, 32, PropModeReplace, reinterpret_cast<const unsigned char*>(&marker), 1);
    XSync(display, False);
    auto frame = std::make_unique<Frame>(capture, source);
    auto stop = std::make_unique<Button>();
    auto* button = stop.get();
    stop->label = "Stop sharing";
    stop->tone = Button::Tone::Danger;
    stop->onClick = [&window] { window.Quit(); };
    stop->bounds = {window.Width() - 146, 8, 134, 34};
    frame->AddChild(std::move(stop));
    window.SetResizeHandler([button](int width, int) { button->bounds.x = width - 146; });
    window.SetRoot(std::move(frame));
    window.SetEventHandler([&window](XEvent& e)
    {
        if (e.type == KeyPress && e.xkey.window == window.GetWindow() && XLookupKeysym(&e.xkey, 0) == XK_Escape)
            window.Quit();
    });

    auto tick = [&]
    {
        const auto previous = capture.Message();
        const bool hadFrame = capture.HasFrame();
        const bool current = capture.Read(window.GetWindow());
        if (current || hadFrame != capture.HasFrame() || previous != capture.Message())
            window.RequestRedraw();
    };
    tick();
    window.SetInterval(fps == 60 ? 16 : 33, tick);
    window.Run();
    capture.Stop();
    return 0;
}
}

int main(int argc, char** argv)
{
    using Kind = Kohiko::CaptureSource::Kind;
    int fps = 30;
    bool list = false;
    std::optional<Kind> kind;
    std::string_view selection;
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view arg = argv[i];
        if (arg == "--help")
        {
            std::cout << usage;
            return 0;
        }
        if (arg == "--fps" && i + 1 < argc)
        {
            const std::string_view value = argv[++i];
            if (value != "30" && value != "60")
            {
                std::cerr << usage;
                return 2;
            }
            fps = value == "30" ? 30 : 60;
        }
        else if (arg == "--list" && !kind)
            list = true;
        else if (!kind && !list && i + 1 < argc &&
                 (arg == "--monitor" || arg == "--window" || arg == "--workspace"))
        {
            kind = arg == "--monitor" ? Kind::Monitor : arg == "--window" ? Kind::Window : Kind::Workspace;
            selection = argv[++i];
        }
        else
        {
            std::cerr << usage;
            return 2;
        }
    }

    ScreenCapture capture;
    auto sources = capture.Sources();
    if (sources.empty())
    {
        std::cerr << "kohiko-share: " << capture.Message() << '\n';
        return 1;
    }
    if (list)
    {
        for (const auto& source : sources)
            std::cout << KindName(source.kind) << '\t'
                      << (source.kind == Kind::Monitor ? source.label : std::to_string(source.id))
                      << '\t' << source.label << '\n';
        return 0;
    }

    std::optional<CaptureSource> selected;
    if (kind)
    {
        for (const auto& source : sources)
            if (source.kind == *kind && (source.kind == Kind::Monitor ? source.label == selection :
                                         std::to_string(source.id) == selection))
                selected = source;
    }
    else
    {
        std::vector<SettingsChoice> choices;
        for (size_t i = 0; i < sources.size(); ++i)
        {
            const auto& source = sources[i];
            const auto detail = source.kind == Kind::Window ? "Window content only" :
                source.kind == Kind::Workspace ? "Pauses when this workspace is hidden" :
                "Entire output, including menus and popups";
            const auto title = source.kind == Kind::Workspace ? source.label :
                               KindName(source.kind) + " · " + source.label;
            choices.push_back({std::to_string(i), title, detail, "monitor", {}});
        }
        EditClipboard clipboard;
        const auto choice = PickSettingsChoice(nullptr, None, clipboard, "Choose a screen-sharing source", std::move(choices));
        if (!choice)
            return 0;
        selected = sources[std::stoul(*choice)];
    }

    if (!selected || !capture.Start(*selected))
    {
        std::cerr << "kohiko-share: the selected source is unavailable. Use --list to see current sources.\n";
        return 1;
    }
    return Preview(capture, *selected, fps);
}
