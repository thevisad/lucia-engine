namespace GameEngine.Updates;

/// <summary>
/// An application's updates, from a static web folder that anyone may read:
/// <code>
/// {base}{channel}/{platform}/index.json, index.json.sig             what is offered, signed
/// {base}{channel}/{platform}/root_patch_metadata.json, z/...        the application, patch format 2
/// {base}{channel}/parts/{part}/{platform or any}/...                a part, versioned on its own
/// </code>
/// A check is one GET of index.json (If-None-Match). Nothing about the user or the computer is ever sent. Nothing is trusted
/// unless the signed index leads to it, and an index that is older than the last one or expired is not taken.
///
/// An update is installed beside the running version and takes over at the next start (<see cref="InstallLayout"/>, and the
/// starter in Apps/Starter), so it is safe while the application runs. Not thread-safe: one call at a time.
/// </summary>
public sealed class UpdateClient : IDisposable
{
    const int kIndexLimit = 256 << 10;
    const int kSignatureLimit = 16 << 10;

    readonly UpdateOptions m_Options;
    readonly Downloader m_Downloader;
    readonly TimeProvider m_Clock;
    readonly IndexStore m_Store;

    /// <summary>Creates the client. Sends nothing.</summary>
    /// <param name="options">Where updates come from and go to.</param>
    /// <param name="handler">How requests are sent, or null for the system's way.</param>
    /// <param name="clock">What time it is, or null for the system's clock.</param>
    public UpdateClient(UpdateOptions options, HttpMessageHandler? handler = null, TimeProvider? clock = null)
    {
        if (options.BaseAddress.Scheme != Uri.UriSchemeHttps && !options.BaseAddress.IsLoopback)
            throw new ArgumentException("the update address must be HTTPS", nameof(options));
        if (!Labels.IsName(options.Channel) || !Labels.IsName(options.Platform))
            throw new ArgumentException("the channel and platform are names of lower-case letters, digits and '-'", nameof(options));
        string folder = options.BaseAddress.AbsoluteUri;
        m_Options = folder.EndsWith('/') ? options : options with { BaseAddress = new Uri(folder + "/") };
        m_Downloader = new Downloader(m_Options, handler);
        m_Clock = clock ?? TimeProvider.System;
        Install = new InstallLayout(options.InstallDirectory);
        m_Store = new IndexStore(Install);
    }

    /// <summary>What is installed.</summary>
    public InstallLayout Install { get; }

    /// <summary>The last index that was accepted, or null.</summary>
    public UpdateIndex? LastGoodIndex => m_Store.Load(m_Options.TrustedKeys)?.Index;

    /// <inheritdoc/>
    public void Dispose() => m_Downloader.Dispose();

    /// <summary>Asks the server what it offers. Throws only when cancelled: a server that cannot be reached and an index
    /// that is refused are results.</summary>
    public async Task<CheckResult> CheckAsync(CancellationToken cancellation = default)
    {
        (UpdateIndex Index, byte[] Bytes, string? ETag)? last = m_Store.Load(m_Options.TrustedKeys);
        try
        {
            UpdateIndex index = await FetchIndexAsync(last, cancellation).ConfigureAwait(false);
            if (m_Options.RunningVersion.Length > 0 && index.MinApp != Labels.Any && Labels.Compare(m_Options.RunningVersion, index.MinApp) < 0)
                throw new UpdateException(UpdateProblem.ApplicationTooOld,
                                          $"this version ({m_Options.RunningVersion}) is too old to update itself; the oldest that can is {index.MinApp}");
            return Compare(index);
        }
        catch (UpdateException error)
        {
            return new CheckResult(error.Problem == UpdateProblem.Network ? CheckOutcome.Unreachable : CheckOutcome.Refused, error.Problem, error.Message, last?.Index);
        }
    }

