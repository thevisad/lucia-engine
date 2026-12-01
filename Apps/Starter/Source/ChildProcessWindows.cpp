#include "ChildProcess.h"

#include <cwchar>
#include <map>
#include <string_view>

#include <windows.h>

namespace Starter {

namespace fs = std::filesystem;

namespace {

volatile LONG s_EndRequested = 0;

BOOL WINAPI OnEndRequest(DWORD)
{
    InterlockedExchange(&s_EndRequested, 1);
    return TRUE;
}

std::wstring Widen(const std::string& text)
{
    return fs::path(std::u8string(text.begin(), text.end())).wstring();
}

/// One argument as CommandLineToArgvW reads it back.
std::wstring Quote(const std::wstring& argument)
{
    if (!argument.empty() && argument.find_first_of(L" \t\n\v\"") == std::wstring::npos)
        return argument;
    std::wstring quoted = L"\"";
    std::size_t backslashes = 0;
    for (const wchar_t c : argument)
    {
        if (c == L'\\')
        {
            ++backslashes;
            continue;
        }
        // Backslashes count double before a quote, and the quote needs one of its own.
        quoted.append(c == L'"' ? backslashes * 2 + 1 : backslashes, L'\\');
        quoted.push_back(c);
        backslashes = 0;
    }
    quoted.append(backslashes * 2, L'\\');
    quoted.push_back(L'"');
    return quoted;
}

struct IgnoreCase
{
    bool operator()(const std::wstring& a, const std::wstring& b) const { return _wcsicmp(a.c_str(), b.c_str()) < 0; }
};

std::wstring EnvironmentBlock(const std::vector<std::pair<std::string, std::string>>& environment)
{
    std::map<std::wstring, std::wstring, IgnoreCase> variables;
    wchar_t* const inherited = GetEnvironmentStringsW();
    for (const wchar_t* entry = inherited; entry != nullptr && *entry != L'\0'; entry += std::wcslen(entry) + 1)
    {
        // The current directories of drives are variables whose names start with '='.
        const std::wstring_view text = entry;
        const auto equals = text.find(L'=', 1);
        if (equals != std::wstring_view::npos)
            variables[std::wstring(text.substr(0, equals))] = std::wstring(text.substr(equals + 1));
    }
    FreeEnvironmentStringsW(inherited);
    for (const auto& [name, value] : environment)
        variables[Widen(name)] = Widen(value);
    std::wstring block;
    for (const auto& [name, value] : variables)
        block.append(name).append(L"=").append(value).push_back(L'\0');
    block.push_back(L'\0');
    return block;
}

class WindowsChildProcess final : public ChildProcess
{
public:
    explicit WindowsChildProcess(HANDLE process)
        : m_Process(process)
    {
    }

    ~WindowsChildProcess() override { CloseHandle(m_Process); }

    State GetState() override
    {
        if (WaitForSingleObject(m_Process, 0) != WAIT_OBJECT_0)
            return State::Running;
        DWORD code = 1;
        GetExitCodeProcess(m_Process, &code);
        // STATUS_CONTROL_C_EXIT: the session ended it.
        constexpr DWORD kControlCExit = 0xC000013A;
        return code == 0 || code == kControlCExit ? State::EndedWell : State::EndedBadly;
    }

    void Kill() override
    {
        TerminateProcess(m_Process, 1);
        WaitForSingleObject(m_Process, 5000);
    }

private:
    HANDLE m_Process;
};

} // namespace

std::unique_ptr<ChildProcess> ChildProcess::Start(const fs::path& program, const std::vector<std::string>& arguments,
                                                  const std::vector<std::pair<std::string, std::string>>& environment,
                                                  const fs::path& workingDirectory)
{
    std::wstring commandLine = Quote(program.wstring());
    for (const std::string& argument : arguments)
        commandLine.append(L" ").append(Quote(Widen(argument)));
    std::wstring block = EnvironmentBlock(environment);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(program.c_str(), commandLine.data(), nullptr, nullptr, FALSE, CREATE_UNICODE_ENVIRONMENT, block.data(), workingDirectory.c_str(),
                        &startup, &process))
        return nullptr;
    CloseHandle(process.hThread);
    return std::make_unique<WindowsChildProcess>(process.hProcess);
}

bool WaitForProcess(unsigned long processId, int seconds)
{
    const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, processId);
    if (process == nullptr)
        return true;
    const DWORD result = WaitForSingleObject(process, static_cast<DWORD>(seconds) * 1000);
    CloseHandle(process);
    return result == WAIT_OBJECT_0;
}

void NoteEndRequests()
{
    SetConsoleCtrlHandler(OnEndRequest, TRUE);
}

bool WasEndRequested()
{
    return s_EndRequested != 0;
}

fs::path GetProgramPath()
{
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    return path;
}

} // namespace Starter
