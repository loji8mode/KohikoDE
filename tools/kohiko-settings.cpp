#include "Xdg.h"
#include "SettingsWindow.h"

int main()
{
    Kohiko::Xdg::PrepareDesktop();
    Kohiko::SettingsWindow window;

    if (!window.Initialize())
        return 1;

    window.Run();

    return 0;
}
