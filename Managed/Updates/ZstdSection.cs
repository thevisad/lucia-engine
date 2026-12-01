namespace GameEngine.Updates;

/// <summary>root_patch_metadata.json's "Zstd" section: the patches of format 2.</summary>
public sealed class ZstdSection
{
    /// <summary>"{from}_to_{to}" to the path of that patch's metadata.</summary>
    public Dictionary<string, string> VersionPatches { get; set; } = new();

    /// <summary>The path of the install package's metadata.</summary>
    public string? InstallMetadata { get; set; }

    /// <summary>The SHA-256 of each metadata file named above, so the signed index fixes them too.</summary>
    public Dictionary<string, string> MetadataHashes { get; set; } = new();
}
