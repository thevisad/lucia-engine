namespace GameEngine.Updates;

/// <summary>Where an application's updates come from and where it is installed.</summary>
public sealed record UpdateOptions
{
    /// <summary>The folder that holds the channels ("https://example.com/updates/"). HTTPS, except to this computer.</summary>
    public required Uri BaseAddress { get; init; }

    /// <summary>The channel ("stable").</summary>
    public required string Channel { get; init; }

    /// <summary>The platform ("linux-x64").</summary>
    public required string Platform { get; init; }

    /// <summary>The keys indexes may be signed with: the current one and the next one, so that keys can be changed.</summary>
    public required IReadOnlyList<UpdateKey> TrustedKeys { get; init; }

    /// <summary>The install folder (<see cref="InstallLayout"/>).</summary>
    public required string InstallDirectory { get; init; }

    /// <summary>The version that is running, or empty when this is not the application itself.</summary>
    public string RunningVersion { get; init; } = "";

    /// <summary>Folders with files that may already be part of a release. A file there with the right SHA-256 is taken
    /// instead of downloaded, and stays where it is.</summary>
    public IReadOnlyList<string> AdoptFrom { get; init; } = [];

    /// <summary>Files fetched at the same time.</summary>
    public int ParallelDownloads { get; init; } = 4;

    /// <summary>How long a connection may send nothing.</summary>
    public TimeSpan StallTimeout { get; init; } = TimeSpan.FromSeconds(60);

    /// <summary>How long to wait before a broken download continues. Doubles with each try.</summary>
    public TimeSpan RetryDelay { get; init; } = TimeSpan.FromSeconds(1);

    /// <summary>The free bytes on the disk that holds a folder. Null asks the system.</summary>
    public Func<string, long>? FreeSpace { get; init; }

    /// <summary>The platform this process runs on, as releases name it ("linux-x64", "windows-x64", "macos-arm64").</summary>
    public static string CurrentPlatform
    {
        get
        {
            string system = OperatingSystem.IsWindows() ? "windows" : OperatingSystem.IsMacOS() ? "macos" : "linux";
            return $"{system}-{System.Runtime.InteropServices.RuntimeInformation.ProcessArchitecture.ToString().ToLowerInvariant()}";
        }
    }
}
