using System.Globalization;

namespace GameEngine.Updates;

/// <summary>A complete application version on disk.</summary>
/// <param name="Label">Its label.</param>
/// <param name="Sequence">The sequence of the index that installed it: the highest is the newest.</param>
/// <param name="Folder">Its folder.</param>
public sealed record InstalledVersion(string Label, long Sequence, string Folder);

/// <summary>
/// The folders of an installed application, which the starter (Apps/Starter) reads too:
/// <code>
/// versions/{label}/              one application version; complete once it holds installed.txt
/// versions/{label}/parts.txt     the part versions it runs with, "name=label" lines
/// parts/{name}/{label}/          one version of a part; complete once it holds installed.txt
/// state/health/{label}.*         confirmed: it started; starting: the starter's tries; failed: it did not start
/// state/index.json, .sig, ...    the last good index, and what was accepted
/// downloads/                     downloads and staging, kept so that a cut-off update continues
/// </code>
/// </summary>
public sealed class InstallLayout
{
    /// <summary>The file that makes a version or part folder complete.</summary>
    public const string MarkerFile = "installed.txt";

    /// <summary>A version's part list.</summary>
    public const string PartsFile = "parts.txt";

    /// <summary>What a folder under construction is called.</summary>
    public const string PartialSuffix = ".partial";

    /// <summary>The install in <paramref name="root"/>, which may not exist yet.</summary>
    public InstallLayout(string root) => Root = Path.GetFullPath(root);

    /// <summary>The install folder.</summary>
    public string Root { get; }

    internal string StateFolder => Path.Combine(Root, "state");
    internal string DownloadsFolder => Path.Combine(Root, "downloads");
    string VersionsFolder => Path.Combine(Root, "versions");
    string PartsFolder => Path.Combine(Root, "parts");
    string HealthFolder => Path.Combine(StateFolder, "health");

    /// <summary>The folder of a version, whether or not it is there.</summary>
    public string VersionFolder(string label) => Path.Combine(VersionsFolder, CheckLabel(label));

    /// <summary>The folder of a part's version, whether or not it is there.</summary>
    public string PartFolder(string name, string label)
    {
        if (!Labels.IsName(name))
            throw new UpdateException(UpdateProblem.UnsafePath, $"'{name}' is not a part name");
        return Path.Combine(PartsFolder, name, CheckLabel(label));
    }

    /// <summary>The complete versions, newest first.</summary>
    public IReadOnlyList<InstalledVersion> Versions()
    {
        var versions = new List<InstalledVersion>();
        if (Directory.Exists(VersionsFolder))
            foreach (string folder in Directory.EnumerateDirectories(VersionsFolder))
                if (Path.GetFileName(folder) is var label && Labels.IsLabel(label) && ReadMarker(folder) is { } sequence)
                    versions.Add(new InstalledVersion(label, sequence, folder));
        return versions.OrderByDescending(version => version.Sequence).ThenByDescending(version => version.Label, Comparer<string>.Create(Labels.Compare)).ToList();
    }

    /// <summary>The newest complete version that has not failed to start, the one the starter runs.</summary>
    public InstalledVersion? Newest() => Versions().FirstOrDefault(version => !HasFailed(version.Label));

    /// <summary>The part versions that <paramref name="version"/> runs with, by part name.</summary>
    public IReadOnlyDictionary<string, string> PartsOf(string version)
    {
        var parts = new SortedDictionary<string, string>(StringComparer.Ordinal);
        string file = Path.Combine(VersionFolder(version), PartsFile);
        if (File.Exists(file))
            foreach ((string name, string label) in ReadPairs(file))
                if (Labels.IsName(name) && Labels.IsLabel(label))
                    parts[name] = label;
        return parts;
    }

    /// <summary>The folder of the part <paramref name="name"/> that <paramref name="version"/> runs with, or null when it
    /// has none or it is not complete.</summary>
    public string? PartPath(string version, string name) =>
        PartsOf(version).TryGetValue(name, out string? label) && PartFolder(name, label) is var folder && ReadMarker(folder) is not null
            ? folder
            : null;

    /// <summary>Whether the part's version is complete on disk.</summary>
    public bool HasPart(string name, string label) => ReadMarker(PartFolder(name, label)) is not null;

    /// <summary>Writes the part versions that <paramref name="version"/> runs with.</summary>
    public void SetParts(string version, IReadOnlyDictionary<string, string> parts) => WriteParts(VersionFolder(version), parts);

    /// <summary>Whether <paramref name="version"/> has started well on this computer.</summary>
    public bool IsConfirmed(string version) => File.Exists(HealthFile(version, "confirmed"));

    /// <summary>Whether the starter gave up on <paramref name="version"/>: it did not start.</summary>
    public bool HasFailed(string version) => File.Exists(HealthFile(version, "failed"));

    /// <summary>The versions the starter gave up on, also those that are no longer on disk.</summary>
    public IReadOnlyList<string> FailedVersions() =>
        Directory.Exists(HealthFolder)
            ? Directory.EnumerateFiles(HealthFolder, "*.failed").Select(file => Path.GetFileNameWithoutExtension(file)!).Where(Labels.IsLabel).ToList()
            : [];

    /// <summary>Marks <paramref name="version"/> as started well.</summary>
    public void Confirm(string version) => AtomicFile.Write(HealthFile(version, "confirmed"), "");

    internal string HealthFile(string version, string kind) => Path.Combine(HealthFolder, $"{CheckLabel(version)}.{kind}");

    /// <summary>Completes a version or part folder: the last file written into it.</summary>
    public static void WriteMarker(string folder, string label, long sequence) =>
        AtomicFile.Write(Path.Combine(folder, MarkerFile), $"label={label}\nsequence={sequence.ToString(CultureInfo.InvariantCulture)}\n");

    internal static void WriteParts(string versionFolder, IReadOnlyDictionary<string, string> parts) =>
        AtomicFile.Write(Path.Combine(versionFolder, PartsFile), string.Concat(parts.Select(part => $"{part.Key}={part.Value}\n")));

    /// <summary>The sequence in a folder's marker, or null when the folder is not complete.</summary>
    static long? ReadMarker(string folder)
    {
        string file = Path.Combine(folder, MarkerFile);
        if (!File.Exists(file))
            return null;
        foreach ((string key, string value) in ReadPairs(file))
            if (key == "sequence" && long.TryParse(value, NumberStyles.None, CultureInfo.InvariantCulture, out long sequence))
                return sequence;
        return null;
    }

    static IEnumerable<(string Key, string Value)> ReadPairs(string file)
    {
        foreach (string line in File.ReadAllLines(file))
            if (line.IndexOf('=') is > 0 and int at)
                yield return (line[..at].Trim(), line[(at + 1)..].Trim());
    }

    static string CheckLabel(string label) =>
        Labels.IsLabel(label) ? label : throw new UpdateException(UpdateProblem.UnsafePath, $"'{label}' is not a version label");
}
