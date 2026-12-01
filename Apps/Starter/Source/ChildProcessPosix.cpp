#include "ChildProcess.h"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <fstream>
#include <spawn.h>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

#if defined(__APPLE__)
#    include <cstdint>
#    include <mach-o/dyld.h>
#endif

extern char** environ;

namespace Starter {

namespace fs = std::filesystem;

namespace {

volatile std::sig_atomic_t s_EndRequested = 0;

void OnEndRequest(int)
{
    s_EndRequested = 1;
}

/// Whether the process is there and runs. One that has ended stays in the table until its parent asks about it, which
/// nobody may do: the starter that was its parent has ended too.
bool IsRunning(pid_t id)
{
    if (kill(id, 0) != 0 && errno != EPERM)
        return false;
#if defined(__linux__)
    // "id (name) state ...": the name may hold spaces and parentheses.
    std::ifstream stat("/proc/" + std::to_string(id) + "/stat");
    std::string text;
    if (std::getline(stat, text))
    {
        const auto name = text.rfind(')');
        if (name != std::string::npos && name + 2 < text.size())
            return text[name + 2] != 'Z' && text[name + 2] != 'X';
    }
#endif
    return true;
}

class PosixChildProcess final : public ChildProcess
{
public:
    explicit PosixChildProcess(pid_t id)
        : m_Id(id)
    {
    }

    State GetState() override
    {
        if (m_State != State::Running)
            return m_State;
        int status = 0;
        if (waitpid(m_Id, &status, WNOHANG) != m_Id)
            return State::Running;
        const bool endedBySession = WIFSIGNALED(status) && (WTERMSIG(status) == SIGTERM || WTERMSIG(status) == SIGINT || WTERMSIG(status) == SIGHUP);
        const bool endedWell = (WIFEXITED(status) && WEXITSTATUS(status) == 0) || endedBySession;
        m_State = endedWell ? State::EndedWell : State::EndedBadly;
        return m_State;
    }

    void Kill() override
    {
        if (m_State != State::Running)
            return;
        kill(m_Id, SIGKILL);
        waitpid(m_Id, nullptr, 0);
        m_State = State::EndedBadly;
    }

private:
    pid_t m_Id;
    State m_State = State::Running;
};

} // namespace

std::unique_ptr<ChildProcess> ChildProcess::Start(const fs::path& program, const std::vector<std::string>& arguments,
                                                  const std::vector<std::pair<std::string, std::string>>& environment,
                                                  const fs::path& workingDirectory)
{
    if (access(program.c_str(), X_OK) != 0)
        return nullptr;
    std::vector<std::string> variables;
    for (char** variable = environ; *variable != nullptr; ++variable)
    {
        const std::string text = *variable;
        bool replaced = false;
        for (const auto& [name, value] : environment)
            replaced = replaced || text.starts_with(name + "=");
        if (!replaced)
            variables.push_back(text);
    }
    for (const auto& [name, value] : environment)
        variables.push_back(name + "=" + value);

    std::string programText = program.string();
    std::vector<char*> argumentPointers{programText.data()};
    for (const std::string& argument : arguments)
        argumentPointers.push_back(const_cast<char*>(argument.c_str()));
    argumentPointers.push_back(nullptr);
    std::vector<char*> variablePointers;
    for (std::string& variable : variables)
        variablePointers.push_back(variable.data());
    variablePointers.push_back(nullptr);

    // The child inherits the working directory, which posix_spawn cannot set everywhere.
    std::error_code ignored;
    fs::current_path(workingDirectory, ignored);
    pid_t id = 0;
    if (posix_spawn(&id, program.c_str(), nullptr, nullptr, argumentPointers.data(), variablePointers.data()) != 0)
        return nullptr;
    return std::make_unique<PosixChildProcess>(id);
}

bool WaitForProcess(unsigned long processId, int seconds)
{
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    while (IsRunning(static_cast<pid_t>(processId)))
    {
        if (std::chrono::steady_clock::now() >= until)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return true;
}

void NoteEndRequests()
{
    for (const int signal : {SIGTERM, SIGINT, SIGHUP})
        std::signal(signal, OnEndRequest);
}

bool WasEndRequested()
{
    return s_EndRequested != 0;
}

fs::path GetProgramPath()
{
#if defined(__APPLE__)
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string path(size, '\0');
    if (_NSGetExecutablePath(path.data(), &size) != 0)
        return {};
    return fs::weakly_canonical(path.c_str());
#else
    std::error_code error;
    return fs::read_symlink("/proc/self/exe", error);
#endif
}

} // namespace Starter
