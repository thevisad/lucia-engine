using System.Security.Cryptography;
using System.Text.Json;
using GameEngine.Updates;
using NUnit.Framework;
using ZstdSharp.Unsafe;
using static ZstdSharp.Unsafe.Methods;

namespace GameEngine.UpdatesTests;

/// <summary>A version's files by path.</summary>
sealed class Build : Dictionary<string, byte[]>
{
    public Build() : base(StringComparer.Ordinal) { }

    public Build(Build other) : base(other, StringComparer.Ordinal) { }
}

/// <summary>Writes a release the way the Patch Creator and the publisher do, as a web server would serve it.</summary>
sealed class TestRelease(string webRoot)
{
    static readonly JsonSerializerOptions kIndented = new() { WriteIndented = true };

    public const int ChunkSize = 64 << 10;

    readonly Dictionary<string, object> m_Parts = new();
    string m_AppLabel = "";
    string m_AppRoot = "";

    public ECDsa Key { get; set; } = ECDsa.Create(ECCurve.NamedCurves.nistP256);
    public DateTimeOffset IssuedAt { get; set; } = new(2026, 12, 1, 0, 0, 0, TimeSpan.Zero);
    public DateTimeOffset ExpiresAt { get; set; } = new(2027, 1, 1, 0, 0, 0, TimeSpan.Zero);
    public string MinApp { get; set; } = "any";
    public string Channel { get; set; } = "stable";

    public string AppFolder => Path.Combine(webRoot, "updates", "stable", "linux-x64");
    public string PartFolder(string name) => Path.Combine(webRoot, "updates", "stable", "parts", name, "any");
    public string IndexFile => Path.Combine(AppFolder, "index.json");

    /// <summary>The application: the install package of the last build and a patch to it from each build before.</summary>
    public void App(params (string Label, Build Files)[] builds) => (m_AppLabel, m_AppRoot) = (builds[^1].Label, WriteFormat2(AppFolder, builds));

    /// <summary>A small part, in patch format 2.</summary>
    public void Part(string name, bool required, string appRange, params (string Label, Build Files)[] builds) =>
        Add(name, builds[^1].Label, WriteFormat2(PartFolder(name), builds), builds[^1].Files, required, appRange);

    /// <summary>A big part, its files whole.</summary>
    public void WholePart(string name, bool required, string label, Build files)
    {
        string folder = PartFolder(name);
        var whole = new List<object>();
        foreach ((string path, byte[] data) in files)
        {
            Write(Path.Combine(folder, "w", label, path), data);
            whole.Add(new
            {
                Path = path, Source = $"w/{label}/{path}", Size = data.Length, Sha256 = Hash(data), ChunkSize,
                Chunks = data.Chunk(ChunkSize).Select(Hash).ToList(),
            });
        }
        var root = new Dictionary<string, object?>
        {
            ["VersionPatches"] = new Dictionary<string, string>(), ["InstallPatch"] = label, ["InstallMetadata"] = null,
            ["FileHashes"] = files.ToDictionary(file => $"{file.Key}_v{label}", file => Hash(file.Value)),
            ["Whole"] = new { Files = whole },
        };
        Add(name, label, WriteRoot(folder, root), files, required, "any");
    }

    void Add(string name, string label, string root, Build files, bool required, string appRange) =>
        m_Parts[name] = new
        {
            label, platform = "any", rootSha256 = root, size = files.Values.Sum(file => (long)file.Length), required, appRange,
            licence = "Apache-2.0", attribution = "its makers",
        };

    /// <summary>Writes and signs the index.</summary>
    public void Publish(long sequence)
    {
        byte[] index = JsonSerializer.SerializeToUtf8Bytes(new
        {
            format = 1, channel = Channel, platform = "linux-x64", sequence, issuedAt = IssuedAt, expiresAt = ExpiresAt, minApp = MinApp,
            app = new { label = m_AppLabel, rootSha256 = m_AppRoot }, parts = m_Parts,
        }, kIndented);
        Write(IndexFile + ".sig", IndexSignature.Sign(index, Key));
        Write(IndexFile, index);
    }

    /// <summary>Changes a root after the fact: what a server that was broken into could do, with the index signed anew or not.</summary>
    public void ChangeRoot(Action<Dictionary<string, object?>> change, bool sign)
    {
        string file = Path.Combine(AppFolder, RootMetadata.FileName);
        var root = JsonSerializer.Deserialize<Dictionary<string, object?>>(File.ReadAllBytes(file))!;
        change(root);
        string hash = WriteRoot(AppFolder, root);
        if (sign)
            m_AppRoot = hash;
    }

