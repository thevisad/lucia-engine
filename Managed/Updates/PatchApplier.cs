namespace GameEngine.Updates;

/// <summary>
/// Applies a format 2 patch (or install package) to a folder in two steps, so that a run cut off anywhere can simply be
/// started again:
/// 1. Staging: every file of the patch is made from its frame and the untouched old files into "staged/" in the work
///    folder, and checked against its SHA-256 (a staged file that is already right is kept). Nothing in the target folder
///    changes.
/// 2. Commit, once everything is staged (marked by "commit.started" in the work folder): the removed files are deleted and
///    every staged file is moved into the target folder. A commit cut off is finished by the next run (it only moves what
///    is left).
/// </summary>
static class PatchApplier
{
    public const string StagingFolder = "staged";
    public const string CommitMarker = "commit.started";

    /// <summary>Whether a commit of the patch with this metadata was started (and maybe cut off) in the work folder.</summary>
    public static bool HasStartedCommit(string workDirectory, string metadataSha256)
    {
        string marker = Path.Combine(workDirectory, CommitMarker);
        return File.Exists(marker) && File.ReadAllText(marker).Trim() == metadataSha256;
    }

    /// <summary>The staged file of <paramref name="file"/>, whether or not it is there.</summary>
    public static string StagedPath(string workDirectory, PatchFile file) =>
        SafePath.Combine(Path.Combine(workDirectory, StagingFolder), file.Path);

    /// <summary>Whether <paramref name="file"/> is staged and right.</summary>
    public static bool IsStaged(string workDirectory, PatchFile file)
    {
        string staged = StagedPath(workDirectory, file);
        return File.Exists(staged) && new FileInfo(staged).Length == file.Size && FileHash.Matches(staged, file.Sha256);
    }

    /// <summary>Step 1. The frames are in <paramref name="workDirectory"/>. Ends by writing the commit marker.</summary>
    public static void Stage(string targetDirectory, PatchMetadata metadata, string metadataSha256, string workDirectory, CancellationToken cancellation)
    {
        string marker = Path.Combine(workDirectory, CommitMarker);
        Directory.CreateDirectory(workDirectory); // a patch without files fetched nothing into it
        File.Delete(marker); // of another patch: this one starts from staging
        foreach (PatchFile file in metadata.Files)
        {
            cancellation.ThrowIfCancellationRequested();
            if (IsStaged(workDirectory, file))
                continue;
            byte[] frame = File.ReadAllBytes(SafePath.Combine(workDirectory, file.Patch));
            if (!FileHash.Equal(FileHash.Of(frame), file.PatchSha256))
                throw new UpdateException(UpdateProblem.Damaged, $"the patch of {file.Path} is damaged (its SHA-256 is wrong)");
            byte[] data;
            try
            {
                data = ZstdPrefix.Decompress(frame, ZstdPrefix.ReadPrefix(targetDirectory, file.References), file.Size);
            }
            catch (Exception error) when (error is UpdateException { Problem: UpdateProblem.Damaged } or FileNotFoundException or DirectoryNotFoundException)
            {
                throw new UpdateException(UpdateProblem.Damaged, $"{file.Path} could not be made ({error.Message}): the installed files are not the version the patch is for", error);
            }
            if (!FileHash.Equal(FileHash.Of(data), file.Sha256))
                throw new UpdateException(UpdateProblem.Damaged, $"{file.Path} came out wrong (its SHA-256 does not match): the installed files are not the version the patch is for");
            string staged = StagedPath(workDirectory, file);
            Directory.CreateDirectory(Path.GetDirectoryName(staged)!);
            string temporary = staged + ".tmp";
            File.WriteAllBytes(temporary, data);
            File.Move(temporary, staged, overwrite: true);
        }
        AtomicFile.Write(marker, metadataSha256);
    }

    /// <summary>Step 2, after <see cref="Stage"/>. Reads no old file, so it can be repeated until it is done.</summary>
    public static void Commit(string targetDirectory, PatchMetadata metadata, string workDirectory)
    {
        Directory.CreateDirectory(targetDirectory);
        foreach (string removed in metadata.RemovedFiles)
        {
            string path = SafePath.Combine(targetDirectory, removed);
            if (File.Exists(path))
                File.Delete(path);
        }
        foreach (PatchFile file in metadata.Files)
        {
            string staged = StagedPath(workDirectory, file);
            if (!File.Exists(staged))
                continue; // moved by an earlier, cut-off commit
            string target = SafePath.Combine(targetDirectory, file.Path);
            Directory.CreateDirectory(Path.GetDirectoryName(target)!);
            File.Move(staged, target, overwrite: true);
        }
        string staging = Path.Combine(workDirectory, StagingFolder);
        if (Directory.Exists(staging))
            Directory.Delete(staging, recursive: true);
        File.Delete(Path.Combine(workDirectory, CommitMarker));
    }
}
