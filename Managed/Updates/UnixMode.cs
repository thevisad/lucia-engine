namespace GameEngine.Updates;

/// <summary>File modes, which a release does not carry.</summary>
static class UnixMode
{
    const UnixFileMode kExecutable = UnixFileMode.UserRead | UnixFileMode.UserWrite | UnixFileMode.UserExecute | UnixFileMode.GroupRead
                                     | UnixFileMode.GroupExecute | UnixFileMode.OtherRead | UnixFileMode.OtherExecute;

    /// <summary>Makes <paramref name="file"/> executable when it is a program or a library: ELF, Mach-O or a script with
    /// "#!". Nothing on Windows.</summary>
    public static void MakeProgramsExecutable(string file)
    {
        if (OperatingSystem.IsWindows())
            return;
        Span<byte> head = stackalloc byte[4];
        int read;
        using (FileStream stream = File.OpenRead(file))
            read = stream.ReadAtLeast(head, head.Length, throwOnEndOfStream: false);
        ReadOnlySpan<byte> bytes = head[..read];
        if (bytes.StartsWith("#!"u8) || bytes.SequenceEqual("\u007FELF"u8) || bytes.SequenceEqual((ReadOnlySpan<byte>)[0xCF, 0xFA, 0xED, 0xFE])
            || bytes.SequenceEqual((ReadOnlySpan<byte>)[0xCA, 0xFE, 0xBA, 0xBE]))
            File.SetUnixFileMode(file, kExecutable);
    }
}
