using System.Text.Json;

namespace GameEngine.Updates;

/// <summary>
/// A patch, or an install package, of patch format 2: every file it writes is one zstd frame, compressed with the bytes of
/// some files of the installed version as its prefix. The references are found by content, not by name, so data that moved
/// from one file to another costs nothing. An install package's files have no references.
/// </summary>
public sealed class PatchMetadata
{
    /// <summary>The patch format this assembly reads.</summary>
    public const int CurrentFormat = 2;

    /// <summary>The patch format.</summary>
    public int Format { get; set; } = CurrentFormat;

    /// <summary>The version the patch applies to ("N/A" for an install package).</summary>
    public string OldVersion { get; set; } = "N/A";

    /// <summary>The version it makes.</summary>
    public string NewVersion { get; set; } = "";

    /// <summary>Files of the old version that the new one does not have.</summary>
    public List<string> RemovedFiles { get; set; } = new();

    /// <summary>Every file the patch writes. Unchanged files are not listed.</summary>
    public List<PatchFile> Files { get; set; } = new();

    /// <summary>Reads a patch's metadata, every path checked.</summary>
    public static PatchMetadata Parse(ReadOnlySpan<byte> json)
    {
        JsonLimits.Check(json, "a patch's metadata");
        PatchMetadata metadata;
        try
        {
            metadata = JsonSerializer.Deserialize<PatchMetadata>(json) ?? throw new JsonException("it is null");
        }
        catch (JsonException error)
        {
            throw new UpdateException(UpdateProblem.Malformed, $"a patch's metadata cannot be read ({error.Message})", error);
        }
        if (metadata.Format != CurrentFormat)
            throw new UpdateException(UpdateProblem.Malformed, $"patch format {metadata.Format} is not supported");
        foreach (PatchFile file in metadata.Files)
        {
            SafePath.Check(file.Path);
            SafePath.Check(file.Patch);
            file.References.ForEach(SafePath.Check);
            if (file.Size < 0 || file.PatchSize < 0)
                throw new UpdateException(UpdateProblem.Malformed, $"{file.Path}: a size is negative");
        }
        metadata.RemovedFiles.ForEach(SafePath.Check);
        return metadata;
    }
}
