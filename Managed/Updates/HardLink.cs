using System.Runtime.InteropServices;

namespace GameEngine.Updates;

/// <summary>A second name for a file on the same disk.</summary>
static partial class HardLink
{
    /// <summary>Whether <paramref name="link"/> now names the file <paramref name="existing"/>. False on another disk, or
    /// where the file system has no hard links.</summary>
    public static bool TryCreate(string existing, string link)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(link)!);
        return OperatingSystem.IsWindows() ? CreateHardLinkW(link, existing, 0) : Link(existing, link) == 0;
    }

    [LibraryImport("libc", EntryPoint = "link", StringMarshalling = StringMarshalling.Utf8)]
    private static partial int Link(string existing, string link);

    [LibraryImport("kernel32", StringMarshalling = StringMarshalling.Utf16)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static partial bool CreateHardLinkW(string link, string existing, nint security);
}
