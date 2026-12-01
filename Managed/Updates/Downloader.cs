using System.Net;
using System.Net.Http.Headers;
using System.Security.Cryptography;

namespace GameEngine.Updates;

/// <summary>
/// Plain GET requests that carry nothing about the user or the computer: no cookies, no agent name, no query. A file's
/// download continues where it stopped (HTTP Range), and is checked before it is used.
/// </summary>
sealed class Downloader : IDisposable
{
    const int kTriesWithoutProgress = 4;
    const int kBufferSize = 1 << 17;

    readonly HttpClient m_Http;
    readonly UpdateOptions m_Options;

    public Downloader(UpdateOptions options, HttpMessageHandler? handler)
    {
        m_Options = options;
        m_Http = new HttpClient(handler ?? new SocketsHttpHandler { UseCookies = false, MaxAutomaticRedirections = 5, ConnectTimeout = TimeSpan.FromSeconds(30) })
        {
            Timeout = Timeout.InfiniteTimeSpan,
        };
    }

    public void Dispose() => m_Http.Dispose();

    /// <summary>A small file, or null when the server says it has not changed since <paramref name="etag"/>.</summary>
    public async Task<(byte[] Bytes, string? ETag)?> FetchSmallAsync(Uri address, int limit, string? etag, CancellationToken cancellation)
    {
        try
        {
            using var request = new HttpRequestMessage(HttpMethod.Get, address);
            if (etag is not null)
                request.Headers.TryAddWithoutValidation("If-None-Match", etag);
            using CancellationTokenSource stall = Stall(cancellation);
            using HttpResponseMessage response = await m_Http.SendAsync(request, HttpCompletionOption.ResponseHeadersRead, stall.Token).ConfigureAwait(false);
            if (etag is not null && response.StatusCode == HttpStatusCode.NotModified)
                return null;
            Require(response, address);
            await using Stream body = await response.Content.ReadAsStreamAsync(stall.Token).ConfigureAwait(false);
            using var bytes = new MemoryStream();
            var buffer = new byte[kBufferSize];
            int read;
            while ((read = await body.ReadAsync(buffer, stall.Token).ConfigureAwait(false)) > 0)
            {
                stall.CancelAfter(m_Options.StallTimeout);
                bytes.Write(buffer, 0, read);
                if (bytes.Length > limit)
                    throw new UpdateException(UpdateProblem.Malformed, $"{address.AbsolutePath} is larger than {limit} bytes");
            }
            if (response.Content.Headers.ContentLength is { } length && length != bytes.Length)
                throw new UpdateException(UpdateProblem.Network, $"{address.AbsolutePath} was cut off");
            return (bytes.ToArray(), response.Headers.TryGetValues("ETag", out IEnumerable<string>? tags) ? tags.FirstOrDefault() : null);
        }
        catch (Exception error) when (IsNetwork(error, cancellation))
        {
            throw new UpdateException(UpdateProblem.Network, $"{address.Host} could not be reached ({error.Message})", error);
        }
    }

    /// <summary>Fetches a file of a known size and SHA-256 to <paramref name="destination"/>. A file already there and right
    /// is kept, and a part of one is continued.</summary>
    public async Task FetchAsync(Uri address, string destination, long size, string sha256, Action<long> progress, CancellationToken cancellation)
    {
        if (File.Exists(destination) && new FileInfo(destination).Length == size && FileHash.Matches(destination, sha256))
        {
            progress(size);
            return;
        }
        Directory.CreateDirectory(Path.GetDirectoryName(destination)!);
        string part = destination + ".part";
        for (int damaged = 0;; damaged++)
        {
            long have = File.Exists(part) ? new FileInfo(part).Length : 0;
            if (have > size)
            {
                File.Delete(part);
                have = 0;
            }
            progress(have);
            await using (var file = new FileStream(part, FileMode.OpenOrCreate, FileAccess.Write, FileShare.None, kBufferSize))
                await AppendAsync(address, file, size, progress, null, cancellation).ConfigureAwait(false);
            if (FileHash.Matches(part, sha256))
                break;
            // The bytes kept from an earlier run may be the wrong ones: start over once.
            File.Delete(part);
            progress(-size);
            if (damaged == 1)
                throw new UpdateException(UpdateProblem.Damaged, $"{address.AbsolutePath} came down damaged (its SHA-256 is wrong)");
        }
        File.Move(part, destination, overwrite: true);
    }

