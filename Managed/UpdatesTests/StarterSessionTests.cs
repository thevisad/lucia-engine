using GameEngine.Updates;
using NUnit.Framework;

namespace GameEngine.UpdatesTests;

/// <summary>What the starter and the application tell each other.</summary>
[NonParallelizable]
public sealed class StarterSessionTests : UpdateTestBase
{
    [TearDown]
    public void Forget()
    {
        foreach (string name in new[] { StarterSession.InstallVariable, StarterSession.VersionVariable, StarterSession.ProgramVariable })
            Environment.SetEnvironmentVariable(name, null);
    }

    [Test]
    public void WithoutAStarterThereIsNoSession() => Assert.That(StarterSession.FromEnvironment(), Is.Null);

    [Test]
    public void ConfirmsTheVersionThatRuns()
    {
        Environment.SetEnvironmentVariable(StarterSession.InstallVariable, InstallFolder);
        Environment.SetEnvironmentVariable(StarterSession.VersionVariable, "1.0");
        StarterSession session = StarterSession.FromEnvironment()!;
        Assert.That(session.Install.IsConfirmed("1.0"), Is.False);
        session.Confirm();
        Assert.That(File.Exists(Path.Combine(InstallFolder, "state", "health", "1.0.confirmed")));
        Assert.That(session.StartAgain(), Is.False, "there is no starter to start");
    }

    [Test]
    public void TheStarterIsReplacedByTheOneThatCameWithTheVersion()
    {
        Directory.CreateDirectory(InstallFolder);
        string program = Path.Combine(InstallFolder, "game");
        File.WriteAllText(program, "old");
        string shipped = Path.Combine(Install.VersionFolder("1.0"), "starter", "game");
        Directory.CreateDirectory(Path.GetDirectoryName(shipped)!);
        File.WriteAllText(shipped, "#!new");
        InstallLayout.WriteMarker(Install.VersionFolder("1.0"), "1.0", 1);
        Environment.SetEnvironmentVariable(StarterSession.InstallVariable, InstallFolder);
        Environment.SetEnvironmentVariable(StarterSession.VersionVariable, "1.0");
        Environment.SetEnvironmentVariable(StarterSession.ProgramVariable, program);
        StarterSession session = StarterSession.FromEnvironment()!;
        InstallLayout.WriteMarker(Install.VersionFolder("1.1"), "1.1", 2); // a newer one that did not start
        Assert.That(session.UpdateStarter("starter/game"), Is.False);
        Directory.Delete(Install.VersionFolder("1.1"), recursive: true);
        Assert.That(session.UpdateStarter("starter/game"));
        Assert.That(File.ReadAllText(program), Is.EqualTo("#!new"));
        Assert.That(session.UpdateStarter("starter/game"), Is.False, "it is the same now");
        Assert.That(session.UpdateStarter("starter/gone"), Is.False);
        if (!OperatingSystem.IsWindows())
            Assert.That(File.GetUnixFileMode(program) & UnixFileMode.UserExecute, Is.Not.EqualTo(UnixFileMode.None));
    }
}
