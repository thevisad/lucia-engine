using GameEngine.Updates;
using NUnit.Framework;

namespace GameEngine.UpdatesTests;

/// <summary>A release on a web server, and an install folder that updates from it.</summary>
public abstract class UpdateTestBase
{
    private protected sealed class Clock : TimeProvider
    {
        public DateTimeOffset Now { get; set; } = new(2026, 12, 2, 12, 0, 0, TimeSpan.Zero);
        public override DateTimeOffset GetUtcNow() => Now;
    }

    string m_Folder = "";
    readonly List<IDisposable> m_Dispose = new();

    private protected TestServer Server { get; private set; } = null!;
    private protected TestRelease Release { get; private set; } = null!;
    private protected Clock Time { get; private set; } = null!;
    private protected string InstallFolder => Path.Combine(m_Folder, "install");
    private protected InstallLayout Install => new(InstallFolder);

    [SetUp]
    public void Begin()
    {
        m_Folder = Path.Combine(Path.GetTempPath(), "updates-tests", Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(Path.Combine(m_Folder, "web"));
        Server = new TestServer(Path.Combine(m_Folder, "web"));
        Release = new TestRelease(Path.Combine(m_Folder, "web"));
        Time = new Clock();
    }

    [TearDown]
    public void End()
    {
        m_Dispose.ForEach(each => each.Dispose());
        m_Dispose.Clear();
        Server.Dispose();
        Directory.Delete(m_Folder, recursive: true);
    }

    private protected string Folder(string name) => Directory.CreateDirectory(Path.Combine(m_Folder, name)).FullName;

    private protected UpdateOptions Options(string running = "") => new()
    {
        BaseAddress = Server.Address, Channel = "stable", Platform = "linux-x64", TrustedKeys = [UpdateKey.Of(Release.Key)],
        InstallDirectory = InstallFolder, RunningVersion = running, RetryDelay = TimeSpan.FromMilliseconds(5), StallTimeout = TimeSpan.FromSeconds(10),
    };

    private protected UpdateClient Client(string running = "", Func<UpdateOptions, UpdateOptions>? change = null)
    {
        UpdateOptions options = Options(running);
        var client = new UpdateClient(change?.Invoke(options) ?? options, null, Time);
        m_Dispose.Add(client);
        return client;
    }

    /// <summary>Checks, plans and installs.</summary>
    private protected async Task<UpdatePlan> UpdateAsync(UpdateClient client, params string[] extraParts)
    {
        CheckResult check = await client.CheckAsync();
        Assert.That(check.Outcome, Is.EqualTo(CheckOutcome.Available), check.Message);
        UpdatePlan plan = await client.PlanAsync(check.Index!, extraParts);
        await client.InstallAsync(plan);
        return plan;
    }

    private protected static void AssertFolder(string folder, Build expected)
    {
        var actual = Directory.EnumerateFiles(folder, "*", SearchOption.AllDirectories).Select(file => SafePath.Relative(folder, file))
                              .Where(file => file is not (InstallLayout.MarkerFile or InstallLayout.PartsFile)).Order(StringComparer.Ordinal).ToList();
        Assert.That(actual, Is.EqualTo(expected.Keys.Order(StringComparer.Ordinal).ToList()));
        foreach ((string path, byte[] data) in expected)
            Assert.That(File.ReadAllBytes(Path.Combine(folder, path)), Is.EqualTo(data), path);
    }

    private protected void AssertVersion(string label, Build expected) => AssertFolder(Install.VersionFolder(label), expected);

    /// <summary>Bytes that do not compress.</summary>
    private protected static byte[] Noise(int length, int seed)
    {
        var bytes = new byte[length];
        new Random(seed).NextBytes(bytes);
        return bytes;
    }

    private protected static byte[] With(byte[] data, int at, params byte[] change)
    {
        byte[] changed = data.ToArray();
        change.CopyTo(changed, at);
        return changed;
    }

    /// <summary>Two builds of an application: one file changed, one the same, one removed, one new.</summary>
    private protected static (Build Old, Build New) TwoBuilds()
    {
        var old = new Build
        {
            ["bin/Game"] = [0x7F, (byte)'E', (byte)'L', (byte)'F', .. Noise(300_000, 1)], ["bin/lib engine.so"] = Noise(200_000, 2),
            ["assets/a.txt"] = "the same"u8.ToArray(), ["assets/old.txt"] = "gone"u8.ToArray(), ["empty"] = [],
        };
        var changed = new Build(old) { ["bin/Game"] = [.. old["bin/Game"][..4], .. old["bin/Game"][150_000..], 1, 2, 3, .. old["bin/Game"][4..150_000]], ["assets/new.txt"] = "here"u8.ToArray() };
        changed.Remove("assets/old.txt");
        return (old, changed);
    }

    private protected static UpdateException Throws(AsyncTestDelegate work) => Assert.ThrowsAsync<UpdateException>(work)!;
}
