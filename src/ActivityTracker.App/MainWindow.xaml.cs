using System.Windows;
using System.Windows.Media;
using System.Windows.Threading;
using ActivityTracker.Core;
using ActivityTracker.Data;
using ActivityTracker.Windows;

namespace ActivityTracker.App;

public partial class MainWindow : Window
{
    private readonly SqliteActivityStore _store = new(SqliteActivityStore.DefaultDatabasePath);
    private readonly List<ActivitySegment> _pending = [];
    private readonly DispatcherTimer _timer = new() { Interval = TimeSpan.FromSeconds(2) };
    private SessionTracker? _tracker;
    private WindowInfo? _lastWindow;
    private DateTime _lastSave = DateTime.Now;
    private bool _isPaused;
    private bool _isTicking;
    private bool _isClosing;
    private bool _allowClose;

    public MainWindow()
    {
        InitializeComponent();
        DateText.Text = DateTime.Now.ToString("dddd, dd MMMM yyyy").ToUpperInvariant();
        _timer.Tick += Timer_Tick;
    }

    private async void Window_Loaded(object sender, RoutedEventArgs e)
    {
        try
        {
            await _store.InitializeAsync();
            _tracker = new SessionTracker(TimeSpan.FromMinutes(5), segment => _pending.Add(segment));
            _lastWindow = WindowsActivityProbe.GetForegroundWindowInfo();
            _tracker.Start(DateTime.Now, _lastWindow);
            _timer.Start();
            PauseButton.IsEnabled = true;
            StatusText.Text = "Tracking";
            DatabaseStatusText.Text = $"Local database: {SqliteActivityStore.DefaultDatabasePath}";
            await RefreshSummaryAsync();
            UpdateCurrentWindow(_lastWindow);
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
            var now = DateTime.Now;
            var current = WindowsActivityProbe.GetForegroundWindowInfo();
            if (current != _lastWindow)
            {
                _lastWindow = current;
                _tracker.ForegroundChanged(current, now);
                UpdateCurrentWindow(current);
            }
            _tracker.Tick(now, WindowsActivityProbe.GetIdleDuration());
            if (now - _lastSave >= TimeSpan.FromSeconds(30))
            {
                _tracker.Flush(now);
                await SavePendingAsync();
                _lastSave = now;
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

    private async Task RefreshSummaryAsync()
    {
        var now = DateTime.Now;
        var segments = await _store.LoadSegmentsAsync(now.Date, now.AddSeconds(1));
        var summary = StatsCalculator.Compute(segments, now.Date, now.AddSeconds(1));
        ActiveTimeText.Text = FormatDuration(summary.Active);
        IdleTimeText.Text = FormatDuration(summary.Idle);
        TopAppText.Text = summary.TopApp ?? "—";
    }

    private async Task SavePendingAsync()
    {
        if (_pending.Count == 0) return;
        var batch = _pending.ToArray();
        _pending.Clear();
        await _store.SaveSegmentsAsync(batch);
    }

    private void UpdateCurrentWindow(WindowInfo? window)
    {
        CurrentAppText.Text = window?.ProcessName ?? "No foreground application";
        CurrentTitleText.Text = string.IsNullOrWhiteSpace(window?.Title) ? "Window title unavailable" : window.Title;
    }

    private async void PauseButton_Click(object sender, RoutedEventArgs e)
    {
        if (_tracker is null) return;
        var now = DateTime.Now;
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
            _lastWindow = WindowsActivityProbe.GetForegroundWindowInfo();
            _tracker.ResumeTracking(now);
            _tracker.ForegroundChanged(_lastWindow, now);
            _isPaused = false;
            PauseButton.Content = "Pause tracking";
            StatusText.Text = "Tracking";
            StatusDot.Fill = new SolidColorBrush(Color.FromRgb(110, 221, 187));
            UpdateCurrentWindow(_lastWindow);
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
            _tracker?.Stop(DateTime.Now);
            await SavePendingAsync();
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