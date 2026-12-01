using GameEngine.Updates;
using NUnit.Framework;

namespace GameEngine.UpdatesTests;

/// <summary>Downloads cut off or damaged, a full disk, and an install cut off at every point.</summary>
public sealed class InterruptionTests : UpdateTestBase
{
    static Build Brain() => new() { ["model.gguf"] = Noise(300_000, 7), ["brain_part.json"] = "{}"u8.ToArray() };

    void PublishBrain()
    {
        (Build old, _) = TwoBuilds();
        Release.App(("1.0", old));
        Release.WholePart("brain", true, "b1", Brain());
        Release.Publish(1);
    }

    [Test]
    public async Task ACutOffDownloadContinuesInTheSameRun()
    {
        PublishBrain();
        Server.CutAfter["model.gguf"] = new([100_000, 70_000]);
        Server.CutAfter["Game.zst"] = new([50_000]);
        await UpdateAsync(Client());
        AssertFolder(Install.PartFolder("brain", "b1"), Brain());
        Assert.That(Server.Requests.Where(request => request.Target.EndsWith("model.gguf")).Select(request => request.Headers.GetValueOrDefault("Range")),
                    Is.EqualTo(new[] { null, "bytes=100000-", "bytes=170000-" }));
    }

    [Test]
    public async Task ACutOffDownloadContinuesInTheNextRun()
    {
        PublishBrain();
        Server.CutAfter["model.gguf"] = new([150_000, 0, 0, 0, 0]);
        UpdateClient first = Client("", options => options with { ParallelDownloads = 1 });
        UpdatePlan plan = await first.PlanAsync((await first.CheckAsync()).Index!);
        Assert.That(Throws(() => first.InstallAsync(plan)).Problem, Is.EqualTo(UpdateProblem.Network));
        Assert.That(Install.Versions(), Is.Empty);

        UpdateClient second = Client();
        second.CleanUp(); // the next start's, before it goes on
        UpdatePlan rest = await second.PlanAsync(second.LastGoodIndex!);
        Assert.That(rest.Items.Single(item => item.Name == "brain").DownloadBytes, Is.EqualTo(150_000 + 2));
        await second.InstallAsync(rest);
        AssertFolder(Install.PartFolder("brain", "b1"), Brain());
        // The last whole chunk that came is where it goes on.
        Assert.That(Server.Requests.Last(request => request.Target.EndsWith("model.gguf")).Headers["Range"], Is.EqualTo($"bytes={2 * TestRelease.ChunkSize}-"));
    }

    [Test]
    public async Task ACancelledDownloadContinues()
    {
        PublishBrain();
        UpdateClient client = Client();
        UpdatePlan plan = await client.PlanAsync((await client.CheckAsync()).Index!);
        using var cancel = new CancellationTokenSource();
        var atBrain = new CancelAt(cancel, 100_000);
        Assert.CatchAsync<OperationCanceledException>(() => client.InstallAsync(plan, atBrain, cancel.Token));
        await client.InstallAsync(await client.PlanAsync(client.LastGoodIndex!));
        AssertFolder(Install.PartFolder("brain", "b1"), Brain());
    }

    sealed class CancelAt(CancellationTokenSource cancel, long bytes) : IProgress<UpdateProgress>
    {
        public void Report(UpdateProgress value)
        {
            if (value.BytesDone >= bytes)
                cancel.Cancel();
        }
    }

    [Test]
    public async Task AServerWithoutRangesWorks()
    {
        PublishBrain();
        Server.Ranges = false;
        Server.CutAfter["model.gguf"] = new([150_000]);
        await UpdateAsync(Client());
        AssertFolder(Install.PartFolder("brain", "b1"), Brain());
    }

    [Test]
    public async Task AWrongChunkIsAskedForAgain()
    {
        PublishBrain();
        Server.WrongByte["model.gguf"] = (TestRelease.ChunkSize + 10, 1);
        await UpdateAsync(Client());
        AssertFolder(Install.PartFolder("brain", "b1"), Brain());
        Assert.That(Server.Requests.Last(request => request.Target.EndsWith("model.gguf")).Headers["Range"], Is.EqualTo($"bytes={TestRelease.ChunkSize}-"));
    }

