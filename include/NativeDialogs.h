#pragma once
#include <X11/Xlib.h>
#include <optional>
#include <string>
namespace Kohiko
{
int OpenWithDialog(const std::string& target);
class EditClipboard;
std::optional<std::string> PickColor(Display*, ::Window, EditClipboard&, unsigned rgb);
}
