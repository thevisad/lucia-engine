namespace GameEngine.Updates;

/// <summary>Relative paths from a release: always '/', always inside the folder they belong to, and names that mean the
/// same file on every platform.</summary>
public static class SafePath
{
    /// <summary>Names that are devices on Windows, with any extension.</summary>
    static readonly HashSet<string> s_Reserved = new(
        new[] { "CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$" }.Concat("0123456789\u00B9\u00B2\u00B3".SelectMany(n => new[] { $"COM{n}", $"LPT{n}" })),
        StringComparer.OrdinalIgnoreCase);

    static readonly char[] s_Forbidden = ['<', '>', ':', '"', '|', '?', '*', '\\'];

    /// <summary>Throws unless <paramref name="relative"/> is a plain relative path ("a/b.dll").</summary>
    public static void Check(string relative)
    {
        if (string.IsNullOrWhiteSpace(relative) || Path.IsPathRooted(relative) || relative.IndexOfAny(s_Forbidden) >= 0
            || relative.Any(char.IsControl) || !relative.Split('/').All(IsName))
            throw new UpdateException(UpdateProblem.UnsafePath, $"the path '{relative}' is not a plain relative path");
    }

    /// <summary>A trailing dot or a trailing space names another file on Windows.</summary>
    static bool IsName(string part) =>
        part is not ("" or "." or "..") && !part.EndsWith('.') && !part.EndsWith(' ') && !s_Reserved.Contains(part.Split('.', 2)[0].TrimEnd(' '));

    /// <summary>The full path of <paramref name="relative"/> under <paramref name="root"/>. Refuses a path that leaves it, also
    /// through a link.</summary>
    public static string Combine(string root, string relative)
    {
        Check(relative);
        string full = Path.GetFullPath(Path.Combine(root, relative.Replace('/', Path.DirectorySeparatorChar)));
        string rootFull = Path.TrimEndingDirectorySeparator(Path.GetFullPath(root)) + Path.DirectorySeparatorChar;
        if (!full.StartsWith(rootFull, StringComparison.Ordinal))
            throw new UpdateException(UpdateProblem.UnsafePath, $"the path '{relative}' leaves its folder");
        string at = rootFull;
        foreach (string part in relative.Split('/'))
        {
            at = Path.Combine(at, part);
            if (new FileInfo(at).LinkTarget is not null)
                throw new UpdateException(UpdateProblem.UnsafePath, $"the path '{relative}' goes through a link");
        }
        return full;
    }

    /// <summary><paramref name="relative"/> for a URL: each part escaped.</summary>
    public static string Escape(string relative) => string.Join('/', relative.Split('/').Select(Uri.EscapeDataString));

    /// <summary>A file of <paramref name="folder"/> as a release names it ('/').</summary>
    public static string Relative(string folder, string file) => Path.GetRelativePath(folder, file).Replace('\\', '/');
}
