namespace ActivityTracker.Core;

/// <summary>
/// Конечный автомат, превращающий события Windows в непересекающиеся сегменты.
/// Время передаётся адаптером; Windows-слой должен измерять интервалы монотонными часами
/// (Stopwatch), а DateTime использовать только как календарную привязку.
/// </summary>
public sealed class SessionTracker
{
    private readonly Action<ActivitySegment> _sink;
    private readonly TimeSpan _idleThreshold;

    private bool _started, _paused, _locked, _suspended, _idleExceeded, _open;
    private WindowInfo? _window;
    private DateTime _segStart, _lastAt;
    private ActivityState _curState;
    private string? _curProc, _curTitle;

    public SessionTracker(TimeSpan idleThreshold, Action<ActivitySegment> sink)
    {
        if (idleThreshold <= TimeSpan.Zero) throw new ArgumentOutOfRangeException(nameof(idleThreshold));
        _idleThreshold = idleThreshold;
        _sink = sink ?? throw new ArgumentNullException(nameof(sink));
    }

    public bool IsPaused => _paused;

    public void Start(DateTime now, WindowInfo? window)
    {
        // Start is deliberately idempotent as a lifecycle boundary: close any old segment
        // and reset every transient flag so a previous lock/sleep/idle state cannot leak.
        if (_started) CloseAt(Norm(now));
        else if (_open) CloseAt(now);

        _started = false;
        _paused = false;
        _locked = false;
        _suspended = false;
        _idleExceeded = false;
        _open = false;
        _curProc = null;
        _curTitle = null;
        _window = window;
        _lastAt = now;
        _segStart = now;
        _started = true;
        Apply(now);
    }

    public void Stop(DateTime now)
    {
        now = Norm(now);
        CloseAt(now);
        _started = false;
        _paused = false;
    }

    public void ForegroundChanged(WindowInfo? window, DateTime now)
    {
        now = Norm(now);
        _window = window;
        Apply(now);
    }

    /// <summary>Периодический опрос. idle — время с последнего ввода.</summary>
    public void Tick(DateTime now, TimeSpan idle)
    {
        if (idle < TimeSpan.Zero) idle = TimeSpan.Zero;
        now = Norm(now);
        if (!_started || _paused) return;
        bool exceeded = idle >= _idleThreshold;
        if (exceeded == _idleExceeded) return;
        _idleExceeded = exceeded;
        var at = exceeded ? now - idle + _idleThreshold : now - idle;
        if (_open && at < _segStart) at = _segStart;
        if (at > now) at = now;
        Apply(at);
    }

    public void Locked(DateTime now) { now = Norm(now); _locked = true; Apply(now); }

    public void Unlocked(DateTime now)
    {
        now = Norm(now);
        _locked = false;
        _idleExceeded = false;
        Apply(now);
    }

    public void Suspending(DateTime now) { now = Norm(now); _suspended = true; Apply(now); }

    public void Resumed(DateTime now)
    {
        now = Norm(now);
        _suspended = false;
        _idleExceeded = false;
        Apply(now);
    }

    public void Pause(DateTime now)
    {
        now = Norm(now);
        CloseAt(now);
        _paused = true;
    }

    public void ResumeTracking(DateTime now)
    {
        now = Norm(now);
        if (!_started) return;
        _paused = false;
        _idleExceeded = false;
        Apply(now);
    }

    public void Flush(DateTime now)
    {
        now = Norm(now);
        if (!_open || now <= _segStart) return;
        _sink(new ActivitySegment(_segStart, now, _curState, _curProc, _curTitle));
        _segStart = now;
    }

    private DateTime Norm(DateTime at)
    {
        if (at < _lastAt) return _lastAt;
        _lastAt = at;
        return at;
    }

    private ActivityState Compute() =>
        _suspended ? ActivityState.Sleep :
        _locked ? ActivityState.Locked :
        _idleExceeded ? ActivityState.Idle : ActivityState.Active;

    private void Apply(DateTime at)
    {
        if (!_started || _paused) return;
        var state = Compute();
        var proc = state == ActivityState.Active ? _window?.ProcessName : null;
        var title = state == ActivityState.Active ? _window?.Title : null;
        if (_open)
        {
            bool sameStateAndProcess = state == _curState &&
                string.Equals(proc, _curProc, StringComparison.OrdinalIgnoreCase);
            bool sameTitle = string.Equals(title, _curTitle, StringComparison.Ordinal);
            if (sameStateAndProcess && sameTitle) return;
            CloseAt(at);
        }
        _segStart = at < _segStart ? _segStart : at;
        _curState = state;
        _curProc = proc;
        _curTitle = title;
        _open = true;
    }

    private void CloseAt(DateTime at)
    {
        if (!_open) return;
        if (at < _segStart) at = _segStart;
        if (at > _segStart) _sink(new ActivitySegment(_segStart, at, _curState, _curProc, _curTitle));
        _segStart = at;
        _open = false;
    }
}