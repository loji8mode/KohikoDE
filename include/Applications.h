#pragma once
#include "AppIndex.h"
#include <string>
#include <vector>

namespace Kohiko::Applications
{
struct Target
{
    std::string uri;
    std::string type;
};

struct Handler
{
    std::string id;
    std::string name;
    std::string icon;
};

struct Choice
{
    std::string label;
    std::vector<std::string> types;
    std::vector<Handler> handlers;
    std::string current;
};

struct StartupSupport
{
    std::string executable;
    std::string trayExecutable;
    bool canTrackProcess = false;
};

StartupSupport InspectStartup(const std::string& id);
std::vector<long> LaunchStartupProcess(const std::string& id, const std::string& display);

// The catalog is shared with the launcher. GIO handles platform MIME
// precedence, content detection, associations and desktop activation.
std::vector<Handler> Compatible(const std::vector<IndexedApp>& catalog, const std::string& type);
std::string Default(const std::string& type);
std::vector<Choice> Preferences();
Target Identify(const std::string& input);
void SetDefault(const std::string& id, const std::vector<std::string>& types);
void Launch(const std::string& id, const std::vector<Target>& targets = {},
            const std::string& action = "", bool autostart = false);
void Open(const std::vector<Target>& targets, const std::string& selected, bool remember);
}
