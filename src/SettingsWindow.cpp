#include "AppIdentity.h"
#include "OperationWorker.h"
#include "ConfigPath.h"
#include "SettingsWindow.h"
#include "NativeDialogs.h"
#include "SettingsDialogs.h"
#include "KeyboardLayoutConfig.h"
#include "SearchPaths.h"
#include "UiTheme.h"
#include "UiDrawing.h"
#include "UiWindow.h"
#include "UiIconCache.h"
#include <fstream>
#include <fcntl.h>
#include <poll.h>
#include <sys/inotify.h>
#include "WindowRule.h"

#include "Config.h"
#include "ManagementMode.h"
#include <filesystem>
#include "Process.h"
#include "Utils.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>

namespace Kohiko
{

namespace
{

constexpr int kWindowDefaultWidth  = 920;
constexpr int kWindowDefaultHeight = 680;
constexpr int kWindowMinWidth      = 560;
constexpr int kWindowMinHeight     = 420;

constexpr int kTopBarHeight     = 46;
constexpr int kBottomBarHeight  = 54;
constexpr int kRowPaddingX      = 18;
constexpr int kRowHeight = 35;
constexpr int kGroupHeaderGap   = 26;
constexpr int kWidgetWidth      = 260;
constexpr int kCheckboxSize     = 18;
constexpr int kInfoIconSize     = 16;
constexpr int kRawBlockLineH    = 20;
constexpr int kRawBlockMinLines = 4;
constexpr int kRawBlockMaxLines = 10;

// --- structured windowrule=/monitor= row editor (see LayoutAndDrawStructuredBlock()) ---

constexpr int kStructuredRowH        = 30; // one rule per row, plus a little breathing room
constexpr int kStructuredRowGap      = 6;
constexpr int kStructuredRemoveW     = 24;  // the "x" remove button, every row
constexpr int kStructuredWorkspaceW  = 56;  // narrow - just a couple of digits
constexpr int kStructuredWorkspaceLabelW = 104; // a window rule's "Workspace" cell: wide enough for its own placeholder
constexpr int kStructuredRoleW       = 250; // a window rule's window-kind role: cell
constexpr int kStructuredChoiceW     = 172; // a window rule's Horizontal/Vertical click-to-cycle buttons
constexpr int kStructuredFieldGap    = 6;
constexpr int kStructuredAddButtonW  = 140;
constexpr int kStructuredAddButtonH  = 26;

// A window rule's click-to-cycle choices, in the order they cycle
// (index 0 is always "Default" = no opinion). The order matches
// WindowRule::Horizontal/Vertical/Mode exactly, so a draft's index IS
// the enum value.
const std::array<const char*, 3> kHorizontalLabels = {"Default", "Left", "Right"};
const std::array<const char*, 3> kVerticalLabels   = {"Default", "Top", "Bottom"};
const std::array<const char*, 4> kModeLabels       = {"Default", "Tiled", "Floating", "Fullscreen"};

unsigned long ParseColorLiteral(
    const std::string& text,
    unsigned long fallback)
{
    if (text.size() < 3 || text[0] != '0' || (text[1] != 'x' && text[1] != 'X'))
        return fallback;

    for (std::size_t i = 2; i < text.size(); ++i)
    {
        if (!std::isxdigit(static_cast<unsigned char>(text[i])))
            return fallback;
    }

    return std::strtoul(text.c_str(), nullptr, 0);
}

unsigned long BlendPixels(
    unsigned long a,
    unsigned long b,
    float t)
{
    auto channel = [&](int shift) -> unsigned long
    {
        int ca = static_cast<int>((a >> shift) & 0xff);
        int cb = static_cast<int>((b >> shift) & 0xff);
        int result = ca + static_cast<int>((static_cast<float>(cb - ca)) * t);
        result = std::clamp(result, 0, 255);
        return static_cast<unsigned long>(result) << shift;
    };

    return channel(16) | channel(8) | channel(0);
}

bool ContainsCaseInsensitive(
    const std::string& haystack,
    const std::string& needleLower)
{
    if (needleLower.empty())
        return true;

    return Utils::Lower(haystack).find(needleLower) != std::string::npos;
}

}

SettingsWindow::SettingsWindow()
    : m_settingsWorker(std::make_unique<OperationWorker>())
{
}

SettingsWindow::~SettingsWindow()
{
    if (!m_display)
        return;

    m_settingsWorker.reset();
    m_settingsIcons.reset();
    if (m_xic)
        XDestroyIC(m_xic);

    if (m_xim)
        XCloseIM(m_xim);

    if (m_xftDraw)
        XftDrawDestroy(m_xftDraw);

    m_titleFont.Unload();
    m_font.Unload();
    m_boldFont.Unload();

    if (m_frame) XFreePixmap(m_display, m_frame);
    if (m_gc)
        XFreeGC(m_display, m_gc);

    if (m_window)
        XDestroyWindow(m_display, m_window);

    XCloseDisplay(m_display);
}

// --- setup --------------------------------------------------------------------

void SettingsWindow::ConfigureTheme(const Config& config)
{
    auto theme = UiTheme::From(config);
    m_backgroundPixel = theme.background;
    m_foregroundPixel = theme.foreground;
    m_accentPixel = theme.accent;
    m_fieldPixel = theme.field;
    m_accentTextPixel = theme.accentForeground;
    m_errorPixel = theme.danger;
    m_borderPixel = theme.border;
    m_panelPixel = theme.surface;
    m_mutedPixel = theme.muted;

    m_font.Load(m_display, m_screen, NativeFont(config, 14));
    m_boldFont.Load(m_display, m_screen, NativeFont(config, 14, "semibold"));
    m_titleFont.Load(m_display, m_screen, NativeFont(config, 21, "bold"));
    if (m_settingsIcons)
        m_settingsIcons->Invalidate();
    if (m_window)
        XSetWindowBackground(m_display, m_window, m_backgroundPixel);
}

bool SettingsWindow::Initialize()
{
    m_display = XOpenDisplay(nullptr);

    if (!m_display)
    {
        std::fprintf(stderr, "kohiko-settings: could not open X display (is DISPLAY set?)\n");
        return false;
    }

    m_screen = DefaultScreen(m_display);

    m_configPath = Kohiko::ConfigPath();

    Config config;

    std::error_code error;
    if (std::filesystem::exists(m_configPath, error) || error)
    {
        if (!config.Load(m_configPath) || !m_writer.Load(m_configPath))
        {
            std::fprintf(stderr, "kohiko-settings: could not read %s\n", m_configPath.c_str());
            return false;
        }
    }

    BuildFields();
    BuildWorkspaceFields();
    BuildRawBlocks();
    m_xkbRules = ReadKeyboardRules(m_display).rules;

    CreateWindow();

    m_gc = XCreateGC(m_display, m_window, 0, nullptr);
    m_settingsIcons = std::make_unique<UiIconCache>(m_display, DefaultVisual(m_display, m_screen),
                                                   DefaultColormap(m_display, m_screen), m_window);

    ConfigureTheme(config);

    m_xftDraw = XftDrawCreate(
        m_display, m_window,
        DefaultVisual(m_display, m_screen),
        DefaultColormap(m_display, m_screen));

    // Same reasoning as Notepad's own XIM/XIC setup - Xutf8LookupString
    // needs it for dead-key/compose sequences and non-ASCII input to
    // work at all in the search box and every text field.
    m_xim = XOpenIM(m_display, nullptr, nullptr, nullptr);

    if (m_xim)
    {
        m_xic = XCreateIC(
            m_xim,
            XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
            XNClientWindow, m_window,
            XNFocusWindow, m_window,
            nullptr);
    }

    XMapWindow(m_display, m_window);
    m_running = true;

    return true;
}

void SettingsWindow::CreateWindow()
{
    m_geometry = Rect{0, 0, kWindowDefaultWidth, kWindowDefaultHeight};

    XSetWindowAttributes attrs{};
    attrs.background_pixel = m_backgroundPixel;
    attrs.event_mask =
        ExposureMask | KeyPressMask | ButtonPressMask | Button1MotionMask | StructureNotifyMask | FocusChangeMask;

    m_window = XCreateWindow(
        m_display,
        RootWindow(m_display, m_screen),
        m_geometry.x, m_geometry.y,
        static_cast<unsigned int>(m_geometry.width),
        static_cast<unsigned int>(m_geometry.height),
        0,
        DefaultDepth(m_display, m_screen),
        InputOutput,
        DefaultVisual(m_display, m_screen),
        CWBackPixel | CWEventMask,
        &attrs);

    SetWmProperties();
}

void SettingsWindow::SetWmProperties()
{
    // A completely ordinary top-level client window - deliberately
    // NOT override-redirect (unlike every window Kohiko draws for
    // itself) so Kohiko (or any other WM) tiles/manages this exactly
    // like any other application. See this class's own header
    // comment.
    SetWindowIconFromName(m_display, m_window, "kohiko-settings");

    XClassHint classHint;
    classHint.res_name = const_cast<char*>("kohiko-settings");
    classHint.res_class = const_cast<char*>("kohiko-settings");
    XSetClassHint(m_display, m_window, &classHint);

    XStoreName(m_display, m_window, "Kohiko Settings");

    Atom netWmName = XInternAtom(m_display, "_NET_WM_NAME", False);
    Atom utf8String = XInternAtom(m_display, "UTF8_STRING", False);
    const char* title = "Kohiko Settings";
    XChangeProperty(
        m_display, m_window, netWmName, utf8String, 8,
        PropModeReplace,
        reinterpret_cast<const unsigned char*>(title),
        static_cast<int>(std::strlen(title)));

    XSizeHints sizeHints{};
    sizeHints.flags = PMinSize | PSize;
    sizeHints.min_width = kWindowMinWidth;
    sizeHints.min_height = kWindowMinHeight;
    sizeHints.width = kWindowDefaultWidth;
    sizeHints.height = kWindowDefaultHeight;
    XSetWMNormalHints(m_display, m_window, &sizeHints);

    m_wmDeleteWindow = XInternAtom(m_display, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(m_display, m_window, &m_wmDeleteWindow, 1);
}

std::string SettingsWindow::HumanizeKey(
    const std::string& key)
{
    if (key == "bar.active") return "Accent color";
    if (key == "bar.background") return "Background color";
    if (key == "bar.foreground") return "Text color";
    if (key == "general.font") return "Desktop font";
    if (key == "ui.font") return "Interface font";
    if (key == "launcher.file_search") return "Search files and folders";
    if (key == "bar.show_cpu") return "CPU utilization";
    if (key == "bar.show_cpu_temperature") return "CPU temperature";
    if (key == "bar.show_keyboard_layout") return "Keyboard layout indicator";
    if (key == "keyboard.layout_toggle") return "Layout switching";
    if (key == "mouse.swap") return "Move or swap window";
    if (key == "mouse.resize") return "Resize window";
    if (key == "notifications.enabled") return "Desktop notifications";
    if (key == "notifications.timeout_ms") return "Timeout override (ms)";
    // "lockscreen.show_clock" -> "Show clock" - drop the namespace
    // prefix (everything through the last '.' before the final
    // segment - or, for something like "auto_start_programs" with no
    // '.' at all, the whole key), turn '_' into spaces, capitalize
    // the first letter. Good enough for every key this schema
    // actually has; not meant as a general-purpose prettifier.
    std::size_t lastDot = key.find_last_of('.');
    std::string tail = (lastDot == std::string::npos) ? key : key.substr(lastDot + 1);

    std::string result;
    result.reserve(tail.size());

    for (char c : tail)
        result += (c == '_') ? ' ' : c;

    if (!result.empty())
        result[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(result[0])));

    return result;
}

void SettingsWindow::BuildFields()
{
    Config config;
    config.Load(m_configPath);

    // Fixed preferred sidebar order, extended automatically with any
    // ConfigSchema category this list doesn't already know about (see
    // this loop's tail) so a future schema addition never silently
    // fails to show up just because SettingsWindow.cpp wasn't updated
    // in lockstep.
    static const std::vector<std::pair<std::string, bool>> kOrder = {
        {"General", false},     {"Default Applications", false},
        {"Appearance", false},  {"Launcher & Search", false},
             {"Bar", false},
        {"Input", true},        {"Monitors", true},
        {"Workspaces", false},  {"Startup", false},
        {"Window Rules", true}, {"Power", false},
        {"Notepad", false},     {"Scratchpad", false},
        {"Developer", true},    {"Lock Screen", false},
    };

    for (const auto& [name, hasRawBlock] : kOrder)
        m_categories.push_back({name, hasRawBlock});

    for (const std::string& schemaCategory : ConfigSchema::Categories())
    {
        bool known = std::any_of(
            m_categories.begin(), m_categories.end(),
            [&](const Category& c) { return c.name == schemaCategory; });

        if (!known)
            m_categories.push_back({schemaCategory, false});
    }

    for (const ConfigOption& option : ConfigSchema::All())
    {
        Field field;
        field.option = &option;

        if (option.key == ModeKey)
            field.loadedValue = ModeName(ReadMode(config));
        else if (option.type == ConfigValueType::Boolean)
        {
            bool defaultBool = (option.defaultValue == "true");
            field.loadedValue = config.GetBool(option.key, defaultBool) ? "true" : "false";
        }
        else
        {
            field.loadedValue = config.GetString(option.key, option.defaultValue);
        }

        field.currentValue = field.loadedValue;
        m_fields.push_back(std::move(field));
    }
}

void SettingsWindow::BuildWorkspaceFields()
{
    for (auto& workspace : m_workspaceFields)
        if (m_focusedField == &workspace)
        {
            ClearFocus();
            break;
        }
    m_workspaceFields.clear();
    m_workspaceOptionStorage.clear();

    int count = 0;

    for (const Field& field : m_fields)
    {
        if (field.option->key == "workspace.count")
        {
            try { count = std::stoi(field.currentValue); }
            catch (...) { count = 0; }

            break;
        }
    }

    count = std::clamp(count, 0, 64); // sanity ceiling - see workspace.count's own description

    Config config;
    config.Load(m_configPath);

    m_workspaceOptionStorage.reserve(static_cast<std::size_t>(count));

    for (int n = 1; n <= count; ++n)
    {
        ConfigOption option;
        option.category = "Startup";
        option.group = "Launch on a workspace";
        option.key = "workspace" + std::to_string(n);
        option.type = ConfigValueType::String;
        option.defaultValue = "";
        option.description =
            "Space-separated programs launched once per login session, like "
            "the list above, whose window then opens on workspace " +
            std::to_string(n) + " (once it actually shows up - however long "
            "that takes). A Window Rule for the same application takes "
            "precedence over this. If a program is also in the list above "
            "or has its own ~/.config/autostart entry, it is started only "
            "once, here. Leave empty to launch nothing on this workspace.";

        m_workspaceOptionStorage.push_back(std::move(option));
    }

    for (const ConfigOption& option : m_workspaceOptionStorage)
    {
        Field field;
        field.option = &option;
        field.loadedValue = config.GetString(option.key, "");
        field.currentValue = field.loadedValue;
        m_workspaceFields.push_back(std::move(field));
    }
}

void SettingsWindow::BuildRawBlocks()
{
    struct Spec
    {
        const char* id;
        const char* category;
        const char* title;
        const char* prefix;
        const char* help;
        RawBlockPanel::Kind kind;
    };

    static const Spec kSpecs[] =
    {
        {
            "windowrule", "Window Rules", "Window rules", "windowrule=",
            "Manual moves never edit these rules. One rule per row: the "
            "application (its WM_CLASS, matched exactly - press Super+Shift+W "
            "on a window to fill one in), then any of Workspace, Horizontal "
            "(Left/Right), Vertical (Top/Bottom) and Mode (Tiled/Floating/"
            "Fullscreen); Default means \"no opinion\" for that choice. "
            "Position moves a newly opened window toward that edge of the "
            "layout (or of the screen, if floating). Role and Type "
            "(a window's WM_WINDOW_ROLE and window type) narrow a rule to "
            "one KIND of an application's windows - a browser and its "
            "Picture-in-Picture overlay share a class but not a role, so "
            "give each its own row; leave both empty for a rule about "
            "every window of the application. instance:/title: narrow "
            "a rule too. The more specific rule wins each choice it makes; "
            "a choice it leaves at Default falls back to the less specific "
            "rule, and a rule whose role/type a window doesn't have never "
            "applies to it. Rules apply to windows opened afterwards, "
            "and only changing them here, in the Super+Shift+W dialog or "
            "in kohiko.conf ever changes one.",
            RawBlockPanel::Kind::WindowRule
        },
        {
            "monitor", "Monitors", "Monitor rules", "monitor=",
            "One rule per row: pins a specific output to always start on a "
            "given workspace. Run `kohikoctl monitors` (with Kohiko running) "
            "to see your output names.",
            RawBlockPanel::Kind::Monitor
        },
        {
            "bind", "Input", "Keybindings", "bind=",
            "<MODS+KEY> <command> [args] per line. See the README's \"Default "
            "keybindings\" section for the full command list.",
            RawBlockPanel::Kind::RawText
        },
        {
            "exec", "Developer", "Named commands", "exec.",
            "<name>=<command> per line - referenced elsewhere as `exec <name>` "
            "(a bind= line, or `kohikoctl dispatch exec <name>`). \"terminal\" "
            "and \"browser\" are used by Kohiko's default keybindings.",
            RawBlockPanel::Kind::RawText
        },
        {
            "startup", "Startup", "Advanced startup entries", "autostart.entry=",
            "Each entry describes one application or custom command for the next session.",
            RawBlockPanel::Kind::RawText
        },
        {
            "wallpapermonitor", "Wallpaper", "Per-monitor wallpapers", "wallpaper.monitor=",
            "One rule per row: <output name>,path=<file>,mode=<fill|fit|center|"
            "stretch> (mode= is optional - falls back to the Mode setting "
            "above). Run `kohikoctl monitors` to see your output names. A "
            "matching per-workspace rule below always wins over one of these.",
            RawBlockPanel::Kind::RawText
        },
        {
            "wallpaperworkspace", "Wallpaper", "Per-workspace wallpapers", "wallpaper.workspace=",
            "One rule per row: <workspace number>,path=<file>,mode=<fill|fit|"
            "center|stretch> (mode= is optional). Wins over a per-monitor rule "
            "above wherever both could apply to the same screen at once.",
            RawBlockPanel::Kind::RawText
        },
    };

    for (const Spec& spec : kSpecs)
    {
        RawBlockPanel panel;
        panel.id = spec.id;
        panel.category = spec.category;
        panel.title = spec.title;
        panel.prefix = spec.prefix;
        panel.helpText = spec.help;
        panel.kind = spec.kind;
        panel.loadedLines = m_writer.GetRawBlock(spec.prefix);
        panel.lines = panel.loadedLines;
        panel.lineErrors.assign(panel.lines.size(), "");

        for (std::size_t i = 0; i < panel.lines.size(); ++i)
            ValidateRawBlockLine(panel, panel.lines[i], panel.lineErrors[i]);

        m_rawBlocks.push_back(std::move(panel));
    }
}

}

