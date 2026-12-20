#pragma once

#include "Types.h"

#include <cairo/cairo.h>

#include <memory>
#include <string>
#include <vector>

namespace Kohiko
{
struct CaptureSource
{
    enum class Kind { Monitor, Window, Workspace };
    Kind kind;
    unsigned long id;
    std::string label;
};

class ScreenCapture
{
public:
    ScreenCapture();
    ~ScreenCapture();
    ScreenCapture(const ScreenCapture&) = delete;
    ScreenCapture& operator=(const ScreenCapture&) = delete;

    bool Available() const;
    std::vector<CaptureSource> Sources();
    bool Start(const CaptureSource&);
    void Stop();
    // Updates the capture. Returns true when a frame or cursor changed.
    bool Read(Window preview = None);
    bool HasFrame() const;
    bool HasEnded() const;
    const std::string& Message() const;
    void Paint(cairo_t*, const Rect&) const;

private:
    struct State;
    std::unique_ptr<State> m_state;
};
}
