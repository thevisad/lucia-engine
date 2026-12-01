namespace GameEngine.Updates;

/// <summary>Finds files that are already on this computer by their size and SHA-256.</summary>
sealed class AdoptionIndex
{
    const int kFileLimit = 100_000;

    readonly Dictionary<long, List<string>> m_BySize = new();
    readonly Dictionary<string, string> m_Hashes = new(StringComparer.Ordinal);

    public AdoptionIndex(IEnumerable<string> folders)
    {
        // Links are not followed: one may lead back up.
        var options = new EnumerationOptions { RecurseSubdirectories = true, IgnoreInaccessible = true, AttributesToSkip = FileAttributes.ReparsePoint };
        foreach (string folder in folders.Select(Path.GetFullPath).Distinct().Where(Directory.Exists))
            foreach (FileInfo file in new DirectoryInfo(folder).EnumerateFiles("*", options).Take(kFileLimit))
            {
                if (!m_BySize.TryGetValue(file.Length, out List<string>? list))
                    m_BySize[file.Length] = list = new List<string>();
                list.Add(file.FullName);
            }
    }

    /// <summary>A file with this content, or null.</summary>
    public string? Find(long size, string sha256)
    {
        if (size == 0 || !m_BySize.TryGetValue(size, out List<string>? files))
            return null;
        return files.FirstOrDefault(file => FileHash.Equal(HashOf(file), sha256));
    }

    string HashOf(string file)
    {
        if (m_Hashes.TryGetValue(file, out string? known))
            return known;
        try
        {
            return m_Hashes[file] = FileHash.OfFile(file);
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            return m_Hashes[file] = "";
        }
    }
}
