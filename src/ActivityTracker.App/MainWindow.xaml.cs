using System.Windows;
using System.Windows.Media;
using System.Windows.Threading;
using System.Windows.Interop;
using ActivityTracker.Core;
using ActivityTracker.Data;
using ActivityTracker.Windows;

namespace ActivityTracker.App;

public partial class MainWindow : Window
{
    private readonly SqliteActivityStore _store = new(SqliteActivityStore.DefaultDatabasePath);
    private readonly List<ActivitySegment> _pending = [];
    private readonly SemaphoreSlim _saveGate = new(1, 1);
    private readonly DispatcherTimer _timer = new() { Interval = TimeSpan.FromSeconds(2) };
    private readonly MonotonicClock _clock = new();
    private SessionTracker? _tracker;
    private WindowsSessionNotifications? _sessionNotifications;
    private WindowInfo? _lastWindow;
    private DateTime _lastSaveUtc;
    private bool _storeWindowTitles;
    private bool _isPaused;
    private bool _isTicking;
    private bool _isClosing;
    private bool _allowClose;

    public MainWindow()
    {
        InitializeComponent();
        DateText.Text = DateTime.Now.ToString("dddd, dd MMMM yyyy").ToUpperInvariant();
        _timer.Tick += Timer_Tick;
        SourceInitialized += Window_SourceInitialized;
    }

    private void Window_SourceInitialized(object? sender, EventArgs e)
    {
        var handle = new WindowInteropHelper(this).Handle;
        _sessionNotifications = new WindowsSessionNotifications(handle, () => _clock.UtcNow,
            OnSessionLocked, OnSessionUnlocked, OnSystemSuspending, OnSystemResumed);
    }

    private async void Window_Loaded(object sender, RoutedEventArgs e)
    {
        try
        {
            await _store.InitializeAsync();
            _storeWindowTitles = bool.TryParse(
                await _store.GetSettingAsync("privacy.storeWindowTitles"), out var enabled) && enabled;
            StoreWindowTitlesCheck.IsChecked = _storeWindowTitles;

            _tracker = new SessionTracker(TimeSpan.FromMinutes(5), segment => _pending.Add(segment));
            _lastWindow = GetTrackedForegroundWindow();
            var now = _clock.UtcNow;
            _tracker.Start(now, _lastWindow);
            _lastSaveUtc = now;
            _timer.Start();
            PauseButton.IsEnabled = true;
            StatusText.Text = "Tracking";
            DatabaseStatusText.Text = $"Local database: {SqliteActivityStore.DefaultDatabasePath}";
            await RefreshSummaryAsync();
            UpdateCurrentWindow(WindowsActivityProbe.GetForegroundWindowInfo());
        }
        catch (Exception ex)
        {
            StatusDot.Fill = new SolidColorBrush(Color.FromRgb(255, 112, 112));
            StatusText.Text = "Tracker unavailable";
            DatabaseStatusText.Text = $"Startup error: {ex.Message}";
            PauseButton.IsEnabled = false;
        }
    }

    private async void Timer_Tick(object? sender, EventArgs e)
    {
        if (_isTicking || _tracker is null || _isClosing) return;
        _isTicking = true;
        try
        {
            var now = _clock.UtcNow;
            var rawWindow = WindowsActivityProbe.GetForegroundWindowInfo();
            var current = ApplyPrivacy(rawWindow);
            if (current != _lastWindow)
            {
                _lastWindow = current;
                _tracker.ForegroundChanged(current, now);
                UpdateCurrentWindow(rawWindow);
            }
            _tracker.Tick(now, WindowsActivityProbe.GetIdleDuration());
            if (now - _lastSaveUtc >= TimeSpan.FromSeconds(30))
            {
                _tracker.Flush(now);
                await SavePendingAsync();
                _lastSaveUtc = now;
                await RefreshSummaryAsync();
            }
        }
        catch (Exception ex)
        {
            StatusText.Text = "Saving issue";
            DatabaseStatusText.Text = ex.Message;
        }
        finally { _isTicking = false; }
    }

    private WindowInfo? ApplyPrivacy(WindowInfo? window) =>
        window is null ? null : new WindowInfo(window.ProcessName, _storeWindowTitles ? window.Title : string.Empty);

    private WindowInfo? GetTrackedForegroundWindow() =>
        ApplyPrivacy(WindowsActivityProbe.GetForegroundWindowInfo());

    private void OnSessionLocked(DateTime atUtc)
    {
        if (_tracker is null || _isPaused || _isClosing) return;
        _tracker.Locked(atUtc);
        StatusText.Text = "Windows session locked";
        _ = SavePendingSafelyAsync();
    }