    /// <summary>Works out what an update does and how much it fetches. Fetches only the release's file lists.</summary>
    /// <param name="index">The index of the check.</param>
    /// <param name="extraParts">Optional parts to install, besides those that are required or installed.</param>
    /// <param name="cancellation">Stops the planning.</param>
    public async Task<UpdatePlan> PlanAsync(UpdateIndex index, IReadOnlyCollection<string>? extraParts = null, CancellationToken cancellation = default)
    {
        return await Guarded(async () =>
        {
            var planner = new UnitPlanner(m_Downloader, Install, m_Options.AdoptFrom);
            InstalledVersion? newest = Install.Newest();
            string target = TargetVersion(index, newest);
            var units = new List<UnitPlan>();
            var parts = new SortedDictionary<string, string>(newest is null ? new Dictionary<string, string>() : Install.PartsOf(newest.Label).ToDictionary(), StringComparer.Ordinal);
            foreach (IndexPart part in WantedParts(index, target, parts, extraParts ?? []))
            {
                if (!Install.HasPart(part.Name, part.Label))
                {
                    var address = new Uri(m_Options.BaseAddress, $"{m_Options.Channel}/parts/{part.Name}/{part.Platform}/");
                    units.Add(await planner.PlanAsync(part.Name, part.Label, part.RootSha256, address, InstalledParts(part.Name, parts), Install.PartFolder(part.Name, part.Label),
                                                      cancellation).ConfigureAwait(false));
                }
                parts[part.Name] = part.Label;
            }
            if (Install.Versions().All(version => version.Label != target))
            {
                // The running version first: it is known to work.
                List<(string Label, string Folder)> installed = Install.Versions().Select(version => (version.Label, version.Folder))
                                                                       .OrderByDescending(version => version.Label == m_Options.RunningVersion).ToList();
                var address = new Uri(m_Options.BaseAddress, $"{m_Options.Channel}/{m_Options.Platform}/");
                units.Add(await planner.PlanAsync(UnitPlan.AppName, target, index.App.RootSha256, address, installed, Install.VersionFolder(target), cancellation)
                                       .ConfigureAwait(false));
            }
            return new UpdatePlan(index, target, units, parts) { NeedsRestart = target != m_Options.RunningVersion };
        }).ConfigureAwait(false);
    }

    /// <summary>Fetches and installs a plan. What was fetched stays when it is cancelled or fails, and the next try
    /// continues. The running version is not touched.</summary>
    public async Task InstallAsync(UpdatePlan plan, IProgress<UpdateProgress>? progress = null, CancellationToken cancellation = default)
    {
        await Guarded(async () =>
        {
            using FileStream installing = Lock();
            long free = FreeSpace.Of(m_Options, Install.Root);
            if (plan.DiskBytes > 0 && free < plan.DiskBytes + FreeSpace.Margin)
                throw FreeSpace.Full(plan.DiskBytes + FreeSpace.Margin, free);
            try
            {
                await InstallUnitsAsync(plan, progress, cancellation).ConfigureAwait(false);
            }
            catch (IOException error) when (FreeSpace.IsFull(error))
            {
                // The disk is not left full.
                foreach (UnitPlan unit in plan.Units)
                {
                    Discard(unit.WorkFolder);
                    Discard(unit.PartialFolder);
                }
                throw;
            }
            Activate(plan);
            return true;
        }).ConfigureAwait(false);
    }

    async Task InstallUnitsAsync(UpdatePlan plan, IProgress<UpdateProgress>? progress, CancellationToken cancellation)
    {
        long total = plan.FetchBytes, fetched = 0;
        var installers = plan.Units.Select(unit => (Unit: unit, Installer: new UnitInstaller(unit, m_Downloader, m_Options))).ToList();
        foreach ((UnitPlan unit, UnitInstaller installer) in installers)
        {
            await installer.FetchAsync(bytes =>
            {
                long now = Interlocked.Add(ref fetched, bytes);
                progress?.Report(new UpdateProgress(UpdatePhase.Download, unit.Name, Math.Clamp(now, 0, total), total));
            }, cancellation).ConfigureAwait(false);
        }
        // The parts come first: an application version is complete only with its parts in place.
        foreach ((UnitPlan unit, UnitInstaller installer) in installers)
        {
            progress?.Report(new UpdateProgress(UpdatePhase.Install, unit.Name, total, total));
            await Task.Run(() => installer.Install(folder => Complete(plan, unit, folder), cancellation), cancellation).ConfigureAwait(false);
        }
    }

