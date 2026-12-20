#include "ScreenCapture.h"

#include "CaptureState.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/XShm.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xdamage.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrandr.h>

#include <sys/ipc.h>
#include <sys/shm.h>

#include <bit>
#include <cstdint>
#include <optional>
#include <set>
#include <utility>

namespace Kohiko
{
namespace
{
// The share process is single-threaded. Only trap expected errors on
// its capture connection, leaving the UI connection's handler intact.
Display* captureDisplay = nullptr;
bool captureError = false;
XErrorHandler previousErrorHandler = nullptr;

int OnCaptureError(Display* display, XErrorEvent* event)
{
    if (display == captureDisplay)
    {
        captureError = true;
        return 0;
    }
    return previousErrorHandler ? previousErrorHandler(display, event) : 0;
}

struct XFreeData
{
    void operator()(void* data) const { if (data) XFree(data); }
};
template<typename T> using XData = std::unique_ptr<T, XFreeData>;

struct Output
{
    RROutput id;
    std::string name;
    Rect rect;
};

struct WorkspaceOutput
{
    Rect rect;
    unsigned long workspace;
    Window panel;
};

struct CaptureGate
{
    Window owner = None;
    unsigned long generation = 0;
    unsigned long workspaceCount = 0;
    std::vector<WorkspaceOutput> outputs;
};

bool Overlaps(const Rect& a, const Rect& b)
{
    return a.x < b.Right() && b.x < a.Right() && a.y < b.Bottom() && b.y < a.Bottom();
}

bool Encloses(const Rect& outer, const Rect& inner)
{
    return inner.width > 0 && inner.height > 0 && outer.Contains({inner.x, inner.y}) &&
        inner.Right() <= outer.Right() && inner.Bottom() <= outer.Bottom();
}

constexpr int maxFrameEdge = 8192;
constexpr int maxFramePixels = 3840 * 2160 + 512 * 512;

bool SupportedSize(const Rect& rect)
{
    return rect.width > 0 && rect.height > 0 && rect.width <= maxFrameEdge &&
           rect.height <= maxFrameEdge && 1LL * rect.width * rect.height <= maxFramePixels;
}

class FrameImage
{
public:
    explicit FrameImage(Display* display) : m_display(display) {}
    ~FrameImage() { Reset(); }

    void Reset()
    {
        if (m_attached)
        {
            XShmDetach(m_display, &m_segment);
            XSync(m_display, False);
            m_attached = false;
        }
        if (m_image)
        {
            if (m_segment.shmaddr)
                m_image->data = nullptr;
            XDestroyImage(m_image);
            m_image = nullptr;
        }
        if (m_segment.shmaddr)
            shmdt(m_segment.shmaddr);
        m_segment = {};
    }

    XImage* Read(Drawable drawable, const Rect& area, Visual* visual, int depth, bool useShm)
    {
        if (m_image && (!m_attached || m_image->width != area.width ||
                        m_image->height != area.height || m_image->depth != depth ||
                        m_visual != visual))
            Reset();
        if (!m_image && useShm && !m_shmFailed)
            PrepareShm(area, visual, depth);
        if (m_attached)
            return XShmGetImage(m_display, drawable, m_image, area.x, area.y, AllPlanes) ? m_image : nullptr;

        m_image = XGetImage(m_display, drawable, area.x, area.y, area.width,
                            area.height, AllPlanes, ZPixmap);
        return m_image;
    }

private:
    void PrepareShm(const Rect& area, Visual* visual, int depth)
    {
        m_visual = visual;
        m_image = XShmCreateImage(m_display, visual, depth, ZPixmap, nullptr,
                                  &m_segment, area.width, area.height);
        if (m_image)
        {
            const auto bytes = static_cast<size_t>(m_image->bytes_per_line) * m_image->height;
            m_segment.shmid = shmget(IPC_PRIVATE, bytes, IPC_CREAT | 0600);
            if (m_segment.shmid >= 0)
            {
                void* address = shmat(m_segment.shmid, nullptr, 0);
                if (address != reinterpret_cast<void*>(-1))
                {
                    m_segment.shmaddr = m_image->data = static_cast<char*>(address);
                    m_segment.readOnly = False;
                    const bool requested = XShmAttach(m_display, &m_segment);
                    XSync(m_display, False);
                    m_attached = requested && !captureError;
                }
                // The attachment owns the lifetime, including after a
                // crash. Never leave a persistent shared-memory segment.
                shmctl(m_segment.shmid, IPC_RMID, nullptr);
            }
        }
        if (!m_attached)
        {
            m_shmFailed = true;
            Reset();
        }
    }

