using GameEngine.Updates;
using NUnit.Framework;

namespace GameEngine.UpdatesTests;

/// <summary>Installing and updating an application and its parts.</summary>
public sealed class UpdateTests : UpdateTestBase
{
    [Test]
    public async Task InstallsThenPatches()
    {
        (Build old, Build changed) = TwoBuilds();
        Release.App(("1.0", old));
        Release.Publish(1);
        await UpdateAsync(Client());
        AssertVersion("1.0", old);
        Assert.That(Install.Newest()!.Label, Is.EqualTo("1.0"));
        if (!OperatingSystem.IsWindows())
            Assert.That(File.GetUnixFileMode(Path.Combine(Install.VersionFolder("1.0"), "bin/Game")) & UnixFileMode.UserExecute, Is.Not.EqualTo(UnixFileMode.None));

        Release.App(("1.0", old), ("1.1", changed));
        Release.Publish(2);
        UpdateClient client = Client("1.0");
        UpdatePlan plan = await UpdateAsync(client);
        AssertVersion("1.1", changed);
        AssertVersion("1.0", old); // the running version is not touched
        Assert.That(plan.DownloadBytes, Is.LessThan(2000), "a small change is a small patch");
        Assert.That(plan.NeedsRestart);
        Assert.That((await client.CheckAsync()).Outcome, Is.EqualTo(CheckOutcome.RestartNeeded));
        Assert.That((await Client("1.1").CheckAsync()).Outcome, Is.EqualTo(CheckOutcome.UpToDate));
        Assert.That(Directory.Exists(Path.Combine(InstallFolder, "downloads", "app", "1.1")), Is.False);
    }

    [Test]
    public async Task AVersionWithTheSameFilesNeedsNoDownload()
    {
        (Build old, _) = TwoBuilds();
        Release.App(("1.0", old));
        Release.Publish(1);
        await UpdateAsync(Client());
        Release.App(("1.0", old), ("1.1", new Build(old)));
        Release.Publish(2);
        UpdatePlan plan = await UpdateAsync(Client("1.0"));
        Assert.That(plan.DownloadBytes, Is.Zero);
        AssertVersion("1.1", old);
    }

    [Test]
    public async Task AVersionWithOneFileLessNeedsNoDownload()
    {
        (Build old, _) = TwoBuilds();
        var less = new Build(old);
        less.Remove("assets/old.txt");
        Release.App(("1.0", old));
        Release.Publish(1);
        await UpdateAsync(Client());
        Release.App(("1.0", old), ("1.1", less));
        Release.Publish(2);
        UpdatePlan plan = await UpdateAsync(Client("1.0"));
        Assert.That(plan.DownloadBytes, Is.Zero);
        AssertVersion("1.1", less);
    }

    [Test]
    public async Task SaysHowBigItIsBeforeItFetchesIt()
    {
        (Build old, _) = TwoBuilds();
        Release.App(("1.0", old));
        Release.WholePart("brain", true, "b1", new Build { ["model.gguf"] = Noise(500_000, 5) });
        Release.Publish(1);
        UpdateClient client = Client();
        CheckResult check = await client.CheckAsync();
        UpdatePlan plan = await client.PlanAsync(check.Index!);
        Assert.That(Server.Requests.All(request => !request.Target.EndsWith(".zst") && !request.Target.Contains("/w/")));
        Assert.That(plan.Items.Select(item => item.Name), Is.EqualTo(new[] { "brain", "app" }));
        Assert.That(plan.Items[0].DownloadBytes, Is.EqualTo(500_000));
        Assert.That(plan.DownloadBytes, Is.GreaterThan(1_000_000));

        var reports = new List<UpdateProgress>();
        await client.InstallAsync(plan, new Reporter(reports));
        long fetched = reports.Where(report => report.Phase == UpdatePhase.Download).Max(report => report.BytesDone);
        Assert.That(fetched, Is.EqualTo(plan.DownloadBytes));
    }

    sealed class Reporter(List<UpdateProgress> reports) : IProgress<UpdateProgress>
    {
        public void Report(UpdateProgress value)
        {
            lock (reports)
                reports.Add(value);
        }
    }

