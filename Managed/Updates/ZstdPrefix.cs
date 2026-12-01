using ZstdSharp.Unsafe;
using static ZstdSharp.Unsafe.Methods;

namespace GameEngine.Updates;

/// <summary>zstd frames whose prefix is the bytes of other files (zstd's --patch-from): how patch format 2 stores a file.</summary>
static unsafe class ZstdPrefix
{
    const int kMaxWindowLog = 31;

    /// <summary>The references of one file are held in memory together.</summary>
    const long kReferenceLimit = 1L << 30;

    /// <summary>Decompresses <paramref name="frame"/> with the prefix it was made with into exactly <paramref name="size"/> bytes.</summary>
    public static byte[] Decompress(ReadOnlySpan<byte> frame, ReadOnlySpan<byte> prefix, long size)
    {
        if (size < 0 || size > Array.MaxLength)
            throw new UpdateException(UpdateProblem.Malformed, $"a file of {size} bytes cannot be patched in memory");
        ZSTD_DCtx_s* context = ZSTD_createDCtx();
        try
        {
            Check(ZSTD_DCtx_setParameter(context, ZSTD_dParameter.ZSTD_d_windowLogMax, kMaxWindowLog), "window");
            var data = new byte[size];
            fixed (byte* p = prefix)
            fixed (byte* f = frame)
            fixed (byte* o = data)
            {
                if (prefix.Length > 0)
                    Check(ZSTD_DCtx_refPrefix_advanced(context, p, (nuint)prefix.Length, ZSTD_dictContentType_e.ZSTD_dct_rawContent), "prefix");
                nuint written = ZSTD_decompressDCtx(context, o, (nuint)data.Length, f, (nuint)frame.Length);
                Check(written, "decompress");
                if ((long)written != size)
                    throw new UpdateException(UpdateProblem.Damaged, $"a zstd frame gave {written} bytes, {size} expected");
                return data;
            }
        }
        finally
        {
            ZSTD_freeDCtx(context);
        }
    }

    /// <summary>The references' bytes, one after the other: the prefix of a frame.</summary>
    public static byte[] ReadPrefix(string root, IReadOnlyList<string> references)
    {
        if (references.Count == 0)
            return [];
        long total = references.Sum(reference => new FileInfo(SafePath.Combine(root, reference)).Length);
        if (total > kReferenceLimit)
            throw new UpdateException(UpdateProblem.Malformed, $"the references of a patched file are {total} bytes (more than {kReferenceLimit})");
        var bytes = new byte[total];
        int at = 0;
        foreach (string reference in references)
        {
            using FileStream stream = File.OpenRead(SafePath.Combine(root, reference));
            int read;
            while ((read = stream.Read(bytes, at, bytes.Length - at)) > 0)
                at += read;
        }
        if (at != total)
            throw new IOException("a reference file changed while it was read");
        return bytes;
    }

    static void Check(nuint code, string what)
    {
        if (ZSTD_isError(code))
            throw new UpdateException(UpdateProblem.Damaged, $"zstd {what}: {ZSTD_getErrorName(code)}");
    }
}
