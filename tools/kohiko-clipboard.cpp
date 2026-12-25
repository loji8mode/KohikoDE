// Kohiko Clipboard: an independent, lightweight X11 clipboard keeper.
// Persists CLIPBOARD after its owner exits, and keeps the last 20 items in RAM.
// Uses XFixes when available, falling back to owner polling; no XFixes headers
// or compile-time dependency required. Never changes PRIMARY or WM focus.
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <poll.h>
#include <unistd.h>
#include <fcntl.h>
#include <dlfcn.h>
#include <signal.h>
#include <errno.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace {
constexpr size_t kMaxPayload = 24u * 1024u * 1024u;
constexpr size_t kMaxHistoryBytes = 64u * 1024u * 1024u;
constexpr size_t kHistoryCount = 20;
constexpr size_t kDirectLimit = 32u * 1024u;
constexpr int kTransferTimeoutMs = 2500;
constexpr int kOutgoingTimeoutMs = 10000;
volatile sig_atomic_t stopped = 0;
void onSignal(int) { stopped = 1; }
// X11 SelectionRequest peers may exit at any moment. The default Xlib
// error handler terminates us for their stale window IDs, which would
// defeat the entire purpose of keeping the clipboard alive.
int xError(Display* d, XErrorEvent* error) {
    if (error->error_code == BadWindow || error->error_code == BadDrawable)
        return 0;
    char message[128]{};
    XGetErrorText(d, error->error_code, message, sizeof(message));
    std::fprintf(stderr, "kohiko-clipboard: X11 error: %s (request=%u)\n",
                 message, error->request_code);
    return 0;
}
using Clock = std::chrono::steady_clock;
using Ms = std::chrono::milliseconds;

// Same wire layout as XFixesSelectionNotifyEvent in libXfixes.
struct FixesSelectionEvent {
    int type; unsigned long serial; Bool send_event; Display* display;
    Window window; int subtype; Window owner; Atom selection;
    Time timestamp; Time selection_timestamp;
};
using XFixesQueryExtensionFn = Bool(*)(Display*, int*, int*);
using XFixesSelectSelectionInputFn = void(*)(Display*, Window, Atom, unsigned long);

struct Payload { Atom target = None; Atom type = None; int format = 8; std::vector<unsigned char> bytes; };
struct Item { std::vector<Payload> formats; Window source = None; size_t size() const { size_t n = 0; for (auto& f : formats) n += f.bytes.size(); return n; } };
struct IncrSend {
    Window requestor = None; Atom property = None; Atom type = None;
    std::vector<unsigned char> data; size_t offset = 0;
    Clock::time_point started = Clock::now();
};

std::string runtimeSocket() {
    const char* rd = std::getenv("XDG_RUNTIME_DIR");
    if (!rd || *rd != '/') return {};
    return std::string(rd) + "/kohiko-clipboard.sock";
}

bool sendAll(int fd, const std::string& data) {
    size_t off = 0;
    while (off < data.size()) {
        const ssize_t n = send(fd, data.data() + off, data.size() - off, MSG_NOSIGNAL);
        if (n <= 0) return false;
        off += size_t(n);
    }
    return true;
}

