#include "ConfigPath.h"
#include "Application.h"
#include "Version.h"
#include <iostream>

#include <cstdlib>
#include <clocale>
#include <string>

int main(int argc, char** argv)
{
    if (argc == 2 && std::string(argv[1]) == "--version")
    {
        std::cout << "KohikoDE " << Kohiko::VERSION << '\n';
        return 0;
    }
    std::setlocale(LC_TIME, "");
    std::string configPath;

    if (argc > 1)
    {
        configPath = argv[1];
    }
    else
    {
        configPath = Kohiko::ConfigPath();
    }

    setenv("KOHIKO_CONFIG_PATH", configPath.c_str(), 1);
    Kohiko::Application application;

    return application.Run(configPath);
}
