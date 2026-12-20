namespace ActivityTracker.Core;

/// <summary>Состояние компьютера: активное использование, простой, блокировка, сон.</summary>
public enum ActivityState { Active, Idle, Locked, Sleep }

public sealed record WindowInfo(string ProcessName, string Title);

/// <summary>Непрерывный отрезок времени в одном состоянии (и, для Active, в одном приложении).</summary>
public sealed record ActivitySegment(DateTime Start, DateTime End, ActivityState State, string? ProcessName, string? Title)
{
    public TimeSpan Duration => End - Start;
}
