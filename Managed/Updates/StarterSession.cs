using System.Diagnostics;

namespace GameEngine.Updates;

/// <summary>
/// The application's side of the starter (Apps/Starter) that started it: which version this is, that it started well, and
/// starting again. The starter hands these over in the environment.
/// </summary>
public sealed class StarterSession
{
    /// <summary>The variable that holds the install folder.</summary>
    public const string InstallVariable = "GE_STARTER_INSTALL";

    /// <summary>The variable that holds the running version's label.</summary>
    public const string VersionVariable = "GE_STARTER_VERSION";

    /// <summary>The variable that holds the starter's path.</summary>
    public const string ProgramVariable = "GE_STARTER_PROGRAM";

    readonly string m_Program;

    StarterSession(string install, string version, string program)
    {
        Install = new InstallLayout(install);
        Version = version;
        m_Program = program;
    }

    /// <summary>The install.</summary>
    public InstallLayout Install { get; }

    /// <summary>The running version's label.</summary>
    public string Version { get; }

    /// <summary>This process's starter session, or null when a starter did not start it.</summary>
    public static StarterSession? FromEnvironment()
    {
        string install = Environment.GetEnvironmentVariable(InstallVariable) ?? "";
        string version = Environment.GetEnvironmentVariable(VersionVariable) ?? "";
        string program = Environment.GetEnvironmentVariable(ProgramVariable) ?? "";
        return install.Length > 0 && Labels.IsLabel(version) ? new StarterSession(install, version, program) : null;
    }

    /// <summary>Says that this version started well. Until it does, the starter waits, and goes back to the version before
    /// it when this one ends or hangs.</summary>
    public void Confirm() => Install.Confirm(Version);

    /// <summary>Replaces the installed starter by the one that came with this version, when they differ and no newer version
    /// is installed: a version that is gone back to does not bring its older starter. True when it was replaced.</summary>
    /// <param name="shipped">The starter in the version's folder, as a relative path.</param>
    public bool UpdateStarter(string shipped)
    {
        string source = SafePath.Combine(Install.VersionFolder(Version), shipped);
        try
        {
            if (Install.Versions().FirstOrDefault()?.Label != Version || !File.Exists(source) || !File.Exists(m_Program) || FileHash.Matches(source, FileHash.OfFile(m_Program)))
                return false;
            string next = m_Program + ".new", before = m_Program + ".old";
            File.Copy(source, next, overwrite: true);
            UnixMode.MakeProgramsExecutable(next);
            // Windows renames a program that runs, and does not replace it.
            File.Delete(before);
            if (OperatingSystem.IsWindows())
                File.Move(m_Program, before);
            File.Move(next, m_Program, overwrite: true);
            return true;
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            return false;
        }
    }

    /// <summary>Starts the newest version once this process has ended. False when the starter is not there.</summary>
    public bool StartAgain()
    {
        if (!File.Exists(m_Program))
            return false;
        var start = new ProcessStartInfo(m_Program) { UseShellExecute = false, WorkingDirectory = Install.Root };
        start.ArgumentList.Add("--after");
        start.ArgumentList.Add(Environment.ProcessId.ToString(System.Globalization.CultureInfo.InvariantCulture));
        foreach (string name in new[] { InstallVariable, VersionVariable, ProgramVariable })
            start.Environment.Remove(name);
        using Process? process = Process.Start(start);
        return process is not null;
    }
}
