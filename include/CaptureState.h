#pragma once

namespace Kohiko
{
// Format-32 CARDINAL on the current _NET_SUPPORTING_WM_CHECK window:
// version, generation, readable, workspace count, then visible
// outputs (x, y, width, height, one-based workspace, panel XID).
inline constexpr char CaptureStateProperty[] = "_KOHIKO_CAPTURE_STATE";
inline constexpr char CaptureWorkspaceProperty[] = "_KOHIKO_CAPTURE_WORKSPACE";
inline constexpr unsigned long CaptureProtocolVersion = 1;
}