int command(const std::vector<std::string>& args) {
    if (args.size() < 2 || (args[1] != "--history" && args[1] != "--clear" && args[1] != "--pick" && args[1] != "--status")) {
        std::fprintf(stderr, "usage: kohiko-clipboard --daemon | --status | --history | --pick N | --clear\n");
        return 2;
    }
    const auto path = runtimeSocket();
    if (path.empty()) { std::fputs("XDG_RUNTIME_DIR is not set\n", stderr); return 1; }
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return 1;
    sockaddr_un sa{}; sa.sun_family = AF_UNIX;
    if (path.size() >= sizeof(sa.sun_path)) { close(fd); return 1; }
    std::strcpy(sa.sun_path, path.c_str());
    if (connect(fd, reinterpret_cast<sockaddr*>(&sa), sizeof(sa)) != 0) {
        std::fprintf(stderr, "kohiko-clipboard is not running (%s)\n", std::strerror(errno));
        close(fd); return 1;
    }
    std::string request;
    if (args[1] == "--history") request = "LIST\n";
    else if (args[1] == "--clear") request = "CLEAR\n";
    else if (args[1] == "--status") request = "STATUS\n";
    else {
        if (args.size() != 3 || args[2].empty() || args[2].find_first_not_of("0123456789") != std::string::npos) {
            std::fputs("--pick requires an integer index from --history\n", stderr);
            close(fd); return 2;
        }
        request = "PICK " + args[2] + "\n";
    }
    if (!sendAll(fd, request)) { close(fd); return 1; }
    shutdown(fd, SHUT_WR);
    char buf[4096]; ssize_t n; bool error = false;
    while ((n = recv(fd, buf, sizeof(buf), 0)) > 0) {
        if (n >= 4 && std::memcmp(buf, "ERR ", 4) == 0) error = true;
        std::fwrite(buf, 1, size_t(n), error ? stderr : stdout);
    }
    close(fd);
    return error ? 1 : 0;
}

class Keeper {
public:
    ~Keeper() {
        if (server_ >= 0) close(server_);
        if (socketCreated_ && !socketPath_.empty()) unlink(socketPath_.c_str());
        if (display_) { XDestroyWindow(display_, window_); XCloseDisplay(display_); }
        if (fixesLib_) dlclose(fixesLib_);
    }

    bool init() {
        display_ = XOpenDisplay(nullptr);
        XSetErrorHandler(xError);
        if (!display_) { std::fputs("kohiko-clipboard: DISPLAY is unavailable\n", stderr); return false; }
        const Window root = DefaultRootWindow(display_);
        window_ = XCreateSimpleWindow(display_, root, -20, -20, 1, 1, 0, 0, 0);
        XSelectInput(display_, window_, PropertyChangeMask);
        clipboard_ = atom("CLIPBOARD");
        manager_ = atom("CLIPBOARD_MANAGER");
        targets_ = atom("TARGETS"); utf8_ = atom("UTF8_STRING");
        string_ = XA_STRING; text_ = atom("TEXT");
        plain_ = atom("text/plain;charset=utf-8"); plainAscii_ = atom("text/plain");
        png_ = atom("image/png"); jpeg_ = atom("image/jpeg");
        bmp_ = atom("image/bmp"); uris_ = atom("text/uri-list");
        gnomeFiles_ = atom("x-special/gnome-copied-files");
        incr_ = atom("INCR"); timestamp_ = atom("TIMESTAMP");
        saveTargets_ = atom("SAVE_TARGETS");
        captureProp_ = atom("_KOHIKO_CLIPBOARD_CAPTURE");
        transientPaste_ = atom("_KOHIKO_TRANSIENT_PASTE");
        preservePaste_ = atom("_KOHIKO_PRESERVE_CLIPBOARD");
        restorePaste_ = atom("_KOHIKO_RESTORE_CLIPBOARD");
        compoundText_ = atom("COMPOUND_TEXT"); html_ = atom("text/html");
        multiple_ = atom("MULTIPLE");

        const Window previousManager = XGetSelectionOwner(display_, manager_);
        if (previousManager != None && previousManager != window_) {
            std::fputs("kohiko-clipboard: another clipboard manager exists; leaving it in charge\n", stderr);
            return false;
        }
        XSetSelectionOwner(display_, manager_, window_, CurrentTime);
        XSync(display_, False);
        if (XGetSelectionOwner(display_, manager_) != window_) {
            std::fputs("kohiko-clipboard: cannot acquire CLIPBOARD_MANAGER\n", stderr);
            return false;
        }

        fixesLib_ = dlopen("libXfixes.so.3", RTLD_NOW | RTLD_LOCAL);
        if (fixesLib_) {
            auto query = reinterpret_cast<XFixesQueryExtensionFn>(dlsym(fixesLib_, "XFixesQueryExtension"));
            auto select = reinterpret_cast<XFixesSelectSelectionInputFn>(dlsym(fixesLib_, "XFixesSelectSelectionInput"));
            int error = 0;
            if (query && select && query(display_, &fixesEvent_, &error)) {
                // SetSelectionOwner, SelectionWindowDestroy, SelectionClientClose.
                select(display_, window_, clipboard_, 1ul | 2ul | 4ul);
                fixes_ = true;
            }
        }
        XFlush(display_);
        socketPath_ = runtimeSocket();
        if (!socketPath_.empty() && !listenSocket())
            std::fputs("kohiko-clipboard: history CLI unavailable; clipboard persistence still active\n", stderr);
        observedOwner_ = XGetSelectionOwner(display_, clipboard_);
        if (observedOwner_ != None && observedOwner_ != window_ && !isTransientOwner(observedOwner_))
            beginCapture(observedOwner_);
        return true;
    }

