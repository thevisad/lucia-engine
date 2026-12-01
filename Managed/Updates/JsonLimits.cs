using System.Text.Json;

namespace GameEngine.Updates;

/// <summary>How much JSON a release may hold, checked before any of it is kept.</summary>
static class JsonLimits
{
    public const int Depth = 16;

    /// <summary>A file of a version is 2 tokens of its root and some 25 of a patch.</summary>
    const int kTokens = 2_000_000;

    /// <summary>Throws when <paramref name="json"/> is not JSON or holds too much.</summary>
    public static void Check(ReadOnlySpan<byte> json, string what)
    {
        try
        {
            var reader = new Utf8JsonReader(json, new JsonReaderOptions { MaxDepth = Depth });
            int tokens = 0;
            while (reader.Read())
                if (++tokens > kTokens)
                    throw new UpdateException(UpdateProblem.Malformed, $"{what} lists too many files");
        }
        catch (JsonException error)
        {
            throw new UpdateException(UpdateProblem.Malformed, $"{what} cannot be read ({error.Message})", error);
        }
    }
}
