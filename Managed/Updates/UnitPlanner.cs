namespace GameEngine.Updates;

/// <summary>Works out how one unit (the application, or a part) gets to a version: the smallest of a chain of patches from
/// what is installed, and the install package less what is already on this computer.</summary>
sealed class UnitPlanner(Downloader downloader, InstallLayout install, IReadOnlyList<string> adoptFrom)
{
    /// <summary>A root lists every file of every version it has a patch for.</summary>
    const int kMetadataLimit = 32 << 20;

    /// <param name="name">The unit.</param>
    /// <param name="label">The version to get to.</param>
    /// <param name="rootSha256">The SHA-256 of the root metadata, from the signed index.</param>
    /// <param name="address">The address of the folder that holds the root metadata.</param>
    /// <param name="installed">The unit's complete versions, the best to start from first: label and folder.</param>
    /// <param name="finalFolder">Where the version goes.</param>
    /// <param name="cancellation">Stops the planning.</param>
    public async Task<UnitPlan> PlanAsync(string name, string label, string rootSha256, Uri address, IReadOnlyList<(string Label, string Folder)> installed,
                                          string finalFolder, CancellationToken cancellation)
    {
        RootMetadata root = RootMetadata.Parse(await FetchCheckedAsync(new Uri(address, RootMetadata.FileName), rootSha256, cancellation).ConfigureAwait(false));
        IReadOnlyDictionary<string, string> files = root.FilesOf(label);
        string work = WorkFolder(install, name, label);
        var adoption = new AdoptionIndex(installed.Select(version => version.Folder).Concat(adoptFrom));

        UnitPlan? best = null;
        if (root.Zstd is { } zstd)
        {
            foreach ((string baseLabel, string baseFolder) in installed)
                if (Chain(zstd.VersionPatches, baseLabel, label) is { } keys && Intact(root, baseLabel, baseFolder))
                {
                    var steps = new List<PatchStep>();
                    foreach (string key in keys)
                        steps.Add(await StepAsync(root, address, zstd.VersionPatches[key], Path.Combine(work, key), cancellation).ConfigureAwait(false));
                    best = Measure(new UnitPlan
                    {
                        Name = name, Label = label, Address = address, Files = files, BaseLabel = baseLabel, BaseFolder = baseFolder,
                        BaseFiles = root.FilesOf(baseLabel).Keys.ToList(), Steps = steps, WorkFolder = work, FinalFolder = finalFolder,
                    }, adoption);
                    break;
                }
            if (zstd.InstallMetadata is { } package && root.InstallPatch == label)
            {
                PatchStep step = await StepAsync(root, address, package, Path.Combine(work, "install"), cancellation).ConfigureAwait(false);
                UnitPlan whole = Measure(new UnitPlan
                {
                    Name = name, Label = label, Address = address, Files = files, Steps = [step],
                    Whole = root.Whole?.Files ?? [], WorkFolder = work, FinalFolder = finalFolder,
                }, adoption);
                if (best is null || whole.DownloadBytes < best.DownloadBytes)
                    best = whole;
            }
        }
        else if (root.Whole is { } section && root.InstallPatch == label)
        {
            best = Measure(new UnitPlan
            {
                Name = name, Label = label, Address = address, Files = files, Steps = [], Whole = section.Files, WorkFolder = work, FinalFolder = finalFolder,
            }, adoption);
        }
        if (best is null)
            throw new UpdateException(UpdateProblem.Malformed, $"the release of {name} has no way to {label}");
        CheckWhole(best);
        return best;
    }

    /// <summary>Where the downloads and the staging of a unit's version go.</summary>
    public static string WorkFolder(InstallLayout install, string name, string label) =>
        Path.Combine(install.DownloadsFolder, name == UnitPlan.AppName ? UnitPlan.AppName : Path.Combine("parts", name), label);

    /// <summary>A metadata file that must have the SHA-256 the signed index leads to.</summary>
    async Task<byte[]> FetchCheckedAsync(Uri address, string sha256, CancellationToken cancellation)
    {
        (byte[] bytes, _) = (await downloader.FetchSmallAsync(address, kMetadataLimit, null, cancellation).ConfigureAwait(false))!.Value;
        if (!FileHash.Equal(FileHash.Of(bytes), sha256))
            throw new UpdateException(UpdateProblem.Damaged, $"{address.AbsolutePath} is not the file the signed index names (a release may be going out just now)");
        return bytes;
    }

