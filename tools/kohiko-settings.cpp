#include "Xdg.h"
#include "SettingsWindow.h"
#include "WallpaperPreview.h"
#include <clocale>

int main(int argc, char** argv)
{
    if (argc == 3 && std::string_view(argv[1]) == "--wallpaper-preview")
        return Kohiko::WriteWallpaperThumbnail(argv[2]);
    std::setlocale(LC_TIME, "");
    Kohiko::Xdg::PrepareDesktop();
    Kohiko::SettingsWindow window;

    if (!window.Initialize())
        return 1;

    window.Run();

    return 0;
}
