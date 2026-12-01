using System.Collections.Concurrent;
using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text;

namespace GameEngine.UpdatesTests;

/// <summary>A request the server got.</summary>
sealed record Request(string Method, string Target, IReadOnlyDictionary<string, string> Headers);

/// <summary>A static web server on this computer (GET, ETag, Range), which can cut a download off, send a wrong byte, or
/// answer with an error.</summary>
sealed class TestServer : IDisposable
{
    readonly TcpListener m_Listener = new(IPAddress.Loopback, 0);
    readonly CancellationTokenSource m_Stop = new();
    readonly string m_Root;

    public TestServer(string root)
    {
        m_Root = root;
        m_Listener.Start();
        _ = Task.Run(AcceptAsync);
    }

    public Uri Address => new($"http://127.0.0.1:{((IPEndPoint)m_Listener.LocalEndpoint).Port}/updates/");

    public ConcurrentQueue<Request> Requests { get; } = new();

    /// <summary>By the end of a path: each response is cut off after the next number of bytes, until they run out.</summary>
    public ConcurrentDictionary<string, ConcurrentQueue<int>> CutAfter { get; } = new();

    /// <summary>By the end of a path: how many more responses get this byte of the file wrong.</summary>
    public ConcurrentDictionary<string, (long Offset, int Times)> WrongByte { get; } = new();

    /// <summary>By the end of a path: the status to answer with.</summary>
    public ConcurrentDictionary<string, int> Status { get; } = new();

    /// <summary>Whether a Range is honored.</summary>
    public bool Ranges { get; set; } = true;

    public int Count(string pathEnd) => Requests.Count(request => request.Target.EndsWith(pathEnd, StringComparison.Ordinal));

    public void Dispose()
    {
        m_Stop.Cancel();
        m_Listener.Stop();
    }

    async Task AcceptAsync()
    {
        try
        {
            while (!m_Stop.IsCancellationRequested)
            {
                TcpClient client = await m_Listener.AcceptTcpClientAsync(m_Stop.Token);
                _ = Task.Run(() => ServeAsync(client));
            }
        }
        catch (Exception error) when (error is OperationCanceledException or SocketException or ObjectDisposedException)
        {
        }
    }

    async Task ServeAsync(TcpClient client)
    {
        using (client)
        {
            try
            {
                NetworkStream stream = client.GetStream();
                using var reader = new StreamReader(stream, Encoding.ASCII, leaveOpen: true);
                string[] first = (await reader.ReadLineAsync() ?? "").Split(' ');
                var headers = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
                while (await reader.ReadLineAsync() is { Length: > 0 } line)
                    headers[line[..line.IndexOf(':')].Trim()] = line[(line.IndexOf(':') + 1)..].Trim();
                if (first.Length < 2)
                    return;
                var request = new Request(first[0], first[1], headers);
                Requests.Enqueue(request);
                await AnswerAsync(stream, request);
            }
            catch (Exception error) when (error is IOException or SocketException)
            {
            }
        }
    }

    async Task AnswerAsync(NetworkStream stream, Request request)
    {
        string path = Uri.UnescapeDataString(request.Target.Split('?')[0]);
        string file = Path.Combine(m_Root, path.TrimStart('/'));
        if (Find(Status, path) is int status)
        {
            await SendAsync(stream, $"HTTP/1.1 {status} No\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
            return;
        }
        if (!File.Exists(file))
        {
            await SendAsync(stream, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
            return;
        }
        byte[] bytes = await File.ReadAllBytesAsync(file);
        string etag = $"\"{Convert.ToHexString(SHA256.HashData(bytes))[..16]}\"";
        if (request.Headers.TryGetValue("If-None-Match", out string? known) && known == etag)
        {
            await SendAsync(stream, $"HTTP/1.1 304 Not Modified\r\nETag: {etag}\r\nConnection: close\r\n\r\n");
            return;
        }
        long from = 0;
        bool partial = Ranges && request.Headers.TryGetValue("Range", out string? range) && long.TryParse(range["bytes=".Length..].TrimEnd('-'), out from);
        if (!partial)
            from = 0;
        string wrong = WrongByte.Keys.FirstOrDefault(end => path.EndsWith(end, StringComparison.Ordinal)) ?? "";
        if (wrong.Length > 0 && WrongByte[wrong] is { Times: > 0 } damage && damage.Offset >= from)
        {
            bytes[damage.Offset] ^= 0x55;
            WrongByte[wrong] = damage with { Times = damage.Times - 1 };
        }
        string head = partial
                          ? $"HTTP/1.1 206 Partial Content\r\nContent-Range: bytes {from}-{bytes.Length - 1}/{bytes.Length}\r\n"
                          : "HTTP/1.1 200 OK\r\n";
        await SendAsync(stream, $"{head}Content-Length: {bytes.Length - from}\r\nETag: {etag}\r\nConnection: close\r\n\r\n");
        int length = (int)(bytes.Length - from);
        if (CutAfter.FirstOrDefault(entry => path.EndsWith(entry.Key, StringComparison.Ordinal)).Value is { } cuts && cuts.TryDequeue(out int cut))
            length = Math.Min(length, cut);
        await stream.WriteAsync(bytes.AsMemory((int)from, length));
        await stream.FlushAsync();
    }

    static object? Find(ConcurrentDictionary<string, int> map, string path) =>
        map.Where(entry => path.EndsWith(entry.Key, StringComparison.Ordinal)).Select(entry => (object)entry.Value).FirstOrDefault();

    static async Task SendAsync(NetworkStream stream, string text) => await stream.WriteAsync(Encoding.ASCII.GetBytes(text));
}
