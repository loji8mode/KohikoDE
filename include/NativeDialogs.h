#pragma once
#include <X11/Xlib.h>
#include <optional>
#include <string>
#include <vector>
namespace Kohiko
{
int OpenWithDialog(const std::string& target);
class EditClipboard;
std::optional<std::string> PickColor(Display*, ::Window, EditClipboard&, unsigned rgb);
std::optional<std::string> PickFolder(Display*, ::Window, EditClipboard&, std::vector<std::string> volumes);
std::optional<std::string> PickWallpaper(Display*, ::Window, EditClipboard&, const std::string& current);
}
