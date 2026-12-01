namespace GameEngine.Updates;

/// <summary>The free space on a disk.</summary>
static class FreeSpace
{
    /// <summary>What stays free after an update.</summary>
    public const long Margin = 64L << 20;

    const int kErrnoNoSpace = 28;
    const int kErrnoQuota = 122;
    const int kWindowsDiskFull = unchecked((int)0x80070070);
    const int kWindowsHandleDiskFull = unchecked((int)0x80070027);

    /// <summary>The free bytes on the disk that holds <paramref name="path"/>, which may not exist yet.</summary>
    public static long Of(UpdateOptions options, string path)
    {
        string existing = Path.GetFullPath(path);
        while (!Directory.Exists(existing) && Path.GetDirectoryName(existing) is { } parent)
            existing = parent;
        if (options.FreeSpace is { } given)
            return given(existing);
        try
        {
            return new DriveInfo(existing).AvailableFreeSpace;
        }
        catch (Exception error) when (error is IOException or ArgumentException or UnauthorizedAccessException)
        {
            return long.MaxValue; // not known: the writes say so
        }
    }

    /// <summary>Whether <paramref name="error"/> says the disk is full.</summary>
    public static bool IsFull(IOException error) =>
        OperatingSystem.IsWindows() ? error.HResult is kWindowsDiskFull or kWindowsHandleDiskFull : error.HResult is kErrnoNoSpace or kErrnoQuota;

    /// <summary>The exception for a full disk.</summary>
    public static UpdateException Full(long needed, long free) =>
        new(UpdateProblem.DiskFull, $"the update needs {needed >> 20} MB free, and there are {free >> 20} MB");
}