namespace Kohiko
{

// --- event loop -----------------------------------------------------------------

void SettingsWindow::Run()
{
    UiWindow::ScopedModalParent modalParent(m_window, [this](const XEvent& ev)
    {
        if (ev.type == Expose)
        {
            if (ev.xexpose.count == 0)
            {
                if (m_frame && m_gc)
                {
                    XSetClipMask(m_display, m_gc, None);
                    XCopyArea(m_display, m_frame, m_window, m_gc, 0, 0,
                              m_geometry.width, m_geometry.height, 0, 0);
                    XFlush(m_display);
                }
                else
                {
                    Redraw();
                }
            }
        }
        else if (ev.type == ConfigureNotify)
        {
            if (ev.xconfigure.width != m_geometry.width || ev.xconfigure.height != m_geometry.height)
            {
                if (m_frame) XFreePixmap(m_display, m_frame);
                m_frame = 0;
                m_geometry.width = ev.xconfigure.width;
                m_geometry.height = ev.xconfigure.height;
                Redraw();
            }
        }
    });
    Redraw();
    int fd = -1;
    auto cache = SearchPaths::Cache();
    auto appsPath = NotificationAppsPath();
    std::filesystem::path watched;
    while (m_running)
    {
        const bool searchPage = m_categories[m_selectedCategory].name == "Launcher & Search" &&
                                m_searchText.empty() && FileSearchEnabled();
        const bool notificationPage = NotificationsVisible() && !appsPath.empty();
        const auto next = searchPage ? cache : notificationPage ? appsPath.parent_path() : std::filesystem::path{};
        if (watched != next)
        {
            if (fd >= 0) close(fd);
            fd = -1;
            watched = next;
            if (!watched.empty())
            {
                std::error_code ec;
                if (notificationPage) std::filesystem::create_directories(watched, ec);
                fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
                if (fd >= 0 && inotify_add_watch(fd, watched.c_str(), IN_MOVED_TO) < 0)
                {
                    close(fd);
                    fd = -1;
                }
            }
        }
        if (!XPending(m_display))
        {
            pollfd fds[] = {{ConnectionNumber(m_display), POLLIN, 0}, {fd, POLLIN, 0}, {m_settingsWorker->Fd(), POLLIN, 0}};
            if (poll(fds, 3, -1) < 0) continue;
            if (fds[2].revents & POLLIN) m_settingsWorker->Dispatch();
            if (fds[1].revents)
            {
                alignas(inotify_event) char buf[4096];
                bool changed = false;
                ssize_t n;
                while ((n = read(fd, buf, sizeof(buf))) > 0)
                    for (ssize_t i = 0; i < n;)
                    {
                        auto e = reinterpret_cast<inotify_event*>(buf + i);
                        if (e->len && (searchPage ? !std::strcmp(e->name, "status") :
                                                        appsPath.filename() == e->name)) changed = true;
                        i += sizeof(*e) + e->len;
                    }
                if (changed)
                {
                    if (searchPage) m_locations = SearchPaths::Volumes();
                    if (notificationPage) m_notificationApps = ReadNotificationApps();
                    Redraw();
                }
            }
            if (!XPending(m_display)) continue;
        }
        XEvent event;
        XNextEvent(m_display, &event);
        HandleEvent(event);
    }
    if (fd >= 0) close(fd);
}

void SettingsWindow::HandleEvent(
    const XEvent& event)
{
    std::string paste;
    if (m_clip.Handle(event, m_window, paste))
    {
        if (!paste.empty())
        {
            EditValue({NoSymbol, paste}, {}, true);
            Redraw();
        }
        return;
    }
    switch (event.type)
    {
    case FocusIn:
        if (m_xic) XSetICFocus(m_xic);
        break;
    case FocusOut:
        if (m_xic) XUnsetICFocus(m_xic);
        m_clip.Cancel();
        break;
    case MotionNotify:
        if (m_selecting && (event.xmotion.state & Button1Mask))
        {
            m_edit.PointAt(m_value, m_font, event.xmotion.x - m_start, true);
            if (m_searchFocused) m_searchCaret = m_edit.caret;
            if (m_focusedField) m_fieldCaret = m_edit.caret;
            if (m_focusedRawBlock) m_focusedRawBlock->caretCol = m_edit.caret;
            Redraw();
        }
        break;
    case Expose:

        if (event.xexpose.count == 0) Redraw();

        break;

    case ConfigureNotify:

        if (event.xconfigure.width != m_geometry.width || event.xconfigure.height != m_geometry.height)
        {
            if (m_frame) XFreePixmap(m_display, m_frame);
            m_frame = 0;
            m_geometry.width = event.xconfigure.width;
            m_geometry.height = event.xconfigure.height;
            Redraw();
        }

        break;

    case KeyPress:
        HandleKeyPress(event.xkey);
        break;

    case ButtonPress:
        m_selecting = false;
        HandleButtonPress(event.xbutton);
        if (event.xbutton.button == Button1 && (m_focusedField || m_focusedRawBlock || m_searchFocused))
            m_selecting = true;
        break;

    case ClientMessage:

        if (static_cast<Atom>(event.xclient.data.l[0]) == m_wmDeleteWindow) m_running = false;

        break;

    default:
        break;
    }
}

std::vector<Rect> SettingsWindow::KeyboardActions() const
{
    std::vector<Rect> actions;
    for (const auto& action : m_interactiveActions) actions.push_back(action.rect);
    if (!m_searchText.empty()) return actions;
    const auto& category = m_categories[m_selectedCategory].name;
    if (category == "General") return {m_generalAdvancedRect};
    if (category == "Notifications")
    {
        std::vector<Rect> actions{m_notificationPreview, m_notificationRestore};
        for (const auto& hit : m_notificationHits) actions.push_back(hit.rect);
        return actions;
    }
    if (category != "Launcher & Search") return actions;
    actions.push_back(m_addFolder);
    if (FileSearchEnabled()) actions.push_back(m_rebuild);
    for (const auto& location : m_locationActions) actions.push_back(location.rect);
    actions.push_back(m_addExclusion);
    actions.push_back(m_searchAdvancedRect);
    return actions;
}

void SettingsWindow::HandleKeyPress(
    const XKeyEvent& event)
{
    auto key = EditKey::Lookup(m_xic, event);
    auto keysym = key.sym;
    if ((event.state & ControlMask) && keysym == XK_s)
    {
        if (DefaultsVisible())
            SaveDefaults();
        else
            Save();
        return;
    }
    if ((event.state & ControlMask) && keysym == XK_f)
    {
        ClearFocus();
        m_searchFocused = true;
        m_edit.caret = m_searchCaret = m_searchText.size();
        Redraw();
        return;
    }
    if ((event.state & ControlMask) && (keysym == XK_Page_Up || keysym == XK_Page_Down))
    {
        int next =
            std::clamp(m_selectedCategory + (keysym == XK_Page_Up ? -1 : 1), 0, int(m_categories.size()) - 1);
        XButtonEvent click{};
        click.x = 4;
        click.y = m_categoryRects[next].y + 4;
        click.button = Button1;
        HandleButtonPress(click);
        return;
    }
    if (keysym == XK_Escape && DefaultsVisible() && m_expandedHandler >= 0)
    {
        m_expandedHandler = -1;
        Redraw();
        return;
    }
    const auto actions = KeyboardActions();
    if ((keysym == XK_Return || keysym == XK_KP_Enter || keysym == XK_space) &&
        m_focusedAction >= 0 && m_focusedAction < int(actions.size()))
    {
        Rect target = actions[m_focusedAction];
        XButtonEvent click{};
        click.x = target.x + target.width / 2;
        click.y = target.y + target.height / 2;
        click.button = Button1;
        HandleButtonPress(click);
        return;
    }
    if (keysym == XK_Tab || keysym == XK_ISO_Left_Tab)
    {
        auto fields = VisibleFields();
        auto blocks = VisibleRawBlocks();
        bool back = event.state & ShiftMask;
        auto it = std::find(fields.begin(), fields.end(), m_focusedField);
        if (m_focusedRawBlock && m_focusedRawBlock->kind != RawBlockPanel::Kind::RawText &&
            !m_focusedRawBlock->lines.empty())
        {
            MoveStructuredFocus(*m_focusedRawBlock, back ? -1 : 1);
            m_edit.Reset();
        }
        else
        {
            int actionStart = 1 + int(fields.size() + blocks.size());
            int count = actionStart + int(actions.size());
            int index = m_focusedAction >= 0 && m_focusedAction < int(actions.size())
                        ? actionStart + m_focusedAction
                        : m_searchFocused ? 0
                        : it != fields.end() ? 1 + int(it - fields.begin())
                        : m_focusedRawBlock
                            ? 1 + int(fields.size()) +
                                  int(std::find(blocks.begin(), blocks.end(), m_focusedRawBlock) - blocks.begin())
                        : back ? 0
                               : -1;
            index = (index + count + (back ? -1 : 1)) % count;
            ClearFocus();
            if (!index)
            {
                m_searchFocused = true;
                m_searchCaret = m_searchText.size();
            }
            else if (index <= int(fields.size()))
            {
                auto field = fields[index - 1];
                FocusField(field, true);
                auto rect = field->widgetRect;
                if (rect.y < m_contentRect.y)
                    m_scrollOffset = std::max(0, m_scrollOffset + rect.y - m_contentRect.y - 4);
                if (rect.Bottom() > m_contentRect.Bottom())
                    m_scrollOffset += rect.Bottom() - m_contentRect.Bottom() + 4;
            }
            else if (index < actionStart)
                FocusRawBlock(blocks[index - fields.size() - 1]);
            else
            {
                m_focusedAction = index - actionStart;
                auto rect = actions[m_focusedAction];
                if (rect.y < m_contentRect.y)
                    m_scrollOffset = std::max(0, m_scrollOffset + rect.y - m_contentRect.y - 4);
                if (rect.Bottom() > m_contentRect.Bottom())
                    m_scrollOffset += rect.Bottom() - m_contentRect.Bottom() + 4;
            }
        }
    }
    else if (keysym == XK_Escape)
    {
        if (m_searchFocused)
        {
            m_searchText.clear();
            m_searchCaret = 0;
            m_scrollOffset = 0;
        }
        ClearFocus();
    }
    else if (m_focusedField && IsInteractiveField(*m_focusedField))
    {
        if (keysym == XK_space || keysym == XK_Return || keysym == XK_KP_Enter)
            EditInteractiveField(*m_focusedField);
    }
    else if (m_focusedField && (m_focusedField->option->type == ConfigValueType::Boolean ||
                                m_focusedField->option->type == ConfigValueType::Enum))
    {
        if (keysym == XK_space || keysym == XK_Return)
        {
            if (m_focusedField->option->type == ConfigValueType::Boolean)
                ToggleBoolField(*m_focusedField);
            else
                CycleEnumField(*m_focusedField);
        }
    }
    else if (keysym == XK_Return || keysym == XK_KP_Enter)
    {
        if (m_focusedRawBlock)
        {
            if (m_focusedRawBlock->kind == RawBlockPanel::Kind::RawText)
                HandleRawBlockKey(event, keysym, {});
            else
                HandleStructuredBlockKey(event, keysym, {});
            m_edit.Reset();
        }
        else
        {
            if (m_focusedField && m_focusedField->option->key == "workspace.count")
                BuildWorkspaceFields();
            else if (m_focusedField && m_focusedField->option->type == ConfigValueType::Color)
                ChooseColor(*m_focusedField);
            ClearFocus();
        }
    }
    else
        EditValue(key, event);
    Redraw();
}

void SettingsWindow::EditValue(const EditKey& key, const XKeyEvent& event, bool pasted)
{
    auto edit = [&](std::string& value, size_t& pos, bool token = false)
    {
        if (m_edit.caret != pos) m_edit.Reset(pos);
        auto input = key;
        if (token)
            std::erase_if(
                input.text, [&](unsigned char c)
                { return std::isspace(c) || (m_focusedCell == StructuredCell::Workspace && !std::isdigit(c)); });
        if (pasted)
        {
            if (!input.text.empty()) m_edit.Insert(value, input.text);
        }
        else
            m_edit.Key(value, input, event, m_clip);
        pos = m_edit.caret;
    };
    if (m_searchFocused)
    {
        edit(m_searchText, m_searchCaret);
        m_scrollOffset = 0;
    }
    else if (m_focusedField)
    {
        auto type = m_focusedField->option->type;
        if (type == ConfigValueType::Boolean || type == ConfigValueType::Enum) return;
        edit(m_focusedField->currentValue, m_fieldCaret);
        ValidateField(*m_focusedField);
    }
    else if (m_focusedRawBlock)
    {
        auto& p = *m_focusedRawBlock;
        if (p.caretRow >= p.lines.size()) return;
        if (p.kind == RawBlockPanel::Kind::RawText)
        {
            auto& line = p.lines[p.caretRow];
            if (key.sym == XK_Up || key.sym == XK_Down ||
                (m_edit.anchor == m_edit.caret &&
                 ((!p.caretCol && (key.sym == XK_BackSpace || key.sym == XK_Left)) ||
                  (p.caretCol == line.size() && (key.sym == XK_Delete || key.sym == XK_Right)))))
            {
                HandleRawBlockKey(event, key.sym, {});
                m_edit.Reset(p.caretCol);
                return;
            }
            edit(line, p.caretCol);
        }
        else
        {
            auto value = StructuredCellText(p, p.caretRow, m_focusedCell);
            edit(value, p.caretCol, true);
            SetStructuredCellText(p, p.caretRow, m_focusedCell, value);
        }
        p.lineErrors.resize(p.lines.size());
        ValidateRawBlockLine(p, p.lines[p.caretRow], p.lineErrors[p.caretRow]);
    }
}

void SettingsWindow::ChooseColor(Field& field)
{
    if (auto value = PickColor(m_display, m_window, m_clip, ParseColorLiteral(field.currentValue, m_accentPixel)))
    {
        field.currentValue = *value;
        ValidateField(field);
    }
}

void SettingsWindow::HandleButtonPress(
    const XButtonEvent& event)
{
    Point click{event.x, event.y};

    if (event.button == Button4) { HandleScroll(-1); return; }
    if (event.button == Button5) { HandleScroll(1);  return; }

    if (event.button != Button1)
        return;

    // Sidebar
    for (std::size_t i = 0; i < m_categoryRects.size(); ++i)
    {
        if (m_categoryRects[i].Contains(click))
        {
            m_selectedCategory = static_cast<int>(i);
            m_searchText.clear();
            m_searchCaret = 0;
            m_expandedHandler = -1;
            m_statusMessage.clear();
            if (DefaultsVisible()) LoadDefaults();
            if (NotificationsVisible()) LoadNotificationSettings();
            if (m_categories[i].name == "Launcher & Search" && FileSearchEnabled()) m_locations = SearchPaths::Volumes();
            m_scrollOffset = 0;
            ClearFocus();
            Redraw();
            return;
        }
    }

    // Search box
    if (m_searchRect.Contains(click))
    {
        if (!m_searchFocused) ClearFocus();
        m_searchFocused = true;
        m_edit.PointAt(m_searchText, m_font, click.x - m_searchRect.x - 32, false);
        m_searchCaret = m_edit.caret;
        Redraw();
        return;
    }

    if (DefaultsVisible())
    {
        if (m_saveButtonRect.Contains(click)) { SaveDefaults(); return; }
        if (m_resetButtonRect.Contains(click))
        {
            m_selectedHandlers.clear();
            LoadDefaults();
            m_expandedHandler = -1;
            ShowStatus("Reloaded application preferences.");
            return;
        }
        if (!m_contentRect.Contains(click)) return;
        for (auto hit : m_appHits)
        {
            if (!hit.rect.Contains(click)) continue;
            if (hit.option < 0)
                m_expandedHandler = m_expandedHandler == hit.row ? -1 : hit.row;
            else
            {
                m_selectedHandlers[hit.row] = m_defaults[hit.row].handlers[hit.option].id;
                m_expandedHandler = -1;
                m_statusMessage = "Click Save to apply your choice.";
            }
            ClearFocus();
            Redraw();
            return;
        }
        return;
    }

    if (NotificationsVisible() && m_contentRect.Contains(click) && HandleNotificationSettingsClick(click))
        return;

    if (m_contentRect.Contains(click) && m_searchText.empty() && m_categories[m_selectedCategory].name == "Launcher & Search")
    {
        if (m_rebuild.Contains(click))
        {
            if (!FileSearchEnabled()) return;
            ShowStatus(ReloadRunningKohiko("reloadlauncher")
                           ? "Rebuild requested for saved locations."
                           : "Could not reach Kohiko.");
            return;
        }
        if (m_searchAdvancedRect.Contains(click))
        {
            m_searchAdvanced = !m_searchAdvanced;
            ClearFocus();
            Redraw();
            return;
        }
        if (m_addFolder.Contains(click) || m_addExclusion.Contains(click))
        {
            ClearFocus();
            const std::string key = m_addFolder.Contains(click) ? "launcher.search_directories"
                                                               : "launcher.excluded_directories";
            if (auto path = PickFolder(m_display, m_window, m_clip, m_locations))
            {
                auto paths = LocationPaths(key);
                if (std::find(paths.begin(), paths.end(), *path) == paths.end()) paths.push_back(*path);
                SetLocationPaths(key, paths);
                m_statusMessage.clear();
            }
            Redraw();
            return;
        }
        for (const auto& action : m_locationActions)
        {
            if (!action.rect.Contains(click)) continue;
            auto paths = LocationPaths(action.key);
            if (!std::erase(paths, action.path) && action.key == "launcher.disabled_volumes")
                paths.push_back(action.path);
            SetLocationPaths(action.key, paths);
            if (action.key == "launcher.search_directories")
            {
                auto disabled = LocationPaths("launcher.disabled_volumes");
                std::erase(disabled, action.path);
                SetLocationPaths("launcher.disabled_volumes", disabled);
            }
            ClearFocus();
            m_statusMessage.clear();
            Redraw();
            return;
        }
    }
    if (m_searchText.empty() && m_categories[m_selectedCategory].name == "General"
        && m_contentRect.Contains(click) && m_generalAdvancedRect.Contains(click))
    {
        m_generalAdvanced = !m_generalAdvanced;
        ClearFocus();
        Redraw();
        return;
    }
    // Bottom bar buttons
    if (m_saveButtonRect.Contains(click))  { Save();  return; }
    if (m_resetButtonRect.Contains(click)) { ResetVisibleToDefault(); return; }

    if (!m_contentRect.Contains(click))
        return;

    for (const auto& action : m_interactiveActions)
        if (m_contentRect.Contains(click) && action.rect.Contains(click))
        {
            auto execute = action.use;
            ClearFocus();
            execute();
            Redraw();
            return;
        }

    for (Field* field : VisibleFields())
    {
        if (field->infoIconRect.Contains(click))
        {
            field->infoExpanded = !field->infoExpanded;
            Redraw();
            return;
        }

        if (field->widgetRect.Contains(click))
        {
            m_searchFocused = false;

            if (IsInteractiveField(*field))
            {
                EditInteractiveField(*field);
                Redraw();
                return;
            }

            switch (field->option->type)
            {
                case ConfigValueType::Boolean:
                    ToggleBoolField(*field);
                    ClearFocus();
                    break;

                case ConfigValueType::Enum:
                    if (field->option->key == ModeKey)
                        field->currentValue =
                            click.x < field->widgetRect.x + field->widgetRect.width / 2 ? "Rules" : "Adaptive";
                    else
                        CycleEnumField(*field);
                    ClearFocus();
                    break;

                default:
                    if (field->option->type == ConfigValueType::Color && click.x < field->widgetRect.x + 26)
                    {
                        ClearFocus();
                        ChooseColor(*field);
                    }
                    else
                        FocusFieldAtClick(field, click);
                    break;
            }

            Redraw();
            return;
        }
    }

    for (RawBlockPanel* panel : VisibleRawBlocks())
    {
        if (panel->kind != RawBlockPanel::Kind::RawText)
        {
            if (HandleStructuredBlockClick(*panel, click))
            {
                Redraw();
                return;
            }

            continue;
        }

        if (panel->textAreaRect.Contains(click))
        {
            FocusRawBlockAtClick(panel, click);
            Redraw();
            return;
        }
    }
}

void SettingsWindow::HandleScroll(
    int direction)
{
    int maxScroll = std::max(0, m_contentTotalHeight - m_contentRect.height);
    m_scrollOffset = std::clamp(m_scrollOffset + direction * (kRowHeight * 2), 0, maxScroll);
    Redraw();
}


// --- field interaction --------------------------------------------------------

void SettingsWindow::FocusField(
    Field* field,
    bool caretAtEnd)
{
    ClearFocus();
    m_focusedField = field;
    m_fieldCaret = caretAtEnd ? field->currentValue.size() : 0;
}

void SettingsWindow::FocusRawBlock(
    RawBlockPanel* panel)
{
    ClearFocus();
    m_focusedRawBlock = panel;
    panel->caretRow = panel->lines.empty() ? 0 : panel->lines.size() - 1;
    panel->caretCol = panel->lines.empty() ? 0 : panel->lines.back().size();

    if (panel->lines.empty())
        panel->lines.emplace_back();
}

void SettingsWindow::ClearFocus()
{
    m_focusedAction = -1;
    m_clip.Cancel();
    m_edit.Reset();
    m_selecting = false;
    m_focusedField = nullptr;
    m_focusedRawBlock = nullptr;
    m_fieldCaret = 0;
    m_searchFocused = false;
}

std::size_t SettingsWindow::CaretIndexForClick(
    const std::string& text,
    int textStartX,
    int clickX) const
{
    std::size_t bestIndex = 0;
    int bestDistance = std::abs(clickX - textStartX);

    for (std::size_t pos = 0; pos <= text.size(); pos = Utils::Utf8NextBoundary(text, pos))
    {
        int width = textStartX + m_font.TextWidth(text.substr(0, pos));
        int distance = std::abs(clickX - width);

        // <= (not <): a click past the last character should land
        // after it, not get stuck on some earlier equally-close
        // boundary from a previous, narrower candidate.
        if (distance <= bestDistance)
        {
            bestDistance = distance;
            bestIndex = pos;
        }

        if (pos == text.size())
            break; // Utf8NextBoundary saturates at size() too, but avoid relying on that to terminate
    }

    return bestIndex;
}

void SettingsWindow::FocusFieldAtClick(
    Field* field,
    const Point& click)
{
    if (m_focusedField != field) ClearFocus();
    m_focusedField = field;

    // Same left edge DrawField() itself starts text at - see its
    // `int textX = widgetX + 8` (plus the color swatch's extra offset
    // for ConfigValueType::Color fields specifically).
    int textX = field->widgetRect.x + 8;

    if (field->option->type == ConfigValueType::Color)
        textX = field->widgetRect.x + 4 + 18 + 8;

    m_edit.PointAt(field->currentValue, m_font, click.x - textX, false);
    m_fieldCaret = m_edit.caret;
}

void SettingsWindow::FocusRawBlockAtClick(
    RawBlockPanel* panel,
    const Point& click)
{
    ClearFocus();
    m_focusedRawBlock = panel;

    if (panel->lines.empty())
        panel->lines.emplace_back();

    // Mirrors LayoutAndDrawRawBlock()'s own line geometry exactly:
    // first line's top at textAreaRect.y + 6, kRawBlockLineH per row.
    int relativeY = click.y - (panel->textAreaRect.y + 6);
    int row = relativeY / kRawBlockLineH;

    panel->caretRow = static_cast<std::size_t>(
        std::clamp(row, 0, static_cast<int>(panel->lines.size()) - 1));

    int textX = panel->textAreaRect.x + 8;
    panel->caretCol = CaretIndexForClick(panel->lines[panel->caretRow], textX, click.x);
}

bool SettingsWindow::HandleStructuredBlockClick(
    RawBlockPanel& panel,
    const Point& click)
{
    if (!panel.rect.Contains(click))
        return false;

    if (panel.addRowButtonRect.Contains(click))
    {
        panel.lines.push_back(DefaultStructuredLine(panel.kind));
        panel.caretRow = panel.lines.size() - 1;
        m_focusedRawBlock = &panel;
        m_focusedCell = StructuredCellOrder(panel, panel.caretRow).front();
        panel.caretCol = 0;

        panel.lineErrors.assign(panel.lines.size(), std::string());

        for (std::size_t i = 0; i < panel.lines.size(); ++i)
            ValidateRawBlockLine(panel, panel.lines[i], panel.lineErrors[i]);

        return true;
    }

    for (std::size_t i = 0; i < panel.rowRects.size() && i < panel.lines.size(); ++i)
    {
        const RawBlockPanel::RowRects& row = panel.rowRects[i];

        if (row.removeRect.Contains(click))
        {
            panel.lines.erase(panel.lines.begin() + static_cast<long>(i));

            if (i < panel.lineErrors.size())
                panel.lineErrors.erase(panel.lineErrors.begin() + static_cast<long>(i));

            if (m_focusedRawBlock == &panel && panel.caretRow == i)
                ClearFocus();
            else if (m_focusedRawBlock == &panel && panel.caretRow > i)
                --panel.caretRow;

            return true;
        }

        if (panel.kind == RawBlockPanel::Kind::WindowRule)
        {
            int which = row.horizontalRect.Contains(click) ? 0
                      : row.verticalRect.Contains(click)   ? 1
                      : row.modeRect.Contains(click)       ? 2
                      : row.typeRect.Contains(click)       ? 3 : -1;

            if (which >= 0)
            {
                CycleStructuredChoice(panel, i, which);
                return true;
            }
        }

        struct CellHit { Rect rect; StructuredCell cell; };

        std::vector<CellHit> cellHits;

        if (panel.kind == RawBlockPanel::Kind::WindowRule)
        {
            cellHits.push_back({row.classRect, StructuredCell::Class});
            cellHits.push_back({row.instanceRect, StructuredCell::Instance});
            cellHits.push_back({row.titleRect, StructuredCell::Title});
            cellHits.push_back({row.roleRect, StructuredCell::Role});
            cellHits.push_back({row.workspaceRect, StructuredCell::Workspace});
        }
        else
        {
            cellHits.push_back({row.outputRect, StructuredCell::Output});
            cellHits.push_back({row.workspaceRect, StructuredCell::Workspace});
        }

        for (const CellHit& hit : cellHits)
        {
            if (!hit.rect.Contains(click))
                continue;

            ClearFocus();
            m_focusedRawBlock = &panel;
            panel.caretRow = i;
            m_focusedCell = hit.cell;

            std::string cellText = StructuredCellText(panel, i, hit.cell);
            panel.caretCol = CaretIndexForClick(cellText, hit.rect.x + 6, click.x);

            return true;
        }
    }

    return true; // inside the panel but not any one control - see this method's own header comment
}

void SettingsWindow::HandleRawBlockKey(
    const XKeyEvent&,
    KeySym keysym,
    const std::string& typed)
{
    RawBlockPanel& panel = *m_focusedRawBlock;

    if (panel.lines.empty())
        panel.lines.emplace_back();

    std::string& line = panel.lines[panel.caretRow];

    switch (keysym)
    {
        case XK_Escape:
            ClearFocus();
            return;

        case XK_Return:
        case XK_KP_Enter:
        {
            std::string tail = line.substr(panel.caretCol);
            line.erase(panel.caretCol);
            panel.lines.insert(panel.lines.begin() + static_cast<long>(panel.caretRow) + 1, tail);
            ++panel.caretRow;
            panel.caretCol = 0;
            break;
        }

        case XK_BackSpace:

            if (panel.caretCol > 0)
            {
                std::size_t start = Utils::Utf8PrevBoundary(line, panel.caretCol);
                line.erase(start, panel.caretCol - start);
                panel.caretCol = start;
            }
            else if (panel.caretRow > 0)
            {
                std::size_t previousLen = panel.lines[panel.caretRow - 1].size();
                panel.lines[panel.caretRow - 1] += line;
                panel.lines.erase(panel.lines.begin() + static_cast<long>(panel.caretRow));
                --panel.caretRow;
                panel.caretCol = previousLen;
            }

            break;

        case XK_Delete:

            if (panel.caretCol < line.size())
            {
                std::size_t end = Utils::Utf8NextBoundary(line, panel.caretCol);
                line.erase(panel.caretCol, end - panel.caretCol);
            }
            else if (panel.caretRow + 1 < panel.lines.size())
            {
                line += panel.lines[panel.caretRow + 1];
                panel.lines.erase(panel.lines.begin() + static_cast<long>(panel.caretRow) + 1);
            }

            break;

        case XK_Left:

            if (panel.caretCol > 0)
            {
                panel.caretCol = Utils::Utf8PrevBoundary(line, panel.caretCol);
            }
            else if (panel.caretRow > 0)
            {
                --panel.caretRow;
                panel.caretCol = panel.lines[panel.caretRow].size();
            }

            break;

        case XK_Right:

            if (panel.caretCol < line.size())
            {
                panel.caretCol = Utils::Utf8NextBoundary(line, panel.caretCol);
            }
            else if (panel.caretRow + 1 < panel.lines.size())
            {
                ++panel.caretRow;
                panel.caretCol = 0;
            }

            break;

        case XK_Up:

            if (panel.caretRow > 0)
            {
                --panel.caretRow;
                panel.caretCol = Utils::Utf8ClampToBoundary(panel.lines[panel.caretRow], panel.caretCol);
            }

            break;

        case XK_Down:

            if (panel.caretRow + 1 < panel.lines.size())
            {
                ++panel.caretRow;
                panel.caretCol = Utils::Utf8ClampToBoundary(panel.lines[panel.caretRow], panel.caretCol);
            }

            break;

        case XK_Home:
            panel.caretCol = 0;
            break;

        case XK_End:
            panel.caretCol = panel.lines[panel.caretRow].size();
            break;

        default:

            for (char c : typed)
            {
                panel.lines[panel.caretRow].insert(
                    panel.lines[panel.caretRow].begin() + static_cast<long>(panel.caretCol), c);
                ++panel.caretCol;
            }

            break;
    }

    panel.lineErrors.assign(panel.lines.size(), "");

    for (std::size_t i = 0; i < panel.lines.size(); ++i)
        ValidateRawBlockLine(panel, panel.lines[i], panel.lineErrors[i]);
}

void SettingsWindow::HandleStructuredBlockKey(const XKeyEvent&, KeySym keysym, const std::string&)
{
    RawBlockPanel& panel = *m_focusedRawBlock;

    if (panel.lines.empty())
        panel.lines.push_back(DefaultStructuredLine(panel.kind));

    if (panel.caretRow >= panel.lines.size())
        panel.caretRow = panel.lines.size() - 1;

    if (keysym == XK_Escape)
    {
        ClearFocus();
        return;
    }

    if (keysym == XK_Return || keysym == XK_KP_Enter)
    {
        // Mirrors the raw editor's own Enter-adds-a-line behavior,
        // but as a whole new *rule* rather than splitting text - a
        // structured row has no equivalent of "split this class
        // pattern in two".
        panel.lines.insert(
            panel.lines.begin() + static_cast<long>(panel.caretRow) + 1,
            DefaultStructuredLine(panel.kind));

        ++panel.caretRow;
        m_focusedCell = StructuredCellOrder(panel, panel.caretRow).front();
        panel.caretCol = 0;

        panel.lineErrors.assign(panel.lines.size(), std::string());

        for (std::size_t i = 0; i < panel.lines.size(); ++i)
            ValidateRawBlockLine(panel, panel.lines[i], panel.lineErrors[i]);

        return;
    }

}

bool SettingsWindow::FileSearchEnabled() const
{
    for (const auto& field : m_fields)
        if (field.option->key == "launcher.file_search") return field.loadedValue == "true";
    return false;
}

void SettingsWindow::ToggleBoolField(Field& field)
{
    field.currentValue = (field.currentValue == "true") ? "false" : "true";
    const bool search = field.option->key == "launcher.file_search";
    const bool panel = field.option->key.starts_with("bar.show_");
    if (!search && !panel && field.option->key != "notifications.enabled") return;
    if (!Save(&field))
    {
        field.currentValue = field.loadedValue;
        return;
    }
    if (search && FileSearchEnabled()) m_locations = SearchPaths::Volumes();
    if (!search && !panel) m_notificationPrefs.enabled = field.currentValue == "true";
    ShowStatus(ReloadRunningKohiko(search ? "reloadsearch" : panel ? "reloadpanel" : "reloadnotifications")
        ? (search ? "Search preference saved." : panel ? "Panel preference saved." : "Notification preference saved.")
        : "Saved. Could not reach Kohiko to apply this change.");
}

void SettingsWindow::CycleEnumField(
    Field& field) const
{
    const std::vector<std::string>& values = field.option->enumValues;

    if (values.empty())
        return;

    auto it = std::find(values.begin(), values.end(), field.currentValue);
    std::size_t index = (it == values.end()) ? 0 : static_cast<std::size_t>(it - values.begin()) + 1;

    field.currentValue = values[index % values.size()];
}

void SettingsWindow::ValidateField(
    Field& field) const
{
    const std::string& value = field.currentValue;
    field.error.clear();
    if ((field.option->key == "bar.clock_format" || field.option->key == "bar.date_format") &&
        value != field.loadedValue)
        field.error = ValidateClockFormat(value);
    if (field.option->key == "launcher.search_directories" ||
        field.option->key == "launcher.excluded_directories" || field.option->key == "launcher.disabled_volumes")
        for (auto& path : Utils::Split(value, ';'))
            if (!Utils::Trim(path).empty() && !SearchPaths::Allowed(Utils::Trim(path)))
                field.error = "Use absolute personal paths separated by semicolons";

    switch (field.option->type)
    {
        case ConfigValueType::Int:
        {
            if (value.empty())
            {
                field.error = "Required";
                break;
            }

            std::size_t pos = 0;

            try
            {
                if (!Config::ValidInteger(field.option->key, std::stoi(value, &pos)))
                    field.error = "Out of range";
            }
            catch (...)
            {
                field.error = "Not a whole number";
                break;
            }

            if (pos != value.size())
                field.error = "Not a whole number";

            break;
        }

        case ConfigValueType::Float:
        {
            if (value.empty())
            {
                field.error = "Required";
                break;
            }

            std::size_t pos = 0;

            try
            {
                std::stof(value, &pos);
            }
            catch (...)
            {
                field.error = "Not a number";
                break;
            }

            if (pos != value.size())
                field.error = "Not a number";

            break;
        }

        case ConfigValueType::Percent:
        {
            if (value.empty() || value.back() != '%')
            {
                field.error = "Expected a value like \"70%\"";
                break;
            }

            std::string number = value.substr(0, value.size() - 1);
            std::size_t pos = 0;

            try
            {
                if (Utils::ParsePercent(value, -1) < 0)
                    field.error = "Expected 1-100%";
                std::stof(number, &pos);
            }
            catch (...)
            {
                field.error = "Expected a value like \"70%\"";
                break;
            }

            if (pos != number.size() || number.empty())
                field.error = "Expected a value like \"70%\"";

            break;
        }

        case ConfigValueType::Color:
        {
            bool ok = value.size() == 8 && value[0] == '0' && (value[1] == 'x' || value[1] == 'X');

            if (ok)
            {
                for (std::size_t i = 2; i < value.size() && ok; ++i)
                    ok = static_cast<bool>(std::isxdigit(static_cast<unsigned char>(value[i])));
            }

            if (!ok)
                field.error = "Expected a value like \"0x89b4fa\"";

            break;
        }

        case ConfigValueType::Boolean:
        case ConfigValueType::Enum:
        case ConfigValueType::String:
        default:
            break; // click-driven (Bool/Enum) or free-form (String) - always valid
    }
}

void SettingsWindow::ValidateRawBlockLine(
    const RawBlockPanel& panel,
    const std::string& rawLine,
    std::string& outError) const
{
    outError.clear();

    std::string line = Utils::Trim(rawLine);

    if (line.empty())
        return; // blank lines are just spacing, not an entry

    if (panel.id == "windowrule")
    {
        // The window manager's own parser decides: whatever it would
        // refuse to load (and log a warning for) is flagged right here,
        // with its own wording, so this editor and Kohiko can never
        // disagree about what a rule means.
        WindowRule parsed;
        std::string error;

        if (!WindowRule::Parse(line, parsed, &error))
            outError = error.empty() ? std::string("Not a valid rule") : error;
    }
    else if (panel.id == "monitor")
    {
        if (line.find(',') == std::string::npos || line.find("workspace=") == std::string::npos)
            outError = "Expected \"<output>,workspace=<N>\"";
    }
    else if (panel.id == "bind")
    {
        std::istringstream stream(line);
        std::string combo, command;
        stream >> combo >> command;

        if (combo.empty() || command.empty())
            outError = "Expected \"<MODS+KEY> <command>\"";
    }
    else if (panel.id == "exec")
    {
        std::size_t eq = line.find('=');

        if (eq == std::string::npos || eq == 0)
            outError = "Expected \"<name>=<command>\"";
    }
}

SettingsWindow::MonitorRuleDraft SettingsWindow::ParseMonitorRuleDraft(
    const std::string& line) const
{
    MonitorRuleDraft draft;

    std::size_t comma = line.find(',');

    draft.outputText = Utils::Trim(comma == std::string::npos ? line : line.substr(0, comma));

    if (comma != std::string::npos)
    {
        std::string rest = line.substr(comma + 1);
        std::size_t eq = rest.find("workspace=");

        if (eq != std::string::npos)
            draft.workspaceText = Utils::Trim(rest.substr(eq + std::strlen("workspace=")));
    }

    return draft;
}

std::string SettingsWindow::SerializeMonitorRuleDraft(
    const MonitorRuleDraft& draft) const
{
    return draft.outputText + ",workspace=" + draft.workspaceText;
}

std::string SettingsWindow::StructuredCellText(
    const RawBlockPanel& panel,
    std::size_t row,
    StructuredCell cell) const
{
    if (row >= panel.lines.size())
        return std::string();

    if (panel.kind == RawBlockPanel::Kind::Monitor)
    {
        MonitorRuleDraft draft = ParseMonitorRuleDraft(panel.lines[row]);
        return (cell == StructuredCell::Workspace) ? draft.workspaceText : draft.outputText;
    }

    WindowRuleDraft draft = ParseWindowRuleDraft(panel.lines[row]);

    switch (cell)
    {
        case StructuredCell::Class:     return draft.firstCellIsClass() ? draft.classText : draft.appText;
        case StructuredCell::Instance:  return draft.instanceText;
        case StructuredCell::Title:     return draft.titleText;
        case StructuredCell::Role:      return draft.roleText;
        case StructuredCell::Workspace: return draft.workspaceText;
        default:                        return std::string();
    }
}

void SettingsWindow::SetStructuredCellText(
    RawBlockPanel& panel,
    std::size_t row,
    StructuredCell cell,
    const std::string& value)
{
    if (row >= panel.lines.size())
        return;

    if (panel.kind == RawBlockPanel::Kind::Monitor)
    {
        MonitorRuleDraft draft = ParseMonitorRuleDraft(panel.lines[row]);

        if (cell == StructuredCell::Workspace) draft.workspaceText = value;
        else                                   draft.outputText = value;

        panel.lines[row] = SerializeMonitorRuleDraft(draft);
        return;
    }

    WindowRuleDraft draft = ParseWindowRuleDraft(panel.lines[row]);

    switch (cell)
    {
        case StructuredCell::Class:
            // The first cell edits whichever selector this row already
            // uses: the exact `app:` key (the default, and what new rows
            // get) or - only for a hand-written legacy rule - `class:`.
            if (draft.firstCellIsClass()) draft.classText = value;
            else                          draft.appText = value;
            break;
        case StructuredCell::Instance:  draft.instanceText = value;  break;
        case StructuredCell::Title:     draft.titleText = value;     break;
        case StructuredCell::Role:      draft.roleText = value;      break;
        case StructuredCell::Workspace: draft.workspaceText = value; break;
        default: break;
    }

    panel.lines[row] = SerializeWindowRuleDraft(draft);
}

std::vector<SettingsWindow::StructuredCell> SettingsWindow::StructuredCellOrder(
    const RawBlockPanel& panel,
    std::size_t row) const
{
    if (panel.kind == RawBlockPanel::Kind::Monitor)
        return {StructuredCell::Output, StructuredCell::Workspace};

    (void)row;

    return {StructuredCell::Class, StructuredCell::Instance, StructuredCell::Title, StructuredCell::Role, StructuredCell::Workspace};
}

void SettingsWindow::MoveStructuredFocus(
    RawBlockPanel& panel,
    int direction)
{
    std::vector<StructuredCell> order = StructuredCellOrder(panel, panel.caretRow);
    auto it = std::find(order.begin(), order.end(), m_focusedCell);
    std::size_t index = (it != order.end()) ? static_cast<std::size_t>(it - order.begin()) : 0;

    if (direction > 0)
    {
        if (index + 1 < order.size())
        {
            m_focusedCell = order[index + 1];
            panel.caretCol = 0;
            return;
        }

        if (panel.caretRow + 1 < panel.lines.size())
        {
            ++panel.caretRow;
            m_focusedCell = StructuredCellOrder(panel, panel.caretRow).front();
            panel.caretCol = 0;
        }

        return;
    }

    if (index > 0)
    {
        m_focusedCell = order[index - 1];
        panel.caretCol = StructuredCellText(panel, panel.caretRow, m_focusedCell).size();
        return;
    }

    if (panel.caretRow > 0)
    {
        --panel.caretRow;
        m_focusedCell = StructuredCellOrder(panel, panel.caretRow).back();
        panel.caretCol = StructuredCellText(panel, panel.caretRow, m_focusedCell).size();
    }
}

void SettingsWindow::CycleStructuredChoice(
    RawBlockPanel& panel,
    std::size_t row,
    int which)
{
    if (row >= panel.lines.size())
        return;

    WindowRuleDraft draft = ParseWindowRuleDraft(panel.lines[row]);

    if (which == 0)      draft.horizontalIndex = (draft.horizontalIndex + 1) % 3;
    else if (which == 1) draft.verticalIndex   = (draft.verticalIndex + 1) % 3;
    else if (which == 2) draft.modeIndex       = (draft.modeIndex + 1) % 4;
    else                 draft.typeText        = NextWindowTypeText(draft.typeText);

    panel.lines[row] = SerializeWindowRuleDraft(draft);

    panel.lineErrors.assign(panel.lines.size(), std::string());

    for (std::size_t i = 0; i < panel.lines.size(); ++i)
        ValidateRawBlockLine(panel, panel.lines[i], panel.lineErrors[i]);
}

std::string SettingsWindow::DefaultStructuredLine(
    RawBlockPanel::Kind kind) const
{
    // A new window rule starts with every choice at Default and no
    // application yet - an empty line. (Blank lines are just spacing
    // as far as validation and saving go, so an untouched new row
    // neither errors nor gets written.)
    return (kind == RawBlockPanel::Kind::Monitor) ? std::string(",workspace=1") : std::string();
}

bool SettingsWindow::FieldDirty(
    const Field& field) const
{
    return field.currentValue != field.loadedValue;
}

bool SettingsWindow::RawBlockDirty(
    const RawBlockPanel& panel) const
{
    return panel.lines != panel.loadedLines;
}

bool SettingsWindow::AnyDirty() const
{
    for (const Field& field : m_fields)
        if (FieldDirty(field)) return true;

    for (const Field& field : m_workspaceFields)
        if (FieldDirty(field)) return true;

    for (const RawBlockPanel& panel : m_rawBlocks)
        if (RawBlockDirty(panel)) return true;

    return false;
}


// --- commands -----------------------------------------------------------------

bool SettingsWindow::DefaultsVisible() const
{
    return m_searchText.empty() && m_categories[m_selectedCategory].name == "Default Applications";
}

void SettingsWindow::LoadDefaults()
{
    // A pending selection survives navigation. Reload explicitly discards it.
    for (size_t i = 0; i < m_selectedHandlers.size(); ++i)
        if (m_selectedHandlers[i] != m_defaults[i].current) return;
    try
    {
        m_defaults = Applications::Preferences();
        m_selectedHandlers.clear();
        for (auto& row : m_defaults) m_selectedHandlers.push_back(row.current);
    }
    catch (const std::exception& error) { m_statusMessage = error.what(); }
}

void SettingsWindow::SaveDefaults()
{
    try
    {
        for (size_t i = 0; i < m_defaults.size(); ++i)
        {
            auto& row = m_defaults[i];
            if (row.current == m_selectedHandlers[i]) continue;
            Applications::SetDefault(m_selectedHandlers[i], row.types);
            row.current = m_selectedHandlers[i];
        }
        m_expandedHandler = -1;
        ShowStatus("Saved application preferences.");
    }
    catch (const std::exception& error) { ShowStatus(error.what()); }
}

void SettingsWindow::DrawDefaults(int x, int& y, int width)
{
    m_appHits.clear();
    DrawText(x, y + m_boldFont.Ascent(), "Default Applications", m_accentPixel);
    y += 32;
    int labelWidth = std::clamp(width / 3, 160, 240);
    auto draw = [&](const Rect& box, std::string text, const std::string& icon, bool active) {
        UiRound(m_display, m_frame, m_gc, box, active ? m_accentPixel : m_borderPixel);
        UiRound(m_display, m_frame, m_gc, box.Shrunk(1), m_fieldPixel, 6);
        bool drewIcon = false;
        const Rect iconBox{box.x + 7, box.y + 6, 18, 18};
        if (!icon.empty() && box.y >= m_contentRect.y && box.Bottom() <= m_contentRect.Bottom())
        {
            if (auto* cr = UiPaintFrame::Context(m_frame))
                drewIcon = m_settingsIcons->Draw(cr, icon, iconBox, m_foregroundPixel);
        }
        if (!drewIcon && box.y >= m_contentRect.y && box.Bottom() <= m_contentRect.Bottom() && !icon.empty())
            UiSymbol(m_display, m_frame, m_gc, iconBox, "application-x-executable", m_mutedPixel);
        while (!text.empty() && m_font.TextWidth(text) > box.width - 60)
            text.resize(Utils::Utf8PrevBoundary(text, text.size()));
        DrawText(box.x + 32, box.y + 15 + m_font.Ascent() / 2, text, m_foregroundPixel);
    };
    for (int i = 0; i < static_cast<int>(m_defaults.size()); ++i)
    {
        auto& row = m_defaults[i];
        auto& id = m_selectedHandlers[i];
        bool dirty = id != row.current;
        DrawText(x, y + 15 + m_font.Ascent() / 2, row.label, dirty ? m_accentPixel : m_foregroundPixel);
        Rect box{x + labelWidth, y, width - labelWidth, 30};
        std::string name = row.handlers.empty() ? "No compatible application" : "Choose application";
        std::string icon;
        for (const auto& option : row.handlers)
            if (option.id == id) { name = option.name; icon = option.icon; }
        draw(box, name, icon, dirty || i == m_expandedHandler);
        if (!row.handlers.empty())
        {
            int right = box.Right() - 15, mid = box.y + 14;
            int dy = i == m_expandedHandler ? -4 : 4;
            XSetForeground(m_display, m_gc, m_mutedPixel);
            XDrawLine(m_display, m_frame, m_gc, right - 4, mid, right, mid + dy);
            XDrawLine(m_display, m_frame, m_gc, right, mid + dy, right + 4, mid);
            m_appHits.push_back({box, i, -1});
        }
        y += 40;
        if (i != m_expandedHandler) continue;
        for (int j = 0; j < static_cast<int>(row.handlers.size()); ++j)
        {
            auto& option = row.handlers[j];
            Rect item{x + 12, y, width - 12, 30};
            draw(item, option.name + "   " + option.id, option.icon, id == option.id);
            m_appHits.push_back({item, i, j});
            y += 34;
        }
        y += 6;
    }
}

bool SettingsWindow::Save(Field* immediate)
{
    // A chooser or editor may have saved new rules since this window
    // opened. Apply only our dirty controls to the current file.
    ConfigWriter current;
    std::error_code readError;
    if (!current.Load(m_configPath) && (std::filesystem::exists(m_configPath, readError) || readError))
    {
        ShowStatus("Could not read current configuration.");
        return false;
    }
    int applied = 0;
    int skipped = 0;
    bool reloadLive = false;
    std::vector<Field*> savedFields;
    std::vector<RawBlockPanel*> savedBlocks;
    if (!immediate)
    {
        for (auto& panel : m_rawBlocks)
        {
            if (!RawBlockDirty(panel)) continue;
            if (current.GetRawBlock(panel.prefix) != panel.loadedLines)
            {
                ShowStatus(panel.title + " changed on disk. Reopen Settings before editing those entries.");
                return false;
            }
            if (panel.id == "bind")
                if (auto conflict = KeybindingConflict(panel); !conflict.empty())
                {
                    ShowStatus(conflict);
                    return false;
                }
        }
    }

    auto applyField = [&](Field& field)
    {
        if (immediate ? immediate != &field : !FieldDirty(field)) return;

        ValidateField(field);

        if (!field.error.empty())
        {
            ++skipped;
            return;
        }

        current.SetScalar(field.option->key, field.currentValue);
        savedFields.push_back(&field);
        reloadLive |= field.option->category != "Startup";
        ++applied;
    };

    for (Field& field : m_fields)
        applyField(field);

    for (Field& field : m_workspaceFields)
        applyField(field);

    for (RawBlockPanel& panel : m_rawBlocks)
    {
        if (immediate || !RawBlockDirty(panel)) continue;

        bool anyError = std::any_of(
            panel.lineErrors.begin(), panel.lineErrors.end(),
            [](const std::string& e) { return !e.empty(); });

        if (anyError)
        {
            ++skipped;
            continue;
        }

        std::vector<std::string> nonEmpty;

        for (const std::string& line : panel.lines)
            if (!Utils::Trim(line).empty())
                nonEmpty.push_back(line);

        current.ReplaceRawBlock(panel.prefix, nonEmpty);
        savedBlocks.push_back(&panel);
        reloadLive |= panel.category != "Startup";
        ++applied;
    }

    if (!applied)
    {
        ShowStatus(skipped ? "Correct the marked settings before saving." : "Nothing to save.");
        return skipped == 0;
    }

    std::error_code error;
    const auto directory = std::filesystem::path(m_configPath).parent_path();
    if (!directory.empty())
        std::filesystem::create_directories(directory, error);
    if (error || !current.Save(m_configPath))
    {
        ShowStatus("Couldn't write " + m_configPath + " - check its permissions.");
        return false;
    }

    m_writer = std::move(current);
    if (immediate)
    {
        immediate->loadedValue = immediate->currentValue;
        return true;
    }
    for (auto* field : savedFields) field->loadedValue = field->currentValue;
    for (auto* panel : savedBlocks)
    {
        panel->loadedLines = m_writer.GetRawBlock(panel->prefix);
        panel->lines = panel->loadedLines;
        panel->lineErrors.assign(panel->lines.size(), "");
    }

    // workspace.count itself may just have been saved - regenerate
    // the per-workspace fields to match before the next redraw.
    BuildWorkspaceFields();

    Config appearance;
    if (appearance.Load(m_configPath)) ConfigureTheme(appearance);
    const bool reloaded = !reloadLive || ReloadRunningKohiko();
    if (NotificationsVisible()) LoadNotificationSettings();

    std::ostringstream message;

    if (applied == 0 && skipped == 0)
        message << "Nothing to save.";
    else
    {
        message << "Saved " << applied << " change" << (applied == 1 ? "" : "s") << ".";

        if (!reloaded) message << " Could not reach Kohiko to apply live changes.";
        if (!reloadLive) message << " Startup changes apply to the next session.";
        if (skipped > 0)
            message << " " << skipped << " field" << (skipped == 1 ? " has" : "s have")
                    << " an error and " << (skipped == 1 ? "was" : "were") << " skipped.";
    }

    // Deliberately no m_running = false here - Save keeps the window
    // open (see this function's own header-comment: it replaces both
    // the old Apply and Save actions, and the whole point of the
    // merge was that you should never have to leave Settings, or
    // restart Kohiko, just to confirm a change actually took).
    ShowStatus(message.str());
    return true;
}

void SettingsWindow::ResetVisibleToDefault()
{
    ClearFocus();
    for (Field* field : VisibleFields(true))
    {
        field->currentValue = field->option->defaultValue;

        if (field->option->type == ConfigValueType::Boolean)
        {
            bool defaultBool = (field->option->defaultValue == "true");
            field->currentValue = defaultBool ? "true" : "false";
        }

        ValidateField(*field);
    }

    auto blocks = VisibleRawBlocks();
    if (m_searchText.empty() && m_categories[m_selectedCategory].name == "Startup" && !m_advancedStartup)
        for (auto& raw : m_rawBlocks)
            if (raw.id == "startup") blocks.push_back(&raw);
    for (auto* raw : blocks)
    {
        if (raw->id == "bind" || raw->id == "wallpapermonitor" || raw->id == "wallpaperworkspace") continue;
        raw->lines.clear();
        raw->lineErrors.clear();
    }

    ShowStatus("Defaults staged. Save to apply.");
}

bool SettingsWindow::ReloadRunningKohiko(const char* action, std::string* result) const
{
    int output[2];
    if (pipe2(output, O_CLOEXEC) < 0) return false;
    pid_t pid = fork();
    if (pid == 0)
    {
        dup2(output[1], STDOUT_FILENO);
        close(output[0]);
        close(output[1]);
        execlp("kohikoctl", "kohikoctl", action, static_cast<char*>(nullptr));
        _exit(127);
    }
    close(output[1]);
    if (pid < 0)
    {
        close(output[0]);
        return false;
    }
    std::string response;
    char buffer[512];
    ssize_t count;
    while ((count = read(output[0], buffer, sizeof(buffer))) > 0)
        if (response.size() < 2048) response.append(buffer, count);
    close(output[0]);
    int status = 0;
    const bool ok = waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status) &&
        !response.starts_with("error:");
    if (result) *result = Utils::Trim(response);
    return ok;
}

