#include "EventDispatcher.h"

#include "KeyboardManager.h"
#include "MouseManager.h"
#include "WindowManager.h"

namespace Kohiko
{

EventDispatcher::EventDispatcher(
    WindowManager& windowManager,
    KeyboardManager& keyboard,
    MouseManager& mouse)
    :
    m_windowManager(windowManager),
    m_keyboard(keyboard),
    m_mouse(mouse)
{
}

void EventDispatcher::Dispatch(
    const XEvent& event)
{
    // XRandR's event numbers (screen/output/CRTC change notifications)
    // are only known at runtime - XRRQueryExtension's event base, set
    // up in MonitorManager::Initialize() - not fixed constants like
    // every case below, so they can't be a `case` label in the switch
    // itself; check for them first instead. IsMonitorEvent() is always
    // false (and this a guaranteed no-op) when XRandR wasn't available
    // at build time.
    if (m_windowManager.IsMonitorEvent(event))
    {
        m_windowManager.HandleMonitorEvent(event);
        return;
    }

    if (m_windowManager.HandlePanelEvent(event)) return;

    const bool skipEmojiPointer =
        (event.type == ButtonPress && !m_windowManager.IsLocked() &&
         m_mouse.MatchesMoveOrResize(event.xbutton)) ||
        ((event.type == MotionNotify || event.type == ButtonRelease) && m_mouse.IsDragging());
    if (!skipEmojiPointer && m_windowManager.EmojiPickerView().HandleEvent(event)) return;

    if (!(event.type == ButtonPress && !m_windowManager.IsLocked() &&
          m_mouse.MatchesMoveOrResize(event.xbutton)))
    {
        if (m_windowManager.LauncherView().EditEvent(event) || m_windowManager.NotepadView().EditEvent(event)) return;
    }

    switch (event.type)
    {
        case MapRequest:
            m_windowManager.HandleMapRequest(event.xmaprequest);
            break;

        case MapNotify:
            if (m_windowManager.IsLocked() && event.xmap.window != m_windowManager.LockScreenWindowId())
                m_windowManager.EnsureLockScreenTop();
            break;

        case VisibilityNotify:
            if (m_windowManager.IsLocked() &&
                event.xvisibility.window == m_windowManager.LockScreenWindowId() &&
                event.xvisibility.state != VisibilityUnobscured)
            {
                m_windowManager.EnsureLockScreenTop();
            }
            break;

        case ConfigureNotify:
            if (event.xconfigure.window == m_windowManager.LauncherWindowId())
                m_windowManager.LauncherView().Resize(event.xconfigure.width, event.xconfigure.height);
            if (m_windowManager.IsLocked() && event.xconfigure.window != m_windowManager.LockScreenWindowId())
                m_windowManager.EnsureLockScreenTop();
            break;

        case ConfigureRequest:
            m_windowManager.HandleConfigureRequest(event.xconfigurerequest);
            break;

        case UnmapNotify:
            m_windowManager.HandleUnmapNotify(event.xunmap);
            break;

        case DestroyNotify:
            m_windowManager.HandleDestroyNotify(event.xdestroywindow);
            break;

        case EnterNotify:
            m_windowManager.HandleEnterNotify(event.xcrossing);
            break;

        case PropertyNotify:
            m_windowManager.HandlePropertyNotify(event.xproperty);
            break;

        // Every managed window has FocusChangeMask selected (see
        // WindowManager::Manage()), so this fires no matter *how* a
        // window ends up focused - through our own SetInputFocus calls
        // as much as through a client calling XSetInputFocus on itself
        // directly, which nothing in the X protocol stops a client
        // from doing regardless of what the window manager wants. This
        // is what lets WindowManager notice and immediately hand focus
        // back to the Launcher/Notepad when that happens (see
        // WindowManager::HandleFocusIn()) instead of the modal quietly
        // going deaf to the keyboard.
        case FocusIn:
            m_windowManager.HandleFocusIn(event.xfocus);
            break;

        case Expose:
            m_windowManager.HandleExpose(event.xexpose);
            break;

        case ClientMessage:
            m_windowManager.HandleClientMessage(event.xclient);
            break;

        case KeyPress:

            // The Launcher/Notepad/Emoji Picker get first refusal on keys
            // while open (see WindowManager::HandleModalKeyPress()).
            if (!m_windowManager.HandleModalKeyPress(event.xkey))
                m_keyboard.HandleKeyPress(event.xkey);

            break;

        case KeyRelease:
            m_windowManager.HandleKeyRelease(event.xkey);
            break;

        case ButtonPress:

    if (m_windowManager.HandleNotificationClick(event.xbutton)) break;
    if (event.xbutton.window ==
        m_windowManager.LauncherWindowId())
    {
        m_windowManager.HandleLauncherButtonPress(
            event.xbutton);
    }
    else if (m_windowManager.HandleBarOrPowerMenuButtonPress(
        event.xbutton))
    {
        // Handled - either the bar's power button, or a click
        // landing inside the already-open PowerMenu itself.
    }
    else if (m_mouse.MatchesMoveOrResize(event.xbutton))
    {
        m_mouse.HandlePress(event.xbutton);
    }
    else
    {
        m_windowManager.HandleButtonPressOnClient(
            event.xbutton);
    }

    break;

        case ButtonRelease:
            m_mouse.HandleRelease(event.xbutton);
            break;

        case MotionNotify:
            m_mouse.HandleMotion(event.xmotion);
            break;

        default:
            break;
    }
}

}
