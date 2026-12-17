// Single-purpose X11 test client for clipboard owner disappearance.
// "owner" serves UTF8_STRING until killed, "paste" requests it.
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <unistd.h>
#include <cstring>
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    Display* d = XOpenDisplay(nullptr);
    if (!d) return 2;
    Window w = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 1, 1, 0, 0, 0);
    XSelectInput(d, w, PropertyChangeMask);
    Atom clipboard = XInternAtom(d, "CLIPBOARD", False);
    Atom utf8 = XInternAtom(d, "UTF8_STRING", False);
    Atom png = XInternAtom(d, "image/png", False);
    const bool binary = argc >= 3 && !std::strcmp(argv[argc - 1], "--png");
    Atom selected = binary ? png : utf8;
    Atom targets = XInternAtom(d, "TARGETS", False);
    Atom prop = XInternAtom(d, "_KOHIKO_TEST_RESULT", False);
    if (!std::strcmp(argv[1], "owner")) {
        if (argc < 3) return 2;
        std::string text = argv[2];
        if (argc >= 4 && !std::strcmp(argv[3], "--large")) text = std::string(150000, 'A') + text;
        if (binary) text = std::string("\x89PNG\r\n\x1a\n", 8) + "BINARY";
        XSetSelectionOwner(d, clipboard, w, CurrentTime);
        XFlush(d);
        if (XGetSelectionOwner(d, clipboard) != w) return 3;
        std::cout << "READY" << std::endl;
        for (;;) {
            XEvent e{}; XNextEvent(d, &e);
            if (e.type != SelectionRequest) continue;
            auto req = e.xselectionrequest;
            Atom property = req.property == None ? req.target : req.property;
            if (req.target == targets) {
                Atom offered[] = {targets, selected};
                XChangeProperty(d, req.requestor, property, XA_ATOM, 32, PropModeReplace,
                    (unsigned char*)offered, 2);
            } else if (req.target == selected) {
                XChangeProperty(d, req.requestor, property, selected, 8, PropModeReplace,
                    (unsigned char*)text.data(), int(text.size()));
            } else property = None;
            XEvent reply{}; reply.xselection.type = SelectionNotify;
            reply.xselection.display = d; reply.xselection.selection = clipboard;
            reply.xselection.target = req.target; reply.xselection.requestor = req.requestor;
            reply.xselection.time = req.time; reply.xselection.property = property;
            XSendEvent(d, req.requestor, False, NoEventMask, &reply);
            XFlush(d);
        }
    } else if (!std::strcmp(argv[1], "paste")) {
        XConvertSelection(d, clipboard, selected, prop, w, CurrentTime);
        XFlush(d);
        for (;;) {
            XEvent e{}; XNextEvent(d, &e);
            if (e.type != SelectionNotify) continue;
            if (e.xselection.property == None) return 4;
            Atom actual; int format; unsigned long n, remaining;
            unsigned char* bytes = nullptr;
            if (XGetWindowProperty(d, w, prop, 0, 16384, True, AnyPropertyType,
                &actual, &format, &n, &remaining, &bytes) != Success) return 5;
            if (actual == XInternAtom(d, "INCR", False)) {
                if (bytes) XFree(bytes);
                // The manager announces INCR. Delete the property to request
                // chunks until the terminal zero-length property arrives.
                // XGetWindowProperty(..., delete=True) already sent the
                // required delete. A second delete can race and discard
                // the first INCR data chunk before it is consumed.
                XFlush(d);
                for (;;) {
                    XEvent ev{}; XNextEvent(d, &ev);
                    if (ev.type != PropertyNotify || ev.xproperty.atom != prop ||
                        ev.xproperty.state != PropertyNewValue) continue;
                    Atom at; int fmt; unsigned long got, after; unsigned char* chunk = nullptr;
                    if (XGetWindowProperty(d, w, prop, 0, 16384, True, AnyPropertyType,
                            &at, &fmt, &got, &after, &chunk) != Success) return 8;
                    // PropertyNotify can be queued before a later delete;
                    // the corresponding property may no longer exist.
                    if (at == None) { if (chunk) XFree(chunk); continue; }
                    if (got == 0) { if (chunk) XFree(chunk); return 0; }
                    std::cout.write((char*)chunk, got);
                    if (chunk) XFree(chunk);
                }
            }
            std::cout.write((char*)bytes, n);
            if (bytes) XFree(bytes);
            return 0;
        }
    }
    return 2;
}
