using System.Security.Cryptography;
using System.Text.Json;

namespace GameEngine.Updates;

/// <summary>A public key an application trusts indexes from: ECDSA on P-256.</summary>
/// <param name="Id">Its id: the first 16 hex digits of the SHA-256 of its SubjectPublicKeyInfo.</param>
/// <param name="SubjectPublicKeyInfo">The key itself, DER.</param>
public sealed record UpdateKey(string Id, byte[] SubjectPublicKeyInfo)
{
    /// <summary>Reads a public key in PEM form ("-----BEGIN PUBLIC KEY-----"), or its base64 alone.</summary>
    public static UpdateKey Parse(string text)
    {
        try
        {
            using ECDsa key = ECDsa.Create();
            if (text.Contains("-----BEGIN", StringComparison.Ordinal))
                key.ImportFromPem(text);
            else
                key.ImportSubjectPublicKeyInfo(Convert.FromBase64String(text.Trim()), out _);
            return Of(key);
        }
        catch (Exception error) when (error is CryptographicException or FormatException or ArgumentException)
        {
            throw new UpdateException(UpdateProblem.Malformed, $"the public key cannot be read ({error.Message})", error);
        }
    }

    /// <summary>The public half of <paramref name="key"/>.</summary>
    public static UpdateKey Of(ECDsa key)
    {
        if (key.KeySize != 256)
            throw new UpdateException(UpdateProblem.Malformed, "the key is not on P-256");
        byte[] info = key.ExportSubjectPublicKeyInfo();
        return new UpdateKey(Convert.ToHexStringLower(SHA256.HashData(info))[..16], info);
    }
}

/// <summary>
/// index.json.sig: {"algorithm": "ecdsa-p256-sha256", "keyId": ..., "signature": base64 of the DER signature} over the
/// exact bytes of index.json.
/// </summary>
public static class IndexSignature
{
    const string kAlgorithm = "ecdsa-p256-sha256";

    /// <summary>The contents of index.json.sig for <paramref name="index"/>.</summary>
    public static byte[] Sign(ReadOnlySpan<byte> index, ECDsa key)
    {
        byte[] signature = key.SignData(index, HashAlgorithmName.SHA256, DSASignatureFormat.Rfc3279DerSequence);
        return JsonSerializer.SerializeToUtf8Bytes(
            new { algorithm = kAlgorithm, keyId = UpdateKey.Of(key).Id, signature = Convert.ToBase64String(signature) },
            new JsonSerializerOptions { WriteIndented = true });
    }

    /// <summary>Throws unless <paramref name="signatureFile"/> is a signature of <paramref name="index"/> by one of
    /// <paramref name="trusted"/>.</summary>
    public static void Verify(ReadOnlySpan<byte> index, ReadOnlySpan<byte> signatureFile, IEnumerable<UpdateKey> trusted)
    {
        string keyId;
        byte[] signature;
        try
        {
            var reader = new Utf8JsonReader(signatureFile, new JsonReaderOptions { MaxDepth = 4 });
            using JsonDocument document = JsonDocument.ParseValue(ref reader);
            if (document.RootElement.GetProperty("algorithm").GetString() != kAlgorithm)
                throw new FormatException("unknown algorithm");
            keyId = document.RootElement.GetProperty("keyId").GetString() ?? "";
            signature = document.RootElement.GetProperty("signature").GetBytesFromBase64();
        }
        catch (Exception error) when (error is JsonException or KeyNotFoundException or InvalidOperationException or FormatException)
        {
            throw new UpdateException(UpdateProblem.BadSignature, $"the index's signature cannot be read ({error.Message})", error);
        }
        UpdateKey known = trusted.FirstOrDefault(key => key.Id == keyId)
                          ?? throw new UpdateException(UpdateProblem.UnknownKey, $"the index is signed with the key '{keyId}', which this application does not know");
        using ECDsa publicKey = ECDsa.Create();
        publicKey.ImportSubjectPublicKeyInfo(known.SubjectPublicKeyInfo, out _);
        bool valid;
        try
        {
            valid = publicKey.VerifyData(index, signature, HashAlgorithmName.SHA256, DSASignatureFormat.Rfc3279DerSequence);
        }
        catch (CryptographicException)
        {
            valid = false;
        }
        if (!valid)
            throw new UpdateException(UpdateProblem.BadSignature, "the index's signature is wrong: it was changed after it was signed");
    }
}
