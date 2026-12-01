namespace GameEngine.Updates;

/// <summary>A file published whole, with the SHA-256 of each of its chunks, so a download resumes and is checked as it
/// arrives.</summary>
public sealed class WholeFile
{
    /// <summary>The file, relative to the part's folder, with '/'.</summary>
    public string Path { get; set; } = "";

    /// <summary>Where it is published, relative to the root metadata.</summary>
    public string Source { get; set; } = "";

    /// <summary>The file's size.</summary>
    public long Size { get; set; }

    /// <summary>The file's SHA-256.</summary>
    public string Sha256 { get; set; } = "";

    /// <summary>The size of every chunk but the last.</summary>
    public int ChunkSize { get; set; }

    /// <summary>The SHA-256 of each chunk, in order.</summary>
    public List<string> Chunks { get; set; } = new();
}