bool SettingsWindow::NotificationsVisible() const
{
    return m_searchText.empty() && m_categories[m_selectedCategory].name == "Notifications";
}

void SettingsWindow::LoadNotificationSettings()
{
    Config config;
    config.Load(m_configPath);
    m_notificationPrefs = NotificationPreferences::From(config);
    m_notificationApps = ReadNotificationApps();
    if (!ReloadRunningKohiko("notificationstatus", &m_notificationStatus))
        m_notificationStatus = "Could not check the desktop notification provider.";
}

bool SettingsWindow::SaveNotificationSettings(const std::string& appId)
{
    ConfigWriter writer;
    std::error_code error;
    if (!writer.Load(m_configPath) && (std::filesystem::exists(m_configPath, error) || error))
    {
        ShowStatus("Could not read current configuration.");
        return false;
    }
    Config config;
    config.Load(m_configPath);
    auto prefs = NotificationPreferences::From(config);
    if (appId.empty())
    {
        prefs = {};
        writer.SetScalar("notifications.enabled", "true");
        writer.SetScalar("notifications.timeout_ms", "0");
    }
    else if (!prefs.disabled.erase(appId))
        prefs.disabled.insert(appId);
    writer.SetScalar("notifications.disabled_apps", prefs.DisabledList());
    std::filesystem::create_directories(std::filesystem::path(m_configPath).parent_path(), error);
    if (error || !writer.Save(m_configPath))
    {
        ShowStatus("Could not save notification preferences.");
        return false;
    }

    m_writer = std::move(writer);
    m_notificationPrefs = std::move(prefs);
    for (auto& field : m_fields)
        if (field.option->key == "notifications.disabled_apps" ||
            (appId.empty() && field.option->category == "Notifications"))
        {
            field.currentValue = field.loadedValue = m_writer.GetScalar(field.option->key);
            ValidateField(field);
        }
    ShowStatus(ReloadRunningKohiko("reloadnotifications") ? "Notification preferences saved."
        : "Saved. Could not reach Kohiko to apply these preferences.");
    return true;
}