    [Test]
    public async Task AFileThatStaysDamagedIsRefused()
    {
        PublishBrain();
        Server.WrongByte["model.gguf"] = (TestRelease.ChunkSize + 10, 100);
        UpdateClient client = Client();
        UpdatePlan plan = await client.PlanAsync((await client.CheckAsync()).Index!);
        Assert.That(Throws(() => client.InstallAsync(plan)).Problem, Is.EqualTo(UpdateProblem.Damaged));
        Server.WrongByte["model.gguf"] = (0, 0);
        Server.WrongByte["Game.zst"] = (500, 100);
        Assert.That(Throws(() => client.InstallAsync(plan)).Problem, Is.EqualTo(UpdateProblem.Damaged));
        Assert.That(Install.Versions(), Is.Empty);
        Server.WrongByte.Clear();
        await client.InstallAsync(await client.PlanAsync(client.LastGoodIndex!));
        Assert.That(Install.Newest()!.Label, Is.EqualTo("1.0"));
    }

    [Test]
    public async Task ATornDownloadIsNotTrusted()
    {
        // A power cut left the right length and the wrong bytes.
        PublishBrain();
        string part = Path.Combine(InstallFolder, "downloads", "parts", "brain", "b1", "whole", "model.gguf.part");
        Directory.CreateDirectory(Path.GetDirectoryName(part)!);
        File.WriteAllBytes(part, [.. Brain()["model.gguf"][..TestRelease.ChunkSize], .. new byte[100_000]]);
        await UpdateAsync(Client());
        AssertFolder(Install.PartFolder("brain", "b1"), Brain());
    }

    [Test]
    public async Task AFullDiskIsSaidBeforeAnythingIsFetched()
    {
        PublishBrain();
        long free = 1 << 20;
        UpdateClient client = Client("", options => options with { FreeSpace = _ => free });
        UpdatePlan plan = await client.PlanAsync((await client.CheckAsync()).Index!);
        int requests = Server.Requests.Count;
        UpdateException full = Throws(() => client.InstallAsync(plan));
        Assert.That(full.Problem, Is.EqualTo(UpdateProblem.DiskFull));
        Assert.That(Server.Requests, Has.Count.EqualTo(requests));
        free = 1 << 30;
        await client.InstallAsync(plan);
        AssertFolder(Install.PartFolder("brain", "b1"), Brain());
    }

    /// <summary>A disk that fills up while the update is written. Needs a small disk: UPDATES_TEST_SMALL_DISK names its
    /// folder, for example one that docker mounts with --tmpfs.</summary>
    [Test]
    public async Task ADiskThatFillsUpIsSaidAndLeavesTheInstallAlone()
    {
        string? small = Environment.GetEnvironmentVariable("UPDATES_TEST_SMALL_DISK");
        if (string.IsNullOrEmpty(small))
            Assert.Ignore("UPDATES_TEST_SMALL_DISK names no small disk");
        (Build old, _) = TwoBuilds();
        Release.App(("1.0", old));
        Release.Publish(1);
        string root = Path.Combine(small!, "install");
        UpdateClient client = Client("", options => options with { InstallDirectory = root, FreeSpace = _ => long.MaxValue });
        await UpdateAsync(client);

        Build bigger = new(old) { ["bin/big"] = Noise((int)new DriveInfo(small!).AvailableFreeSpace, 3) };
        Release.App(("1.0", old), ("1.1", bigger));
        Release.Publish(2);
        UpdatePlan plan = await client.PlanAsync((await client.CheckAsync()).Index!);
        Assert.That(Throws(() => client.InstallAsync(plan)).Problem, Is.EqualTo(UpdateProblem.DiskFull));
        Assert.That(client.Install.Newest()!.Label, Is.EqualTo("1.0"));
        AssertFolder(client.Install.VersionFolder("1.0"), old);
        // The disk is not left full.
        Assert.That(new DriveInfo(small!).AvailableFreeSpace, Is.GreaterThan(bigger["bin/big"].Length / 2));
        Directory.Delete(root, recursive: true);
    }

