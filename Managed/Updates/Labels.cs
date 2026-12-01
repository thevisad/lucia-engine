using System.Globalization;
using System.Text.RegularExpressions;

namespace GameEngine.Updates;

/// <summary>
/// Version labels ("2026.12.01-01", "Build9"): letters, digits, '.' and '-', with a number in them, as the Patch Creator
/// takes them. They are folder names, so they neither start nor end with '.' or '-'.
/// </summary>
public static partial class Labels
{
    /// <summary>Whether <paramref name="label"/> is a label.</summary>
    public static bool IsLabel(string? label) =>
        label is not null && Pattern().IsMatch(label) && label.Any(char.IsAsciiDigit) && !label.Contains("..") && label[0] is not ('.' or '-')
        && label[^1] is not ('.' or '-') && !label.EndsWith(InstallLayout.PartialSuffix, StringComparison.OrdinalIgnoreCase);

    /// <summary>Whether <paramref name="name"/> is a channel, platform or part name (lower-case letters, digits, '-').</summary>
    public static bool IsName(string? name) => name is not null && NamePattern().IsMatch(name);

    /// <summary>Compares two labels by their numbers, first to last: "Build9" comes before "Build10".</summary>
    public static int Compare(string a, string b)
    {
        List<ulong> left = Numbers(a), right = Numbers(b);
        for (int i = 0; i < Math.Max(left.Count, right.Count); i++)
        {
            int order = (i < left.Count ? left[i] : 0).CompareTo(i < right.Count ? right[i] : 0);
            if (order != 0)
                return order;
        }
        return 0;
    }

    /// <summary>The range that holds every label.</summary>
    public const string Any = "any";

    /// <summary>Whether <paramref name="range"/> is a range: "any", one label, or "FROM..TO" with at least one end.</summary>
    public static bool IsRange(string? range)
    {
        if (range is null)
            return false;
        string[] ends = range.Split("..", 2);
        return range == Any || ends.Length == 1 && IsLabel(range)
               || ends.Length == 2 && range != ".." && ends.All(end => end.Length == 0 || IsLabel(end));
    }

    /// <summary>Whether <paramref name="label"/> is in <paramref name="range"/>: "any", one label, or "FROM..TO" with both ends
    /// included and either one left out. A range that cannot be read holds nothing.</summary>
    public static bool InRange(string label, string? range)
    {
        if (!IsRange(range))
            return false;
        if (range == Any)
            return true;
        string[] ends = range!.Split("..", 2);
        if (ends.Length != 2)
            return Compare(label, range) == 0;
        return (ends[0].Length == 0 || Compare(label, ends[0]) >= 0) && (ends[1].Length == 0 || Compare(label, ends[1]) <= 0);
    }

    static List<ulong> Numbers(string label)
    {
        var numbers = new List<ulong>();
        foreach (Match match in DigitRuns().Matches(label))
            numbers.Add(ulong.TryParse(match.Value, NumberStyles.None, CultureInfo.InvariantCulture, out ulong n) ? n : ulong.MaxValue);
        return numbers;
    }

    [GeneratedRegex("^[A-Za-z0-9.-]{1,64}$", RegexOptions.CultureInvariant)]
    private static partial Regex Pattern();

    [GeneratedRegex("^[a-z0-9][a-z0-9-]{0,31}$", RegexOptions.CultureInvariant)]
    private static partial Regex NamePattern();

    [GeneratedRegex("[0-9]+", RegexOptions.CultureInvariant)]
    private static partial Regex DigitRuns();
}