    [Test]
    public async Task ACheckSendsNothingAboutTheUser()
    {
        (Build old, _) = TwoBuilds();
        Release.App(("1.0", old));
        Release.Publish(1);
        UpdateClient client = Client("1.0");
        await client.CheckAsync();
        await client.CheckAsync();
        Assert.That(Server.Requests.Select(request => request.Target), Is.EqualTo(new[]
        {
            "/updates/stable/linux-x64/index.json", "/updates/stable/linux-x64/index.json.sig", "/updates/stable/linux-x64/index.json",
        }), "the second check is one request");
        string[] allowed = ["Host", "If-None-Match"];
        foreach (Request request in Server.Requests)
        {
            Assert.That(request.Method, Is.EqualTo("GET"));
            Assert.That(request.Headers.Keys.Except(allowed, StringComparer.OrdinalIgnoreCase), Is.Empty);
        }
        Assert.That(Server.Requests.Last().Headers.ContainsKey("If-None-Match"));
    }

    [Test]
    public async Task ADownloadSendsOnlyARange()
    {
        (Build old, _) = TwoBuilds();
        Release.App(("1.0", old));
        Release.Publish(1);
        Server.CutAfter["Game.zst"] = new([1000]);
        await UpdateAsync(Client());
        string[] allowed = ["Host", "If-None-Match", "Range"];
        Assert.That(Server.Requests.SelectMany(request => request.Headers.Keys).Except(allowed, StringComparer.OrdinalIgnoreCase), Is.Empty);
    }

    [Test]
    public async Task AnAppUpdateDoesNotFetchAPartAgain()
    {
        (Build old, Build changed) = TwoBuilds();
        var brain = new Build { ["model.gguf"] = Noise(700_000, 7), ["brain_part.json"] = "{}"u8.ToArray() };
        Release.App(("1.0", old));
        Release.WholePart("brain", true, "b1", brain);
        Release.Publish(1);
        await UpdateAsync(Client());
        AssertFolder(Install.PartFolder("brain", "b1"), brain);
        Assert.That(Install.PartPath("1.0", "brain"), Is.EqualTo(Install.PartFolder("brain", "b1")));

        Release.App(("1.0", old), ("1.1", changed));
        Release.Publish(2);
        UpdatePlan plan = await UpdateAsync(Client("1.0"));
        Assert.That(plan.Items.Select(item => item.Name), Is.EqualTo(new[] { "app" }));
        Assert.That(Server.Count("model.gguf"), Is.EqualTo(1));
        Assert.That(Install.PartPath("1.1", "brain"), Is.EqualTo(Install.PartFolder("brain", "b1")));
    }

    [Test]
    public async Task APartUpdatesOnItsOwn()
    {
        (Build old, _) = TwoBuilds();
        byte[] model = Noise(700_000, 7);
        Release.App(("1.0", old));
        Release.WholePart("brain", true, "b1", new Build { ["model.gguf"] = model, ["template.txt"] = "one"u8.ToArray() });
        Release.Part("mate", true, "any", ("m1", new Build { ["mate.json"] = Noise(90_000, 3) }));
        Release.Publish(1);
        await UpdateAsync(Client());

        var mate = new Build { ["mate.json"] = With(Noise(90_000, 3), 5, 9, 9), ["hat.png"] = Noise(10_000, 4) };
        Release.Part("mate", true, "any", ("m1", new Build { ["mate.json"] = Noise(90_000, 3) }), ("m2", mate));
        Release.WholePart("brain", true, "b2", new Build { ["model.gguf"] = model, ["template.txt"] = "two"u8.ToArray() });
        Release.Publish(2);
        UpdateClient client = Client("1.0");
        UpdatePlan plan = await UpdateAsync(client);
        Assert.That(plan.NeedsRestart, Is.False);
        AssertFolder(Install.PartPath("1.0", "mate")!, mate);
        Assert.That(Install.PartsOf("1.0"), Is.EqualTo(new Dictionary<string, string> { ["brain"] = "b2", ["mate"] = "m2" }));
        // Only the file that changed was fetched: the model is taken from the version before.
        Assert.That(plan.Items.Single(item => item.Name == "brain").DownloadBytes, Is.EqualTo(3));
        Assert.That((await client.CheckAsync()).Outcome, Is.EqualTo(CheckOutcome.UpToDate));
        client.CleanUp();
        Assert.That(Directory.Exists(Install.PartFolder("brain", "b1")), Is.False);
        AssertFolder(Install.PartFolder("brain", "b2"), new Build { ["model.gguf"] = model, ["template.txt"] = "two"u8.ToArray() });
    }