bool SettingsWindow::HandleNotificationSettingsClick(Point point)
{
    if (m_notificationPreview.Contains(point))
    {
        if (!ReloadRunningKohiko("notificationpreview")) ShowStatus("Could not show the notification preview.");
        return true;
    }
    if (m_notificationRestore.Contains(point))
    {
        SaveNotificationSettings({});
        return true;
    }
    for (const auto& hit : m_notificationHits)
        if (hit.rect.Contains(point))
        {
            SaveNotificationSettings(hit.app);
            return true;
        }
    return false;
}

void SettingsWindow::DrawNotifications(int x, int& y, int width)
{
    m_notificationHits.clear();
    y += 4;
    DrawText(x, y + m_font.Ascent(), m_notificationStatus, m_mutedPixel);
    y += 28;
    m_notificationPreview = {x, y, 162, 32};
    m_notificationRestore = {x + 172, y, 151, 32};
    DrawButton(m_notificationPreview, "Show preview", true, false);
    DrawButton(m_notificationRestore, "Restore defaults", false, false);
    y += 53;
    DrawText(x, y + m_boldFont.Ascent(), "Applications", m_accentPixel);
    y += 29;
    if (m_notificationApps.empty())
    {
        DrawText(x, y + m_font.Ascent(), "Apps appear here after they send a notification.", m_mutedPixel);
        y += 29;
    }
    LoadStartupApps();
    for (const auto& app : m_notificationApps)
    {
        Rect row{x, y, width, 40};
        if (row.Bottom() >= m_contentRect.y && row.y < m_contentRect.Bottom())
        {
            UiRound(m_display, m_frame, m_gc, row, m_panelPixel);
            const Rect iconBox{x + 11, y + 11, 18, 18};
            bool drewIcon = false;
            auto match = AppIdentity::MatchNotificationApp(
                m_startupApps, app.id, app.name, m_settingsIcons ? &m_settingsIcons->Resolver() : nullptr);
            if (!match.icon.empty() && m_settingsIcons)
            {
                if (auto* cr = UiPaintFrame::Context(m_frame))
                    drewIcon = m_settingsIcons->Draw(cr, match.icon, iconBox, m_foregroundPixel);
            }
            if (!drewIcon)
                UiSymbol(m_display, m_frame, m_gc, iconBox, "bell", m_mutedPixel);
            auto label = app.name.empty() ? app.id : app.name;
            while (!label.empty() && m_font.TextWidth(label) > width - 110)
                label.resize(Utils::Utf8PrevBoundary(label, label.size()));
            DrawText(x + 43, y + (40 - m_font.Height()) / 2 + m_font.Ascent(), label, m_foregroundPixel);
            DrawSwitch({row.Right() - 53, y + 9, 38, 22}, !m_notificationPrefs.disabled.contains(app.id));
        }
        m_notificationHits.push_back({row, app.id});
        y += 46;
    }
}

