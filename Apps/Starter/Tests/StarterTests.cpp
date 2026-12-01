#include "ChildProcess.h"
#include "Install.h"
#include "StartConfig.h"
#include "Starter.h"

#include <gtest/gtest.h>

#include <chrono>
#include <fstream>
#include <thread>

#ifdef _WIN32
#    include <process.h>
#else
#    include <sys/wait.h>
#    include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

unsigned long GetOwnProcessId()
{
#ifdef _WIN32
    return static_cast<unsigned long>(_getpid());
#else
    return static_cast<unsigned long>(getpid());
#endif
}

/// An install folder of its own, whose versions run StarterTestProgram.
class StarterTest : public testing::Test
{
protected:
    void SetUp() override
    {
        const auto* const test = testing::UnitTest::GetInstance()->current_test_info();
        // The space and the letters outside ASCII are part of the test.
        m_Root = fs::temp_directory_path() / fs::path(u8"starter tést") / test->name();
        fs::remove_all(m_Root);
        fs::create_directories(m_Root);
    }

    void TearDown() override
    {
        std::error_code ignored;
        fs::remove_all(m_Root, ignored);
    }

    void Write(const fs::path& relative, const std::string& text) const
    {
        fs::create_directories((m_Root / relative).parent_path());
        std::ofstream(m_Root / relative, std::ios::binary) << text;
    }

    /// A version whose program does this. Sequence 0: not complete.
    void AddVersion(const std::string& label, int sequence, const std::string& what, const std::string& more = "") const
    {
        const fs::path folder = fs::path("versions") / label;
        fs::create_directories(m_Root / folder / "bin");
        fs::copy_file(STARTER_TEST_PROGRAM, m_Root / folder / "bin" / fs::path(STARTER_TEST_PROGRAM).filename());
        Write(folder / "starter.conf", "# how it starts\r\nprogram=bin/" + fs::path(STARTER_TEST_PROGRAM).filename().string() +
                                           "\nargument=" + what + "\n" + more);
        if (sequence > 0)
            Write(folder / "installed.txt", "label=" + label + "\nsequence=" + std::to_string(sequence) + "\n");
    }

    int RunStarter(std::vector<std::string> arguments = {})
    {
        return Starter::Run(Starter::ParseRequest(arguments, m_Root / "starter"), m_Why);
    }

    std::string Started() const
    {
        std::ifstream log(m_Root / "started.log");
        std::string line, all;
        while (std::getline(log, line))
            all += line.substr(0, line.find(' ')) + " ";
        return all;
    }