    static string WriteFormat2(string folder, (string Label, Build Files)[] builds)
    {
        (string label, Build newest) = builds[^1];
        var hashes = new Dictionary<string, string>();
        foreach ((string each, Build files) in builds)
            foreach ((string path, byte[] data) in files)
                hashes[$"{path}_v{each}"] = Hash(data);
        var metadataHashes = new Dictionary<string, string>();
        var patches = new Dictionary<string, string>();
        string installMetadata = "z/InstallVersion/patch_metadata_install.json";
        metadataHashes[installMetadata] = WritePatch(folder, installMetadata, "N/A", new Build(), label, newest);
        foreach ((string from, Build files) in builds[..^1])
        {
            string key = $"{from}_to_{label}", path = $"z/patch_{key}/patch_metadata_{key}.json";
            patches[key] = path;
            metadataHashes[path] = WritePatch(folder, path, from, files, label, newest);
        }
        return WriteRoot(folder, new Dictionary<string, object?>
        {
            ["VersionPatches"] = new Dictionary<string, string>(), ["InstallPatch"] = label, ["InstallMetadata"] = null, ["FileHashes"] = hashes,
            ["Zstd"] = new { VersionPatches = patches, InstallMetadata = installMetadata, MetadataHashes = metadataHashes },
        });
    }

    static string WritePatch(string folder, string metadataPath, string from, Build old, string to, Build files)
    {
        string patchFolder = Path.GetDirectoryName(Path.Combine(folder, metadataPath))!;
        var metadata = new PatchMetadata { OldVersion = from, NewVersion = to, RemovedFiles = old.Keys.Where(path => !files.ContainsKey(path)).ToList() };
        foreach ((string path, byte[] data) in files)
        {
            if (old.TryGetValue(path, out byte[]? before) && before.AsSpan().SequenceEqual(data))
                continue;
            byte[] frame = Compress(data, before ?? []);
            Write(Path.Combine(patchFolder, path + ".zst"), frame);
            metadata.Files.Add(new PatchFile
            {
                Path = path, Patch = path + ".zst", References = before is null ? [] : [path], Size = data.Length, Sha256 = Hash(data), PatchSize = frame.Length,
                PatchSha256 = Hash(frame),
            });
        }
        byte[] json = JsonSerializer.SerializeToUtf8Bytes(metadata, kIndented);
        Write(Path.Combine(folder, metadataPath), json);
        return Hash(json);
    }

    static string WriteRoot(string folder, Dictionary<string, object?> root)
    {
        byte[] json = JsonSerializer.SerializeToUtf8Bytes(root, kIndented);
        Write(Path.Combine(folder, RootMetadata.FileName), json);
        return Hash(json);
    }

    public static string Hash(byte[] data) => Convert.ToHexStringLower(SHA256.HashData(data));

    static void Write(string file, byte[] data)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(file)!);
        File.WriteAllBytes(file, data);
    }

    /// <summary>The Patch Creator's frames: zstd with the old file as the prefix, long-distance matching on.</summary>
    static unsafe byte[] Compress(byte[] data, byte[] prefix)
    {
        ZSTD_CCtx_s* context = ZSTD_createCCtx();
        try
        {
            ZSTD_CCtx_setParameter(context, ZSTD_cParameter.ZSTD_c_compressionLevel, 3);
            ZSTD_CCtx_setParameter(context, ZSTD_cParameter.ZSTD_c_windowLog, 24);
            ZSTD_CCtx_setParameter(context, ZSTD_cParameter.ZSTD_c_enableLongDistanceMatching, 1);
            ZSTD_CCtx_setParameter(context, ZSTD_cParameter.ZSTD_c_checksumFlag, 1);
            var frame = new byte[(int)ZSTD_compressBound((nuint)data.Length)];
            fixed (byte* p = prefix)
            fixed (byte* d = data)
            fixed (byte* o = frame)
            {
                if (prefix.Length > 0)
                    ZSTD_CCtx_refPrefix_advanced(context, p, (nuint)prefix.Length, ZSTD_dictContentType_e.ZSTD_dct_rawContent);
                nuint written = ZSTD_compress2(context, o, (nuint)frame.Length, d, (nuint)data.Length);
                Assert.That(ZSTD_isError(written), Is.False);
                return frame[..(int)written];
            }
        }
        finally
        {
            ZSTD_freeCCtx(context);
        }
    }
}
