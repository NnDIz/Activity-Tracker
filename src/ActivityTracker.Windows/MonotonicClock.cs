using System.Diagnostics;

namespace ActivityTracker.Windows;

/// <summary>
/// Converts Stopwatch's monotonic elapsed time into UTC timestamps.
/// Wall-clock adjustments cannot make a running session go backwards or jump forward.
/// </summary>
public sealed class MonotonicClock
{
    private readonly long _originTimestamp = Stopwatch.GetTimestamp();
    private readonly DateTime _originUtc = DateTime.UtcNow;

    public DateTime UtcNow => DateTime.SpecifyKind(
        _originUtc + Stopwatch.GetElapsedTime(_originTimestamp, Stopwatch.GetTimestamp()),
        DateTimeKind.Utc);
}