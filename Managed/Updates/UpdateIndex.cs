using System.Text.Json;

namespace GameEngine.Updates;

/// <summary>The application in an index.</summary>
/// <param name="Label">The version to install.</param>
/// <param name="RootSha256">The SHA-256 of its root_patch_metadata.json.</param>
public sealed record IndexApp(string Label, string RootSha256);

/// <summary>A separately versioned part in an index: a model, a voice, a character.</summary>
/// <param name="Name">The part's name ("brain").</param>
/// <param name="Platform">The platform folder it is published under, or "any".</param>
/// <param name="Label">The version to install.</param>
/// <param name="RootSha256">The SHA-256 of its root_patch_metadata.json.</param>
/// <param name="Size">Its installed size in bytes.</param>
/// <param name="Required">Whether the application needs it.</param>
/// <param name="AppRange">The application versions it works with (<see cref="Labels.InRange"/>).</param>
/// <param name="Licence">Its license, to show.</param>
/// <param name="Attribution">Who made it, to show.</param>
public sealed record IndexPart(string Name, string Platform, string Label, string RootSha256, long Size, bool Required, string AppRange,
                               string Licence, string Attribution);

/// <summary>
/// What a channel offers on a platform: index.json, trusted only with its signature (<see cref="IndexSignature"/>). Each
/// SHA-256 in it fixes one root_patch_metadata.json, and each root fixes every file of its release.
/// </summary>
public sealed record UpdateIndex
{
    /// <summary>The index format this assembly reads.</summary>
    public const int CurrentFormat = 1;

    /// <summary>The channel ("dev", "beta", "stable").</summary>
    public required string Channel { get; init; }

    /// <summary>The platform ("linux-x64").</summary>
    public required string Platform { get; init; }

    /// <summary>Rises with every index signed for the channel and platform.</summary>
    public required long Sequence { get; init; }

    /// <summary>When it was signed off.</summary>
    public required DateTimeOffset IssuedAt { get; init; }

    /// <summary>When it stops being taken as current.</summary>
    public required DateTimeOffset ExpiresAt { get; init; }

    /// <summary>The oldest application version that can take it, or "any".</summary>
    public required string MinApp { get; init; }

    /// <summary>The application.</summary>
    public required IndexApp App { get; init; }

    /// <summary>The parts, by name.</summary>
    public required IReadOnlyDictionary<string, IndexPart> Parts { get; init; }

    /// <summary>Reads index.json. Throws <see cref="UpdateException"/> (Malformed) when it is not one.</summary>
    public static UpdateIndex Parse(ReadOnlySpan<byte> json)
    {
        try
        {
            JsonLimits.Check(json, "the index");
            var reader = new Utf8JsonReader(json, new JsonReaderOptions { MaxDepth = JsonLimits.Depth });
            using JsonDocument document = JsonDocument.ParseValue(ref reader);
            JsonElement root = document.RootElement;
            int format = root.GetProperty("format").GetInt32();
            if (format != CurrentFormat)
                throw new UpdateException(UpdateProblem.Malformed, $"the index has format {format}, this updater reads {CurrentFormat}");
            JsonElement app = root.GetProperty("app");
            var parts = new SortedDictionary<string, IndexPart>(StringComparer.Ordinal);
            if (root.TryGetProperty("parts", out JsonElement list))
                foreach (JsonProperty part in list.EnumerateObject())
                    parts[part.Name] = ReadPart(part.Name, part.Value);
            var index = new UpdateIndex
            {
                Channel = Name(root, "channel"),
                Platform = Name(root, "platform"),
                Sequence = root.GetProperty("sequence").GetInt64(),
                IssuedAt = root.GetProperty("issuedAt").GetDateTimeOffset(),
                ExpiresAt = root.GetProperty("expiresAt").GetDateTimeOffset(),
                MinApp = root.GetProperty("minApp").GetString() is { } oldest && (oldest == Labels.Any || Labels.IsLabel(oldest))
                             ? oldest
                             : throw new FormatException("minApp is neither a label nor \"any\""),
                App = new IndexApp(Label(app, "label"), Hash(app, "rootSha256")),
                Parts = parts,
            };
            if (index.Sequence <= 0)
                throw new FormatException("sequence must be above 0");
            return index;
        }
        catch (Exception error) when (error is JsonException or KeyNotFoundException or InvalidOperationException or FormatException)
        {
            throw new UpdateException(UpdateProblem.Malformed, $"the index cannot be read ({error.Message})", error);
        }
    }

    static IndexPart ReadPart(string name, JsonElement part)
    {
        if (!Labels.IsName(name))
            throw new FormatException($"'{name}' is not a part name");
        string platform = Text(part, "platform");
        if (platform.Length == 0)
            platform = "any";
        if (!Labels.IsName(platform))
            throw new FormatException($"'{platform}' is not a platform");
        long size = part.GetProperty("size").GetInt64();
        if (size < 0)
            throw new FormatException($"{name}: size {size}");
        string range = part.GetProperty("appRange").GetString() ?? "";
        if (!Labels.IsRange(range))
            throw new FormatException($"{name}: the appRange '{range}' cannot be read");
        return new IndexPart(name, platform, Label(part, "label"), Hash(part, "rootSha256"), size,
                             part.TryGetProperty("required", out JsonElement required) && required.GetBoolean(), range,
                             Text(part, "licence"), Text(part, "attribution"));
    }

    static string Text(JsonElement element, string name) =>
        element.TryGetProperty(name, out JsonElement value) && value.ValueKind != JsonValueKind.Null ? value.GetString() ?? "" : "";

    static string Name(JsonElement element, string name) =>
        element.GetProperty(name).GetString() is { } value && Labels.IsName(value) ? value : throw new FormatException($"'{name}' is not a name");

    static string Label(JsonElement element, string name) =>
        element.GetProperty(name).GetString() is { } value && Labels.IsLabel(value) ? value : throw new FormatException($"'{name}' is not a label");

    static string Hash(JsonElement element, string name) =>
        element.GetProperty(name).GetString() is { Length: 64 } value && value.All(char.IsAsciiHexDigit)
            ? value.ToLowerInvariant()
            : throw new FormatException($"'{name}' is not a SHA-256");
}
