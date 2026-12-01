// What the starter starts in StarterTests: it notes that it ran, and then does what its argument says.

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <thread>

namespace {

std::string Variable(const char* name)
{
    const char* const value = std::getenv(name);
    return value != nullptr ? value : "";
}

} // namespace

int main(int count, char** arguments)
{
    const std::filesystem::path install = Variable("GE_STARTER_INSTALL");
    const std::string version = Variable("GE_STARTER_VERSION");
    {
        std::ofstream log(install / "started.log", std::ios::app);
        log << version;
        for (int i = 2; i < count; ++i)
            log << ' ' << arguments[i];
        log << ' ' << Variable("STARTER_TEST") << '\n';
    }
    const std::string_view what = count > 1 ? arguments[1] : "";
    if (what == "confirm" || what == "confirm-and-crash")
        std::ofstream(install / "state" / "health" / (version + ".confirmed")) << "";
    if (what == "confirm" || what == "hang")
        std::this_thread::sleep_for(std::chrono::seconds(what == "hang" ? 60 : 1));
    if (what == "crash")
        std::abort();
    return what == "fail" || what == "confirm-and-crash" ? 3 : 0;
}
