namespace GameEngine.Updates;

/// <summary>One thing an update installs: the application, or a part.</summary>
/// <param name="Name">The part's name, or "app".</param>
/// <param name="Label">The version.</param>
/// <param name="DownloadBytes">What is left to fetch for it.</param>
/// <param name="AdoptedBytes">What is already on this computer.</param>
public sealed record PlannedItem(string Name, string Label, long DownloadBytes, long AdoptedBytes);

/// <summary>What an update would do, worked out before anything of it is fetched.</summary>
public sealed class UpdatePlan
{
    internal UpdatePlan(UpdateIndex index, string targetVersion, IReadOnlyList<UnitPlan> units, IReadOnlyDictionary<string, string> parts)
    {
        Index = index;
        TargetVersion = targetVersion;
        Units = units;
        Parts = parts;
        Items = units.Select(unit => new PlannedItem(unit.Name, unit.Label, unit.DownloadBytes, unit.AdoptedBytes)).ToList();
    }

    /// <summary>The index it follows.</summary>
    public UpdateIndex Index { get; }

    /// <summary>The application version it leads to.</summary>
    public string TargetVersion { get; }

    /// <summary>What it installs. Empty when only a version that is on disk becomes the newest again.</summary>
    public IReadOnlyList<PlannedItem> Items { get; }

    /// <summary>What is left to fetch.</summary>
    public long DownloadBytes => Units.Sum(unit => unit.DownloadBytes);

    internal long FetchBytes => Units.Sum(unit => unit.FetchBytes);

    /// <summary>The free space it needs, the downloads included.</summary>
    public long DiskBytes => Units.Sum(unit => unit.DiskBytes);

    /// <summary>Whether the application has to start again for it.</summary>
    public bool NeedsRestart { get; internal init; }

    internal IReadOnlyList<UnitPlan> Units { get; }
    internal IReadOnlyDictionary<string, string> Parts { get; }
}
