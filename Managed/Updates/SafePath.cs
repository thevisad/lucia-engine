namespace GameEngine.Updates;

/// <summary>Relative paths from a release: always '/', always inside the folder they belong to.</summary>
public static class SafePath
{
    /// <summary>Throws unless <paramref name="relative"/> is a plain relative path ("a/b.dll").</summary>
    public static void Check(string relative)
    {
        // A control character, a trailing dot or a trailing space names another file on Windows.
        if (string.IsNullOrWhiteSpace(relative) || Path.IsPathRooted(relative) || relative.Contains(':') || relative.Contains('\\')
            || relative.Any(char.IsControl)
            || relative.Split('/').Any(part => part is "" or "." or ".." || part.EndsWith('.') || part.EndsWith(' ')))
            throw new UpdateException(UpdateProblem.UnsafePath, $"the path '{relative}' is not a plain relative path");
    }

    /// <summary>The full path of <paramref name="relative"/> under <paramref name="root"/>. Refuses a path that leaves it.</summary>
    public static string Combine(string root, string relative)
    {
        Check(relative);
        string full = Path.GetFullPath(Path.Combine(root, relative.Replace('/', Path.DirectorySeparatorChar)));
        string rootFull = Path.TrimEndingDirectorySeparator(Path.GetFullPath(root)) + Path.DirectorySeparatorChar;
        if (!full.StartsWith(rootFull, StringComparison.Ordinal))
            throw new UpdateException(UpdateProblem.UnsafePath, $"the path '{relative}' leaves its folder");
        return full;
    }

    /// <summary><paramref name="relative"/> for a URL: each part escaped.</summary>
    public static string Escape(string relative) => string.Join('/', relative.Split('/').Select(Uri.EscapeDataString));

    /// <summary>A file of <paramref name="folder"/> as a release names it ('/').</summary>
    public static string Relative(string folder, string file) => Path.GetRelativePath(folder, file).Replace('\\', '/');
}
