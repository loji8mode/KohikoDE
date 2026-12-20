#include "KeyCombo.h"

#include "Utils.h"

#include <X11/Xlib.h>

#include <vector>
#include <cctype>

namespace Kohiko
{

ParsedCombo ParseCombo(
    const std::string& text)
{
    ParsedCombo result;

    std::vector<std::string> tokens;
    std::string current;

    for (char c : text)
    {
        if (c == '+')
        {
            tokens.push_back(current);
            current.clear();
        }
        else
        {
            current += c;
        }
    }

    tokens.push_back(current);

    if (tokens.empty())
        return result;

    result.token = Utils::Trim(tokens.back());
    tokens.pop_back();

    for (const auto& raw : tokens)
    {
        std::string mod = Utils::Lower(Utils::Trim(raw));

        if (mod == "super")
            result.modifiers |= Mod4Mask;
        else if (mod == "shift")
            result.modifiers |= ShiftMask;
        else if (mod == "ctrl" || mod == "control")
            result.modifiers |= ControlMask;
        else if (mod == "alt")
            result.modifiers |= Mod1Mask;
    }

    result.valid = !result.token.empty();

    return result;
}

KeySym ResolveBindingKeysym(
    const std::string& token)
{
    KeySym sym = XStringToKeysym(token.c_str());

    if (sym != NoSymbol)
        return sym;

    std::string lower = Utils::Lower(token);
    sym = XStringToKeysym(lower.c_str());

    if (sym != NoSymbol)
        return sym;

    std::string title = lower;

    if (!title.empty())
        title[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(title[0])));

    return XStringToKeysym(title.c_str());
}

unsigned int ResolveBindingButton(
    const std::string& token)
{
    std::string lower = Utils::Lower(token);

    if (lower.rfind("btn", 0) != 0 || lower.size() <= 3)
        return 0;

    try
    {
        switch (std::stoi(lower.substr(3)))
        {
            case 1: return Button1;
            case 2: return Button2;
            case 3: return Button3;
            case 4: return Button4;
            case 5: return Button5;
            default: return 0;
        }
    }
    catch (...)
    {
        return 0;
    }
}

}
