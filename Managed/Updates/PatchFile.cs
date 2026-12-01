namespace GameEngine.Updates;

/// <summary>A file of a format 2 patch.</summary>
public sealed class PatchFile
{
    /// <summary>The file, relative to the application's folder, with '/'.</summary>
    public string Path { get; set; } = "";

    /// <summary>Its zstd frame, relative to the folder of the metadata.</summary>
    public string Patch { get; set; } = "";

    /// <summary>Files of the old version whose bytes, one after the other in this order, are the frame's prefix.</summary>
    public List<string> References { get; set; } = new();

    /// <summary>The file's size.</summary>
    public long Size { get; set; }

    /// <summary>The file's SHA-256.</summary>
    public string Sha256 { get; set; } = "";

    /// <summary>The frame's size.</summary>
    public long PatchSize { get; set; }

    /// <summary>The frame's SHA-256.</summary>
    public string PatchSha256 { get; set; } = "";
}