void SettingsWindow::ShowStatus(
    const std::string& message)
{
    m_statusMessage = message;
    Redraw();
}


// --- visible-set helpers --------------------------------------------------------

std::vector<SettingsWindow::Field*> SettingsWindow::VisibleFields(bool advanced)
{
    std::vector<Field*> result;
    std::string needle = Utils::Lower(m_searchText);
    std::string currentCategory = m_categories[static_cast<std::size_t>(m_selectedCategory)].name;

    auto matches = [&](const Field& f) -> bool
    {
        if (f.option->key == "notifications.disabled_apps") return false;
        if (!advanced && (f.option->key == "keyboard.layouts" || f.option->key == "keyboard.variants")) return false;
        if (!advanced && !m_advancedStartup && f.option->category == "Startup" &&
            (needle.empty() || !f.option->key.starts_with("bootsplash."))) return false;
        if (!advanced && !m_advancedWallpaper && (f.option->key == "wallpaper.default" || f.option->key == "wallpaper.mode"))
            return false;
        if (needle.empty())
        {
            if (f.option->category != currentCategory) return false;
            const auto& key = f.option->key;
            if (advanced) return true;
            if (currentCategory == "Launcher & Search") return m_searchAdvanced || key == "launcher.file_search";
            if (currentCategory == "General")
                return m_generalAdvanced || key == ModeKey || key == "general.focus_follows_mouse";
            return true;
        }

        return ContainsCaseInsensitive(f.option->key, needle) ||
               ContainsCaseInsensitive(HumanizeKey(f.option->key), needle) ||
               ContainsCaseInsensitive(f.option->description, needle) ||
               ContainsCaseInsensitive(f.option->category, needle) ||
               ContainsCaseInsensitive(f.option->group, needle);
    };

    for (Field& f : m_fields)
        if (matches(f)) result.push_back(&f);

    for (Field& f : m_workspaceFields)
        if (matches(f)) result.push_back(&f);

    return result;
}