    void run() {
        std::fprintf(stderr, "kohiko-clipboard: active (%s owner notifications)\n", fixes_ ? "XFixes" : "polled");
        while (!stopped) {
            while (XPending(display_)) {
                XEvent e{}; XNextEvent(display_, &e); dispatch(e);
            }
            // XFixes reports ownership changes, including a fresh copy by
            // the same owner. Racing that event with a second poll could
            // start two TARGETS requests sharing one capture property.
            if (!fixes_) {
                Window owner = XGetSelectionOwner(display_, clipboard_);
                if (owner != observedOwner_) ownerChanged(owner);
            }
            const auto now = Clock::now();
            if (capture_.active && now - capture_.since > Ms(kTransferTimeoutMs))
                nextTarget();
            sends_.erase(std::remove_if(sends_.begin(), sends_.end(), [now](const auto& s) {
                return now - s.started > Ms(kOutgoingTimeoutMs);
            }), sends_.end());
            pollfd fds[2] = {{ConnectionNumber(display_), POLLIN, 0}, {server_, POLLIN, 0}};
            int count = server_ < 0 ? 1 : 2;
            // A round trip can have queued more events inside Xlib.
            if (XPending(display_)) continue;
            const int timeout = fixes_ && !capture_.active && sends_.empty() ? 1000 : 75;
            const int r = poll(fds, count, timeout);
            if (r > 0 && count == 2 && (fds[1].revents & POLLIN)) handleCli();
        }
    }

private:
    Atom atom(const char* name) { return XInternAtom(display_, name, False); }
    bool listenSocket() {
        if (socketPath_.empty() || socketPath_.size() >= sizeof(sockaddr_un::sun_path)) return false;
        struct stat st{};
        if (lstat(socketPath_.c_str(), &st) == 0) {
            // Don't unlink an arbitrary pre-existing file or an active server.
            if (!S_ISSOCK(st.st_mode) || st.st_uid != getuid()) return false;
            int test = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
            sockaddr_un sa{}; sa.sun_family = AF_UNIX;
            std::strcpy(sa.sun_path, socketPath_.c_str());
            bool occupied = test >= 0 && connect(test, (sockaddr*)&sa, sizeof(sa)) == 0;
            if (test >= 0) close(test);
            if (occupied) return false;
            unlink(socketPath_.c_str());
        }
        server_ = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        if (server_ < 0) return false;
        sockaddr_un sa{}; sa.sun_family = AF_UNIX;
        std::strcpy(sa.sun_path, socketPath_.c_str());
        if (bind(server_, (sockaddr*)&sa, sizeof(sa)) != 0) return false;
        socketCreated_ = true;
        chmod(socketPath_.c_str(), 0600);
        if (listen(server_, 8) != 0) return false;
        return true;
    }

