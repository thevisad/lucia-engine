#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace Starter {

/// What the starter was asked to do.
struct Request
{
    /// The install folder: where the starter is.
    std::filesystem::path Install;
    /// The starter itself, which the application starts again through.
    std::filesystem::path Program;
    /// A process to wait for first, or 0.
    unsigned long After = 0;
    /// Passed on to the application after its own arguments.
    std::vector<std::string> Arguments;
};

/// Reads "[--after <process id>] [--] [arguments for the application]".
Request ParseRequest(const std::vector<std::string>& arguments, const std::filesystem::path& program);

/// Starts the newest version that has not failed. A version that has started well before is started and left alone. A new
/// one is watched until it says that it started well (GameEngine.Updates, StarterSession.Confirm): when it ends badly twice
/// before that, or says nothing in its time, the version before it is started instead and it is not tried again. The last
/// version that is left is never given up. Returns the starter's exit code and, when nothing could be started, why.
int Run(const Request& request, std::string& why);

} // namespace Starter
