#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace Starter {

/// A program that was started, on this platform.
class ChildProcess
{
public:
    enum class State
    {
        Running,
        /// It ended by itself with exit code 0, or the user's session ended it.
        EndedWell,
        /// It ended with another exit code, or crashed.
        EndedBadly,
    };

    /// Starts the program with these variables added to this process's environment. Null when it cannot be started.
    static std::unique_ptr<ChildProcess> Start(const std::filesystem::path& program, const std::vector<std::string>& arguments,
                                               const std::vector<std::pair<std::string, std::string>>& environment,
                                               const std::filesystem::path& workingDirectory);

    /// The program keeps running when this goes away.
    virtual ~ChildProcess() = default;

    virtual State GetState() = 0;

    /// Ends the program at once.
    virtual void Kill() = 0;
};

/// Waits until the process with this id has ended, at most this many seconds. False when it is still there.
bool WaitForProcess(unsigned long processId, int seconds);

/// From now on a request to end this process (the session ends, Ctrl+C) is only noted.
void NoteEndRequests();
bool WasEndRequested();

/// This program's own path.
std::filesystem::path GetProgramPath();

} // namespace Starter
