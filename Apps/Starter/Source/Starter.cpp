#include "Starter.h"

#include "ChildProcess.h"
#include "Install.h"
#include "StartConfig.h"

#include <charconv>
#include <chrono>
#include <memory>
#include <thread>

namespace Starter {

namespace fs = std::filesystem;

namespace {

constexpr int kTries = 2;
constexpr int kAfterSeconds = 60;
constexpr auto kPoll = std::chrono::milliseconds(100);
constexpr int kNothingStarted = 1;

enum class Outcome
{
    Confirmed,
    /// It ended by itself, or the session ended, before it said anything.
    Ended,
    EndedBadly,
    Hung,
    NotStarted,
};

std::unique_ptr<ChildProcess> Start(const Request& request, const Version& version, const StartConfig& config)
{
    std::vector<std::string> arguments = config.Arguments;
    arguments.insert(arguments.end(), request.Arguments.begin(), request.Arguments.end());
    std::vector<std::pair<std::string, std::string>> environment = config.Environment;
    environment.emplace_back("GE_STARTER_INSTALL", ToUtf8(request.Install));
    environment.emplace_back("GE_STARTER_VERSION", version.Label);
    environment.emplace_back("GE_STARTER_PROGRAM", ToUtf8(request.Program));
    return ChildProcess::Start(config.Program, arguments, environment, version.Folder);
}

/// Waits until the new version says that it started well, ends, or runs out of time.
Outcome Watch(const Install& install, const Version& version, const StartConfig& config, ChildProcess& child)
{
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(config.ConfirmSeconds);
    while (true)
    {
        const ChildProcess::State state = child.GetState();
        // A version that confirmed and then ended has started well.
        if (install.IsConfirmed(version.Label))
            return Outcome::Confirmed;
        if (state == ChildProcess::State::EndedBadly)
            return Outcome::EndedBadly;
        if (state == ChildProcess::State::EndedWell || WasEndRequested())
            return Outcome::Ended;
        if (std::chrono::steady_clock::now() >= until)
        {
            child.Kill();
            return Outcome::Hung;
        }
        std::this_thread::sleep_for(kPoll);
    }
}

Outcome StartAndWatch(const Request& request, const Install& install, const Version& version)
{
    const auto config = ReadStartConfig(version.Folder, request.Install);
    if (!config)
        return Outcome::NotStarted;
    const std::unique_ptr<ChildProcess> child = Start(request, version, *config);
    if (!child)
        return Outcome::NotStarted;
    return install.IsConfirmed(version.Label) ? Outcome::Confirmed : Watch(install, version, *config, *child);
}

const char* Describe(Outcome outcome)
{
    switch (outcome)
    {
    case Outcome::EndedBadly: return "it ended badly before it said that it had started";
    case Outcome::Hung: return "it did not say that it had started in its time";
    case Outcome::NotStarted: return "its program could not be started";
    case Outcome::Confirmed:
    case Outcome::Ended: break;
    }
    return "";
}

} // namespace

Request ParseRequest(const std::vector<std::string>& arguments, const fs::path& program)
{
    Request request;
    request.Program = program;
    request.Install = program.parent_path();
    std::size_t at = 0;
    if (arguments.size() >= 2 && arguments[0] == "--after")
    {
        std::from_chars(arguments[1].data(), arguments[1].data() + arguments[1].size(), request.After);
        at = 2;
    }
    if (at < arguments.size() && arguments[at] == "--")
        ++at;
    request.Arguments.assign(arguments.begin() + static_cast<std::ptrdiff_t>(at), arguments.end());
    return request;
}

int Run(const Request& request, std::string& why)
{
    if (request.After != 0 && !WaitForProcess(request.After, kAfterSeconds))
    {
        why = "the application that was to end first is still running";
        return kNothingStarted;
    }
    const Install install(request.Install);
    std::vector<Version> versions = install.GetVersions();
    std::erase_if(versions, [&](const Version& version) { return install.HasFailed(version.Label); });
    why = "no version is installed in " + ToUtf8(request.Install);
    for (std::size_t i = 0; i < versions.size(); ++i)
    {
        const Version& version = versions[i];
        const bool last = i + 1 == versions.size();
        while (true)
        {
            const bool confirmed = install.IsConfirmed(version.Label);
            const int tries = install.GetTries(version.Label);
            if (tries >= kTries && !confirmed && !last)
            {
                install.MarkFailed(version.Label, why.empty() ? "it did not start" : why);
                break;
            }
            // Noted before the try: one that takes the computer down counts.
            if (!confirmed)
                install.SetTries(version.Label, tries + 1);
            const Outcome outcome = StartAndWatch(request, install, version);
            if (outcome == Outcome::Confirmed || outcome == Outcome::Ended)
            {
                install.SetTries(version.Label, outcome == Outcome::Confirmed ? 0 : tries);
                return 0;
            }
            why = version.Label + ": " + Describe(outcome);
            if (last)
                break;
            // A program that is not there will not be there next time either, and a hang has taken its time.
            if (outcome == Outcome::EndedBadly)
                continue;
            install.MarkFailed(version.Label, why);
            break;
        }
    }
    return kNothingStarted;
}

} // namespace Starter