    /// <summary>A commit cut off after each file it moves: the next run finishes it.</summary>
    [Test]
    public async Task ACommitCutOffAnywhereIsFinished()
    {
        (Build old, Build changed) = TwoBuilds();
        for (int cut = 0; cut <= 3; cut++)
        {
            Directory.CreateDirectory(InstallFolder);
            Directory.Delete(InstallFolder, recursive: true);
            Release.App(("1.0", old));
            Release.Publish(1);
            await UpdateAsync(Client());
            Release.App(("1.0", old), ("1.1", changed));
            Release.Publish(2);
            UpdateClient client = Client("1.0");
            UpdatePlan plan = await client.PlanAsync((await client.CheckAsync()).Index!);
            UnitPlan unit = plan.Units.Single();
            PatchStep step = unit.Steps.Single();

            // As far as the install gets before the power goes: everything staged, and so many files moved.
            string partial = unit.PartialFolder;
            var installer = new UnitInstaller(unit, new Downloader(Options(), null), Options());
            await installer.FetchAsync(_ => { }, default);
            Assert.Throws<IOException>(() => installer.Install(_ => throw new IOException("the power went"), default));
            foreach (string file in Directory.EnumerateFiles(partial, "*", SearchOption.AllDirectories).ToList())
                File.Delete(file);
            foreach ((string path, byte[] data) in old)
            {
                Directory.CreateDirectory(Path.GetDirectoryName(Path.Combine(partial, path))!);
                File.WriteAllBytes(Path.Combine(partial, path), data);
            }
            string progress = Path.Combine(unit.WorkFolder, "progress.txt");
            File.WriteAllText(progress, File.ReadAllLines(progress)[0] + "\n0\n");
            PatchApplier.Stage(partial, step.Metadata, step.MetadataSha256, step.WorkFolder, default);
            foreach (PatchFile file in step.Metadata.Files.Take(cut))
                File.Move(PatchApplier.StagedPath(step.WorkFolder, file), SafePath.Combine(partial, file.Path), overwrite: true);
            if (cut == 3)
                PatchApplier.Commit(partial, step.Metadata, step.WorkFolder); // done, and cut off before that was noted

            UpdateClient next = Client("1.0");
            Assert.That(Install.Newest()!.Label, Is.EqualTo("1.0"));
            await next.InstallAsync(await next.PlanAsync(next.LastGoodIndex!));
            AssertVersion("1.1", changed);
            AssertVersion("1.0", old);
        }
    }

    [Test]
    public async Task AnInstallCutOffBeforeItHasItsNameIsFinished()
    {
        PublishBrain();
        UpdateClient client = Client();
        UpdatePlan plan = await client.PlanAsync((await client.CheckAsync()).Index!);
        foreach (UnitPlan unit in plan.Units)
        {
            var installer = new UnitInstaller(unit, new Downloader(Options(), null), Options());
            await installer.FetchAsync(_ => { }, default);
            Assert.Throws<IOException>(() => installer.Install(_ => throw new IOException("the power went"), default));
        }
        Assert.That(Install.Versions(), Is.Empty);
        int fetches = Server.Count("model.gguf");
        UpdateClient next = Client();
        await next.InstallAsync(await next.PlanAsync(next.LastGoodIndex!));
        AssertFolder(Install.PartFolder("brain", "b1"), Brain());
        Assert.That(Install.PartPath("1.0", "brain"), Is.Not.Null);
        Assert.That(Server.Count("model.gguf"), Is.EqualTo(fetches), "nothing is fetched twice");
    }

