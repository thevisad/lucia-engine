namespace GameEngine.Updates;

/// <summary>Why an update could not be checked, taken or installed.</summary>
public enum UpdateProblem
{
    /// <summary>The server could not be reached, or the connection broke. Trying again later continues.</summary>
    Network,

    /// <summary>The index's signature does not match its bytes.</summary>
    BadSignature,

    /// <summary>The index is signed with a key this application does not know.</summary>
    UnknownKey,

    /// <summary>The server offers an index older than one this computer has already accepted.</summary>
    OlderIndex,

    /// <summary>The index is past its expiry date: the server may be holding back newer ones.</summary>
    ExpiredIndex,

    /// <summary>The index is for another channel or platform.</summary>
    WrongIndex,

    /// <summary>The index or another file of the release cannot be read.</summary>
    Malformed,

    /// <summary>This application is older than the oldest that can take the index.</summary>
    ApplicationTooOld,

    /// <summary>A file does not match what the signed index says it must be.</summary>
    Damaged,

    /// <summary>A path in the release leaves its folder.</summary>
    UnsafePath,

    /// <summary>There is not enough free space.</summary>
    DiskFull,

    /// <summary>Another process is installing updates into the same folder.</summary>
    Busy,
}

/// <summary>An update step failed. Nothing that was installed before has changed.</summary>
public sealed class UpdateException : Exception
{
    /// <summary>Creates the exception.</summary>
    public UpdateException(UpdateProblem problem, string message, Exception? inner = null)
        : base(message, inner) => Problem = problem;

    /// <summary>What went wrong.</summary>
    public UpdateProblem Problem { get; }
}
