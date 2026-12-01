namespace GameEngine.Updates;

/// <summary>One patch or install package on the way to a unit's version.</summary>
/// <param name="Metadata">Its metadata.</param>
/// <param name="MetadataSha256">The SHA-256 of the metadata's bytes, which names the commit.</param>
/// <param name="Folder">The address its frames are relative to.</param>
/// <param name="WorkFolder">Where its frames and staging go.</param>
sealed record PatchStep(PatchMetadata Metadata, string MetadataSha256, Uri Folder, string WorkFolder)
{
    /// <summary>Files found on this computer, by path.</summary>
    public Dictionary<string, string> Adopted { get; } = new(StringComparer.Ordinal);
}

/// <summary>How the application or a part gets to its version.</summary>
sealed class UnitPlan
{
    public const string AppName = "app";

    public required string Name { get; init; }
    public required string Label { get; init; }

    /// <summary>The address of the unit's root metadata.</summary>
    public required Uri Address { get; init; }

    /// <summary>Every file of the version and its SHA-256.</summary>
    public required IReadOnlyDictionary<string, string> Files { get; init; }

    /// <summary>The installed version the steps start from, or null for an install package.</summary>
    public string? BaseLabel { get; init; }

    /// <summary>That version's folder.</summary>
    public string? BaseFolder { get; init; }

    /// <summary>The files of the base that are copied.</summary>
    public IReadOnlyCollection<string> BaseFiles { get; init; } = [];

    public required IReadOnlyList<PatchStep> Steps { get; init; }
    public IReadOnlyList<WholeFile> Whole { get; init; } = [];

    /// <summary>Whole files found on this computer, by path.</summary>
    public Dictionary<string, string> AdoptedWhole { get; } = new(StringComparer.Ordinal);

    /// <summary>Downloads and staging.</summary>
    public required string WorkFolder { get; init; }

    /// <summary>The version's folder.</summary>
    public required string FinalFolder { get; init; }

    public string PartialFolder => FinalFolder + InstallLayout.PartialSuffix;

    /// <summary>What is fetched for it in all, an earlier run's part of it included.</summary>
    public long FetchBytes { get; set; }

    /// <summary>What is left to fetch.</summary>
    public long DownloadBytes { get; set; }

    /// <summary>What is already on this computer.</summary>
    public long AdoptedBytes { get; set; }

    /// <summary>The free space it needs.</summary>
    public long DiskBytes { get; set; }
}
