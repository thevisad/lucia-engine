using System.Security.Cryptography;
using System.Text;
using GameEngine.Updates;
using NUnit.Framework;

namespace GameEngine.UpdatesTests;

/// <summary>What the client refuses: wrong signatures, old and expired indexes, changed files, paths that leave their folder.</summary>
public sealed class RefusalTests : UpdateTestBase
{
    [SetUp]
    public async Task InstallOne()
    {
        (Build old, _) = TwoBuilds();
        Release.App(("1.0", old));
        Release.Publish(5);
        await UpdateAsync(Client());
    }

    void PublishTwo(long sequence)
    {
        (Build old, Build changed) = TwoBuilds();
        Release.App(("1.0", old), ("1.1", changed));
        Release.Publish(sequence);
    }

    async Task AssertRefused(UpdateProblem problem, string inMessage = "")
    {
        UpdateClient client = Client("1.0");
        CheckResult check = await client.CheckAsync();
        Assert.That(check.Outcome, Is.EqualTo(CheckOutcome.Refused), check.Message);
        Assert.That(check.Problem, Is.EqualTo(problem), check.Message);
        Assert.That(check.Message, Does.Contain(inMessage));
        Assert.That(check.Index!.Sequence, Is.EqualTo(5), "the last good index counts");
        Assert.That(client.LastGoodIndex!.Sequence, Is.EqualTo(5));
    }

    [Test]
    public async Task AChangedIndex()
    {
        PublishTwo(6);
        string index = File.ReadAllText(Release.IndexFile);
        File.WriteAllText(Release.IndexFile, index.Replace("\"sequence\": 6", "\"sequence\": 7"));
        await AssertRefused(UpdateProblem.BadSignature);
    }

    [Test]
    public async Task AnotherKey()
    {
        ECDsa mine = Release.Key;
        Release.Key = ECDsa.Create(ECCurve.NamedCurves.nistP256);
        PublishTwo(6);
        Release.Key = mine;
        await AssertRefused(UpdateProblem.UnknownKey);
    }

    [Test]
    public async Task AnotherKeyUnderAKnownName()
    {
        ECDsa mine = Release.Key;
        using ECDsa other = ECDsa.Create(ECCurve.NamedCurves.nistP256);
        Release.Key = other;
        PublishTwo(6);
        Release.Key = mine;
        string signature = File.ReadAllText(Release.IndexFile + ".sig");
        File.WriteAllText(Release.IndexFile + ".sig", signature.Replace(UpdateKey.Of(other).Id, UpdateKey.Of(mine).Id));
        await AssertRefused(UpdateProblem.BadSignature);
    }

    [Test]
    public async Task NoSignature()
    {
        PublishTwo(6);
        File.WriteAllText(Release.IndexFile + ".sig", "{}");
        await AssertRefused(UpdateProblem.BadSignature);
    }

    [Test]
    public async Task AnOlderIndex()
    {
        PublishTwo(4);
        await AssertRefused(UpdateProblem.OlderIndex, "index 4");
    }

    [Test]
    public async Task AnotherIndexWithTheSameSequence()
    {
        PublishTwo(5);
        await AssertRefused(UpdateProblem.OlderIndex);
    }

    [Test]
    public async Task AnOlderIndexAfterTheKeysChanged()
    {
        // The last good index no longer verifies, and its sequence still counts.
        using ECDsa next = ECDsa.Create(ECCurve.NamedCurves.nistP256);
        Release.Key = next;
        PublishTwo(4);
        CheckResult check = await Client("1.0").CheckAsync();
        Assert.That(check.Problem, Is.EqualTo(UpdateProblem.OlderIndex));
    }

    [Test]
    public async Task AnExpiredIndex()
    {
        Release.ExpiresAt = new DateTimeOffset(2026, 12, 2, 0, 0, 0, TimeSpan.Zero);
        PublishTwo(6);
        await AssertRefused(UpdateProblem.ExpiredIndex, "2026-12-02");
    }

    [Test]
    public async Task AServerThatHoldsNewIndexesBack()
    {
        Time.Now = new DateTimeOffset(2027, 2, 1, 0, 0, 0, TimeSpan.Zero);
        await AssertRefused(UpdateProblem.ExpiredIndex, "2027-01-01"); // 304, or the same bytes again
    }

    [Test]
    public async Task AnIndexOfAnotherChannel()
    {
        Release.Channel = "beta";
        PublishTwo(6);
        await AssertRefused(UpdateProblem.WrongIndex);
    }

    [Test]
    public async Task AnIndexThatCannotBeRead()
    {
        byte[] index = Encoding.UTF8.GetBytes("{\"format\": 2}");
        File.WriteAllBytes(Release.IndexFile + ".sig", IndexSignature.Sign(index, Release.Key));
        File.WriteAllBytes(Release.IndexFile, index);
        await AssertRefused(UpdateProblem.Malformed, "format 2");
    }