    void handleCli() {
        int fd = accept4(server_, nullptr, nullptr, SOCK_CLOEXEC);
        if (fd < 0) return;
        // The connecting client may not have sent its command yet.
        // Wait briefly rather than reading a nonblocking fd too early.
        pollfd client = {fd, POLLIN, 0};
        if (poll(&client, 1, 200) <= 0) { close(fd); return; }
        char line[128]{};
        const ssize_t n = recv(fd, line, sizeof(line)-1, 0);
        std::string req = n > 0 ? std::string(line, size_t(n)) : "";
        std::string result;
        if (req.rfind("LIST", 0) == 0) {
            if (history_.empty()) result = "Clipboard history is empty\n";
            for (size_t i = 0; i < history_.size(); ++i) {
                const auto& item = history_[i];
                const Payload* preferred = nullptr;
                for (const auto& p : item.formats) {
                    if (isText(p.target)) { preferred = &p; break; }
                }
                result += std::to_string(i) + "  ";
                if (preferred) {
                    size_t limit = std::min(preferred->bytes.size(), size_t(100));
                    for (size_t k = 0; k < limit; ++k) {
                        unsigned char c = preferred->bytes[k];
                        result.push_back((c == '\r' || c == '\n' || c == '\t' || c < 32) ? ' ' : char(c));
                    }
                } else if (!item.formats.empty()) {
                    char* name = XGetAtomName(display_, item.formats.front().target);
                    result += "[" + std::string(name ? name : "binary") + ", " +
                              std::to_string(item.size()) + " bytes]";
                    if (name) XFree(name);
                }
                result += "\n";
            }
        } else if (req.rfind("PICK ", 0) == 0) {
            const std::string index = req.substr(5);
            char* end = nullptr;
            unsigned long v = std::strtoul(index.c_str(), &end, 10);
            if (end == index.c_str() || (*end != '\n' && *end != '\0') || v >= history_.size())
                result = "ERR invalid history index\n";
            else {
                Item item = history_[v];
                history_.erase(history_.begin() + v);
                history_.insert(history_.begin(), std::move(item));
                XSetSelectionOwner(display_, clipboard_, window_, CurrentTime);
                XFlush(display_);
                observedOwner_ = window_;
                result = "OK clipboard restored\n";
            }
        } else if (req.rfind("STATUS", 0) == 0) {
            result = "Running, " + std::to_string(history_.size()) + " item(s), monitoring=" +
                     std::string(fixes_ ? "XFixes" : "polling") + "\n";
        } else if (req.rfind("CLEAR", 0) == 0) {
            history_.clear(); capture_.active = false; capturedOwner_ = None;
            if (XGetSelectionOwner(display_, clipboard_) == window_) {
                XSetSelectionOwner(display_, clipboard_, None, CurrentTime);
                XFlush(display_);
            }
            result = "OK history cleared\n";
        } else result = "ERR unknown command\n";
        sendAll(fd, result);
        close(fd);
    }

    bool isText(Atom a) const { return a == utf8_ || a == plain_ || a == plainAscii_ || a == string_ || a == text_; }
    void ownerChanged(Window owner) {
        const Window old = observedOwner_;
        if (std::getenv("KOHIKO_CLIP_DEBUG")) std::fprintf(stderr,"owner %lx -> %lx, captured=%lx, history=%zu\n", old, owner, capturedOwner_, history_.size());
        observedOwner_ = owner;
        if (owner == window_) return;
        if (owner == None) {
            const bool interruptedPaste = old != None && old == pasteRequestor_;
            pasteRequestor_ = None;
            if (old != None && old != window_ && (old == capturedOwner_ || interruptedPaste) &&
                !history_.empty() && XGetSelectionOwner(display_, clipboard_) == None) {
                XSetSelectionOwner(display_, clipboard_, window_, CurrentTime);
                XFlush(display_);
                observedOwner_ = window_;
            }
            return;
        }
        if (isTransientOwner(owner)) return;
        pasteRequestor_ = None;
        beginCapture(owner);
    }

    bool isTransientOwner(Window owner) {
        if (owner == None) return false;
        Atom actual = None;
        int format = 0;
        unsigned long count = 0, rest = 0;
        unsigned char* data = nullptr;
        bool transient = false;
        if (XGetWindowProperty(display_, owner, transientPaste_, 0, 1, False, XA_CARDINAL,
                               &actual, &format, &count, &rest, &data) == Success &&
            actual == XA_CARDINAL && format == 32 && count == 1 && data) {
            transient = (*reinterpret_cast<unsigned long*>(data) == 1);
        }
        if (data) XFree(data);
        return transient;
    }