std::vector<SettingsWindow::RawBlockPanel*> SettingsWindow::VisibleRawBlocks()
{
    std::vector<RawBlockPanel*> result;
    std::string needle = Utils::Lower(m_searchText);
    std::string currentCategory = m_categories[static_cast<std::size_t>(m_selectedCategory)].name;

    for (RawBlockPanel& panel : m_rawBlocks)
    {
        if (panel.id == "bind" && !m_advancedKeybindings) continue;
        if (panel.id == "startup" && !m_advancedStartup) continue;
        if ((panel.id == "wallpapermonitor" || panel.id == "wallpaperworkspace") && !m_advancedWallpaper) continue;
        bool show = needle.empty()
            ? panel.category == currentCategory
            : (ContainsCaseInsensitive(panel.category, needle) ||
               ContainsCaseInsensitive(panel.title, needle) ||
               ContainsCaseInsensitive(panel.helpText, needle));

        if (show)
            result.push_back(&panel);
    }

    return result;
}

// --- drawing primitives -------------------------------------------------------

void SettingsWindow::DrawText(
    int x,
    int y,
    const std::string& text,
    unsigned long pixel)
{
    TextColor color(m_display, DefaultVisual(m_display, m_screen), DefaultColormap(m_display, m_screen), pixel);
    m_font.DrawString(m_xftDraw, x, y, text, color.Get());
}

void SettingsWindow::DrawCheckbox(
    const Rect& rect,
    bool checked)
{
    UiRound(m_display, m_frame, m_gc, rect, checked ? m_accentPixel : m_borderPixel, 4);
    if (checked) UiSymbol(m_display, m_frame, m_gc, rect, "emblem-ok", m_accentTextPixel);
    else UiRound(m_display, m_frame, m_gc, rect.Shrunk(1), m_fieldPixel, 3);
}

void SettingsWindow::DrawSwitch(Rect rect, bool on)
{
    UiRound(m_display, m_frame, m_gc, rect, on ? m_accentPixel : m_borderPixel, rect.height / 2);
    int knob = rect.height - 6;
    UiRound(m_display, m_frame, m_gc,
            {on ? rect.Right() - knob - 3 : rect.x + 3, rect.y + 3, knob, knob},
            on ? m_accentTextPixel : m_foregroundPixel, knob / 2);
}

void SettingsWindow::DrawButton(const Rect& rect, const std::string& label, bool enabled, bool primary)
{
    unsigned long background = !enabled ? m_panelPixel : (primary ? m_accentPixel : m_fieldPixel);
    UiRound(m_display, m_frame, m_gc, rect, background, 7);
    unsigned long textPixel = !enabled ? m_mutedPixel : (primary ? m_accentTextPixel : m_foregroundPixel);
    auto text = label;
    if (m_font.TextWidth(text) > rect.width - 8)
    {
        while (!text.empty() && m_font.TextWidth(text + "…") > rect.width - 8)
            text.resize(Utils::Utf8PrevBoundary(text, text.size()));
        if (!text.empty()) text += "…";
    }
    int textWidth = m_font.TextWidth(text);
    int tx = rect.x + (rect.width - textWidth) / 2;
    int ty = rect.y + rect.height / 2 + m_font.Ascent() / 2;
    DrawText(tx, ty, text, textPixel);
}

std::vector<std::string> SettingsWindow::WrapText(
    const std::string& text,
    int maxWidth) const
{
    std::vector<std::string> lines;
    std::istringstream words(text);
    std::string word, current;

    while (words >> word)
    {
        std::string candidate = current.empty() ? word : current + " " + word;

        if (!current.empty() && m_font.TextWidth(candidate) > maxWidth)
        {
            lines.push_back(current);
            current = word;
        }
        else
        {
            current = candidate;
        }
    }

    if (!current.empty())
        lines.push_back(current);

    return lines;
}


// --- layout & drawing: whole-window passes --------------------------------------

void SettingsWindow::Redraw()
{
    if (!m_xftDraw || !m_gc)
        return;

    if (!m_frame)
    {
        m_frame = XCreatePixmap(m_display, m_window, m_geometry.width, m_geometry.height,
                                DefaultDepth(m_display, m_screen));
        XftDrawChange(m_xftDraw, m_frame);
    }
    UiPaintFrame frame(m_display, m_frame, DefaultVisual(m_display, m_screen),
                       m_geometry.width, m_geometry.height);
    XSetForeground(m_display, m_gc, m_backgroundPixel);
    XFillRectangle(m_display, m_frame, m_gc, 0, 0, static_cast<unsigned int>(m_geometry.width),
                   static_cast<unsigned int>(m_geometry.height));

    int sidebarWidth = 0;
    LayoutAndDrawSidebar(sidebarWidth);
    LayoutAndDrawTopBar(sidebarWidth);
    LayoutAndDrawContent(sidebarWidth);
    if (m_focusedAction >= 0)
    {
        auto actions = KeyboardActions();
        if (m_focusedAction < int(actions.size()))
        {
            auto rect = actions[m_focusedAction].Shrunk(1);
            if (rect.width > 0 && rect.height > 0 && rect.y >= m_contentRect.y &&
                rect.Bottom() <= m_contentRect.Bottom())
            {
                XSetForeground(m_display, m_gc, m_accentPixel);
                XDrawRectangle(m_display, m_frame, m_gc, rect.x, rect.y, rect.width - 1, rect.height - 1);
            }
        }
    }
    LayoutAndDrawBottomBar();
    XCopyArea(m_display, m_frame, m_window, m_gc, 0, 0, m_geometry.width, m_geometry.height, 0, 0);

    XFlush(m_display);
}

void SettingsWindow::LayoutAndDrawSidebar(
    int& outWidth)
{
    int width = std::clamp(m_geometry.width / 5, 176, 220);
    outWidth = width;

    m_sidebarRect = Rect{0, 0, width, m_geometry.height};

    XSetForeground(m_display, m_gc, m_panelPixel);
    XFillRectangle(m_display, m_frame, m_gc, 0, 0, static_cast<unsigned int>(width),
                   static_cast<unsigned int>(m_geometry.height));

    m_categoryRects.clear();

    int y = 12;
    int rowH = std::min(34, (m_geometry.height - 18) / static_cast<int>(m_categories.size()));

    for (std::size_t i = 0; i < m_categories.size(); ++i)
    {
        m_categoryRects.push_back(Rect{0, y, width, rowH});

        bool selected = (static_cast<int>(i) == m_selectedCategory) && m_searchText.empty();

        if (selected)
        {
            UiRound(m_display, m_frame, m_gc, {9, y + 1, width - 18, rowH - 2},
                    UiTheme::Mix(m_panelPixel, m_accentPixel, 26));
            UiRound(m_display, m_frame, m_gc, {9, y + 7, 3, rowH - 14}, m_accentPixel, 1);
        }

        const auto& label = m_categories[i].name;
        const char* icon = label == "Appearance" ? "preferences-desktop-theme"
            : label == "Launcher & Search" ? "edit-find" : label == "Notifications" ? "bell" : label == "Input" ? "input-keyboard"
            : label == "Monitors" || label == "Workspaces" ? "display"
            : label == "Default Applications" || label == "Startup" ? "application-x-executable"
            : label == "Lock Screen" ? "network-lock" : "settings";
        unsigned long textPixel = selected ? m_foregroundPixel : m_mutedPixel;
        UiSymbol(m_display, m_frame, m_gc, {20, y + (rowH - 16) / 2, 16, 16}, icon, textPixel);
        DrawText(45, y + rowH / 2 + m_font.Ascent() / 2, label, textPixel);

        y += rowH;
    }
}

void SettingsWindow::LayoutAndDrawTopBar(
    int sidebarWidth)
{
    const int available = m_geometry.width - sidebarWidth;
    const std::string heading = m_searchText.empty() ? m_categories[m_selectedCategory].name : "Search results";
    const int start = sidebarWidth + kRowPaddingX;
    const int searchWidth = std::clamp(available / 3, 116, 280);
    m_searchRect = {m_geometry.width - 16 - searchWidth, 7, searchWidth, kTopBarHeight - 12};
    XRectangle clip{short(start), 0, static_cast<unsigned short>(std::max(1, m_searchRect.x - start - 10)),
                    kTopBarHeight};
    XftDrawSetClipRectangles(m_xftDraw, 0, 0, &clip, 1);
    TextColor title(m_display, DefaultVisual(m_display, m_screen), DefaultColormap(m_display, m_screen),
                    m_foregroundPixel);
    m_titleFont.DrawString(m_xftDraw, start, 29, heading, title.Get());
    XftDrawSetClip(m_xftDraw, nullptr);

    if (m_searchFocused) UiRound(m_display, m_frame, m_gc, m_searchRect, m_accentPixel);
    UiRound(m_display, m_frame, m_gc, m_searchFocused ? m_searchRect.Shrunk(1) : m_searchRect, m_fieldPixel);
    UiSymbol(m_display, m_frame, m_gc, {m_searchRect.x + 8, m_searchRect.y + 9, 16, 16},
             "edit-find", m_mutedPixel);
    int baseline = m_searchRect.y + m_searchRect.height / 2 + m_font.Ascent() / 2;
    if (m_searchFocused)
        DrawInput(m_searchRect, m_searchText, m_searchRect.x + 32, baseline, m_searchCaret);
    else
        DrawText(m_searchRect.x + 32, baseline, m_searchText.empty() ? "Find a setting" : m_searchText,
                 m_searchText.empty() ? m_mutedPixel : m_foregroundPixel);

}

void SettingsWindow::DrawInput(const Rect& rect, const std::string& value, int start, int baseline, size_t caret)
{
    m_start = start;
    m_value = value;
    if (m_edit.caret != caret) m_edit.Reset(caret);
    bool top = rect.y == m_searchRect.y && m_searchFocused;
    int y = top ? rect.y : std::max(rect.y, m_contentRect.y);
    int h = (top ? rect.Bottom() : std::min(m_contentRect.Bottom(), rect.Bottom())) - y;
    if (h <= 0) return;
    auto line = m_edit.Measure(value, m_font, start, rect.Right() - start - 6);
    XRectangle clip{short(start), short(y), static_cast<unsigned short>(std::max(1, rect.Right() - start - 4)),
                    static_cast<unsigned short>(h)};
    auto set = [&](XRectangle& area)
    {
        XSetClipRectangles(m_display, m_gc, 0, 0, &area, 1, Unsorted);
        XftDrawSetClipRectangles(m_xftDraw, 0, 0, &area, 1);
    };
    set(clip);
    XSetForeground(m_display, m_gc, BlendPixels(m_accentPixel, m_backgroundPixel, .55f));
    if (line.right > line.left)
        XFillRectangle(m_display, m_frame, m_gc, line.left, baseline - m_font.Ascent(), line.right - line.left,
                       m_font.Height());
    DrawText(line.x, baseline, value, m_foregroundPixel);
    XSetForeground(m_display, m_gc, m_accentPixel);
    XFillRectangle(m_display, m_frame, m_gc, line.cursor, baseline - m_font.Ascent(), 2, m_font.Height());
    if (top)
    {
        XSetClipMask(m_display, m_gc, None);
        XftDrawSetClip(m_xftDraw, None);
    }
    else
    {
        XRectangle content{short(m_contentRect.x), short(m_contentRect.y),
                           static_cast<unsigned short>(m_contentRect.width),
                           static_cast<unsigned short>(m_contentRect.height)};
        set(content);
    }
}

std::vector<std::string> SettingsWindow::LocationPaths(const std::string& key) const
{
    for (const auto& field : m_fields)
    {
        if (field.option->key != key) continue;
        std::vector<std::string> paths;
        for (const auto& value : Utils::Split(field.currentValue, ';'))
        {
            auto path = Utils::Trim(value);
            if (!path.empty() && std::find(paths.begin(), paths.end(), path) == paths.end())
                paths.push_back(std::move(path));
        }
        return paths;
    }
    return {};
}

void SettingsWindow::SetLocationPaths(const std::string& key, const std::vector<std::string>& paths)
{
    for (auto& field : m_fields)
    {
        if (field.option->key != key) continue;
        field.currentValue.clear();
        for (const auto& path : paths)
        {
            if (!field.currentValue.empty()) field.currentValue += ";";
            field.currentValue += path;
        }
        ValidateField(field);
        return;
    }
}

void SettingsWindow::DrawSearch(int x, int& y, int width)
{
    const bool enabled = FileSearchEnabled();
    std::string status = "Index paused · Saved index retained";
    if (enabled)
    {
        std::ifstream input(SearchPaths::Cache() / "status");
        if (!std::getline(input, status)) status = "Waiting for index status…";
    }
    UiRound(m_display, m_frame, m_gc, {x, y, width, 39}, m_panelPixel);
    UiSymbol(m_display, m_frame, m_gc, {x + 10, y + 10, 18, 18}, "drive-harddisk",
             enabled ? m_accentPixel : m_mutedPixel);
    m_rebuild = {x + width - 105, y + 5, 99, 29};
    DrawButton(m_rebuild, "Rebuild", enabled, false);
    auto clipped = [&](int left, int top, int right, const std::string& value, unsigned long color)
    {
        if (right <= left) return;
        if (m_font.TextWidth(value) <= right - left) DrawText(left, top, value, color);
        else
        {
            size_t length = 0;
            int limit = right - left - m_font.TextWidth("…");
            while (length < value.size())
            {
                size_t next = Utils::Utf8NextBoundary(value, length);
                if (m_font.TextWidth(value.substr(0, next)) > limit) break;
                length = next;
            }
            DrawText(left, top, value.substr(0, length) + "…", color);
        }
    };
    clipped(x + 35, y + 24, m_rebuild.x - 10, status, m_foregroundPixel);
    y += 52;
    DrawText(x, y + 21, "Search locations", m_foregroundPixel);
    m_addFolder = {x + width - 105, y, 105, 29};
    DrawButton(m_addFolder, "+ Add folder", true, true);
    y += 36;

    m_locationActions.clear();
    auto disabled = LocationPaths("launcher.disabled_volumes");
    auto custom = LocationPaths("launcher.search_directories");
    auto excluded = LocationPaths("launcher.excluded_directories");
    auto roots = m_locations;
    const auto* home = std::getenv("HOME");
    if (roots.empty() && home && *home) roots.emplace_back(home);
    auto location = [&](const std::string& path, bool removable, bool exclusion)
    {
        const bool isHome = home && path == home;
        auto label = isHome ? "Home folder" : std::filesystem::path(path).filename().string();
        if (label.empty()) label = path;
        const int removeX = x + width - 32;
        const int switchX = x + width - 86;
        UiRound(m_display, m_frame, m_gc, {x, y, width, 43}, m_panelPixel);
        UiRound(m_display, m_frame, m_gc, {x + 8, y + 7, 29, 29},
                UiTheme::Mix(m_panelPixel, m_accentPixel, 18), 6);
        const char* icon = isHome ? "user-home" : removable ? "folder" : "drive-harddisk";
        UiSymbol(m_display, m_frame, m_gc, {x + 13, y + 12, 19, 19}, icon, m_accentPixel);
        clipped(x + 48, y + 17, switchX - 8, label, m_foregroundPixel);
        clipped(x + 48, y + 35, switchX - 8, isHome ? "Personal files" : path, m_mutedPixel);
        if (!exclusion)
        {
            DrawSwitch({switchX, y + 11, 38, 21}, std::find(disabled.begin(), disabled.end(), path) == disabled.end());
            m_locationActions.push_back({{x, y, width - (removable ? 42 : 0), 43},
                                         "launcher.disabled_volumes", path});
        }
        if (removable)
        {
            UiSymbol(m_display, m_frame, m_gc, {removeX, y + 12, 18, 18}, "edit-delete", m_mutedPixel);
            m_locationActions.push_back({{removeX - 7, y, 39, 43},
                exclusion ? "launcher.excluded_directories" : "launcher.search_directories", path});
        }
        y += 49;
    };
    for (const auto& path : roots) location(path, std::find(custom.begin(), custom.end(), path) != custom.end(), false);
    for (const auto& path : custom)
        if (std::find(roots.begin(), roots.end(), path) == roots.end()) location(path, true, false);
    y += 6;
    DrawText(x, y + 21, "Excluded folders", m_foregroundPixel);
    m_addExclusion = {x + width - 122, y, 122, 29};
    DrawButton(m_addExclusion, "+ Add exclusion", true, false);
    y += 36;
    if (excluded.empty())
    {
        DrawText(x + 8, y + 17, "No custom exclusions", m_mutedPixel);
        y += 26;
    }
    for (const auto& path : excluded) location(path, true, true);
    m_searchAdvancedRect = {x, y, width, 31};
    DrawButton(m_searchAdvancedRect, m_searchAdvanced ? "Hide advanced search settings" : "Advanced search settings",
               true, false);
    y += 39;
}

