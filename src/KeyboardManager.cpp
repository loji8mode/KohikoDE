#include "KeyboardManager.h"

#include "Config.h"
#include "KeyCombo.h"
#include "Utils.h"
#include "WindowManager.h"
#include "XConnection.h"

#include <cctype>

namespace Kohiko
{

KeyboardManager::KeyboardManager(
    XConnection& connection,
    WindowManager& windowManager)
    :
    m_connection(connection),
    m_windowManager(windowManager)
{
}

void KeyboardManager::Configure(
    const Config& config)
{
    m_bindings.clear();
    m_connection.UngrabAllKeys();

    for (const std::string& entry : config.GetAll("bind"))
    {
        std::string trimmed = Utils::Trim(entry);
        auto spacePos = trimmed.find(' ');

        if (spacePos == std::string::npos)
            continue;

        std::string comboText  = trimmed.substr(0, spacePos);
        std::string actionText = Utils::Trim(trimmed.substr(spacePos + 1));

        ParsedCombo combo = ParseCombo(comboText);

        if (!combo.valid)
            continue;

        KeySym keysym = ResolveBindingKeysym(combo.token);

        if (keysym == NoSymbol)
            continue;

        KeyCode keycode = m_connection.KeysymToKeycode(keysym);

        if (keycode == 0)
            continue;

        Binding binding;
        binding.modifiers = combo.modifiers;
        binding.keycode = keycode;
        binding.command = Command::Parse(actionText);

        m_bindings.push_back(binding);

        for (unsigned int variant : m_connection.LockVariants(combo.modifiers))
            m_connection.GrabKey(keycode, variant);
    }
}

const KeyboardManager::Binding* KeyboardManager::FindBinding(
    const XKeyEvent& event) const
{
    static constexpr unsigned int kRelevantMask =
        ShiftMask | ControlMask | Mod1Mask | Mod4Mask;

    unsigned int modifiers = event.state & kRelevantMask;

    for (const Binding& binding : m_bindings)
    {
        if (binding.keycode == event.keycode && binding.modifiers == modifiers)
            return &binding;
    }

    return nullptr;
}

bool KeyboardManager::IsGlobalShortcut(
    const XKeyEvent& event) const
{
    return FindBinding(event) != nullptr;
}

void KeyboardManager::HandleKeyPress(
    const XKeyEvent& event)
{
    if (const Binding* binding = FindBinding(event))
        m_windowManager.Execute(binding->command);
}

void KeyboardManager::RegrabKey(unsigned int keycode)
{
    for (const Binding& binding : m_bindings)
    {
        if (binding.keycode == keycode)
        {
            for (unsigned int variant : m_connection.LockVariants(binding.modifiers))
                m_connection.GrabKey(keycode, variant);
        }
    }
}


}
