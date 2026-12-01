namespace GameEngine.Updates;

/// <summary>root_patch_metadata.json's "Whole" section: the files of the newest version that are not in format 2.</summary>
public sealed class WholeSection
{
    /// <summary>The files.</summary>
    public List<WholeFile> Files { get; set; } = new();
}
