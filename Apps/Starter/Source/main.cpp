#include "ChildProcess.h"
#include "StartConfig.h"
#include "Starter.h"

#include <cstdio>
#include <string>
#include <vector>

#ifdef _WIN32
#    include <windows.h>

#    include <shellapi.h>
#endif

namespace {

int Main(const std::vector<std::string>& arguments)
{
    Starter::NoteEndRequests();
    std::string why;
    const int code = Starter::Run(Starter::ParseRequest(arguments, Starter::GetProgramPath()), why);
    if (code != 0)
    {
#ifdef _WIN32
        const std::wstring text = L"It could not be started.\n\n" + Starter::FromUtf8(why).wstring();
        MessageBoxW(nullptr, text.c_str(), Starter::GetProgramPath().stem().c_str(), MB_OK | MB_ICONERROR);
#else
        std::fprintf(stderr, "It could not be started: %s\n", why.c_str());
#endif
    }
    return code;
}

} // namespace

#ifdef _WIN32
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    int count = 0;
    wchar_t** const texts = CommandLineToArgvW(GetCommandLineW(), &count);
    std::vector<std::string> arguments;
    for (int i = 1; texts != nullptr && i < count; ++i)
        arguments.push_back(Starter::ToUtf8(texts[i]));
    LocalFree(texts);
    return Main(arguments);
}
#else
int main(int count, char** texts)
{
    return Main({texts + 1, texts + count});
}
#endif