    Display* m_display;
    Visual* m_visual = nullptr;
    XImage* m_image = nullptr;
    XShmSegmentInfo m_segment{};
    bool m_attached = false;
    bool m_shmFailed = false;
};

struct Cursor
{
    unsigned long serial = 0;
    Rect rect;
    int stride = 0;
    std::vector<std::uint32_t> pixels;

    void Read(Display* display, const Rect& bounds)
    {
        rect = {};
        XData<XFixesCursorImage> image(XFixesGetCursorImage(display));
        if (!image || !bounds.Contains({image->x, image->y}) ||
            image->width == 0 || image->height == 0 || image->width > 512 || image->height > 512)
            return;
        if (pixels.empty() || serial != image->cursor_serial)
        {
            pixels.assign(image->pixels, image->pixels + image->width * image->height);
            serial = image->cursor_serial;
            stride = image->width * 4;
        }
        rect = {image->x - image->xhot - bounds.x, image->y - image->yhot - bounds.y,
                image->width, image->height};
    }
};
}

struct ScreenCapture::State
{
    Display* display = captureDisplay;
    Window root = DefaultRootWindow(display);
    Atom wmCheck = XInternAtom(display, "_NET_SUPPORTING_WM_CHECK", False);
    Atom gateAtom = XInternAtom(display, CaptureStateProperty, False);
    Atom workspaceAtom = XInternAtom(display, CaptureWorkspaceProperty, False);
    Atom clientList = XInternAtom(display, "_NET_CLIENT_LIST", False);
    Atom windowName = XInternAtom(display, "_NET_WM_NAME", False);
    Atom utf8 = XInternAtom(display, "UTF8_STRING", False);
    Atom previewAtom = XInternAtom(display, "_KOHIKO_SHARE_PREVIEW", False);
    FrameImage image{display};
    Cursor cursor;
    cairo_surface_t* surface = nullptr;
    std::optional<CaptureSource> source;
    std::string status;
    Window owner = None;
    Window redirected = None;
    Pixmap pixmap = None;
    Rect pixmapContent;
    int compositeOffset = 0;
    std::set<Window> offeredWindows;
    Damage damage = None;
    int damageEvent = 0;
    bool damaged = true;
    bool damageAvailable = false;
    bool composite = false;
    bool randr = false;
    bool fixes = false;
    bool shm = XShmQueryExtension(display);
    bool ended = false;
    bool watchWorkspace = false;
    bool sceneChanged = false;

    State()
    {
        int event = 0, error = 0, major = 0, minor = 0;
        composite = XCompositeQueryExtension(display, &event, &error) &&
                    XCompositeQueryVersion(display, &major, &minor) && (major > 0 || minor >= 2);
        damageAvailable = XDamageQueryExtension(display, &damageEvent, &error);
        fixes = XFixesQueryExtension(display, &event, &error) &&
                XFixesQueryVersion(display, &major, &minor) && major >= 2;
        randr = XRRQueryExtension(display, &event, &error) &&
                XRRQueryVersion(display, &major, &minor) && (major > 1 || (major == 1 && minor >= 3));
    }

    void ClearFrame()
    {
        if (surface)
            cairo_surface_destroy(std::exchange(surface, nullptr));
    }

    void ReleaseWindow()
    {
        if (damage)
            XDamageDestroy(display, std::exchange(damage, None));
        if (pixmap)
            XFreePixmap(display, std::exchange(pixmap, None));
        if (redirected)
        {
            XCompositeUnredirectWindow(display, redirected, CompositeRedirectAutomatic);
            XSelectInput(display, std::exchange(redirected, None), NoEventMask);
        }
    }

