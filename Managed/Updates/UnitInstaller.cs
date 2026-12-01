using System.Globalization;

namespace GameEngine.Updates;

/// <summary>
/// Fetches one unit and builds its version's folder under a ".partial" name: the base's files copied, each patch staged and
/// committed, the whole files put in, every file checked, and the folder renamed once it is complete. A run cut off
/// anywhere is continued by the next one.
/// </summary>
sealed class UnitInstaller(UnitPlan unit, Downloader downloader, UpdateOptions options)
{
    const int kNothingDone = -1;

    string ProgressFile => Path.Combine(unit.WorkFolder, "progress.txt");

    /// <summary>What the folder under construction starts from. Another start throws it away.</summary>
    string ProgressKey => $"{unit.BaseLabel ?? "install"} {string.Join(' ', unit.Steps.Select(step => step.MetadataSha256))}";

    public static string FetchedPath(UnitPlan unit, WholeFile file) => SafePath.Combine(Path.Combine(unit.WorkFolder, "whole"), file.Path);

    public async Task FetchAsync(Action<long> progress, CancellationToken cancellation)
    {
        ForgetOtherStart();
        var fetches = new List<Func<CancellationToken, Task>>();
        foreach (PatchStep step in unit.Steps)
        {
            if (PatchApplier.HasStartedCommit(step.WorkFolder, step.MetadataSha256))
                continue;
            foreach (PatchFile file in step.Metadata.Files.Where(file => !step.Adopted.ContainsKey(file.Path)))
                fetches.Add(token => downloader.FetchAsync(new Uri(step.Folder, SafePath.Escape(file.Patch)), SafePath.Combine(step.WorkFolder, file.Patch),
                                                           file.PatchSize, file.PatchSha256, progress, token));
        }
        foreach (WholeFile file in unit.Whole.Where(file => !unit.AdoptedWhole.ContainsKey(file.Path)))
        {
            if (File.Exists(FetchedPath(unit, file)))
                progress(file.Size);
            else
                fetches.Add(token => downloader.FetchWholeAsync(new Uri(unit.Address, SafePath.Escape(file.Source)), FetchedPath(unit, file), file, progress, token));
        }
        await Parallel.ForEachAsync(fetches, new ParallelOptions { MaxDegreeOfParallelism = Math.Max(1, options.ParallelDownloads), CancellationToken = cancellation },
                                    async (fetch, token) => await fetch(token).ConfigureAwait(false)).ConfigureAwait(false);
    }

    /// <summary>Builds the version's folder.</summary>
    /// <param name="complete">Runs on the finished folder before it gets its name, to write the files that complete it.</param>
    /// <param name="cancellation">Stops the install between files.</param>
    public void Install(Action<string> complete, CancellationToken cancellation)
    {
        try
        {
            Build(cancellation);
        }
        catch (UpdateException error) when (error.Problem == UpdateProblem.Damaged)
        {
            // What it was built from is wrong: the next try starts from nothing.
            DeleteFolder(unit.PartialFolder);
            throw;
        }
        complete(unit.PartialFolder);
        DeleteFolder(unit.FinalFolder); // an incomplete one
        Directory.Move(unit.PartialFolder, unit.FinalFolder);
        try
        {
            DeleteFolder(unit.WorkFolder);
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            // A scanner may hold a file. CleanUp deletes it.
        }
    }

    void Build(CancellationToken cancellation)
    {
        int done = StepsDone();
        bool resumed = done != kNothingDone;
        if (!resumed)
        {
            DeleteFolder(unit.PartialFolder);
            Directory.CreateDirectory(unit.PartialFolder);
            foreach (string file in unit.BaseFiles)
            {
                cancellation.ThrowIfCancellationRequested();
                Copy(SafePath.Combine(unit.BaseFolder!, file), SafePath.Combine(unit.PartialFolder, file));
            }
            SetStepsDone(0);
            done = 0;
        }
        for (; done < unit.Steps.Count; done++)
        {
            PatchStep step = unit.Steps[done];
            // Committed, and cut off before that was noted.
            bool applied = resumed && !PatchApplier.HasStartedCommit(step.WorkFolder, step.MetadataSha256) && IsApplied(step);
            if (!applied)
            {
                if (!PatchApplier.HasStartedCommit(step.WorkFolder, step.MetadataSha256))
                {
                    StageAdopted(step, cancellation);
                    PatchApplier.Stage(unit.PartialFolder, step.Metadata, step.MetadataSha256, step.WorkFolder, cancellation);
                }
                PatchApplier.Commit(unit.PartialFolder, step.Metadata, step.WorkFolder);
            }
            SetStepsDone(done + 1);
        }
        foreach (WholeFile file in unit.Whole)
        {
            cancellation.ThrowIfCancellationRequested();
            PlaceWhole(file);
        }
        Verify(cancellation);
    }

