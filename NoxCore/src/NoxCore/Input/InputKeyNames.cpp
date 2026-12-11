#include "Key.h"

#include <SDL3/SDL_keyboard.h>

namespace Nox
{
    // The name of a keyboard key as the player's layout prints it (Key.h): the key left of E is "W" on QWERTY and QWERTZ, "Z" on
    // AZERTY; the one right of L is ";" on US, "Ö" on German. Only keys that type a character are asked of SDL -- the rest (Space,
    // Left Shift, F1) have one name on every layout, and SDL's names for them ("Left Shift") match ours. Before SDL's video starts,
    // SDL answers with the US layout.
    std::string KeyDisplayName(Key key)
    {
        if (GetKeyDevice(key) != KeyDevice::Keyboard)
            return KeyDefaultDisplayName(key);
        const bool printable = (key >= Key::A && key <= Key::Alpha0) || (key >= Key::Minus && key <= Key::Slash) || key == Key::NonUSBackslash;
        if (!printable)
            return KeyDefaultDisplayName(key);
        const SDL_Keycode code = SDL_GetKeyFromScancode(static_cast<SDL_Scancode>(static_cast<uint16_t>(key)), SDL_KMOD_NONE, false);
        if (code == SDLK_UNKNOWN || (code & SDLK_SCANCODE_MASK) != 0)
            return KeyDefaultDisplayName(key);
        const char* name = SDL_GetKeyName(code);
        if (!name || !*name)
            return KeyDefaultDisplayName(key);
        return name;
    }
}