    void Reset()
    {
        ClearFrame();
        image.Reset();
        ReleaseWindow();
        source.reset();
        cursor = {};
        if (watchWorkspace)
            XSelectInput(display, root, NoEventMask);
        watchWorkspace = false;
        if (owner)
            XSelectInput(display, std::exchange(owner, None), NoEventMask);
        ended = false;
        damaged = true;
        XSync(display, False);
    }

    template<typename T>
    XData<T> Property(Window window, Atom property, Atom expected, int bits,
                      unsigned long limit, unsigned long& count) const
    {
        Atom type = None;
        int format = 0;
        unsigned long trailing = 0;
        unsigned char* data = nullptr;
        count = 0;
        const auto result = XGetWindowProperty(display, window, property, 0, limit, False,
                                                expected, &type, &format, &count, &trailing, &data);
        XData<T> value(reinterpret_cast<T*>(data));
        if (result != Success || type != expected || format != bits || trailing)
        {
            count = 0;
            return {};
        }
        return value;
    }

    std::optional<CaptureGate> Gate() const
    {
        unsigned long count = 0;
        auto wm = Property<unsigned long>(root, wmCheck, XA_WINDOW, 32, 1, count);
        if (!wm || count != 1 || *wm == None)
            return {};
        auto check = Property<unsigned long>(*wm, wmCheck, XA_WINDOW, 32, 1, count);
        if (!check || count != 1 || *check != *wm)
            return {};
        auto raw = Property<unsigned long>(*wm, gateAtom, XA_CARDINAL, 32, 4 + 6 * 64, count);
        if (!raw || count < 10 || (count - 4) % 6)
            return {};
        auto* data = raw.get();
        if (data[0] != CaptureProtocolVersion || data[2] != 1 || data[3] == 0 || data[3] > 256)
            return {};
        CaptureGate gate{*wm, data[1], data[3], {}};
        for (unsigned long i = 4; i < count; i += 6)
        {
            if (data[i] > 65535 || data[i + 1] > 65535 || !data[i + 2] || !data[i + 3] ||
                data[i + 2] > 65535 || data[i + 3] > 65535 || !data[i + 4] || data[i + 4] > data[3])
                return {};
            gate.outputs.push_back({
                {static_cast<int>(data[i]), static_cast<int>(data[i + 1]),
                 static_cast<int>(data[i + 2]), static_cast<int>(data[i + 3])}, data[i + 4], data[i + 5]});
        }
        return gate;
    }

    std::vector<Output> Outputs() const
    {
        std::vector<Output> outputs;
        if (!randr)
            return outputs;
        auto resources = std::unique_ptr<XRRScreenResources, decltype(&XRRFreeScreenResources)>(
            XRRGetScreenResourcesCurrent(display, root), XRRFreeScreenResources);
        if (!resources)
            return outputs;
        for (int i = 0; i < resources->noutput; ++i)
        {
            const auto id = resources->outputs[i];
            auto output = std::unique_ptr<XRROutputInfo, decltype(&XRRFreeOutputInfo)>(
                XRRGetOutputInfo(display, resources.get(), id), XRRFreeOutputInfo);
            if (!output || output->connection != RR_Connected || !output->crtc)
                continue;
            auto crtc = std::unique_ptr<XRRCrtcInfo, decltype(&XRRFreeCrtcInfo)>(
                XRRGetCrtcInfo(display, resources.get(), output->crtc), XRRFreeCrtcInfo);
            if (crtc && crtc->width && crtc->height)
                outputs.push_back({id, {output->name, static_cast<size_t>(output->nameLen)},
                    {crtc->x, crtc->y, static_cast<int>(crtc->width), static_cast<int>(crtc->height)}});
        }
        return outputs;
    }

    bool WindowRect(Window window, Rect& rect, XWindowAttributes& attrs) const
    {
        if (!XGetWindowAttributes(display, window, &attrs) || attrs.map_state != IsViewable ||
            attrs.c_class != InputOutput || attrs.root != root)
            return false;
        Window child = None;
        rect.width = attrs.width;
        rect.height = attrs.height;
        return XTranslateCoordinates(display, window, root, 0, 0, &rect.x, &rect.y, &child);
    }