    /// <summary>How many steps the folder under construction has behind it.</summary>
    int StepsDone()
    {
        if (File.Exists(ProgressFile) && Directory.Exists(unit.PartialFolder))
        {
            string[] lines = File.ReadAllLines(ProgressFile);
            if (lines.Length == 2 && lines[0] == ProgressKey && int.TryParse(lines[1], NumberStyles.None, CultureInfo.InvariantCulture, out int done) && done <= unit.Steps.Count)
                return done;
        }
        return kNothingDone;
    }

    /// <summary>What was staged or half committed for another start is of no use. The downloads stay.</summary>
    void ForgetOtherStart()
    {
        if (StepsDone() != kNothingDone)
            return;
        DeleteFolder(unit.PartialFolder);
        foreach (PatchStep step in unit.Steps)
        {
            DeleteFolder(Path.Combine(step.WorkFolder, PatchApplier.StagingFolder));
            if (Directory.Exists(step.WorkFolder))
                File.Delete(Path.Combine(step.WorkFolder, PatchApplier.CommitMarker));
        }
    }

    void SetStepsDone(int done) => AtomicFile.Write(ProgressFile, $"{ProgressKey}\n{done.ToString(CultureInfo.InvariantCulture)}\n");

    bool IsApplied(PatchStep step) =>
        step.Metadata.RemovedFiles.All(file => !File.Exists(SafePath.Combine(unit.PartialFolder, file)))
        && step.Metadata.Files.All(file => SafePath.Combine(unit.PartialFolder, file.Path) is var path && File.Exists(path) && FileHash.Matches(path, file.Sha256));

    static void StageAdopted(PatchStep step, CancellationToken cancellation)
    {
        foreach (PatchFile file in step.Metadata.Files)
        {
            cancellation.ThrowIfCancellationRequested();
            if (!step.Adopted.TryGetValue(file.Path, out string? source) || PatchApplier.IsStaged(step.WorkFolder, file))
                continue;
            string staged = PatchApplier.StagedPath(step.WorkFolder, file);
            Copy(source, staged + ".tmp");
            if (!FileHash.Matches(staged + ".tmp", file.Sha256))
                throw new UpdateException(UpdateProblem.Damaged, $"{source} changed while it was taken into the update");
            File.Move(staged + ".tmp", staged, overwrite: true);
        }
    }

    void PlaceWhole(WholeFile file)
    {
        string target = SafePath.Combine(unit.PartialFolder, file.Path);
        if (File.Exists(target))
            return; // Verify reads every file
        string fetched = FetchedPath(unit, file);
        if (File.Exists(fetched))
        {
            Directory.CreateDirectory(Path.GetDirectoryName(target)!);
            File.Move(fetched, target);
            return;
        }
        string source = unit.AdoptedWhole[file.Path];
        // A hard link takes no space. A release never changes a file in place.
        if (HardLink.TryCreate(source, target))
            return;
        EnsureFree(file.Size);
        Copy(source, target);
    }

    void EnsureFree(long bytes)
    {
        long free = FreeSpace.Of(options, unit.FinalFolder);
        if (free < bytes)
            throw FreeSpace.Full(bytes, free);
    }

    /// <summary>Every file is there and right, nothing else is, and all of it is on the disk.</summary>
    void Verify(CancellationToken cancellation)
    {
        foreach (string file in Directory.EnumerateFiles(unit.PartialFolder, "*", SearchOption.AllDirectories).ToList())
            if (!unit.Files.ContainsKey(SafePath.Relative(unit.PartialFolder, file)))
                File.Delete(file);
        foreach ((string path, string sha256) in unit.Files)
        {
            cancellation.ThrowIfCancellationRequested();
            string file = SafePath.Combine(unit.PartialFolder, path);
            if (!File.Exists(file) || !FileHash.Matches(file, sha256))
                throw new UpdateException(UpdateProblem.Damaged, $"{path} of {unit.Name} {unit.Label} is not what the signed index says");
            UnixMode.MakeProgramsExecutable(file);
            FlushToDisk(file);
        }
    }

    /// <summary>After a power cut the folder must not be complete with empty files in it.</summary>
    static void FlushToDisk(string file)
    {
        try
        {
            // Windows flushes through a handle that may write.
            using var stream = new FileStream(file, FileMode.Open, OperatingSystem.IsWindows() ? FileAccess.ReadWrite : FileAccess.Read, FileShare.ReadWrite);
            RandomAccess.FlushToDisk(stream.SafeFileHandle);
        }
        catch (Exception error) when (error is UnauthorizedAccessException || error is IOException io && !FreeSpace.IsFull(io))
        {
            // A linked file that is in use or read-only was on the disk before.
        }
    }

    static void Copy(string from, string to)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(to)!);
        File.Copy(from, to, overwrite: true);
        // A file that was read-only where it came from is ours to replace later.
        File.SetAttributes(to, File.GetAttributes(to) & ~FileAttributes.ReadOnly);
    }

    static void DeleteFolder(string folder)
    {
        if (Directory.Exists(folder))
            Directory.Delete(folder, recursive: true);
    }
}