    /// Waits for a program that was started and left alone.
    std::string StartedSoon(const std::string& expected) const
    {
        for (int i = 0; i < 100 && Started() != expected; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        return Started();
    }

    fs::path m_Root;
    std::string m_Why;
};

TEST_F(StarterTest, StartsTheNewestCompleteVersion)
{
    AddVersion("1.0", 1, "confirm");
    AddVersion("1.2", 3, "confirm");
    AddVersion("1.1", 2, "confirm");
    AddVersion("1.3", 0, "confirm"); // still being installed
    EXPECT_EQ(RunStarter(), 0);
    EXPECT_EQ(Started(), "1.2 ");
    EXPECT_TRUE(Starter::Install(m_Root).IsConfirmed("1.2"));
}

TEST_F(StarterTest, TheSequenceAndNotTheLabelMakesAVersionTheNewest)
{
    // A release taken back: the older label was offered again with a newer index.
    AddVersion("2.0", 5, "confirm");
    AddVersion("1.0", 6, "confirm");
    EXPECT_EQ(RunStarter(), 0);
    EXPECT_EQ(Started(), "1.0 ");
}

TEST_F(StarterTest, AConfirmedVersionIsStartedAndLeftAlone)
{
    AddVersion("1.0", 1, "confirm");
    AddVersion("1.1", 2, "hang");
    Write("state/health/1.1.confirmed", "");
    const auto before = std::chrono::steady_clock::now();
    EXPECT_EQ(RunStarter(), 0);
    EXPECT_LT(std::chrono::steady_clock::now() - before, std::chrono::seconds(5));
    EXPECT_EQ(StartedSoon("1.1 "), "1.1 ");
}

TEST_F(StarterTest, GoesBackAfterTwoCrashes)
{
    AddVersion("1.0", 1, "confirm");
    AddVersion("1.1", 2, "crash");
    EXPECT_EQ(RunStarter(), 0);
    EXPECT_EQ(Started(), "1.1 1.1 1.0 ");
    EXPECT_TRUE(Starter::Install(m_Root).HasFailed("1.1"));

    // It is not tried again.
    fs::remove(m_Root / "started.log");
    EXPECT_EQ(RunStarter(), 0);
    EXPECT_EQ(StartedSoon("1.0 "), "1.0 ");
}

TEST_F(StarterTest, GoesBackWhenANewVersionSaysNothing)
{
    AddVersion("1.0", 1, "confirm");
    AddVersion("1.1", 2, "hang", "confirm-seconds=1\n");
    EXPECT_EQ(RunStarter(), 0);
    EXPECT_EQ(Started(), "1.1 1.0 ");
    EXPECT_TRUE(Starter::Install(m_Root).HasFailed("1.1"));
}

TEST_F(StarterTest, GoesBackPastAVersionThatHasNoProgram)
{
    AddVersion("1.0", 1, "confirm");
    AddVersion("1.1", 2, "confirm");
    Write("versions/1.1/starter.conf", "program=bin/gone\n");
    AddVersion("1.2", 3, "confirm");
    Write("versions/1.2/starter.conf", "program=../1.0/bin/StarterTestProgram\n");
    EXPECT_EQ(RunStarter(), 0);
    EXPECT_EQ(Started(), "1.0 ");
    EXPECT_TRUE(Starter::Install(m_Root).HasFailed("1.1"));
    EXPECT_TRUE(Starter::Install(m_Root).HasFailed("1.2"));
}

TEST_F(StarterTest, ATryThatTookTheComputerDownCounts)
{
    AddVersion("1.0", 1, "confirm");
    AddVersion("1.1", 2, "confirm");
    Write("state/health/1.1.starting", "2"); // two tries, and no word of either
    EXPECT_EQ(RunStarter(), 0);
    EXPECT_EQ(Started(), "1.0 ");
    EXPECT_TRUE(Starter::Install(m_Root).HasFailed("1.1"));
}

TEST_F(StarterTest, EndingEarlyByItselfIsNoFailure)
{
    AddVersion("1.0", 1, "confirm");
    AddVersion("1.1", 2, "quit");
    for (int i = 0; i < 4; ++i)
        EXPECT_EQ(RunStarter(), 0);
    EXPECT_EQ(Started(), "1.1 1.1 1.1 1.1 ");
    EXPECT_FALSE(Starter::Install(m_Root).HasFailed("1.1"));
}

TEST_F(StarterTest, AConfirmedCrashIsNoFailure)
{
    AddVersion("1.0", 1, "confirm");
    AddVersion("1.1", 2, "confirm-and-crash");
    EXPECT_EQ(RunStarter(), 0);
    EXPECT_EQ(Started(), "1.1 ");
    EXPECT_FALSE(Starter::Install(m_Root).HasFailed("1.1"));
}

TEST_F(StarterTest, TheLastVersionIsNeverGivenUp)
{
    AddVersion("1.0", 1, "fail");
    for (int i = 0; i < 3; ++i)
        EXPECT_NE(RunStarter(), 0);
    EXPECT_EQ(Started(), "1.0 1.0 1.0 ");
    EXPECT_FALSE(Starter::Install(m_Root).HasFailed("1.0"));
    EXPECT_NE(m_Why.find("1.0"), std::string::npos);
}

TEST_F(StarterTest, SaysThatNothingIsInstalled)
{
    EXPECT_NE(RunStarter(), 0);
    EXPECT_NE(m_Why.find("no version"), std::string::npos);
}

TEST_F(StarterTest, PassesArgumentsAndVariablesOn)
{
    AddVersion("1.0", 1, "confirm", "argument={version}\nenvironment=STARTER_TEST={install}=x\n");
    EXPECT_EQ(RunStarter({"--", "--headless", "two words"}), 0);
    std::ifstream log(m_Root / "started.log");
    std::string line;
    std::getline(log, line);
    const std::string root = Starter::ToUtf8(m_Root);
    EXPECT_EQ(line, "1.0 " + Starter::ToUtf8(m_Root / "versions" / "1.0") + " --headless two words " + root + "=x");
}

TEST_F(StarterTest, ReadsItsArguments)
{
    const Starter::Request request = Starter::ParseRequest({"--after", "123456", "--", "x"}, m_Root / "starter");
    EXPECT_EQ(request.After, 123456u);
    EXPECT_EQ(request.Install, m_Root);
    EXPECT_EQ(request.Arguments, std::vector<std::string>{"x"});
}

TEST_F(StarterTest, WaitsForTheProcessBefore)
{
    // This process does not end while it waits. One that has long ended is not waited for.
    EXPECT_FALSE(Starter::WaitForProcess(GetOwnProcessId(), 1));
    EXPECT_TRUE(Starter::WaitForProcess(0x7FFFFFF0, 1));
#ifndef _WIN32
    // One that has ended and that nobody has asked about.
    const pid_t ended = fork();
    if (ended == 0)
        _exit(0);
    EXPECT_TRUE(Starter::WaitForProcess(static_cast<unsigned long>(ended), 5));
    waitpid(ended, nullptr, 0);
#endif
}

TEST(StarterLabels, AreTheUpdateClientsLabels)
{
    for (const char* const label : {"2026.12.01-01", "Build9", "1"})
        EXPECT_TRUE(Starter::IsLabel(label)) << label;
    for (const char* const label : {"", ".", "..", "a", "1..2", ".1", "1.", "-1", "1-", "1/2", "1_2", "1.partial", "1 2"})
        EXPECT_FALSE(Starter::IsLabel(label)) << label;
}

TEST_F(StarterTest, TheProgramItselfStartsTheVersion)
{
    AddVersion("1.0", 1, "confirm");
    const fs::path program = m_Root / fs::path(STARTER_PROGRAM).filename();
    fs::copy_file(STARTER_PROGRAM, program);
    const auto starter = Starter::ChildProcess::Start(program, {}, {}, m_Root);
    ASSERT_NE(starter, nullptr);
    while (starter->GetState() == Starter::ChildProcess::State::Running)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    EXPECT_EQ(starter->GetState(), Starter::ChildProcess::State::EndedWell);
    EXPECT_EQ(Started(), "1.0 ");
}

} // namespace
