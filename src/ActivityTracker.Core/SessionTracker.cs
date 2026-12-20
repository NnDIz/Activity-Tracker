namespace ActivityTracker.Core;

/// <summary>
/// Конечный автомат, превращающий события Windows (смена окна, опрос простоя, блокировка, сон)
/// в последовательность непересекающихся сегментов. Не зависит от Win32, поэтому полностью тестируется.
/// Смена только заголовка окна внутри одного процесса новый сегмент не создаёт.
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
        _lastAt = now;
        _started = true;
        _paused = false;
        _window = window;
        Apply(now);
    }

    public void Stop(DateTime now)
    {
        now = Norm(now);
        CloseAt(now);
        _started = false;
    }

    public void ForegroundChanged(WindowInfo? window, DateTime now)
    {
        now = Norm(now);
        _window = window;
        Apply(now);
    }

    /// <summary>Периодический опрос. <paramref name="idle"/> — время с последнего ввода (GetLastInputInfo).</summary>
    public void Tick(DateTime now, TimeSpan idle)
    {
        now = Norm(now);
        if (!_started || _paused) return;
        bool exceeded = idle >= _idleThreshold;
        if (exceeded == _idleExceeded) return;
        _idleExceeded = exceeded;
        // Простой начинается через порог после последнего ввода; возврат — в момент последнего ввода.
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
        _idleExceeded = false; // разблокировка — это ввод пользователя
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

    /// <summary>Пауза сбора из трея: открытый сегмент закрывается, пока пауза — ничего не пишется.</summary>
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

    /// <summary>Отдаёт накопленную часть открытого сегмента (для пакетной записи) и продолжает его.</summary>
    public void Flush(DateTime now)
    {
        now = Norm(now);
        if (!_open || now <= _segStart) return;
        _sink(new ActivitySegment(_segStart, now, _curState, _curProc, _curTitle));
        _segStart = now;
    }

    private DateTime Norm(DateTime at)
    {
        if (at < _lastAt) return _lastAt; // защита от перевода часов назад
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
        if (_open)
        {
            if (state == _curState && string.Equals(proc, _curProc, StringComparison.OrdinalIgnoreCase)) return;
            CloseAt(at);
        }
        _segStart = at < _segStart ? _segStart : at;
        _curState = state;
        _curProc = proc;
        _curTitle = state == ActivityState.Active ? _window?.Title : null;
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
