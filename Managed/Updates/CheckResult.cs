namespace GameEngine.Updates;

/// <summary>What a check found.</summary>
public enum CheckOutcome
{
    /// <summary>Everything is current.</summary>
    UpToDate,

    /// <summary>There is something to install (<see cref="UpdateClient.PlanAsync"/> says what and how big).</summary>
    Available,

    /// <summary>The newest version is installed and runs at the next start.</summary>
    RestartNeeded,

    /// <summary>The offered version did not start on this computer, so it is not offered again.</summary>
    FailedHere,

    /// <summary>The server could not be reached.</summary>
    Unreachable,

    /// <summary>What the server offers is not taken. <see cref="CheckResult.Problem"/> says why.</summary>
    Refused,
}

/// <summary>The result of a check.</summary>
/// <param name="Outcome">What it found.</param>
/// <param name="Problem">Why, when the server could not be reached or its index was refused.</param>
/// <param name="Message">What happened, for a log.</param>
/// <param name="Index">The index that counts: the new one, or the last good one when a new one was refused.</param>
public sealed record CheckResult(CheckOutcome Outcome, UpdateProblem? Problem, string Message, UpdateIndex? Index);