    [Test]
    public async Task AVersionTooOldToUpdateItself()
    {
        Release.MinApp = "1.1";
        PublishTwo(6);
        CheckResult check = await Client("1.0").CheckAsync();
        Assert.That(check.Problem, Is.EqualTo(UpdateProblem.ApplicationTooOld));
        Assert.That((await Client("1.1").CheckAsync()).Outcome, Is.EqualTo(CheckOutcome.Available));
    }

    [Test]
    public async Task TheNextKeyIsTaken()
    {
        ECDsa current = Release.Key;
        using ECDsa next = ECDsa.Create(ECCurve.NamedCurves.nistP256);
        Release.Key = next;
        PublishTwo(6);
        UpdateClient client = Client("1.0", options => options with { TrustedKeys = [UpdateKey.Of(current), UpdateKey.Of(next)] });
        Assert.That((await client.CheckAsync()).Outcome, Is.EqualTo(CheckOutcome.Available));
        Release.Key = current;
    }

    [Test]
    public async Task AServerThatIsNotThere()
    {
        Server.Status["index.json"] = 503;
        CheckResult check = await Client("1.0").CheckAsync();
        Assert.That(check.Outcome, Is.EqualTo(CheckOutcome.Unreachable));
        Assert.That(check.Index!.Sequence, Is.EqualTo(5));
        Server.Dispose();
        Assert.That((await Client("1.0").CheckAsync()).Outcome, Is.EqualTo(CheckOutcome.Unreachable));
    }

    [Test]
    public async Task ARootThatIsNotTheSignedOne()
    {
        PublishTwo(6);
        Release.ChangeRoot(root => root["FileHashes"] = new Dictionary<string, string>(), sign: false);
        UpdateClient client = Client("1.0");
        CheckResult check = await client.CheckAsync();
        Assert.That(Throws(() => client.PlanAsync(check.Index!)).Problem, Is.EqualTo(UpdateProblem.Damaged));
    }

    [Test]
    public async Task PatchMetadataThatIsNotTheSignedOne()
    {
        PublishTwo(6);
        string metadata = Path.Combine(Release.AppFolder, "z", "patch_1.0_to_1.1", "patch_metadata_1.0_to_1.1.json");
        File.WriteAllText(metadata, File.ReadAllText(metadata).Replace("assets/new.txt", "bin/evil.so"));
        UpdateClient client = Client("1.0");
        CheckResult check = await client.CheckAsync();
        Assert.That(Throws(() => client.PlanAsync(check.Index!)).Problem, Is.EqualTo(UpdateProblem.Damaged));
        Assert.That(File.Exists(Path.Combine(Install.VersionFolder("1.0"), "bin/evil.so")), Is.False);
    }

    [TestCase("../evil")]
    [TestCase("/etc/evil")]
    [TestCase("a/../../evil")]
    [TestCase("C:/evil")]
    [TestCase("a\\..\\evil")]
    [TestCase("a//b")]
    [TestCase("a/./b")]
    [TestCase("a/b.")]
    [TestCase("")]
    [TestCase("NUL")]
    [TestCase("a/com1.txt")]
    [TestCase("a/Aux .tar.gz")]
    [TestCase("a/b?")]
    public async Task APathThatLeavesTheFolderEvenWhenSigned(string path)
    {
        (Build old, _) = TwoBuilds();
        byte[] data = "evil"u8.ToArray();
        Release.App(("1.0", old));
        Release.ChangeRoot(root =>
        {
            root["InstallPatch"] = "1.1";
            root["FileHashes"] = new Dictionary<string, string> { [$"{path}_v1.1"] = TestRelease.Hash(data) };
            root["Zstd"] = null;
            root["Whole"] = new { Files = new[] { new { Path = path, Source = "w/x", Size = data.Length, Sha256 = TestRelease.Hash(data), ChunkSize = 64, Chunks = new[] { TestRelease.Hash(data) } } } };
        }, sign: true);
        Release.Publish(6);
        UpdateClient client = Client("1.0");
        CheckResult check = await client.CheckAsync();
        UpdateProblem problem = Throws(() => client.PlanAsync(check.Index! with { App = check.Index!.App with { Label = "1.1" } })).Problem;
        Assert.That(problem, Is.EqualTo(UpdateProblem.UnsafePath));
    }