    /// <summary>Deletes what no longer has a use: versions other than the running one, the newest and the one to fall back
    /// to, the parts only they used, and downloads of what is no longer offered. A download that was cut off stays, so it
    /// continues. What is in use elsewhere stays for the next time. Call it once the running version has proved itself.</summary>
    public void CleanUp()
    {
        try
        {
            using FileStream installing = Lock();
            // What the last good index offers may be under way.
            List<(string WorkFolder, string FinalFolder)> offered = LastGoodIndex is not { } index ? [] :
                [(UnitPlanner.WorkFolder(Install, UnitPlan.AppName, index.App.Label), Install.VersionFolder(index.App.Label)),
                 .. index.Parts.Values.Select(part => (UnitPlanner.WorkFolder(Install, part.Name, part.Label), Install.PartFolder(part.Name, part.Label)))];
            bool IsOffered(string folder) => offered.Any(unit => folder == unit.FinalFolder || folder == unit.FinalFolder + InstallLayout.PartialSuffix);
            IReadOnlyList<InstalledVersion> versions = Install.Versions();
            var keep = new HashSet<string>(StringComparer.Ordinal) { m_Options.RunningVersion };
            if (Install.Newest() is { } newest)
                keep.Add(newest.Label);
            if (versions.FirstOrDefault(version => version.Label != m_Options.RunningVersion && Install.IsConfirmed(version.Label) && !Install.HasFailed(version.Label)) is { } fallback)
                keep.Add(fallback.Label);
            foreach (InstalledVersion version in versions.Where(version => !keep.Contains(version.Label)))
                Discard(version.Folder);
            var parts = keep.Where(Labels.IsLabel).SelectMany(version => Install.PartsOf(version)).Select(part => Install.PartFolder(part.Key, part.Value)).ToHashSet();
            string partsFolder = Path.Combine(Install.Root, "parts");
            if (Directory.Exists(partsFolder))
                foreach (string folder in Directory.EnumerateDirectories(partsFolder).SelectMany(Directory.EnumerateDirectories).ToList())
                    if (!parts.Contains(folder) && !IsOffered(folder))
                        Discard(folder);
            foreach (string partial in Directory.EnumerateDirectories(Path.Combine(Install.Root, "versions"), "*" + InstallLayout.PartialSuffix).ToList())
                if (!IsOffered(partial))
                    Discard(partial);
            foreach (string download in Directory.Exists(Install.DownloadsFolder) ? Directory.EnumerateFiles(Install.DownloadsFolder, "*", SearchOption.AllDirectories).ToList() : [])
                if (!offered.Any(unit => download.StartsWith(unit.WorkFolder + Path.DirectorySeparatorChar, StringComparison.Ordinal)))
                    File.Delete(download);
            if (Directory.Exists(Install.DownloadsFolder) && !Directory.EnumerateFiles(Install.DownloadsFolder, "*", SearchOption.AllDirectories).Any())
                Directory.Delete(Install.DownloadsFolder, recursive: true);
        }
        catch (Exception error) when (error is UpdateException or IOException or UnauthorizedAccessException)
        {
            // Another process is installing, or a file is in use: next time.
        }
    }

    async Task<UpdateIndex> FetchIndexAsync((UpdateIndex Index, byte[] Bytes, string? ETag)? last, CancellationToken cancellation)
    {
        var address = new Uri(m_Options.BaseAddress, $"{m_Options.Channel}/{m_Options.Platform}/index.json");
        UpdateIndex index;
        byte[]? bytes = null, signature = null;
        string? etag = null;
        if (await m_Downloader.FetchSmallAsync(address, kIndexLimit, last?.ETag, cancellation).ConfigureAwait(false) is { } fetched)
        {
            (bytes, etag) = fetched;
            (signature, _) = (await m_Downloader.FetchSmallAsync(new Uri(address.AbsoluteUri + ".sig"), kSignatureLimit, null, cancellation).ConfigureAwait(false))!.Value;
            IndexSignature.Verify(bytes, signature, m_Options.TrustedKeys);
            index = UpdateIndex.Parse(bytes);
        }
        else
        {
            index = last!.Value.Index;
        }
        if (index.Channel != m_Options.Channel || index.Platform != m_Options.Platform)
            throw new UpdateException(UpdateProblem.WrongIndex, $"the index is for {index.Channel} on {index.Platform}, not for {m_Options.Channel} on {m_Options.Platform}");
        long highest = m_Store.HighestSequence;
        if (index.Sequence < highest)
            throw new UpdateException(UpdateProblem.OlderIndex, $"the server offers index {index.Sequence}, and index {highest} was accepted before");
        if (index.ExpiresAt <= m_Clock.GetUtcNow())
            throw new UpdateException(UpdateProblem.ExpiredIndex, $"the server's index {index.Sequence} expired on {index.ExpiresAt.UtcDateTime:yyyy-MM-dd}");
        if (bytes is not null)
        {
            if (index.Sequence == highest && last is { } known && known.Index.Sequence == highest && !known.Bytes.AsSpan().SequenceEqual(bytes))
                throw new UpdateException(UpdateProblem.OlderIndex, $"the server offers another index {index.Sequence} than the one that was accepted before");
            Stored(() => m_Store.Save(index, bytes, signature!, etag));
        }
        return index;
    }