    std::optional<Rect> RootArea(const CaptureGate& gate, Window preview) const
    {
        auto outputs = Outputs();
        Rect area;
        if (source->kind == CaptureSource::Kind::Workspace)
        {
            const auto match = std::find_if(gate.outputs.begin(), gate.outputs.end(),
                [this](const auto& output) { return output.workspace == source->id; });
            if (match == gate.outputs.end() ||
                std::count_if(outputs.begin(), outputs.end(),
                    [&match](const auto& output) { return output.rect == match->rect; }) != 1)
                return {};
            area = match->rect;
            if (std::any_of(gate.outputs.begin(), gate.outputs.end(), [&match, &area](const auto& output)
                { return &output != &*match && Overlaps(area, output.rect); }))
                return {};
        }
        else
        {
            const auto match = std::find_if(outputs.begin(), outputs.end(), [this](const auto& output)
                { return source->id == output.id && source->label == output.name; });
            if (match == outputs.end())
                return {};
            area = match->rect;
        }
        XWindowAttributes rootAttrs{};
        if (!XGetWindowAttributes(display, root, &rootAttrs) ||
            !Encloses({0, 0, rootAttrs.width, rootAttrs.height}, area))
            return {};

        Rect window;
        XWindowAttributes attrs{};
        if (preview && WindowRect(preview, window, attrs))
        {
            const int border = attrs.border_width;
            window = {window.x - border, window.y - border,
                      window.width + border * 2, window.height + border * 2};
            if (Overlaps(area, window))
                return {};
        }
        return area;
    }

    bool WorkspaceObscured(const Rect& area, const CaptureGate& gate) const
    {
        Window treeRoot = None, parent = None, *children = nullptr;
        unsigned int count = 0;
        const auto ok = XQueryTree(display, root, &treeRoot, &parent, &children, &count);
        XData<Window> windows(children);
        if (!ok)
            return true;
        for (unsigned i = 0; i < count; ++i)
        {
            XWindowAttributes attrs{};
            if (!XGetWindowAttributes(display, children[i], &attrs))
                return true;
            if (attrs.map_state != IsViewable || attrs.c_class != InputOutput)
                continue;
            const int border = attrs.border_width;
            const Rect footprint{attrs.x, attrs.y, attrs.width + 2 * border, attrs.height + 2 * border};
            if (!Overlaps(area, footprint))
                continue;
            if (!Encloses(area, footprint))
                return true;
            const bool panel = std::any_of(gate.outputs.begin(), gate.outputs.end(),
                [&](const auto& output) { return output.workspace == source->id && output.panel == children[i]; });
            if (panel)
                continue;
            // An unowned popup can outlive the workspace that opened it.
            // Pause while any ambiguous surface intersects this workspace.
            unsigned long length = 0;
            const auto membership = Property<unsigned long>(children[i], workspaceAtom, XA_CARDINAL, 32, 1, length);
            if (!membership || length != 1 || *membership != source->id || attrs.override_redirect)
                return true;
        }
        return false;
    }

    bool Eligible(Window window, Rect& rect, XWindowAttributes& attrs) const
    {
        unsigned long count = 0;
        const auto preview = Property<unsigned long>(window, previewAtom, XA_CARDINAL, 32, 1, count);
        return !preview && WindowRect(window, rect, attrs) && !attrs.override_redirect;
    }

    bool WindowPixels(const Rect& area, const XWindowAttributes& attrs)
    {
        if (pixmap && pixmapContent.width == area.width && pixmapContent.height == area.height &&
            compositeOffset == attrs.border_width)
            return true;
        if (pixmap)
            XFreePixmap(display, pixmap);
        pixmap = XCompositeNameWindowPixmap(display, redirected);
        Window pixmapRoot = None;
        int x = 0, y = 0;
        unsigned w = 0, h = 0, border = 0, depth = 0;
        if (!XGetGeometry(display, pixmap, &pixmapRoot, &x, &y, &w, &h, &border, &depth) ||
            w != static_cast<unsigned>(area.width + 2 * attrs.border_width) ||
            h != static_cast<unsigned>(area.height + 2 * attrs.border_width))
            return false;
        compositeOffset = attrs.border_width;
        pixmapContent = {compositeOffset, compositeOffset, area.width, area.height};
        return true;
    }