    [Test]
    public async Task OptionalPartsComeWhenAskedFor()
    {
        (Build old, _) = TwoBuilds();
        Release.App(("1.0", old));
        Release.Part("eyes", false, "any", ("e1", new Build { ["face.task"] = Noise(1000, 1) }));
        Release.Part("later", true, "2.0..", ("l1", new Build { ["x"] = Noise(10, 1) }));
        Release.Publish(1);
        UpdateClient client = Client();
        await UpdateAsync(client);
        Assert.That(Install.PartsOf("1.0"), Is.Empty);
        Assert.That((await client.CheckAsync()).Outcome, Is.EqualTo(CheckOutcome.UpToDate), "an optional part, and one for a newer version, are not offered");
        await client.InstallAsync(await client.PlanAsync(client.LastGoodIndex!, ["eyes"]));
        Assert.That(Install.PartsOf("1.0").Keys, Is.EqualTo(new[] { "eyes" }));
    }

    [Test]
    public async Task AdoptsWhatIsOnTheComputer()
    {
        (Build old, _) = TwoBuilds();
        byte[] model = Noise(700_000, 7);
        Release.App(("1.0", old));
        Release.WholePart("brain", true, "b1", new Build { ["model.gguf"] = model, ["template.txt"] = "one"u8.ToArray() });
        Release.Publish(1);
        string mine = Folder("my brain");
        File.WriteAllBytes(Path.Combine(mine, "renamed.bin"), model);
        File.WriteAllBytes(Path.Combine(mine, "same size"), With(model, 5, 1, 2, 3));
        File.WriteAllBytes(Path.Combine(mine, "Game"), old["bin/Game"]);
        UpdatePlan plan = await UpdateAsync(Client("", options => options with { AdoptFrom = [mine] }));
        Assert.That(Server.Count("model.gguf"), Is.Zero);
        Assert.That(Server.Count("Game.zst"), Is.Zero);
        Assert.That(plan.Items.Single(item => item.Name == "brain").AdoptedBytes, Is.EqualTo(model.Length));
        Assert.That(File.ReadAllBytes(Path.Combine(Install.PartFolder("brain", "b1"), "model.gguf")), Is.EqualTo(model));
        AssertVersion("1.0", old);
        Assert.That(File.ReadAllBytes(Path.Combine(mine, "renamed.bin")), Is.EqualTo(model), "it stays where it was");
    }

    [Test]
    public async Task ADamagedInstallIsMadeWholeFromThePackage()
    {
        (Build old, Build changed) = TwoBuilds();
        Release.App(("1.0", old));
        Release.Publish(1);
        await UpdateAsync(Client());
        File.WriteAllBytes(Path.Combine(Install.VersionFolder("1.0"), "bin/lib engine.so"), Noise(200_000, 99));

        Release.App(("1.0", old), ("1.1", changed));
        Release.Publish(2);
        UpdatePlan plan = await UpdateAsync(Client("1.0"));
        AssertVersion("1.1", changed);
        Assert.That(plan.Items[0].AdoptedBytes, Is.GreaterThan(0), "what is still right is not fetched again");
        Assert.That(Server.Count("InstallVersion/bin/lib%20engine.so.zst"), Is.EqualTo(2));
    }