    [Test]
    public async Task AFileThatChangedWhileTheVersionWasBuiltIsRefused()
    {
        (Build old, Build changed) = TwoBuilds();
        Release.App(("1.0", old));
        Release.Publish(1);
        await UpdateAsync(Client());
        Release.App(("1.0", old), ("1.1", changed));
        Release.Publish(2);
        UpdateClient client = Client("1.0");
        UpdatePlan plan = await client.PlanAsync((await client.CheckAsync()).Index!);
        UnitPlan unit = plan.Units.Single();
        var installer = new UnitInstaller(unit, new Downloader(Options(), null), Options());
        await installer.FetchAsync(_ => { }, default);
        Assert.Throws<IOException>(() => installer.Install(_ => throw new IOException("the power went"), default));
        File.WriteAllBytes(Path.Combine(unit.PartialFolder, "bin/lib engine.so"), new byte[200_000]); // what the power cut left of it
        Assert.That(Throws(() => client.InstallAsync(plan)).Problem, Is.EqualTo(UpdateProblem.Damaged));
        Assert.That(Install.Newest()!.Label, Is.EqualTo("1.0"));
        await client.InstallAsync(await client.PlanAsync(client.LastGoodIndex!));
        AssertVersion("1.1", changed);
    }

    [Test]
    public async Task APartThatWaitsForItsVersionIsNotCleanedUp()
    {
        (Build old, Build changed) = TwoBuilds();
        Release.App(("1.0", old));
        Release.Publish(1);
        await UpdateAsync(Client());
        Release.App(("1.0", old), ("1.1", changed));
        Release.WholePart("brain", true, "b1", Brain());
        Release.Publish(2);
        Server.Status["z/patch_1.0_to_1.1/bin/Game.zst"] = 503;
        UpdateClient client = Client("1.0");
        UpdatePlan plan = await client.PlanAsync((await client.CheckAsync()).Index!);
        Assert.That(Throws(() => client.InstallAsync(plan)).Problem, Is.EqualTo(UpdateProblem.Network));
        UnitPlan brain = plan.Units.First(unit => unit.Name == "brain");
        new UnitInstaller(brain, new Downloader(Options(), null), Options()).Install(folder => InstallLayout.WriteMarker(folder, "b1", 2), default);
        Server.Status.Clear();
        UpdateClient next = Client("1.0");
        next.CleanUp();
        await next.InstallAsync(await next.PlanAsync(next.LastGoodIndex!));
        Assert.That(Server.Count("model.gguf"), Is.EqualTo(1));
        AssertFolder(Install.PartPath("1.1", "brain")!, Brain());
    }

    [Test]
    public async Task WhatIsNoLongerOfferedIsCleanedUp()
    {
        (Build old, Build changed) = TwoBuilds();
        Release.App(("1.0", old));
        Release.Publish(1);
        await UpdateAsync(Client());
        Release.App(("1.0", old), ("1.1", changed));
        Release.Publish(2);
        UpdateClient client = Client("1.0");
        UpdatePlan plan = await client.PlanAsync((await client.CheckAsync()).Index!);
        UnitPlan unit = plan.Units.Single();
        var installer = new UnitInstaller(unit, new Downloader(Options(), null), Options());
        await installer.FetchAsync(_ => { }, default);
        Assert.Throws<IOException>(() => installer.Install(_ => throw new IOException("the power went"), default));
        client.CleanUp();
        Assert.That(Directory.Exists(unit.PartialFolder) && Directory.Exists(unit.WorkFolder), "it may go on");

        Release.App(("1.0", old), ("1.2", changed));
        Release.Publish(3);
        await client.CheckAsync();
        client.CleanUp();
        Assert.That(Directory.Exists(unit.PartialFolder), Is.False);
        Assert.That(Directory.Exists(Path.Combine(InstallFolder, "downloads")), Is.False);
        Assert.That(Install.Newest()!.Label, Is.EqualTo("1.0"));
    }

    [Test]
    public async Task AVersionFolderWithoutItsMarkerIsNotAVersion()
    {
        (Build old, _) = TwoBuilds();
        string torn = Install.VersionFolder("1.0");
        Directory.CreateDirectory(torn);
        File.WriteAllText(Path.Combine(torn, "left over"), "");
        Release.App(("1.0", old));
        Release.Publish(1);
        await UpdateAsync(Client());
        AssertVersion("1.0", old);
    }
}