    void DrainEvents()
    {
        // Map/unmap may allocate a fresh redirected pixmap even if the
        // size is identical. Drop its predecessor before using it again.
        while (XPending(display))
        {
            XEvent event{};
            XNextEvent(display, &event);
            if (watchWorkspace && event.xany.window == root &&
                (event.type == MapNotify || event.type == UnmapNotify || event.type == ConfigureNotify ||
                 event.type == ReparentNotify || event.type == DestroyNotify || event.type == CirculateNotify))
                sceneChanged = true;
            if (event.type == DestroyNotify)
            {
                const auto window = event.xdestroywindow.window;
                offeredWindows.erase(window);
                if (window == owner)
                {
                    owner = None;
                    ended = true;
                }
                if (window == redirected)
                {
                    redirected = None;
                    ended = true;
                }
            }
            if (damage && event.type == damageEvent + XDamageNotify)
                damaged = true;
            if (pixmap && (event.type == MapNotify || event.type == UnmapNotify || ended))
            {
                XFreePixmap(display, std::exchange(pixmap, None));
                damaged = true;
            }
        }
    }

    bool DrawImage(XImage& frame)
    {
        const auto format = frame.depth == 32 ? CAIRO_FORMAT_ARGB32 : CAIRO_FORMAT_RGB24;
        const bool native = frame.byte_order == (std::endian::native == std::endian::little ? LSBFirst : MSBFirst);
        unsigned char* data = reinterpret_cast<unsigned char*>(frame.data);
        int stride = frame.bytes_per_line;
        // XShm describes the window visual even for a named pixmap. On
        // the GetImage fallback Xlib leaves pixmap masks unspecified.
        if (frame.bits_per_pixel != 32 || !native ||
            !((frame.red_mask == 0xff0000 && frame.green_mask == 0xff00 && frame.blue_mask == 0xff) ||
              (!frame.red_mask && !frame.green_mask && !frame.blue_mask && frame.depth >= 24)))
            return false;
        surface = cairo_image_surface_create_for_data(data, format, frame.width, frame.height, stride);
        return cairo_surface_status(surface) == CAIRO_STATUS_SUCCESS;
    }
};

ScreenCapture::ScreenCapture()
{
    if (captureDisplay)
        return;
    captureDisplay = XOpenDisplay(nullptr);
    if (!captureDisplay)
        return;
    previousErrorHandler = XSetErrorHandler(OnCaptureError);
    m_state = std::make_unique<State>();
}

ScreenCapture::~ScreenCapture()
{
    if (!m_state)
        return;
    Stop();
    auto* display = captureDisplay;
    m_state.reset();
    XCloseDisplay(display);
    captureDisplay = nullptr;
    XSetErrorHandler(previousErrorHandler);
}

bool ScreenCapture::Available() const { return m_state && m_state->fixes; }

std::vector<CaptureSource> ScreenCapture::Sources()
{
    std::vector<CaptureSource> sources;
    if (!Available())
        return sources;
    auto& state = *m_state;
    state.status = "Capture is unavailable while the session is locked or starting.";
    auto gate = state.Gate();
    if (!gate)
        return sources;
    state.status = "No eligible screen sources were found.";
    for (auto& output : state.Outputs())
        if (SupportedSize(output.rect))
            sources.push_back({CaptureSource::Kind::Monitor, output.id, std::move(output.name)});
    if (state.randr)
        for (unsigned long id = 1; id <= gate->workspaceCount; ++id)
            sources.push_back({CaptureSource::Kind::Workspace, id, "Workspace " + std::to_string(id)});

    unsigned long count = 0;
    auto clients = state.Property<Window>(state.root, state.clientList, XA_WINDOW, 32, 8192, count);
    for (unsigned long i = 0; state.composite && i < count; ++i)
    {
        Rect rect;
        XWindowAttributes attrs{};
        const auto window = clients.get()[i];
        if (!state.Eligible(window, rect, attrs) || !SupportedSize(rect))
            continue;
        unsigned long length = 0;
        auto name = state.Property<char>(window, state.windowName, state.utf8, 8, 1024, length);
        std::string label = name && length ? std::string(name.get(), length) : std::string{};
        if (label.empty())
        {
            char* title = nullptr;
            if (XFetchName(state.display, window, &title) && title)
                label = title;
            XFree(title);
        }
        if (label.empty())
            label = "Untitled window (" + std::to_string(window) + ")";
        for (char& c : label)
            if (static_cast<unsigned char>(c) < ' ')
                c = ' ';
        XSelectInput(state.display, window, StructureNotifyMask);
        state.offeredWindows.insert(window);
        sources.push_back({CaptureSource::Kind::Window, window, std::move(label)});
    }
    return sources;
}

bool ScreenCapture::Start(const CaptureSource& source)
{
    if (!Available())
        return false;
    Stop();
    auto& state = *m_state;
    auto gate = state.Gate();
    if (!gate)
        return false;
    if (source.kind == CaptureSource::Kind::Window)
    {
        state.DrainEvents();
        if (!state.offeredWindows.contains(source.id))
            return false;
        unsigned long count = 0;
        auto clients = state.Property<Window>(state.root, state.clientList, XA_WINDOW, 32, 8192, count);
        if (!clients || std::find(clients.get(), clients.get() + count, source.id) == clients.get() + count)
            return false;
        Rect rect;
        XWindowAttributes attrs{};
        if (!state.composite || !state.Eligible(source.id, rect, attrs) || !SupportedSize(rect))
            return false;
        captureError = false;
        XCompositeRedirectWindow(state.display, source.id, CompositeRedirectAutomatic);
        XSync(state.display, False);
        if (captureError)
        {
            XSelectInput(state.display, source.id, NoEventMask);
            return false;
        }
        state.redirected = source.id;
        if (state.damageAvailable)
            state.damage = XDamageCreate(state.display, source.id, XDamageReportNonEmpty);
    }
    for (auto window : state.offeredWindows)
        if (window != state.redirected)
            XSelectInput(state.display, window, NoEventMask);
    state.offeredWindows.clear();
    captureError = false;
    XSelectInput(state.display, gate->owner, StructureNotifyMask);
    const auto current = state.Gate();
    state.owner = gate->owner;
    if (captureError || !current || current->owner != gate->owner || current->generation != gate->generation)
    {
        Stop();
        return false;
    }
    state.source = source;
    if (source.kind == CaptureSource::Kind::Workspace)
    {
        XSelectInput(state.display, state.root, SubstructureNotifyMask);
        state.watchWorkspace = true;
    }
    state.status = "Waiting for the first frame.";
    return true;
}

void ScreenCapture::Stop()
{
    if (m_state)
        m_state->Reset();
}

bool ScreenCapture::Read(Window preview)
{
    if (!m_state || !m_state->source)
        return false;
    auto& state = *m_state;
    state.DrainEvents();
    state.sceneChanged = false;
    captureError = false;
    auto fail = [&state](std::string message)
    {
        state.status = std::move(message);
        state.ClearFrame();
        state.image.Reset();
        state.damaged = true;
        return false;
    };
    if (state.ended)
    {
        state.ReleaseWindow();
        return fail("The selected source ended. Choose a new source.");
    }
    auto before = state.Gate();
    if (!before)
        return fail("Capture paused while the session is locked or changing.");
    if (before->owner != state.owner)
    {
        state.ended = true;
        state.ReleaseWindow();
        return fail("The desktop session changed. Choose a new source.");
    }
    Rect area, pixels;
    Drawable drawable = state.root;
    XWindowAttributes attrs{};
    const bool window = state.source->kind == CaptureSource::Kind::Window;
    const bool workspace = state.source->kind == CaptureSource::Kind::Workspace;
    if (window)
    {
        if (!state.WindowRect(state.redirected, area, attrs) || !SupportedSize(area))
            return fail("Capture paused while the selected window is hidden.");
        if (!state.pixmap || state.pixmapContent.width != area.width || state.pixmapContent.height != area.height ||
            state.compositeOffset != attrs.border_width)
            state.damaged = true;
        if (!state.WindowPixels(area, attrs))
            return fail("Waiting for the selected window's XComposite image.");
        pixels = state.pixmapContent;
        drawable = state.pixmap;
    }
    else
    {
        const auto rootArea = state.RootArea(*before, preview);
        if (!rootArea || !SupportedSize(*rootArea))
            return fail("Source unavailable. Keep this preview outside the shared output.");
        area = pixels = *rootArea;
        if (!XGetWindowAttributes(state.display, state.root, &attrs) ||
            (workspace && state.WorkspaceObscured(area, *before)))
            return fail("Workspace paused while an unrelated or overlapping surface is visible.");
    }

    const bool refresh = !window || !state.damage || state.damaged || !state.surface;
    const auto oldCursor = state.cursor.rect;
    const auto oldSerial = state.cursor.serial;
    XImage* frame = nullptr;
    if (refresh)
    {
        state.ClearFrame();
        state.damaged = false;
        if (state.damage)
            XDamageSubtract(state.display, state.damage, None, None);
        frame = state.image.Read(drawable, pixels, attrs.visual, attrs.depth, state.shm);
    }
    state.cursor.Read(state.display, area);
    if (window && state.cursor.rect.width)
    {
        Window root = None, child = None;
        int rx = 0, ry = 0, x = 0, y = 0;
        unsigned buttons = 0;
        if (!XQueryPointer(state.display, state.root, &root, &child, &rx, &ry, &x, &y, &buttons) ||
            child != state.redirected)
            state.cursor.rect = {};
    }
    auto after = state.Gate();
    const auto currentArea = window ? std::optional<Rect>{} : state.RootArea(*before, preview);
    Rect currentWindow;
    XWindowAttributes currentAttrs{};
    const bool sameWindow = !window ||
        (state.WindowRect(state.redirected, currentWindow, currentAttrs) &&
         currentWindow == area && currentAttrs.border_width == attrs.border_width);
    const bool obscured = workspace && state.WorkspaceObscured(area, *before);
    state.DrainEvents();
    if (!after || before->owner != after->owner || before->generation != after->generation)
        return fail("Capture paused while the session is locked or changing.");
    if (state.ended || captureError || (refresh && !frame) || !sameWindow || (window && !state.pixmap) ||
        (!window && (!currentArea || *currentArea != area)) || obscured || state.sceneChanged)
        return fail("The source changed. Waiting for a current frame.");
    if (refresh && !state.DrawImage(*frame))
        return fail("This X11 pixel format is unsupported.");
    state.status.clear();
    return refresh || oldCursor != state.cursor.rect || oldSerial != state.cursor.serial;
}

bool ScreenCapture::HasFrame() const { return m_state && m_state->surface; }
bool ScreenCapture::HasEnded() const { return m_state && m_state->ended; }

const std::string& ScreenCapture::Message() const
{
    static const std::string unavailable = "X11 and XFixes cursor capture are required.";
    return m_state ? m_state->status : unavailable;
}

void ScreenCapture::Paint(cairo_t* cr, const Rect& bounds) const
{
    if (!HasFrame() || bounds.width <= 0 || bounds.height <= 0)
        return;
    const auto& state = *m_state;
    const int width = cairo_image_surface_get_width(state.surface);
    const int height = cairo_image_surface_get_height(state.surface);
    const auto scale = std::min(static_cast<double>(bounds.width) / width,
                                static_cast<double>(bounds.height) / height);
    cairo_save(cr);
    cairo_translate(cr, bounds.x + (bounds.width - width * scale) / 2,
                    bounds.y + (bounds.height - height * scale) / 2);
    cairo_scale(cr, scale, scale);
    cairo_rectangle(cr, 0, 0, width, height);
    cairo_clip(cr);
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_paint(cr);
    cairo_set_source_surface(cr, state.surface, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_FAST);
    cairo_paint(cr);
    if (state.cursor.rect.width)
    {
        const auto& r = state.cursor.rect;
        auto* shape = cairo_image_surface_create_for_data(
            const_cast<unsigned char*>(reinterpret_cast<const unsigned char*>(state.cursor.pixels.data())),
            CAIRO_FORMAT_ARGB32, r.width, r.height, state.cursor.stride);
        cairo_set_source_surface(cr, shape, r.x, r.y);
        cairo_paint(cr);
        // Drop the cairo pattern before the borrowed cursor bytes can
        // be overwritten by the next capture tick.
        cairo_set_source_rgb(cr, 0, 0, 0);
        cairo_surface_destroy(shape);
    }
    cairo_restore(cr);
}
}
