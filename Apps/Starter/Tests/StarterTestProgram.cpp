// What the starter starts in StarterTests: it notes that it ran, and then does what its argument says.

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <thread>

namespace {

/// A variable as a path: on Windows its letters outside ASCII come through only wide.
#ifdef _WIN32
#    define VARIABLE(name) Variable(_wgetenv(L##name))
#else
#    define VARIABLE(name) Variable(std::getenv(name))
#endif

template <typename Char> std::filesystem::path Variable(const Char* value)
{
    return value != nullptr ? std::filesystem::path(value) : std::filesystem::path();
}

std::string Utf8(const std::filesystem::path& path)
{
    const std::u8string text = path.u8string();
    return {text.begin(), text.end()};
}

} // namespace

int main(int count, char** arguments)
{
    const std::filesystem::path install = VARIABLE("GE_STARTER_INSTALL");
    const std::string version = Utf8(VARIABLE("GE_STARTER_VERSION"));
    {
        std::ofstream log(install / "started.log", std::ios::app);
        log << version;
        for (int i = 2; i < count; ++i)
            log << ' ' << arguments[i];
        log << ' ' << Utf8(VARIABLE("STARTER_TEST")) << '\n';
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