    async Task<PatchStep> StepAsync(RootMetadata root, Uri address, string path, string work, CancellationToken cancellation)
    {
        if (!root.Zstd!.MetadataHashes.TryGetValue(path, out string? sha256))
            throw new UpdateException(UpdateProblem.Malformed, $"{RootMetadata.FileName} does not fix {path}");
        var metadataAddress = new Uri(address, SafePath.Escape(path));
        byte[] bytes = await FetchCheckedAsync(metadataAddress, sha256, cancellation).ConfigureAwait(false);
        PatchMetadata metadata = PatchMetadata.Parse(bytes);
        IReadOnlyDictionary<string, string> files = root.FilesOf(metadata.NewVersion);
        foreach (PatchFile file in metadata.Files)
            if (!files.TryGetValue(file.Path, out string? expected) || !FileHash.Equal(expected, file.Sha256))
                throw new UpdateException(UpdateProblem.Malformed, $"{path} makes {file.Path}, which is not a file of {metadata.NewVersion}");
        return new PatchStep(metadata, FileHash.Of(bytes), new Uri(metadataAddress, "."), work);
    }

    /// <summary>The shortest chain of patches, as the keys of <paramref name="patches"/>, or null when there is none.</summary>
    internal static List<string>? Chain(IReadOnlyDictionary<string, string> patches, string from, string to)
    {
        var paths = new Dictionary<string, List<string>> { [from] = [] };
        var queue = new Queue<string>([from]);
        while (queue.TryDequeue(out string? at))
        {
            if (at == to)
                return paths[at];
            foreach (string key in patches.Keys.Order(StringComparer.Ordinal))
            {
                string[] ends = key.Split("_to_", 2);
                if (ends.Length != 2 || ends[0] != at || paths.ContainsKey(ends[1]))
                    continue;
                paths[ends[1]] = [.. paths[at], key];
                queue.Enqueue(ends[1]);
            }
        }
        return null;
    }

    static bool Intact(RootMetadata root, string label, string folder)
    {
        IReadOnlyDictionary<string, string> files;
        try
        {
            files = root.FilesOf(label);
        }
        catch (UpdateException)
        {
            return false;
        }
        return files.AsParallel().All(file =>
        {
            string path = SafePath.Combine(folder, file.Key);
            return File.Exists(path) && FileHash.Matches(path, file.Value);
        });
    }

    static void CheckWhole(UnitPlan unit)
    {
        foreach (WholeFile file in unit.Whole)
            if (!unit.Files.TryGetValue(file.Path, out string? expected) || !FileHash.Equal(expected, file.Sha256))
                throw new UpdateException(UpdateProblem.Malformed, $"{file.Path} is not a file of {unit.Label}");
    }

    /// <summary>Fills in what is left to fetch, what is adopted, and the space needed.</summary>
    static UnitPlan Measure(UnitPlan unit, AdoptionIndex adoption)
    {
        foreach (PatchStep step in unit.Steps)
        {
            bool committing = PatchApplier.HasStartedCommit(step.WorkFolder, step.MetadataSha256);
            foreach (PatchFile file in step.Metadata.Files)
            {
                if (committing)
                    continue;
                unit.DiskBytes += file.Size;
                string frame = SafePath.Combine(step.WorkFolder, file.Patch);
                if (File.Exists(frame) && new FileInfo(frame).Length == file.PatchSize && FileHash.Matches(frame, file.PatchSha256))
                {
                    unit.FetchBytes += file.PatchSize;
                    continue;
                }
                if (adoption.Find(file.Size, file.Sha256) is { } found)
                {
                    step.Adopted[file.Path] = found;
                    unit.AdoptedBytes += file.Size;
                }
                else
                {
                    Count(unit, file.PatchSize, frame + ".part");
                }
            }
        }
        AdoptionIndex underConstruction = new([unit.PartialFolder]);
        foreach (WholeFile file in unit.Whole)
        {
            if (File.Exists(UnitInstaller.FetchedPath(unit, file)))
            {
                unit.FetchBytes += file.Size;
                continue;
            }
            // Put in place by a run that was cut off, or somewhere else on this computer.
            if ((underConstruction.Find(file.Size, file.Sha256) ?? adoption.Find(file.Size, file.Sha256)) is { } found)
            {
                unit.AdoptedWhole[file.Path] = found;
                unit.AdoptedBytes += file.Size;
            }
            else
            {
                Count(unit, file.Size, UnitInstaller.FetchedPath(unit, file) + ".part");
            }
        }
        // The files of the version it starts from are copied.
        unit.DiskBytes += unit.BaseFiles.Sum(file => new FileInfo(SafePath.Combine(unit.BaseFolder!, file)).Length);
        return unit;
    }

    static void Count(UnitPlan unit, long size, string part)
    {
        long left = size - (File.Exists(part) ? Math.Min(size, new FileInfo(part).Length) : 0);
        unit.FetchBytes += size;
        unit.DownloadBytes += left;
        unit.DiskBytes += left;
    }
}