    [Test]
    public async Task AVersionThatDidNotStartIsNotOfferedAgain()
    {
        (Build old, Build changed) = TwoBuilds();
        Release.App(("1.0", old));
        Release.Publish(1);
        await UpdateAsync(Client());
        Release.App(("1.0", old), ("1.1", changed));
        Release.Publish(2);
        await UpdateAsync(Client("1.0"));
        Directory.CreateDirectory(Path.GetDirectoryName(Install.HealthFile("1.1", "failed"))!);
        File.WriteAllText(Install.HealthFile("1.1", "failed"), "it crashed"); // the starter's word
        UpdateClient client = Client("1.0");
        Assert.That((await client.CheckAsync()).Outcome, Is.EqualTo(CheckOutcome.FailedHere));
        Install.Confirm("1.0");
        client.CleanUp();
        Assert.That(Install.Versions().Select(version => version.Label), Is.EqualTo(new[] { "1.0" }));
        Assert.That(Install.FailedVersions(), Is.EqualTo(new[] { "1.1" }));

        Release.App(("1.0", old), ("1.2", changed));
        Release.Publish(3);
        await UpdateAsync(Client("1.0"));
        Assert.That(Install.Newest()!.Label, Is.EqualTo("1.2"));
    }

    [Test]
    public async Task AReleaseTakenBackRunsTheOldVersionAgain()
    {
        (Build old, Build changed) = TwoBuilds();
        Release.App(("1.0", old));
        Release.Publish(1);
        await UpdateAsync(Client());
        Release.App(("1.0", old), ("1.1", changed));
        Release.Publish(2);
        await UpdateAsync(Client("1.0"));
        int requests = Server.Requests.Count(request => request.Target.EndsWith(".zst"));

        Release.App(("1.0", old)); // the owner offers 1.0 again, with a newer index
        Release.Publish(3);
        UpdatePlan plan = await UpdateAsync(Client("1.1"));
        Assert.That(plan.DownloadBytes, Is.Zero);
        Assert.That(Server.Requests.Count(request => request.Target.EndsWith(".zst")), Is.EqualTo(requests));
        Assert.That(Install.Newest()!.Label, Is.EqualTo("1.0"));
    }

    [Test]
    public async Task CleaningUpKeepsTheRunningTheNewestAndTheOneBefore()
    {
        (Build build, _) = TwoBuilds();
        var builds = new List<(string, Build)>();
        for (int i = 0; i < 4; i++)
        {
            build = new Build(build) { ["assets/a.txt"] = [(byte)i] };
            builds.Add(($"1.{i}", build));
            Release.App([.. builds]);
            Release.Publish(i + 1);
            await UpdateAsync(Client(i == 0 ? "" : $"1.{i - 1}"));
            Install.Confirm($"1.{i}");
        }
        Client("1.3").CleanUp();
        Assert.That(Install.Versions().Select(version => version.Label), Is.EqualTo(new[] { "1.3", "1.2" }));
        Assert.That(Directory.Exists(Path.Combine(InstallFolder, "downloads")), Is.False);
    }

    [Test]
    public void FindsTheShortestChainOfPatches()
    {
        var patches = new Dictionary<string, string> { ["1_to_2"] = "", ["2_to_3"] = "", ["3_to_4"] = "", ["1_to_3"] = "" };
        Assert.That(UnitPlanner.Chain(patches, "1", "4"), Is.EqualTo(new[] { "1_to_3", "3_to_4" }));
        Assert.That(UnitPlanner.Chain(patches, "4", "1"), Is.Null);
    }

    [Test]
    public async Task OneProcessInstallsAtATime()
    {
        (Build old, _) = TwoBuilds();
        Release.App(("1.0", old));
        Release.Publish(1);
        UpdateClient client = Client();
        UpdatePlan plan = await client.PlanAsync((await client.CheckAsync()).Index!);
        using (new FileStream(Path.Combine(InstallFolder, "state", "installing.lock"), FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None))
            Assert.That(Throws(() => client.InstallAsync(plan)).Problem, Is.EqualTo(UpdateProblem.Busy));
        await client.InstallAsync(plan);
    }

    [Test]
    public void TheAddressMustBeHttps()
    {
        Assert.Throws<ArgumentException>(() => new UpdateClient(Options() with { BaseAddress = new Uri("http://updates.example.com/") }));
        new UpdateClient(Options() with { BaseAddress = new Uri("https://updates.example.com/updates") }).Dispose();
    }
}