    struct Capture {
        bool active = false; bool incr = false; bool queryingTargets = true; bool complete = false;
        Window owner = None;
        Atom target = None;
        std::vector<Atom> queue;
        size_t index = 0;
        Item item;
        std::vector<unsigned char> buffer;
        Clock::time_point since = Clock::now();
    } capture_;

    void beginCapture(Window owner) {
        capture_ = Capture{};
        capture_.active = true;
        capture_.owner = owner;
        capture_.item.source = owner;
        capturedOwner_ = None;
        completeCapture_ = false;
        XConvertSelection(display_, clipboard_, targets_, captureProp_, window_, CurrentTime);
        XFlush(display_);
    }

    void requestTarget() {
        if (!capture_.active) return;
        if (capture_.index >= capture_.queue.size()) { finishCapture(); return; }
        capture_.target = capture_.queue[capture_.index];
        capture_.buffer.clear(); capture_.incr = false;
        capture_.since = Clock::now();
        XConvertSelection(display_, clipboard_, capture_.target, captureProp_, window_, CurrentTime);
        XFlush(display_);
    }
    void nextTarget() {
        if (!capture_.active) return;
        if (capture_.queryingTargets) {
            capture_.queryingTargets = false;
            capture_.queue = {utf8_, plain_, plainAscii_, string_, png_, jpeg_, bmp_, uris_, gnomeFiles_};
            capture_.index = 0; requestTarget();
        } else {
            ++capture_.index; requestTarget();
        }
    }

    // Read up to kMaxPayload bytes, never unbounded property contents.
    bool readProperty(Atom& type, int& format, std::vector<unsigned char>& out) {
        Atom actual = None; int fmt = 0; unsigned long n = 0, remaining = 0;
        unsigned char* bytes = nullptr;
        const long limit = long((kMaxPayload + 4) / 4);
        int rc = XGetWindowProperty(display_, window_, captureProp_, 0, limit, True,
                                    AnyPropertyType, &actual, &fmt, &n, &remaining, &bytes);
        if (rc != Success || remaining || actual == None || (fmt != 8 && fmt != 32)) {
            if (bytes) XFree(bytes);
            return false;
        }
        size_t len = fmt == 8 ? size_t(n) : size_t(n) * sizeof(unsigned long);
        if (len > kMaxPayload + 64) { if (bytes) XFree(bytes); return false; }
        if (len == 0) out.clear();
        else out.assign(bytes, bytes + len);
        if (bytes) XFree(bytes);
        type = actual; format = fmt; return true;
    }

