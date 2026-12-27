// The program a player starts in a packaged game's folder (Windows): it runs <its folder>/Data/<its own name>.exe with the same arguments
// and ends with it, giving back its exit code. So the folder shows one program and one folder instead of forty libraries, as Unreal's
// packaged games do. No library of its own: it runs on every Windows, and can say what is wrong when files are missing.
#include <windows.h>

#include <string>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR arguments, int)
{
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    const size_t slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos)
        return 1;
    const std::wstring name = path.substr(slash + 1);
    const std::wstring game = path.substr(0, slash) + L"\\Data\\" + name;
    std::wstring command = L"\"" + game + L"\"";
    if (arguments && *arguments)
        command += std::wstring(L" ") + arguments;

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(game.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process))
    {
        wchar_t reason[512] = L"";
        FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, GetLastError(), 0, reason, 512, nullptr);
        MessageBoxW(nullptr, (L"The game could not be started:\n" + game + L"\n\n" + reason + L"\nThe Data folder belongs next to this program.").c_str(), name.c_str(),
                    MB_OK | MB_ICONERROR);
        return 1;
    }
    AllowSetForegroundWindow(process.dwProcessId); // (the game's window comes to the front, as this program's would)
    CloseHandle(process.hThread);
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD result = 0;
    GetExitCodeProcess(process.hProcess, &result);
    CloseHandle(process.hProcess);
    return static_cast<int>(result);
}