void SettingsWindow::LayoutAndDrawContent(
    int sidebarWidth)
{
    m_contentRect = Rect{
        sidebarWidth, kTopBarHeight,
        m_geometry.width - sidebarWidth,
        m_geometry.height - kTopBarHeight - kBottomBarHeight};

    XRectangle clip{
        static_cast<short>(m_contentRect.x), static_cast<short>(m_contentRect.y),
        static_cast<unsigned short>(std::max(0, m_contentRect.width)),
        static_cast<unsigned short>(std::max(0, m_contentRect.height))};

    UiPaintFrame::Clip(m_frame, &m_contentRect);
    XSetClipRectangles(m_display, m_gc, 0, 0, &clip, 1, Unsorted);
    XftDrawSetClipRectangles(m_xftDraw, 0, 0, &clip, 1);

    int x = m_contentRect.x + kRowPaddingX;
    int width = std::max(100, m_contentRect.width - kRowPaddingX * 2);
    int y = m_contentRect.y - m_scrollOffset + 12;

    const bool general = m_searchText.empty() && m_categories[m_selectedCategory].name == "General";
    const bool searchPage = m_searchText.empty() && m_categories[m_selectedCategory].name == "Launcher & Search";
    m_interactiveActions.clear();
    if (m_searchText.empty() && m_categories[m_selectedCategory].name == "Input")
        DrawKeyboardLayouts(x, y, width);
    if (m_searchText.empty() && m_categories[m_selectedCategory].name == "Startup")
    {
        DrawAutostart(x, y, width);
        DrawBootSplash(x, y, width);
    }
    if (m_searchText.empty() && m_categories[m_selectedCategory].name == "Wallpaper")
        DrawWallpaper(x, y, width);
    else
        m_wallpaperOutputsLoaded = false;
    m_generalAdvancedRect = {};
    if (general)
    {
        DrawText(x, y + 18, "Window management", m_accentPixel);
        y += 29;
    }
    if (DefaultsVisible()) DrawDefaults(x, y, width);
    bool searching = !m_searchText.empty();
    std::string lastGroup;
    std::string lastCategory;

    std::vector<Field*> fields = VisibleFields();
    std::vector<RawBlockPanel*> blocks = VisibleRawBlocks();

    for (Field* field : fields)
    {
        if (searching && field->option->category != lastCategory)
        {
            lastCategory = field->option->category;
            lastGroup.clear();
            DrawText(x, y + m_boldFont.Ascent(), lastCategory, m_accentPixel);
            y += kGroupHeaderGap;
        }

        if (!field->option->group.empty() && field->option->group != lastGroup)
        {
            lastGroup = field->option->group;
            DrawText(x, y + m_font.Ascent(), lastGroup, m_mutedPixel);
            y += kGroupHeaderGap - 4;
        }
        else if (field->option->group.empty())
        {
            lastGroup.clear();
        }

        int rowHeight = 0;
        LayoutAndDrawField(*field, x, y, width, rowHeight);
        y += rowHeight;
        if (searchPage && field->option->key == "launcher.file_search") DrawSearch(x, y, width);
        if (general && field->option->key == "general.focus_follows_mouse")
        {
            m_generalAdvancedRect = {x, y + 4, width, 32};
            DrawButton(m_generalAdvancedRect, m_generalAdvanced ? "Hide advanced tiling settings" : "Advanced tiling settings",
                       true, false);
            y += 45;
        }
    }

    if (NotificationsVisible()) DrawNotifications(x, y, width);
    if (searching || m_categories[m_selectedCategory].name == "Input")
        DrawKeybindings(x, y, width, searching);

    for (RawBlockPanel* panel : blocks)
    {
        if (searching && panel->category != lastCategory)
        {
            lastCategory = panel->category;
            DrawText(x, y + m_boldFont.Ascent(), lastCategory, m_accentPixel);
            y += kGroupHeaderGap;
        }

        int rowHeight = 0;
        LayoutAndDrawRawBlock(*panel, x, y, width, rowHeight);
        y += rowHeight;
    }

    m_contentTotalHeight = (y + m_scrollOffset) - m_contentRect.y;
    if (m_contentTotalHeight > m_contentRect.height)
    {
        int h = m_contentRect.height;
        XSetForeground(m_display, m_gc, m_mutedPixel);
        XFillRectangle(m_display, m_frame, m_gc, m_contentRect.Right() - 5,
                       m_contentRect.y + m_scrollOffset * h / m_contentTotalHeight, 3,
                       std::max(6, h * h / m_contentTotalHeight));
    }

    UiPaintFrame::Clip(m_frame, nullptr);
    XSetClipMask(m_display, m_gc, None);
    XftDrawSetClip(m_xftDraw, None);
}

void SettingsWindow::LayoutAndDrawField(
    Field& field,
    int x,
    int y,
    int width,
    int& outHeight)
{
    int rowTop = y;
    int rowH = kRowHeight;
    if (field.option->key == ModeKey)
    {
        rowH = 76;
        field.infoIconRect = {};
        field.rowRect = {x, y, width, rowH};
        field.widgetRect = field.rowRect;
        const int half = width / 2;
        for (int i = 0; i < 2; ++i)
        {
            const std::string label = i ? "Adaptive" : "Rules";
            bool on = field.currentValue == label;
            Rect card{x + i * half, y, half - 5, rowH};
            UiRound(m_display, m_frame, m_gc, card,
                    on ? UiTheme::Mix(m_panelPixel, m_accentPixel, 24) : m_panelPixel, 8);
            UiSymbol(m_display, m_frame, m_gc, {card.x + 12, y + 12, 20, 20},
                     i ? "preferences-desktop-theme" : "settings", m_accentPixel);
            DrawText(card.x + 44, y + 26, label, m_foregroundPixel);
            if (half >= 232)
                DrawText(card.x + 12, y + 54, i ? "Learn from deliberate moves" : "Follow explicit placement rules",
                         m_mutedPixel);
            if (on) UiSymbol(m_display, m_frame, m_gc, {card.Right() - 27, y + 13, 16, 16},
                             "emblem-ok", m_accentPixel);
        }
        if (m_focusedField == &field)
        {
            XSetForeground(m_display, m_gc, m_accentPixel);
            XDrawRectangle(m_display, m_frame, m_gc, x, y, width - 5, rowH - 1);
        }
        outHeight = rowH + 9;
        return;
    }
    UiRound(m_display, m_frame, m_gc, {x, y, width, rowH}, m_panelPixel, 7);

    field.infoIconRect = Rect{x, y + (rowH - kInfoIconSize) / 2, kInfoIconSize, kInfoIconSize};

    UiRound(m_display, m_frame, m_gc, {field.infoIconRect.x, field.infoIconRect.y, kInfoIconSize, kInfoIconSize}, m_mutedPixel, 20);

    int iw = m_font.TextWidth("i");
    DrawText(
        field.infoIconRect.x + (kInfoIconSize - iw) / 2,
        field.infoIconRect.y + kInfoIconSize / 2 + m_font.Ascent() / 2 - 1,
        "i", m_backgroundPixel);

    int labelX = x + kInfoIconSize + 10;
    bool dirty = FieldDirty(field);

    if (dirty)
    {
        UiRound(m_display, m_frame, m_gc, {labelX, y + rowH / 2 - 3, 6, 6}, m_accentPixel, 20);
        labelX += 12;
    }

    DrawText(labelX, y + rowH / 2 + m_font.Ascent() / 2, HumanizeKey(field.option->key), m_foregroundPixel);

    int widgetH = 26;
    int widgetW = std::min(kWidgetWidth, std::max(120, width / 2));
    int widgetX = x + width - widgetW;
    int widgetY = y + (rowH - widgetH) / 2;

    bool isFocused = (m_focusedField == &field);

    if (IsInteractiveField(field))
    {
        field.widgetRect = {widgetX, widgetY, widgetW, widgetH};
        UiRound(m_display, m_frame, m_gc, field.widgetRect, isFocused ? m_accentPixel : m_fieldPixel, 6);
        if (isFocused) UiRound(m_display, m_frame, m_gc, field.widgetRect.Shrunk(1), m_fieldPixel, 5);
        auto label = InteractiveSummary(field);
        if (widgetW < 225 && field.option->key.starts_with("mouse.") && label.ends_with(" button"))
            label.resize(label.size() - 7);
        while (!label.empty() && m_font.TextWidth(label) > widgetW - 34)
            label.resize(Utils::Utf8PrevBoundary(label, label.size()));
        DrawText(widgetX + 8, widgetY + (widgetH + m_font.Ascent()) / 2, label, m_foregroundPixel);
        UiSymbol(m_display, m_frame, m_gc, {widgetX + widgetW - 22, widgetY + 5, 16, 16}, "go-next", m_mutedPixel);
    }
    else if (field.option->key == "launcher.file_search" || field.option->key == "notifications.enabled" || field.option->key.starts_with("bar.show_"))
    {
        bool on = field.currentValue == "true";
        field.widgetRect = {labelX, y, x + width - labelX, rowH};
        int left = x + width - 48, top = widgetY + 3;
        DrawSwitch({left, top, 39, 21}, on);
        if (isFocused)
        {
            XSetForeground(m_display, m_gc, m_accentPixel);
            XDrawRectangle(m_display, m_frame, m_gc, left - 3, top - 3, 53, 29);
        }
    }
    else if (field.option->type == ConfigValueType::Boolean)
    {
        widgetW = kCheckboxSize;
        widgetH = kCheckboxSize;
        widgetX = x + width - widgetW;
        widgetY = y + (rowH - widgetH) / 2;
        field.widgetRect = Rect{widgetX, widgetY, widgetW, widgetH};
        DrawCheckbox(field.widgetRect, field.currentValue == "true");
        if (isFocused)
        {
            XSetForeground(m_display, m_gc, m_accentPixel);
            XDrawRectangle(m_display, m_frame, m_gc, widgetX - 3, widgetY - 3, widgetW + 5, widgetH + 5);
        }
    }
    else
    {
        field.widgetRect = Rect{widgetX, widgetY, widgetW, widgetH};

        bool hasError = !field.error.empty();
        if (hasError || isFocused)
            UiRound(m_display, m_frame, m_gc, field.widgetRect, hasError ? m_errorPixel : m_accentPixel);
        UiRound(m_display, m_frame, m_gc, hasError || isFocused ? field.widgetRect.Shrunk(1) : field.widgetRect,
                m_fieldPixel, 6);

        int textX = widgetX + 8;

        if (field.option->type == ConfigValueType::Color)
        {
            unsigned long swatch = ParseColorLiteral(field.currentValue, m_borderPixel);
            XSetForeground(m_display, m_gc, swatch);
            XFillRectangle(m_display, m_frame, m_gc, widgetX + 4, widgetY + 4, 18,
                           static_cast<unsigned int>(widgetH - 8));
            XSetForeground(m_display, m_gc, m_borderPixel);
            XDrawRectangle(m_display, m_frame, m_gc, widgetX + 4, widgetY + 4, 17,
                           static_cast<unsigned int>(widgetH - 9));
            textX = widgetX + 4 + 18 + 8;
        }

        int baseline = widgetY + widgetH / 2 + m_font.Ascent() / 2;
        if (isFocused && field.option->type != ConfigValueType::Enum)
            DrawInput(field.widgetRect, field.currentValue, textX, baseline, m_fieldCaret);
        else
        {
            auto displayValue = field.currentValue;
            int limit = widgetX + widgetW - textX - 24;
            if (m_font.TextWidth(displayValue) > limit)
            {
                size_t p = 0;
                while (p < displayValue.size() && m_font.TextWidth(displayValue.substr(0, p)) < limit - 10)
                    p = Utils::Utf8NextBoundary(displayValue, p);
                displayValue.resize(p);
                displayValue += "…";
            }
            DrawText(textX, baseline, displayValue, m_foregroundPixel);
        }
        if (field.option->type == ConfigValueType::Enum)
            DrawText(widgetX + widgetW - 18, baseline, "▾", m_mutedPixel);
    }

    int consumed = rowH;

    if (!field.error.empty())
    {
        DrawText(x + width - kWidgetWidth, y + rowH + 14, field.error, m_errorPixel);
        consumed += 20;
    }

    if (field.infoExpanded)
    {
        int panelY = rowTop + consumed;

        std::vector<std::string> descLines = WrapText(field.option->description, width - 24);

        std::string defaultText = "Default: " + (field.option->defaultValue.empty() ? std::string("(empty)") : field.option->defaultValue);
        std::vector<std::string> defaultLines = WrapText(defaultText, width - 24);

        std::vector<std::string> allowedLines;

        if (field.option->type == ConfigValueType::Enum)
        {
            std::string allowed = "Allowed values: ";

            for (std::size_t i = 0; i < field.option->enumValues.size(); ++i)
            {
                if (i > 0) allowed += ", ";
                allowed += field.option->enumValues[i];
            }

            allowedLines = WrapText(allowed, width - 24);
        }

        int panelHeight = 12
            + static_cast<int>(descLines.size()) * 18
            + 6 + static_cast<int>(defaultLines.size()) * 18
            + (allowedLines.empty() ? 0 : 6 + static_cast<int>(allowedLines.size()) * 18)
            + 10;

        XSetForeground(m_display, m_gc, m_panelPixel);
        XFillRectangle(m_display, m_frame, m_gc, x, panelY, static_cast<unsigned int>(width),
                       static_cast<unsigned int>(panelHeight));

        int ty = panelY + 12 + m_font.Ascent();

        for (const std::string& line : descLines) { DrawText(x + 12, ty, line, m_mutedPixel); ty += 18; }

        ty += 6;
        for (const std::string& line : defaultLines) { DrawText(x + 12, ty, line, m_mutedPixel); ty += 18; }

        if (!allowedLines.empty())
        {
            ty += 6;
            for (const std::string& line : allowedLines) { DrawText(x + 12, ty, line, m_mutedPixel); ty += 18; }
        }

        consumed += panelHeight;
    }

    field.rowRect = Rect{x, rowTop, width, consumed};
    outHeight = consumed + 6;
}