    void selectionNotify(const XSelectionEvent& e) {
        if (e.selection != clipboard_ || !capture_.active || e.requestor != window_) return;
        if (XGetSelectionOwner(display_, clipboard_) != capture_.owner) return;
        if (e.target != (capture_.queryingTargets ? targets_ : capture_.target)) return;
        if (e.property == None) { nextTarget(); return; }
        Atom type; int format; std::vector<unsigned char> data;
        if (!readProperty(type, format, data)) { nextTarget(); return; }
        if (capture_.queryingTargets) {
            capture_.queryingTargets = false;
            capture_.queue.clear();
            if (type == XA_ATOM && format == 32) {
                const size_t count = data.size() / sizeof(unsigned long);
                std::set<Atom> offered;
                for (size_t i = 0; i < count; ++i) {
                    unsigned long a;
                    std::memcpy(&a, data.data() + i * sizeof(unsigned long), sizeof(a));
                    offered.insert(Atom(a));
                }
                for (Atom a : {utf8_, plain_, plainAscii_, string_, text_, compoundText_, html_,
                               png_, jpeg_, bmp_, uris_, gnomeFiles_})
                    if (offered.erase(a)) capture_.queue.push_back(a);
                for (Atom a : {targets_, timestamp_, multiple_, saveTargets_})
                    offered.erase(a);
                capture_.complete = offered.empty() && !capture_.queue.empty();
            }
            if (capture_.queue.empty()) capture_.queue = {utf8_, plain_, string_};
            requestTarget(); return;
        }
        if (type == incr_) {
            capture_.incr = true;
            capture_.buffer.clear();
            capture_.since = Clock::now();
            return;
        }
        if (format == 8 && data.size() <= kMaxPayload) {
            capture_.item.formats.push_back({capture_.target, type, 8, std::move(data)});
        }
        nextTarget();
    }
    void receiveIncrChunk() {
        if (!capture_.active || !capture_.incr) return;
        Atom type; int format; std::vector<unsigned char> data;
        if (!readProperty(type, format, data) || format != 8) { nextTarget(); return; }
        if (data.empty()) {
            capture_.item.formats.push_back({capture_.target, capture_.target, 8, std::move(capture_.buffer)});
            nextTarget(); return;
        }
        if (capture_.buffer.size() + data.size() > kMaxPayload) { nextTarget(); return; }
        capture_.buffer.insert(capture_.buffer.end(), data.begin(), data.end());
        capture_.since = Clock::now();
    }
    void finishCapture() {
        if (!capture_.active) return;
        const Window source = capture_.owner;
        Item item = std::move(capture_.item);
        capture_.active = false;
        if (!item.formats.empty() && item.size() <= kMaxHistoryBytes) {
            // Suppress immediate same-format duplicate entries.
            bool same = !history_.empty() && item.formats.size() == history_[0].formats.size();
            if (same) {
                for (size_t i = 0; i < item.formats.size(); ++i) {
                    if (item.formats[i].target != history_[0].formats[i].target ||
                        item.formats[i].bytes != history_[0].formats[i].bytes) { same = false; break; }
                }
            }
            if (!same) history_.insert(history_.begin(), std::move(item));
            capturedOwner_ = source;
            completeCapture_ = capture_.complete && history_[0].formats.size() == capture_.queue.size();
            if (std::getenv("KOHIKO_CLIP_DEBUG")) std::fprintf(stderr,"captured owner %lx, bytes=%zu, still_owner=%lx\n", source, history_[0].size(), XGetSelectionOwner(display_, clipboard_));
            size_t size = 0;
            while (!history_.empty()) {
                for (const auto& h : history_) size += h.size();
                if (size <= kMaxHistoryBytes && history_.size() <= kHistoryCount) break;
                history_.pop_back(); size = 0;
            }
            // The owner may have closed while the last request was in flight.
            if (XGetSelectionOwner(display_, clipboard_) == None) {
                XSetSelectionOwner(display_, clipboard_, window_, CurrentTime);
                XFlush(display_);
                observedOwner_ = window_;
            }
        }
        if (savePending_) {
            XSelectionRequestEvent req = *savePending_;
            savePending_.reset();
            // Explicit SAVE_TARGETS means the requesting app intends to exit.
            // Claim only if we actually copied its data.
            const bool ok = source == capturedOwner_ && !history_.empty();
            if (ok && XGetSelectionOwner(display_, clipboard_) == source) {
                XSetSelectionOwner(display_, clipboard_, window_, CurrentTime);
                XFlush(display_); observedOwner_ = window_;
            }
            notify(req, ok ? (req.property == None ? req.target : req.property) : None);
        }
    }

    void notify(const XSelectionRequestEvent& req, Atom property) {
        XEvent response{};
        response.xselection.type = SelectionNotify;
        response.xselection.display = display_;
        response.xselection.requestor = req.requestor;
        response.xselection.selection = req.selection;
        response.xselection.target = req.target;
        response.xselection.property = property;
        response.xselection.time = req.time;
        XSendEvent(display_, req.requestor, False, NoEventMask, &response);
        XFlush(display_);
    }

