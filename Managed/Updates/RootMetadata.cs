using System.Text.Json;

namespace GameEngine.Updates;

/// <summary>
/// root_patch_metadata.json: the versions of an application or part, as the Patch Creator writes it, with the hashes of the
/// metadata it names ("Zstd": "MetadataHashes") and the files published whole ("Whole").
/// </summary>
public sealed class RootMetadata
{
    /// <summary>The name of the file.</summary>
    public const string FileName = "root_patch_metadata.json";

    /// <summary>The newest version, the one the install package makes.</summary>
    public string InstallPatch { get; set; } = "";

    /// <summary>"{path}_v{label}" to the SHA-256 of every file of every version.</summary>
    public Dictionary<string, string> FileHashes { get; set; } = new();

    /// <summary>The patches and the install package of format 2.</summary>
    public ZstdSection? Zstd { get; set; }

    /// <summary>The files published whole.</summary>
    public WholeSection? Whole { get; set; }

    /// <summary>Reads the root, every path and hash checked.</summary>
    public static RootMetadata Parse(ReadOnlySpan<byte> json)
    {
        JsonLimits.Check(json, FileName);
        RootMetadata root;
        try
        {
            root = JsonSerializer.Deserialize<RootMetadata>(json) ?? throw new JsonException("it is null");
        }
        catch (JsonException error)
        {
            throw new UpdateException(UpdateProblem.Malformed, $"{FileName} cannot be read ({error.Message})", error);
        }
        foreach (string path in (root.Zstd?.VersionPatches.Values ?? Enumerable.Empty<string>()).Append(root.Zstd?.InstallMetadata ?? "z"))
            SafePath.Check(path);
        foreach (WholeFile file in root.Whole?.Files ?? [])
        {
            SafePath.Check(file.Path);
            SafePath.Check(file.Source);
            long chunks = file.ChunkSize <= 0 || file.Size < 0 ? -1 : (file.Size + file.ChunkSize - 1) / file.ChunkSize;
            if (chunks != file.Chunks.Count)
                throw new UpdateException(UpdateProblem.Malformed, $"{file.Path}: its chunks do not add up to its size");
        }
        return root;
    }

    /// <summary>The files of a version and their SHA-256. Throws when the root does not list that version.</summary>
    public IReadOnlyDictionary<string, string> FilesOf(string label)
    {
        var files = new Dictionary<string, string>(StringComparer.Ordinal);
        string suffix = "_v" + label;
        foreach ((string key, string hash) in FileHashes)
        {
            // A label holds no '_', so the last "_v" is the separator.
            int separator = key.LastIndexOf("_v", StringComparison.Ordinal);
            if (separator <= 0 || key.AsSpan(separator).SequenceEqual(suffix) is false)
                continue;
            string path = key[..separator];
            SafePath.Check(path);
            files[path] = hash.ToLowerInvariant();
        }
        if (files.Count == 0)
            throw new UpdateException(UpdateProblem.Malformed, $"{FileName} lists no files of {label}");
        return files;
    }
}