void SettingsWindow::LayoutAndDrawRawBlock(
    RawBlockPanel& panel,
    int x,
    int y,
    int width,
    int& outHeight)
{
    if (panel.kind != RawBlockPanel::Kind::RawText)
    {
        LayoutAndDrawStructuredBlock(panel, x, y, width, outHeight);
        return;
    }

    int titleY = y + m_boldFont.Ascent();
    DrawText(x, titleY, panel.title, m_foregroundPixel);

    if (RawBlockDirty(panel))
    {
        int tw = m_font.TextWidth(panel.title);
        UiRound(m_display, m_frame, m_gc, {x + tw + 10, y + 4, 6, 6}, m_accentPixel, 20);
    }

    int helpY = titleY + 20;
    std::vector<std::string> helpLines = WrapText(panel.helpText, width);

    for (const std::string& line : helpLines)
    {
        DrawText(x, helpY, line, m_mutedPixel);
        helpY += 16;
    }

    int textAreaY = helpY + 6;
    int visibleLines = std::clamp(static_cast<int>(panel.lines.size()) + 1, kRawBlockMinLines, kRawBlockMaxLines);
    int textAreaH = visibleLines * kRawBlockLineH + 12;

    panel.textAreaRect = Rect{x, textAreaY, width, textAreaH};

    XSetForeground(m_display, m_gc, m_fieldPixel);
    XFillRectangle(m_display, m_frame, m_gc, x, textAreaY, static_cast<unsigned int>(width),
                   static_cast<unsigned int>(textAreaH));

    XSetForeground(m_display, m_gc, (m_focusedRawBlock == &panel) ? m_accentPixel : m_borderPixel);
    XDrawRectangle(m_display, m_frame, m_gc, x, textAreaY, static_cast<unsigned int>(width - 1),
                   static_cast<unsigned int>(textAreaH - 1));

    XRectangle innerClip{
        static_cast<short>(x), static_cast<short>(textAreaY),
        static_cast<unsigned short>(width), static_cast<unsigned short>(textAreaH)};
    XftDrawSetClipRectangles(m_xftDraw, 0, 0, &innerClip, 1);

    int ly = textAreaY + 6 + m_font.Ascent();

    for (std::size_t i = 0; i < panel.lines.size() && static_cast<int>(i) < kRawBlockMaxLines; ++i)
    {
        bool lineHasError = i < panel.lineErrors.size() && !panel.lineErrors[i].empty();
        if (m_focusedRawBlock == &panel && panel.caretRow == i)
            DrawInput({x, ly - m_font.Ascent(), width, m_font.Height()}, panel.lines[i], x + 8, ly,
                      panel.caretCol);
        else
            DrawText(x + 8, ly, panel.lines[i], lineHasError ? m_errorPixel : m_foregroundPixel);

        ly += kRawBlockLineH;
    }

    // Back to the whole content area's own clip (set by
    // LayoutAndDrawContent, which is still mid-loop at this point) -
    // NOT XftDrawSetClip(..., None), which would remove clipping
    // entirely for every row drawn after this one this pass.
    XRectangle contentClip{
        static_cast<short>(m_contentRect.x), static_cast<short>(m_contentRect.y),
        static_cast<unsigned short>(std::max(0, m_contentRect.width)),
        static_cast<unsigned short>(std::max(0, m_contentRect.height))};
    XftDrawSetClipRectangles(m_xftDraw, 0, 0, &contentClip, 1);

    std::string firstError;

    for (const std::string& error : panel.lineErrors)
    {
        if (!error.empty()) { firstError = error; break; }
    }

    int afterY = textAreaY + textAreaH;

    if (!firstError.empty())
    {
        DrawText(x, afterY + 14, "Line error: " + firstError, m_errorPixel);
        afterY += 20;
    }

    panel.rect = Rect{x, y, width, afterY - y};
    outHeight = (afterY - y) + 20;
}

void SettingsWindow::LayoutAndDrawStructuredBlock(
    RawBlockPanel& panel,
    int x,
    int y,
    int width,
    int& outHeight)
{
    int titleY = y + m_boldFont.Ascent();
    DrawText(x, titleY, panel.title, m_foregroundPixel);

    if (RawBlockDirty(panel))
    {
        int tw = m_font.TextWidth(panel.title);
        UiRound(m_display, m_frame, m_gc, {x + tw + 10, y + 4, 6, 6}, m_accentPixel, 20);
    }

    int helpY = titleY + 20;
    std::vector<std::string> helpLines = WrapText(panel.helpText, width);

    for (const std::string& line : helpLines)
    {
        DrawText(x, helpY, line, m_mutedPixel);
        helpY += 16;
    }

    int rowY = helpY + 10;

    panel.rowRects.assign(panel.lines.size(), RawBlockPanel::RowRects{});

    // Draws one labelled text cell, with the caret if this exact
    // (row, cell) is the one currently focused - shared by every
    // text cell below, both WindowRule's and Monitor's.
    auto drawCell = [&](const Rect& rect, const std::string& placeholder, const std::string& value,
                         std::size_t row, StructuredCell cell, const std::string& leadingIcon = {})
    {
        bool focused = (m_focusedRawBlock == &panel) && (panel.caretRow == row) && (m_focusedCell == cell);

        XSetForeground(m_display, m_gc, m_fieldPixel);
        XFillRectangle(m_display, m_frame, m_gc, rect.x, rect.y, static_cast<unsigned int>(rect.width),
                       static_cast<unsigned int>(rect.height));
        XSetForeground(m_display, m_gc, focused ? m_accentPixel : m_borderPixel);
        XDrawRectangle(m_display, m_frame, m_gc, rect.x, rect.y, static_cast<unsigned int>(rect.width - 1),
                       static_cast<unsigned int>(rect.height - 1));

        int textStartX = rect.x + 6;
        if (!leadingIcon.empty() && m_settingsIcons &&
            rect.y >= m_contentRect.y && rect.Bottom() <= m_contentRect.Bottom())
        {
            if (auto* cr = UiPaintFrame::Context(m_frame))
            {
                const Rect iconBox{rect.x + 5, rect.y + (rect.height - 16) / 2, 16, 16};
                if (m_settingsIcons->Draw(cr, leadingIcon, iconBox, m_foregroundPixel))
                    textStartX = rect.x + 25;
            }
        }
        bool showingPlaceholder = value.empty() && !focused;

        XRectangle clip{
            static_cast<short>(rect.x), static_cast<short>(rect.y),
            static_cast<unsigned short>(rect.width), static_cast<unsigned short>(rect.height)};
        XftDrawSetClipRectangles(m_xftDraw, 0, 0, &clip, 1);

        int baseline = rect.y + rect.height / 2 + m_font.Ascent() / 2;
        if (focused)
            DrawInput(rect, value, textStartX, baseline, panel.caretCol);
        else
            DrawText(textStartX, baseline, showingPlaceholder ? placeholder : value,
                     showingPlaceholder ? m_mutedPixel : m_foregroundPixel);

        XRectangle contentClip{
            static_cast<short>(m_contentRect.x), static_cast<short>(m_contentRect.y),
            static_cast<unsigned short>(std::max(0, m_contentRect.width)),
            static_cast<unsigned short>(std::max(0, m_contentRect.height))};
        XftDrawSetClipRectangles(m_xftDraw, 0, 0, &contentClip, 1);
    };

    for (std::size_t i = 0; i < panel.lines.size(); ++i)
    {
        RawBlockPanel::RowRects rowRects;
        int rx = x;

        if (panel.kind == RawBlockPanel::Kind::WindowRule)
        {
            LoadStartupApps();
            WindowRuleDraft draft = ParseWindowRuleDraft(panel.lines[i]);

            // Line 1: WHICH windows - the application (exact `app:` key,
            // or a legacy `class:` substring), plus the optional
            // instance/title selectors.
            rowRects.removeRect = Rect{x + width - kStructuredRemoveW, rowY, kStructuredRemoveW, kStructuredRowH};

            int fieldsRight = rowRects.removeRect.x - kStructuredFieldGap;
            int fieldsTotalW = std::max(0, fieldsRight - rx);
            int firstW = std::max(100, fieldsTotalW / 2);
            int smallW = std::max(60, (fieldsTotalW - firstW - 2 * kStructuredFieldGap) / 2);

            auto ruleMatch = AppIdentity::MatchWindowRuleIdentity(
                m_startupApps, draft.appText, draft.classText);
            rowRects.classRect = Rect{rx, rowY, firstW, kStructuredRowH};
            drawCell(rowRects.classRect,
                     draft.firstCellIsClass() ? "class:" : "application, e.g. firefox",
                     draft.firstCellIsClass() ? draft.classText : draft.appText,
                     i, StructuredCell::Class, ruleMatch.icon);
            rx += firstW + kStructuredFieldGap;

            rowRects.instanceRect = Rect{rx, rowY, smallW, kStructuredRowH};
            drawCell(rowRects.instanceRect, "instance:", draft.instanceText, i, StructuredCell::Instance);
            rx += smallW + kStructuredFieldGap;

            rowRects.titleRect = Rect{rx, rowY, std::max(60, fieldsRight - rx), kStructuredRowH};
            drawCell(rowRects.titleRect, "title:", draft.titleText, i, StructuredCell::Title);

            DrawButton(rowRects.removeRect, "x", true, false);

            // Line 2: WHICH KIND of that application's windows - the
            // window's WM_WINDOW_ROLE and _NET_WM_WINDOW_TYPE. Empty/Any
            // means every window of the application. This is what keeps
            // a browser and its Picture-in-Picture overlay (same WM_CLASS,
            // different role) in separate rules.
            int kindY = rowY + kStructuredRowH + 4;
            int kx = x;

            rowRects.roleRect = Rect{kx, kindY, kStructuredRoleW, kStructuredRowH};
            drawCell(rowRects.roleRect, "role: any (e.g. PictureInPicture)", draft.roleText, i, StructuredCell::Role);
            kx += kStructuredRoleW + kStructuredFieldGap;

            rowRects.typeRect = Rect{kx, kindY, kStructuredChoiceW, kStructuredRowH};
            DrawButton(rowRects.typeRect, "Type: " + (draft.typeText.empty() ? std::string("Any") : draft.typeText), true, false);
            kx += kStructuredChoiceW + kStructuredFieldGap;

            DrawText(kx, kindY + kStructuredRowH / 2 + m_font.Ascent() / 2,
                     "Window kind: " + draft.KindDescription(),
                     draft.roleText.empty() && draft.typeText.empty() ? m_mutedPixel : m_accentPixel);

            // Line 3: WHAT to do with them - every choice has an
            // explicit Default meaning "no opinion". Indented to line up
            // under the application cell.
            int line2Y = kindY + kStructuredRowH + 4;
            int bx = x;

            rowRects.workspaceRect = Rect{bx, line2Y, kStructuredWorkspaceLabelW, kStructuredRowH};
            drawCell(rowRects.workspaceRect, "Workspace", draft.workspaceText, i, StructuredCell::Workspace);
            bx += kStructuredWorkspaceLabelW + kStructuredFieldGap;

            rowRects.horizontalRect = Rect{bx, line2Y, kStructuredChoiceW, kStructuredRowH};
            DrawButton(rowRects.horizontalRect, std::string("Horizontal: ") + kHorizontalLabels[static_cast<std::size_t>(draft.horizontalIndex)], true, false);
            bx += kStructuredChoiceW + kStructuredFieldGap;

            rowRects.verticalRect = Rect{bx, line2Y, kStructuredChoiceW, kStructuredRowH};
            DrawButton(rowRects.verticalRect, std::string("Vertical: ") + kVerticalLabels[static_cast<std::size_t>(draft.verticalIndex)], true, false);
            bx += kStructuredChoiceW + kStructuredFieldGap;

            rowRects.modeRect = Rect{bx, line2Y, kStructuredChoiceW + 20, kStructuredRowH};
            DrawButton(rowRects.modeRect, std::string("Mode: ") + kModeLabels[static_cast<std::size_t>(draft.modeIndex)], true, false);

            rowY += 2 * (kStructuredRowH + 4); // the second and third lines (the common bottom of the loop adds the first)
        }
        else // Monitor
        {
            rowRects.removeRect = Rect{x + width - kStructuredRemoveW, rowY, kStructuredRemoveW, kStructuredRowH};
            rowRects.workspaceRect = Rect{
                rowRects.removeRect.x - kStructuredFieldGap - kStructuredWorkspaceW,
                rowY, kStructuredWorkspaceW, kStructuredRowH};

            int outputW = std::max(80, rowRects.workspaceRect.x - kStructuredFieldGap - rx);
            rowRects.outputRect = Rect{rx, rowY, outputW, kStructuredRowH};

            MonitorRuleDraft draft = ParseMonitorRuleDraft(panel.lines[i]);
            drawCell(rowRects.outputRect, "e.g. HDMI-1", draft.outputText, i, StructuredCell::Output);
            drawCell(rowRects.workspaceRect, "WS", draft.workspaceText, i, StructuredCell::Workspace);

            DrawButton(rowRects.removeRect, "x", true, false);
        }

        panel.rowRects[i] = rowRects;
        rowY += kStructuredRowH;

        bool lineHasError = i < panel.lineErrors.size() && !panel.lineErrors[i].empty();

        if (lineHasError)
        {
            DrawText(x, rowY + 14, panel.lineErrors[i], m_errorPixel);
            rowY += 20;
        }

        // A window rule is three lines tall, so leave a clearly bigger gap
        // BETWEEN rules than between a rule's own two lines - otherwise
        // it's impossible to tell which pair of lines belongs together.
        rowY += kStructuredRowGap + (panel.kind == RawBlockPanel::Kind::WindowRule ? 12 : 0);
    }

    panel.addRowButtonRect = Rect{x, rowY, kStructuredAddButtonW, kStructuredAddButtonH};
    DrawButton(panel.addRowButtonRect, (panel.kind == RawBlockPanel::Kind::Monitor) ? "+ Add monitor rule" : "+ Add rule", true, false);
    rowY += kStructuredAddButtonH;

    panel.rect = Rect{x, y, width, rowY - y};
    outHeight = (rowY - y) + 20;
}

void SettingsWindow::LayoutAndDrawBottomBar()
{
    int barY = m_geometry.height - kBottomBarHeight;

    XSetForeground(m_display, m_gc, m_panelPixel);
    XFillRectangle(m_display, m_frame, m_gc, m_sidebarRect.width, barY,
                   static_cast<unsigned int>(m_geometry.width - m_sidebarRect.width),
                   static_cast<unsigned int>(kBottomBarHeight));

    int buttonW = 100;
    int buttonH = 30;
    int gap = 10;
    int bx = m_geometry.width - gap - buttonW;
    int by = barY + (kBottomBarHeight - buttonH) / 2;

    m_saveButtonRect = Rect{bx, by, buttonW, buttonH};
    bx -= buttonW + gap;
    m_resetButtonRect = Rect{bx, by, buttonW, buttonH};

    DrawButton(m_resetButtonRect, DefaultsVisible() ? "Reload" : "Reset", true, false);
    DrawButton(m_saveButtonRect, "Save", true, true);

    std::string status = m_statusMessage;

    if (status.empty() && !DefaultsVisible() && AnyDirty())
        status = "Unsaved changes.";

    const int start = m_sidebarRect.width + kRowPaddingX;
    const int available = m_resetButtonRect.x - start - 10;
    if (!status.empty() && available > 15)
    {
        auto lines = WrapText(status, available);
        if (lines.size() > 2)
        {
            lines.resize(2);
            lines.back() += "…";
        }
        const int lineHeight = m_font.Height();
        int baseline = barY + (kBottomBarHeight - lineHeight * static_cast<int>(lines.size())) / 2 + m_font.Ascent();
        for (auto line : lines)
        {
            if (m_font.TextWidth(line) > available)
            {
                while (!line.empty() && m_font.TextWidth(line + "…") > available)
                    line.resize(Utils::Utf8PrevBoundary(line, line.size()));
                if (!line.empty()) line += "…";
            }
            DrawText(start, baseline, line, m_mutedPixel);
            baseline += lineHeight;
        }
    }
}

}
