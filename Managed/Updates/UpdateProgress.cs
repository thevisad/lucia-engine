namespace GameEngine.Updates;

/// <summary>What an install is doing.</summary>
public enum UpdatePhase
{
    /// <summary>Fetching files.</summary>
    Download,

    /// <summary>Making the new version's files from what was fetched, and checking them.</summary>
    Install,
}

/// <summary>How far an install is.</summary>
/// <param name="Phase">What it is doing.</param>
/// <param name="Item">The part it is doing it for, or "app".</param>
/// <param name="BytesDone">Bytes fetched so far, what an earlier run fetched included.</param>
/// <param name="BytesTotal">Bytes to fetch in all, what an earlier run fetched included.</param>
public readonly record struct UpdateProgress(UpdatePhase Phase, string Item, long BytesDone, long BytesTotal);