    /// <summary>Fetches a file published whole. Each chunk is checked as it arrives, a chunk that is wrong is asked for
    /// again, and a download cut off continues from its last good chunk.</summary>
    public async Task FetchWholeAsync(Uri address, string destination, WholeFile whole, Action<long> progress, CancellationToken cancellation)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(destination)!);
        string part = destination + ".part";
        await using (var file = new FileStream(part, FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None, kBufferSize))
        {
            long good = await GoodChunksAsync(file, whole, cancellation).ConfigureAwait(false);
            file.SetLength(good);
            file.Position = good;
            progress(good);
            var check = new ChunkCheck(whole, (int)(good / whole.ChunkSize));
            if (whole.Size > 0)
                await AppendAsync(address, file, whole.Size, progress, check, cancellation).ConfigureAwait(false);
            file.Flush(flushToDisk: true);
        }
        if (!FileHash.Matches(part, whole.Sha256))
        {
            File.Delete(part);
            progress(-whole.Size);
            throw new UpdateException(UpdateProblem.Damaged, $"{address.AbsolutePath} came down damaged (its SHA-256 is wrong)");
        }
        File.Move(part, destination, overwrite: true);
    }

    /// <summary>How many bytes of <paramref name="file"/> are whole chunks with the right hash.</summary>
    static async Task<long> GoodChunksAsync(FileStream file, WholeFile whole, CancellationToken cancellation)
    {
        file.Position = 0;
        var buffer = new byte[whole.ChunkSize];
        long good = 0;
        foreach (string expected in whole.Chunks)
        {
            int length = (int)Math.Min(whole.ChunkSize, whole.Size - good);
            if (file.Length < good + length)
                break;
            await file.ReadExactlyAsync(buffer.AsMemory(0, length), cancellation).ConfigureAwait(false);
            if (!FileHash.Equal(FileHash.Of(buffer.AsSpan(0, length)), expected))
                break;
            good += length;
        }
        return good;
    }

    /// <summary>Appends to <paramref name="file"/> until it has <paramref name="size"/> bytes, over as many requests as it
    /// takes while any of them makes progress.</summary>
    async Task AppendAsync(Uri address, FileStream file, long size, Action<long> progress, ChunkCheck? check, CancellationToken cancellation)
    {
        file.Seek(0, SeekOrigin.End);
        int tries = 0;
        while (file.Length < size)
        {
            long from = file.Length;
            try
            {
                await AppendOnceAsync(address, file, size, progress, check, cancellation).ConfigureAwait(false);
            }
            catch (Exception error) when (IsNetwork(error, cancellation) || error is UpdateException { Problem: UpdateProblem.Network })
            {
                if (file.Length > from)
                    tries = 0;
                if (++tries >= kTriesWithoutProgress)
                    throw error as UpdateException ?? new UpdateException(UpdateProblem.Network, $"the download of {address.AbsolutePath} broke off ({error.Message})", error);
                await Task.Delay(m_Options.RetryDelay * (1 << (tries - 1)), cancellation).ConfigureAwait(false);
            }
        }
    }

    async Task AppendOnceAsync(Uri address, FileStream file, long size, Action<long> progress, ChunkCheck? check, CancellationToken cancellation)
    {
        long from = file.Length;
        using var request = new HttpRequestMessage(HttpMethod.Get, address);
        if (from > 0)
            request.Headers.Range = new RangeHeaderValue(from, null);
        using CancellationTokenSource stall = Stall(cancellation);
        using HttpResponseMessage response = await m_Http.SendAsync(request, HttpCompletionOption.ResponseHeadersRead, stall.Token).ConfigureAwait(false);
        Require(response, address);
        if (from > 0 && response.StatusCode == HttpStatusCode.OK)
        {
            // The server does not do ranges: from the start.
            file.SetLength(0);
            progress(-from);
            check?.Restart();
        }
        else if (from > 0 && response.Content.Headers.ContentRange?.From != from)
        {
            throw new UpdateException(UpdateProblem.Network, $"the server sent another range of {address.AbsolutePath}");
        }
        await using Stream body = await response.Content.ReadAsStreamAsync(stall.Token).ConfigureAwait(false);
        var buffer = new byte[kBufferSize];
        while (file.Length < size)
        {
            int wanted = (int)Math.Min(buffer.Length, size - file.Length);
            int read = await body.ReadAsync(buffer.AsMemory(0, wanted), stall.Token).ConfigureAwait(false);
            if (read == 0)
                throw new UpdateException(UpdateProblem.Network, $"the download of {address.AbsolutePath} was cut off");
            stall.CancelAfter(m_Options.StallTimeout);
            await file.WriteAsync(buffer.AsMemory(0, read), cancellation).ConfigureAwait(false);
            progress(read);
            if (check is not null && check.Add(buffer.AsSpan(0, read)) is long good and >= 0)
            {
                // The last chunk is wrong: drop it and ask for it again.
                progress(good - file.Length);
                file.SetLength(good);
                file.Position = good;
                if (check.TooManyDamaged)
                    throw new UpdateException(UpdateProblem.Damaged, $"{address.AbsolutePath} keeps coming down damaged (a chunk's SHA-256 is wrong)");
                return;
            }
        }
        await file.FlushAsync(cancellation).ConfigureAwait(false);
    }

    CancellationTokenSource Stall(CancellationToken cancellation)
    {
        var stall = CancellationTokenSource.CreateLinkedTokenSource(cancellation);
        stall.CancelAfter(m_Options.StallTimeout);
        return stall;
    }

    static void Require(HttpResponseMessage response, Uri address)
    {
        if (response.StatusCode is not (HttpStatusCode.OK or HttpStatusCode.PartialContent))
            throw new UpdateException(UpdateProblem.Network, $"{address.AbsolutePath}: the server answered {(int)response.StatusCode}");
    }

    /// <summary>A broken connection or a stall, but not a cancellation by the caller nor a full disk.</summary>
    static bool IsNetwork(Exception error, CancellationToken cancellation) =>
        error is HttpRequestException or HttpIOException || error is OperationCanceledException && !cancellation.IsCancellationRequested
        || error is IOException { InnerException: System.Net.Sockets.SocketException };

    /// <summary>The chunks of a download as they arrive.</summary>
    sealed class ChunkCheck(WholeFile whole, int next)
    {
        const int kDamagedLimit = 3;

        readonly IncrementalHash m_Hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        int m_Next = next;
        long m_InChunk;
        int m_Damaged;

        public bool TooManyDamaged => m_Damaged >= kDamagedLimit;

        public void Restart()
        {
            m_Hash.GetHashAndReset();
            m_Next = 0;
            m_InChunk = 0;
        }

        /// <summary>Takes the next bytes. -1 while all is well, else the length that is good before a wrong chunk.</summary>
        public long Add(ReadOnlySpan<byte> bytes)
        {
            while (bytes.Length > 0)
            {
                long start = (long)m_Next * whole.ChunkSize;
                long length = Math.Min(whole.ChunkSize, whole.Size - start);
                int take = (int)Math.Min(bytes.Length, length - m_InChunk);
                m_Hash.AppendData(bytes[..take]);
                m_InChunk += take;
                bytes = bytes[take..];
                if (m_InChunk < length)
                    break;
                m_InChunk = 0;
                if (!FileHash.Equal(Convert.ToHexStringLower(m_Hash.GetHashAndReset()), whole.Chunks[m_Next]))
                {
                    m_Damaged++;
                    return start;
                }
                m_Next++;
            }
            return -1;
        }
    }
}
