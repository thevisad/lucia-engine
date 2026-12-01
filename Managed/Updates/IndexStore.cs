using System.Globalization;

namespace GameEngine.Updates;

/// <summary>The last index that was accepted, its signature and ETag, and the highest sequence ever accepted.</summary>
sealed class IndexStore(InstallLayout install)
{
    string IndexFile => Path.Combine(install.StateFolder, "index.json");
    string SignatureFile => IndexFile + ".sig";
    string ETagFile => Path.Combine(install.StateFolder, "index.etag");
    string SequenceFile => Path.Combine(install.StateFolder, "sequence.txt");

    /// <summary>The highest sequence accepted: kept on its own, so it outlives the keys the index was signed with.</summary>
    public long HighestSequence
    {
        get
        {
            try
            {
                return File.Exists(SequenceFile) && long.TryParse(File.ReadAllText(SequenceFile).Trim(), NumberStyles.None, CultureInfo.InvariantCulture, out long sequence)
                           ? sequence
                           : 0;
            }
            catch (IOException)
            {
                return 0;
            }
        }
    }

    /// <summary>The last good index, or null when there is none or it is not signed with a known key.</summary>
    public (UpdateIndex Index, byte[] Bytes, string? ETag)? Load(IReadOnlyList<UpdateKey> trusted)
    {
        try
        {
            if (!File.Exists(IndexFile) || !File.Exists(SignatureFile))
                return null;
            byte[] bytes = File.ReadAllBytes(IndexFile);
            IndexSignature.Verify(bytes, File.ReadAllBytes(SignatureFile), trusted);
            string? etag = File.Exists(ETagFile) ? File.ReadAllText(ETagFile).Trim() : null;
            return (UpdateIndex.Parse(bytes), bytes, string.IsNullOrEmpty(etag) ? null : etag);
        }
        catch (Exception error) when (error is UpdateException or IOException)
        {
            return null;
        }
    }

    public void Save(UpdateIndex index, byte[] bytes, byte[] signature, string? etag)
    {
        Directory.CreateDirectory(install.StateFolder);
        // The ETag goes first and comes back last: without it the next check fetches the index again.
        File.Delete(ETagFile);
        AtomicFile.Write(SequenceFile, Math.Max(index.Sequence, HighestSequence).ToString(CultureInfo.InvariantCulture));
        AtomicFile.Write(SignatureFile, signature);
        AtomicFile.Write(IndexFile, bytes);
        if (etag is not null)
            AtomicFile.Write(ETagFile, etag);
    }
}