    const Payload* locatePayload(Atom requested) const {
        if (history_.empty()) return nullptr;
        for (const auto& p : history_.front().formats)
            if (p.target == requested) return &p;
        if (isText(requested)) {
            for (const auto& p : history_.front().formats)
                if (isText(p.target)) {
                    if (requested == string_) {
                        // X11 STRING is ISO-8859-1. Don't mislabel UTF-8.
                        if (std::any_of(p.bytes.begin(), p.bytes.end(), [](unsigned char c){ return c >= 128; })) continue;
                    }
                    return &p;
                }
        }
        return nullptr;
    }

    void selectionRequest(const XSelectionRequestEvent& e) {
        Atom prop = e.property == None ? e.target : e.property;
        if (e.selection == manager_) {
            if (e.target == targets_) {
                Atom supported[] = {targets_, saveTargets_};
                XChangeProperty(display_, e.requestor, prop, XA_ATOM, 32, PropModeReplace,
                                reinterpret_cast<unsigned char*>(supported), 2);
                notify(e, prop);
            } else if (e.target == preservePaste_) {
                const auto owner = XGetSelectionOwner(display_, clipboard_);
                const bool ready = !history_.empty() && (owner == window_ ||
                    (owner != None && owner == capturedOwner_ && completeCapture_ && !capture_.active));
                if (ready) {
                    pasteRequestor_ = e.requestor;
                    const unsigned long data = owner;
                    XChangeProperty(display_, e.requestor, prop, XA_WINDOW, 32, PropModeReplace,
                                    reinterpret_cast<const unsigned char*>(&data), 1);
                }
                notify(e, ready ? prop : None);
            } else if (e.target == restorePaste_) {
                // Check and restore together. A different app may have copied
                // something while the picker was serving the temporary text.
                XGrabServer(display_);
                const auto owner = XGetSelectionOwner(display_, clipboard_);
                const bool restore = pasteRequestor_ == e.requestor && !history_.empty() &&
                    (owner == e.requestor || (owner == None && observedOwner_ == e.requestor));
                if (restore) {
                    XSetSelectionOwner(display_, clipboard_, window_, CurrentTime);
                    observedOwner_ = window_;
                }
                if (pasteRequestor_ == e.requestor) pasteRequestor_ = None;
                XUngrabServer(display_);
                notify(e, restore ? prop : None);
            } else if (e.target == saveTargets_) {
                Window owner = XGetSelectionOwner(display_, clipboard_);
                if (owner == window_ && !history_.empty()) notify(e, prop);
                else if (owner != None && owner == capturedOwner_ && !history_.empty()) {
                    XSetSelectionOwner(display_, clipboard_, window_, CurrentTime);
                    XFlush(display_); observedOwner_ = window_;
                    notify(e, prop);
                } else if (owner != None && !isTransientOwner(owner)) {
                    savePending_ = e;
                    if (!capture_.active || capture_.owner != owner) beginCapture(owner);
                } else notify(e, None);
            } else notify(e, None);
            return;
        }
        if (e.selection != clipboard_ || XGetSelectionOwner(display_, clipboard_) != window_) {
            notify(e, None); return;
        }
        if (e.target == targets_) {
            std::vector<Atom> supported = {targets_, timestamp_};
            if (!history_.empty()) {
                for (const auto& f : history_.front().formats)
                    if (std::find(supported.begin(), supported.end(), f.target) == supported.end()) supported.push_back(f.target);
                if (locatePayload(utf8_)) {
                    for (Atom t : {utf8_, plain_, plainAscii_, text_})
                        if (std::find(supported.begin(), supported.end(), t) == supported.end()) supported.push_back(t);
                }
            }
            XChangeProperty(display_, e.requestor, prop, XA_ATOM, 32, PropModeReplace,
                            reinterpret_cast<unsigned char*>(supported.data()), int(supported.size()));
            notify(e, prop); return;
        }
        if (e.target == timestamp_) {
            const unsigned long t = lastTime_;
            XChangeProperty(display_, e.requestor, prop, XA_INTEGER, 32, PropModeReplace,
                            reinterpret_cast<const unsigned char*>(&t), 1);
            notify(e, prop); return;
        }
        const Payload* p = locatePayload(e.target);
        if (!p) { notify(e, None); return; }
        if (p->format != 8) { notify(e, None); return; }
        const Atom responseType = isText(e.target) ? e.target : p->type;
        if (p->bytes.size() <= kDirectLimit) {
            XChangeProperty(display_, e.requestor, prop, responseType, 8, PropModeReplace,
                            p->bytes.empty() ? nullptr : p->bytes.data(), int(p->bytes.size()));
            notify(e, prop);
        } else {
            if (sends_.size() >= 8) { notify(e, None); return; }
            unsigned long total = p->bytes.size();
            XSelectInput(display_, e.requestor, PropertyChangeMask);
            XChangeProperty(display_, e.requestor, prop, incr_, 32, PropModeReplace,
                            reinterpret_cast<unsigned char*>(&total), 1);
            sends_.push_back({e.requestor, prop, responseType, p->bytes, 0, Clock::now()});
            notify(e, prop);
        }
    }