    [Test]
    public void APathThatLeavesTheFolderThroughALink()
    {
        string root = Folder("root"), outside = Folder("outside");
        Directory.CreateSymbolicLink(Path.Combine(root, "link"), outside);
        Assert.That(Assert.Throws<UpdateException>(() => SafePath.Combine(root, "link/evil"))!.Problem, Is.EqualTo(UpdateProblem.UnsafePath));
        File.CreateSymbolicLink(Path.Combine(root, "file"), Path.Combine(outside, "not there"));
        Assert.That(Assert.Throws<UpdateException>(() => SafePath.Combine(root, "file"))!.Problem, Is.EqualTo(UpdateProblem.UnsafePath));
        Assert.That(SafePath.Combine(root, "auxiliary/console.txt"), Is.EqualTo(Path.Combine(root, "auxiliary", "console.txt")));
    }

    [TestCase("\"minApp\": \"any\"", "\"minApp\": \"\"")]
    [TestCase("\"minApp\": \"any\"", "\"minApp\": \"newest\"")]
    [TestCase("\"minApp\": \"any\",", "")]
    [TestCase("\"appRange\": \"any\"", "\"appRange\": \"\"")]
    [TestCase("\"appRange\": \"any\"", "\"appRange\": \"..\"")]
    [TestCase("\"appRange\": \"any\"", "\"appRange\": \"1.0 to 2.0\"")]
    [TestCase("\"appRange\": \"any\",", "")]
    [TestCase("\"sequence\": 6", "\"sequence\": 0")]
    [TestCase("\"label\": \"e1\"", "\"label\": \"../e1\"")]
    public async Task AFieldThatCannotBeRead(string field, string wrong)
    {
        (Build old, _) = TwoBuilds();
        Release.App(("1.0", old));
        Release.Part("eyes", false, "any", ("e1", new Build { ["x"] = Noise(10, 1) }));
        Release.Publish(6);
        string text = File.ReadAllText(Release.IndexFile);
        Assert.That(text, Does.Contain(field));
        byte[] index = Encoding.UTF8.GetBytes(text.Replace(field, wrong));
        File.WriteAllBytes(Release.IndexFile + ".sig", IndexSignature.Sign(index, Release.Key));
        File.WriteAllBytes(Release.IndexFile, index);
        await AssertRefused(UpdateProblem.Malformed);
    }

    [Test]
    public void ARootThatListsTooManyFiles()
    {
        byte[] json = Encoding.UTF8.GetBytes("{\"FileHashes\": {}, \"More\": [" + string.Join(',', Enumerable.Repeat("0", 2_000_001)) + "]}");
        Assert.That(Assert.Throws<UpdateException>(() => RootMetadata.Parse(json))!.Problem, Is.EqualTo(UpdateProblem.Malformed));
    }

    [Test]
    public async Task AnAnswerThatIsTooLarge()
    {
        File.WriteAllBytes(Release.IndexFile, new byte[300 << 10]);
        await AssertRefused(UpdateProblem.Malformed, "larger");
    }

    [TestCase("1.0/../../x")]
    [TestCase("..")]
    [TestCase("1..2")]
    [TestCase("1.partial")]
    [TestCase("a_v1")]
    public void ALabelThatIsNotOne(string label)
    {
        Assert.That(Labels.IsLabel(label), Is.False);
        Assert.That(Assert.Throws<UpdateException>(() => Install.VersionFolder(label))!.Problem, Is.EqualTo(UpdateProblem.UnsafePath));
        Assert.That(Assert.Throws<UpdateException>(() => Install.PartFolder("brain", label))!.Problem, Is.EqualTo(UpdateProblem.UnsafePath));
        Assert.That(Assert.Throws<UpdateException>(() => Install.PartFolder("../x", "1"))!.Problem, Is.EqualTo(UpdateProblem.UnsafePath));
    }

    [TestCase("Build9", "Build10", -1)]
    [TestCase("2026.12.01-01", "2026.12.01-02", -1)]
    [TestCase("2027.01.01-01", "2026.12.31-99", 1)]
    [TestCase("1.0", "1", 0)]
    public void LabelsCompareByTheirNumbers(string a, string b, int order) => Assert.That(Math.Sign(Labels.Compare(a, b)), Is.EqualTo(order));

    [TestCase("1.5", "1.0..2.0", true)]
    [TestCase("2.0", "1.0..2.0", true)]
    [TestCase("2.1", "1.0..2.0", false)]
    [TestCase("9", "1.0..", true)]
    [TestCase("0.9", "..1.0", true)]
    [TestCase("1.1", "1.1", true)]
    [TestCase("1.1", "any", true)]
    [TestCase("1.1", "", false)]
    [TestCase("1.1", "..", false)]
    [TestCase("1.1", "all", false)]
    public void Ranges(string label, string range, bool holds) => Assert.That(Labels.InRange(label, range), Is.EqualTo(holds));
}