    CheckResult Compare(UpdateIndex index)
    {
        InstalledVersion? newest = Install.Newest();
        string target = TargetVersion(index, newest);
        IReadOnlyDictionary<string, string> parts = newest is null ? new Dictionary<string, string>() : Install.PartsOf(newest.Label);
        bool newParts = WantedParts(index, target, parts, []).Any(part => !parts.TryGetValue(part.Name, out string? label) || label != part.Label || !Install.HasPart(part.Name, label));
        if (newest?.Label != target || newParts)
            return new CheckResult(CheckOutcome.Available, null, $"{index.App.Label} (index {index.Sequence}) is available", index);
        if (target != index.App.Label)
            return new CheckResult(CheckOutcome.FailedHere, null, $"{index.App.Label} did not start on this computer", index);
        if (m_Options.RunningVersion.Length > 0 && m_Options.RunningVersion != newest.Label)
            return new CheckResult(CheckOutcome.RestartNeeded, null, $"{newest.Label} is installed and runs at the next start", index);
        return new CheckResult(CheckOutcome.UpToDate, null, $"{newest.Label} is current", index);
    }

    /// <summary>The application version to get to: the index's, unless it did not start on this computer.</summary>
    string TargetVersion(UpdateIndex index, InstalledVersion? newest) =>
        newest is not null && Install.HasFailed(index.App.Label) ? newest.Label : index.App.Label;

    static IEnumerable<IndexPart> WantedParts(UpdateIndex index, string target, IReadOnlyDictionary<string, string> installed, IReadOnlyCollection<string> extra) =>
        index.Parts.Values.Where(part => (part.Required || installed.ContainsKey(part.Name) || extra.Contains(part.Name)) && Labels.InRange(target, part.AppRange));

    /// <summary>The versions of a part on disk, the one in use first.</summary>
    List<(string Label, string Folder)> InstalledParts(string name, IReadOnlyDictionary<string, string> inUse)
    {
        string folder = Path.Combine(Install.Root, "parts", name);
        if (!Directory.Exists(folder))
            return [];
        inUse.TryGetValue(name, out string? current);
        return Directory.EnumerateDirectories(folder).Select(path => (Label: Path.GetFileName(path), Folder: path))
                        .Where(part => Labels.IsLabel(part.Label) && Install.HasPart(name, part.Label))
                        .OrderByDescending(part => part.Label == current).ThenByDescending(part => part.Label, Comparer<string>.Create(Labels.Compare)).ToList();
    }

    static void Complete(UpdatePlan plan, UnitPlan unit, string folder)
    {
        if (unit.Name == UnitPlan.AppName)
            InstallLayout.WriteParts(folder, plan.Parts);
        InstallLayout.WriteMarker(folder, unit.Label, plan.Index.Sequence);
    }

    /// <summary>The target version is on disk: it gets its parts and, when the index names it, becomes the newest (again).</summary>
    void Activate(UpdatePlan plan)
    {
        Install.SetParts(plan.TargetVersion, plan.Parts);
        if (plan.TargetVersion == plan.Index.App.Label && Install.Newest()?.Label != plan.TargetVersion)
            InstallLayout.WriteMarker(Install.VersionFolder(plan.TargetVersion), plan.TargetVersion, plan.Index.Sequence);
    }

    FileStream Lock()
    {
        try
        {
            Directory.CreateDirectory(Install.StateFolder);
            return new FileStream(Path.Combine(Install.StateFolder, "installing.lock"), FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None);
        }
        catch (IOException error) when (!FreeSpace.IsFull(error))
        {
            throw new UpdateException(UpdateProblem.Busy, "another process is installing updates", error);
        }
    }

    /// <summary>Deletes a folder, which stops being complete first.</summary>
    static void Discard(string folder)
    {
        try
        {
            if (!Directory.Exists(folder))
                return;
            File.Delete(Path.Combine(folder, InstallLayout.MarkerFile));
            Directory.Delete(folder, recursive: true);
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            // In use: next time.
        }
    }

    /// <summary>Keeps the check's answer when the index cannot be kept (a full disk): it is fetched again next time.</summary>
    static void Stored(Action save)
    {
        try
        {
            save();
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            throw new UpdateException(error is IOException full && FreeSpace.IsFull(full) ? UpdateProblem.DiskFull : UpdateProblem.Busy,
                                      $"the index could not be kept ({error.Message})", error);
        }
    }

    /// <summary>A full disk shows up as an <see cref="UpdateException"/> wherever it is met.</summary>
    static async Task<T> Guarded<T>(Func<Task<T>> work)
    {
        try
        {
            return await work().ConfigureAwait(false);
        }
        catch (IOException error) when (FreeSpace.IsFull(error))
        {
            throw new UpdateException(UpdateProblem.DiskFull, "the disk is full", error);
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            throw new UpdateException(UpdateProblem.Busy, $"a file could not be read or written ({error.Message})", error);
        }
    }
}