    private void OnSessionUnlocked(DateTime atUtc)
    {
        if (_tracker is null || _isPaused || _isClosing) return;
        _tracker.Unlocked(atUtc);
        _lastWindow = GetTrackedForegroundWindow();
        _tracker.ForegroundChanged(_lastWindow, atUtc);
        StatusText.Text = "Tracking";
    }

    private void OnSystemSuspending(DateTime atUtc)
    {
        if (_tracker is null || _isPaused || _isClosing) return;
        _tracker.Suspending(atUtc);
        StatusText.Text = "Computer sleeping";
        _ = SavePendingSafelyAsync();
    }

    private void OnSystemResumed(DateTime atUtc)
    {
        if (_tracker is null || _isPaused || _isClosing) return;
        _tracker.Resumed(atUtc);
        _lastWindow = GetTrackedForegroundWindow();
        _tracker.ForegroundChanged(_lastWindow, atUtc);
        StatusText.Text = "Tracking";
        UpdateCurrentWindow(WindowsActivityProbe.GetForegroundWindowInfo());
    }

    private async Task SavePendingSafelyAsync()
    {
        try { await SavePendingAsync(); }
        catch (Exception ex)
        {
            StatusText.Text = "Saving issue";
            DatabaseStatusText.Text = ex.Message;
        }
    }

    private async Task RefreshSummaryAsync()
    {
        var now = DateTime.Now;
        var end = now.AddSeconds(1);
        var segments = await _store.LoadSegmentsAsync(now.Date, end);
        var summary = StatsCalculator.Compute(segments, now.Date, end);
        ActiveTimeText.Text = FormatDuration(summary.Active);
        IdleTimeText.Text = FormatDuration(summary.Idle);
        TopAppText.Text = summary.TopApp ?? "—";
    }

    private async Task SavePendingAsync()
    {
        await _saveGate.WaitAsync();
        try
        {
            if (_pending.Count == 0) return;
            var batch = _pending.ToArray();
            await _store.SaveSegmentsAsync(batch);
            _pending.RemoveRange(0, batch.Length);
        }
        finally { _saveGate.Release(); }
    }

    private void UpdateCurrentWindow(WindowInfo? window)
    {
        CurrentAppText.Text = window?.ProcessName ?? "No foreground application";
        CurrentTitleText.Text = string.IsNullOrWhiteSpace(window?.Title) ? "Window title is not displayed" : window.Title;
    }

    private async void StoreWindowTitlesCheck_Click(object sender, RoutedEventArgs e)
    {
        _storeWindowTitles = StoreWindowTitlesCheck.IsChecked == true;
        try
        {
            await _store.SetSettingAsync("privacy.storeWindowTitles", _storeWindowTitles.ToString());
            var raw = WindowsActivityProbe.GetForegroundWindowInfo();
            _lastWindow = ApplyPrivacy(raw);
            _tracker?.ForegroundChanged(_lastWindow, _clock.UtcNow);
            UpdateCurrentWindow(raw);
            PrivacyStatusText.Text = _storeWindowTitles
                ? "Window titles will be stored locally."
                : "Window titles are not stored.";
        }
        catch (Exception ex)
        {
            PrivacyStatusText.Text = $"Could not save setting: {ex.Message}";
        }
    }

    private async void PauseButton_Click(object sender, RoutedEventArgs e)
    {
        if (_tracker is null) return;
        var now = _clock.UtcNow;
        if (!_isPaused)
        {
            _tracker.Pause(now);
            await SavePendingAsync();
            _isPaused = true;
            PauseButton.Content = "Resume tracking";
            StatusText.Text = "Paused";
            StatusDot.Fill = new SolidColorBrush(Color.FromRgb(255, 190, 92));
        }
        else
        {
            _lastWindow = GetTrackedForegroundWindow();
            _tracker.ResumeTracking(now);
            _tracker.ForegroundChanged(_lastWindow, now);
            _isPaused = false;
            PauseButton.Content = "Pause tracking";
            StatusText.Text = "Tracking";
            StatusDot.Fill = new SolidColorBrush(Color.FromRgb(110, 221, 187));
            UpdateCurrentWindow(WindowsActivityProbe.GetForegroundWindowInfo());
        }
    }

    private async void Window_Closing(object? sender, System.ComponentModel.CancelEventArgs e)
    {
        if (_allowClose) return;
        e.Cancel = true;
        if (_isClosing) return;
        _isClosing = true;
        _timer.Stop();
        try
        {
            while (_isTicking) await Task.Delay(50);
            _tracker?.Stop(_clock.UtcNow);
            await SavePendingAsync();
            _sessionNotifications?.Dispose();
            await _store.DisposeAsync();
        }
        finally
        {
            _allowClose = true;
            Close();
        }
    }

    private static string FormatDuration(TimeSpan value) =>
        value.TotalHours >= 1 ? $"{(int)value.TotalHours}h {value.Minutes:D2}m" : $"{value.Minutes}m";
}