    void sendNextIncr(Window w, Atom prop) {
        auto it = std::find_if(sends_.begin(), sends_.end(), [=](const auto& x){ return x.requestor == w && x.property == prop; });
        if (it == sends_.end()) return;
        if (std::getenv("KOHIKO_CLIP_DEBUG")) std::fprintf(stderr,"send chunk to %lx offset=%zu of %zu\n", w, it->offset, it->data.size());
        const size_t rem = it->data.size() - it->offset;
        const size_t n = std::min(rem, kDirectLimit);
        XChangeProperty(display_, it->requestor, it->property, it->type, 8,
                        PropModeReplace, n ? it->data.data() + it->offset : nullptr, int(n));
        it->offset += n;
        it->started = Clock::now();
        XFlush(display_);
        if (n == 0) sends_.erase(it);
    }

    void dispatch(XEvent& e) {
        if (fixes_ && e.type == fixesEvent_) {
            auto& n = reinterpret_cast<FixesSelectionEvent&>(e);
            if (n.selection == clipboard_) { lastTime_ = n.timestamp; ownerChanged(n.owner); }
        } else if (e.type == SelectionNotify) selectionNotify(e.xselection);
        else if (e.type == SelectionRequest) selectionRequest(e.xselectionrequest);
        else if (e.type == PropertyNotify) {
            if (e.xproperty.window == window_ && e.xproperty.atom == captureProp_ &&
                e.xproperty.state == PropertyNewValue && capture_.incr)
                receiveIncrChunk();
            else if (e.xproperty.state == PropertyDelete) sendNextIncr(e.xproperty.window, e.xproperty.atom);
        } else if (e.type == SelectionClear && e.xselectionclear.selection == manager_) stopped = 1;
    }

    Display* display_ = nullptr;
    Window window_ = None; Atom clipboard_ = None, manager_ = None, targets_ = None;
    Atom utf8_ = None, string_ = None, text_ = None, plain_ = None, plainAscii_ = None;
    Atom png_ = None, jpeg_ = None, bmp_ = None, uris_ = None, gnomeFiles_ = None;
    Atom incr_ = None, timestamp_ = None, saveTargets_ = None, captureProp_ = None;
    Atom transientPaste_ = None, preservePaste_ = None, restorePaste_ = None;
    Atom compoundText_ = None, html_ = None, multiple_ = None;
    Window pasteRequestor_ = None;
    bool completeCapture_ = false;
    Window observedOwner_ = None, capturedOwner_ = None;
    Time lastTime_ = CurrentTime;
    std::optional<XSelectionRequestEvent> savePending_;
    std::vector<IncrSend> sends_;
    std::vector<Item> history_;
    void* fixesLib_ = nullptr; int fixesEvent_ = -1; bool fixes_ = false;
    int server_ = -1; bool socketCreated_ = false; std::string socketPath_;
};
} // namespace

int main(int argc, char** argv) {
    std::vector<std::string> args(argv, argv + argc);
    if (args.size() > 1 && args[1] != "--daemon") return command(args);
    signal(SIGINT, onSignal);
    signal(SIGTERM, onSignal);
    Keeper keeper;
    if (!keeper.init()) return 1;
    keeper.run();
    return 0;
}
