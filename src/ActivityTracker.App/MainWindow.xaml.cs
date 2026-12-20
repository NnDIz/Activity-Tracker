using System.Windows;
using System.Windows.Media;
using System.Windows.Controls;
using System.Windows.Threading;
using System.Windows.Interop;
using System.Text.Json;
using System.Globalization;
using Color = System.Windows.Media.Color;
using HorizontalAlignment = System.Windows.HorizontalAlignment;
using ProgressBar = System.Windows.Controls.ProgressBar;
using Button = System.Windows.Controls.Button;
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
    private System.Windows.Forms.NotifyIcon? _trayIcon;
    private System.Windows.Forms.ToolStripMenuItem? _trayPauseItem;
    private WindowInfo? _lastWindow;
    private DateTime _lastSaveUtc;
    private DateTime _lastProcessRefreshUtc = DateTime.MinValue;
    private DateTime _selectedDate = DateTime.Today;
    private bool _storeWindowTitles;
    private readonly HashSet<string> _excludedProcesses = new(StringComparer.OrdinalIgnoreCase);
    private CategoryConfiguration _categoryConfiguration = new([], [], new Dictionary<string, string>());
    private Categorizer _categorizer = new();
    private readonly List<ActivityGoal> _goals = [];
    private bool _isPaused;
    private bool _isExcludedWindow;
    private bool _isTicking;
    private bool _isClosing;
    private bool _allowClose;

    public MainWindow()
    {
        InitializeComponent();
        SelectedDatePicker.SelectedDate = _selectedDate;
        DateText.Text = DateTime.Now.ToString("dddd, dd MMMM yyyy", CultureInfo.GetCultureInfo("ru-RU")).ToUpperInvariant();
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
            var exclusionsJson = await _store.GetSettingAsync("privacy.excludedProcesses");
            if (!string.IsNullOrWhiteSpace(exclusionsJson))
            {
                try
                {
                    var storedNames = JsonSerializer.Deserialize<string[]>(exclusionsJson) ?? [];
                    foreach (var name in storedNames.Where(x => !string.IsNullOrWhiteSpace(x)))
                        _excludedProcesses.Add(Categorizer.Normalize(name));
                }
                catch (JsonException)
                {
                    ExcludedProcessesStatusText.Text = "Не удалось прочитать сохранённый список исключений.";
                }
            }
            ExcludedProcessesText.Text = string.Join(Environment.NewLine, _excludedProcesses.OrderBy(x => x));
            _categoryConfiguration = await _store.LoadCategoryConfigurationAsync();
            _categorizer = new Categorizer(_categoryConfiguration.Rules, _categoryConfiguration.ManualCategories);
            PopulateCategoryEditors();
            _goals.Clear();
            _goals.AddRange(await _store.LoadGoalsAsync());
            ExcludedProcessesStatusText.Text = _excludedProcesses.Count == 0
                ? "Нет исключённых приложений."
                : $"Исключено приложений: {_excludedProcesses.Count}.";
            try
            {
                StartupCheck.IsChecked = StartupManager.IsEnabled;
                StartupStatusText.Text = StartupCheck.IsChecked == true ? "Запускается при входе в Windows." : "Автозапуск выключен.";
            }
            catch (Exception ex)
            {
                StartupCheck.IsChecked = false;
                StartupStatusText.Text = $"Не удалось прочитать настройку автозапуска: {ex.Message}";
            }

            _tracker = new SessionTracker(TimeSpan.FromMinutes(5), segment => _pending.Add(segment));
            var rawWindow = WindowsActivityProbe.GetForegroundWindowInfo();
            _isExcludedWindow = IsExcluded(rawWindow);
            _lastWindow = ApplyPrivacy(rawWindow);
            var now = _clock.UtcNow;
            _tracker.Start(now, _lastWindow);
            if (_isExcludedWindow) _tracker.Pause(now);
            _lastSaveUtc = now;
            _timer.Start();
            try { InitializeTrayIcon(); }
            catch (Exception ex) { StatusText.Text = $"Запись активна (системный трей недоступен: {ex.Message})"; }
            PauseButton.IsEnabled = true;
            StatusText.Text = _isExcludedWindow ? "Приложение исключено" : "Запись активности";
            DatabaseStatusText.Text = $"Локальная база данных: {SqliteActivityStore.DefaultDatabasePath}";
            await RefreshSummaryAsync();
            await RefreshRunningProcessesAsync();
            _lastProcessRefreshUtc = _clock.UtcNow;
            UpdateCurrentWindow(WindowsActivityProbe.GetForegroundWindowInfo());
            if (_trayIcon is not null && Environment.GetCommandLineArgs().Contains("--background", StringComparer.OrdinalIgnoreCase))
                Hide();
        }
        catch (Exception ex)
        {
            StatusDot.Fill = new SolidColorBrush(Color.FromRgb(255, 112, 112));
            StatusText.Text = "Трекер недоступен";
            DatabaseStatusText.Text = $"Ошибка запуска: {ex.Message}";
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
            if (now - _lastProcessRefreshUtc >= TimeSpan.FromSeconds(10))
            {
                await RefreshRunningProcessesAsync();
                _lastProcessRefreshUtc = now;
            }
            var rawWindow = WindowsActivityProbe.GetForegroundWindowInfo();
            var excluded = IsExcluded(rawWindow);
            var current = ApplyPrivacy(rawWindow);
            if (excluded != _isExcludedWindow)
            {
                _isExcludedWindow = excluded;
                if (excluded)
                {
                    if (!_isPaused && !_tracker.IsPaused) _tracker.Pause(now);
                    _lastWindow = null;
                }
                else
                {
                    _lastWindow = current;
                    if (!_isPaused)
                    {
                        if (_tracker.IsPaused) _tracker.ResumeTracking(now);
                        _tracker.ForegroundChanged(current, now);
                    }
                }
                UpdateCurrentWindow(rawWindow);
                StatusText.Text = excluded ? "Приложение исключено" : "Запись активности";
            }
            else if (!excluded && current != _lastWindow)
            {
                _lastWindow = current;
                if (!_isPaused) _tracker.ForegroundChanged(current, now);
                UpdateCurrentWindow(rawWindow);
            }
            if (!excluded && !_isPaused) _tracker.Tick(now, WindowsActivityProbe.GetIdleDuration());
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
            StatusText.Text = "Ошибка сохранения";
            DatabaseStatusText.Text = ex.Message;
        }
        finally { _isTicking = false; }
    }

    private async Task RefreshRunningProcessesAsync()
    {
        var processes = await Task.Run(WindowsActivityProbe.GetRunningProcesses);
        RunningProcessesGrid.ItemsSource = processes.Select(process => new
        {
            process.Name,
            process.ProcessId,
            Memory = $"{process.MemoryMb:0} МБ",
            Window = process.HasMainWindow ? "Есть" : "Нет",
            Foreground = process.IsForeground ? "Да" : "—"
        }).ToList();
        RunningProcessesCountText.Text = $"Найдено процессов: {processes.Count}";
    }

    private bool IsExcluded(WindowInfo? window) =>
        window is not null && _excludedProcesses.Contains(Categorizer.Normalize(window.ProcessName));

    private WindowInfo? ApplyPrivacy(WindowInfo? window) =>
        window is null ? null : new WindowInfo(window.ProcessName, _storeWindowTitles ? window.Title : string.Empty);

    private WindowInfo? GetTrackedForegroundWindow() =>
        ApplyPrivacy(WindowsActivityProbe.GetForegroundWindowInfo());

    private void OnSessionLocked(DateTime atUtc)
    {
        if (_tracker is null || _isPaused || _isClosing) return;
        _tracker.Locked(atUtc);
        StatusText.Text = "Сеанс Windows заблокирован";
        _ = SavePendingSafelyAsync();
    }

    private void OnSessionUnlocked(DateTime atUtc)
    {
        if (_tracker is null || _isPaused || _isClosing) return;
        _tracker.Unlocked(atUtc);
        var rawWindow = WindowsActivityProbe.GetForegroundWindowInfo();
        _isExcludedWindow = IsExcluded(rawWindow);
        _lastWindow = ApplyPrivacy(rawWindow);
        if (!_isExcludedWindow && !_isPaused)
        {
            if (_tracker.IsPaused) _tracker.ResumeTracking(atUtc);
            _tracker.ForegroundChanged(_lastWindow, atUtc);
        }
        UpdateCurrentWindow(rawWindow);
        StatusText.Text = _isExcludedWindow ? "Приложение исключено" : "Запись активности";
    }

    private void OnSystemSuspending(DateTime atUtc)
    {
        if (_tracker is null || _isPaused || _isClosing) return;
        _tracker.Suspending(atUtc);
        StatusText.Text = "Компьютер переходит в сон";
        _ = SavePendingSafelyAsync();
    }

    private void OnSystemResumed(DateTime atUtc)
    {
        if (_tracker is null || _isPaused || _isClosing) return;
        _tracker.Resumed(atUtc);
        var rawWindow = WindowsActivityProbe.GetForegroundWindowInfo();
        _isExcludedWindow = IsExcluded(rawWindow);
        _lastWindow = ApplyPrivacy(rawWindow);
        if (!_isExcludedWindow && !_isPaused)
        {
            if (_tracker.IsPaused) _tracker.ResumeTracking(atUtc);
            _tracker.ForegroundChanged(_lastWindow, atUtc);
        }
        StatusText.Text = _isExcludedWindow ? "Приложение исключено" : "Запись активности";
        UpdateCurrentWindow(rawWindow);
    }

    private async Task SavePendingSafelyAsync()
    {
        try { await SavePendingAsync(); }
        catch (Exception ex)
        {
            StatusText.Text = "Ошибка сохранения";
            DatabaseStatusText.Text = ex.Message;
        }
    }

    private async Task RefreshSummaryAsync()
    {
        var day = _selectedDate.Date;
        var now = DateTime.Now;
        var end = day == now.Date ? now.AddSeconds(1) : day.AddDays(1);
        var segments = await _store.LoadSegmentsAsync(day, end);
        var categorizer = _categorizer;
        var summary = StatsCalculator.Compute(segments, day, end,
            options: new StatsOptions(ExcludedProcesses: _excludedProcesses), categorizer: categorizer);

        DateText.Text = day.ToString("dddd, dd MMMM yyyy", CultureInfo.GetCultureInfo("ru-RU")).ToUpperInvariant();
        ActiveTimeText.Text = FormatDuration(summary.Active);
        IdleTimeText.Text = FormatDuration(summary.Idle);
        TopAppText.Text = summary.TopApp ?? "—";
        SessionsText.Text = summary.Sessions.ToString();
        AverageSessionText.Text = $"Средняя: {FormatDuration(summary.AverageSession)}";
        CalendarActiveText.Text = FormatDuration(summary.Active);
        CalendarIdleText.Text = FormatDuration(summary.Idle);
        CalendarSessionsText.Text = summary.Sessions.ToString();
        AnalyticsLockedText.Text = FormatDuration(summary.Locked);
        AnalyticsSleepText.Text = FormatDuration(summary.Sleep);
        AnalyticsAppsText.Text = summary.AppCount.ToString();
        AnalyticsPeakText.Text = summary.PeakHour is int peakHour ? $"{peakHour:00}:00" : "—";

        var applicationRows = summary.ByApp
            .OrderByDescending(x => x.Value)
            .Select(x => new
            {
                Application = x.Key,
                Category = categorizer.Categorize(x.Key, null),
                ActiveTime = FormatDuration(x.Value),
                Share = summary.Active > TimeSpan.Zero ? $"{x.Value.TotalSeconds / summary.Active.TotalSeconds:P0}" : "0%"
            }).ToList();
        ApplicationsGrid.ItemsSource = applicationRows;
        DetailedAnalyticsGrid.ItemsSource = applicationRows;

        var categoryRows = summary.ByCategory
            .OrderByDescending(x => x.Value)
            .Select(x => new
            {
                Category = x.Key,
                ActiveTime = FormatDuration(x.Value),
                Share = summary.Active > TimeSpan.Zero ? $"{x.Value.TotalSeconds / summary.Active.TotalSeconds:P0}" : "0%"
            }).ToList();
        DetailedCategoriesGrid.ItemsSource = categoryRows;

        var browserProcesses = new HashSet<string>(StringComparer.OrdinalIgnoreCase)
            { "chrome", "msedge", "firefox", "brave", "opera", "vivaldi", "zen", "browser" };
        var siteRows = segments
            .Where(x => x.State == ActivityState.Active
                && !string.IsNullOrWhiteSpace(x.ProcessName)
                && browserProcesses.Contains(Categorizer.Normalize(x.ProcessName))
                && !string.IsNullOrWhiteSpace(x.Title)
                && !_excludedProcesses.Contains(Categorizer.Normalize(x.ProcessName)))
            .GroupBy(x => new { Browser = x.ProcessName!, PageTitle = x.Title!.Trim() })
            .Select(group => new
            {
                group.Key.Browser,
                group.Key.PageTitle,
                TotalSeconds = group.Sum(x => x.Duration.TotalSeconds)
            })
            .OrderByDescending(x => x.TotalSeconds)
            .Select(x => new
            {
                x.Browser,
                x.PageTitle,
                ActiveTime = FormatDuration(TimeSpan.FromSeconds(x.TotalSeconds))
            })
            .ToList();
        SitesGrid.ItemsSource = siteRows;

        TimelineGrid.ItemsSource = segments
            .Where(x => x.ProcessName is null || !_excludedProcesses.Contains(Categorizer.Normalize(x.ProcessName)))
            .OrderByDescending(x => x.Start)
            .Select(x => new
            {
                Start = x.Start.ToString("HH:mm:ss"),
                End = x.End.ToString("HH:mm:ss"),
                State = x.State switch
                {
                    ActivityState.Active => "Активность",
                    ActivityState.Idle => "Простой",
                    ActivityState.Locked => "Заблокировано",
                    ActivityState.Sleep => "Сон",
                    _ => "Неизвестно"
                },
                Application = x.ProcessName ?? "—",
                WindowTitle = string.IsNullOrWhiteSpace(x.Title) ? "—" : x.Title,
                Duration = FormatDuration(x.Duration)
            }).ToList();
        DetailedTimelineGrid.ItemsSource = TimelineGrid.ItemsSource;

        TopAppsPanel.Children.Clear();
        var topApps = summary.ByApp.OrderByDescending(x => x.Value).Take(6).ToArray();
        if (topApps.Length == 0)
        {
            TopAppsPanel.Children.Add(new TextBlock
            {
                Text = "Пока нет данных о приложениях",
                Foreground = new SolidColorBrush(Color.FromRgb(154, 168, 199)),
                FontSize = 12
            });
        }
        else
        {
            var maxAppTime = topApps[0].Value.TotalSeconds;
            foreach (var app in topApps)
            {
                var row = new Grid { Margin = new Thickness(0, 5, 0, 5) };
                row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(125) });
                row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
                row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(58) });
                var name = new TextBlock
                {
                    Text = app.Key,
                    Foreground = new SolidColorBrush(Color.FromRgb(220, 228, 247)),
                    FontSize = 11,
                    VerticalAlignment = VerticalAlignment.Center,
                    TextTrimming = TextTrimming.CharacterEllipsis,
                    ToolTip = app.Key
                };
                var bar = new ProgressBar
                {
                    Minimum = 0,
                    Maximum = 100,
                    Value = maxAppTime <= 0 ? 0 : app.Value.TotalSeconds / maxAppTime * 100,
                    Height = 7,
                    VerticalAlignment = VerticalAlignment.Center,
                    Margin = new Thickness(8, 0, 8, 0),
                    Foreground = new SolidColorBrush(Color.FromRgb(112, 143, 255)),
                    Background = new SolidColorBrush(Color.FromRgb(40, 54, 83))
                };
                var duration = new TextBlock
                {
                    Text = FormatDuration(app.Value),
                    Foreground = new SolidColorBrush(Color.FromRgb(154, 168, 199)),
                    FontSize = 10,
                    HorizontalAlignment = HorizontalAlignment.Right,
                    VerticalAlignment = VerticalAlignment.Center
                };
                Grid.SetColumn(bar, 1);
                Grid.SetColumn(duration, 2);
                row.Children.Add(name);
                row.Children.Add(bar);
                row.Children.Add(duration);
                TopAppsPanel.Children.Add(row);
            }
        }

        CategoriesPanel.Children.Clear();
        foreach (var category in summary.ByCategory.OrderByDescending(x => x.Value).Take(5))
        {
            var categoryRow = new DockPanel { Margin = new Thickness(0, 3, 0, 3) };
            var categoryName = new TextBlock
            {
                Text = category.Key,
                Foreground = new SolidColorBrush(Color.FromRgb(190, 204, 230)),
                FontSize = 10
            };
            var categoryTime = new TextBlock
            {
                Text = FormatDuration(category.Value),
                Foreground = new SolidColorBrush(Color.FromRgb(125, 146, 190)),
                FontSize = 10,
                HorizontalAlignment = HorizontalAlignment.Right
            };
            DockPanel.SetDock(categoryTime, Dock.Right);
            categoryRow.Children.Add(categoryTime);
            categoryRow.Children.Add(categoryName);
            CategoriesPanel.Children.Add(categoryRow);
        }

        HourlyChart.Children.Clear();
        var maxHour = summary.ByHour.Max(x => x.TotalSeconds);
        for (var hour = 0; hour < 24; hour++)
        {
            var column = new StackPanel
            {
                VerticalAlignment = VerticalAlignment.Bottom,
                HorizontalAlignment = HorizontalAlignment.Center
            };
            var bar = new Border
            {
                Height = Math.Max(3, maxHour <= 0 ? 3 : 78 * summary.ByHour[hour].TotalSeconds / maxHour),
                Width = 9,
                CornerRadius = new CornerRadius(3, 3, 1, 1),
                Background = new SolidColorBrush(Color.FromRgb(105, 133, 255)),
                ToolTip = $"{hour:00}:00 — {FormatDuration(summary.ByHour[hour])}",
                Margin = new Thickness(0, 0, 0, 5)
            };
            var label = new TextBlock
            {
                Text = hour % 4 == 0 ? hour.ToString("00") : string.Empty,
                Foreground = new SolidColorBrush(Color.FromRgb(120, 137, 171)),
                FontSize = 8,
                HorizontalAlignment = HorizontalAlignment.Center
            };
            column.Children.Add(bar);
            column.Children.Add(label);
            HourlyChart.Children.Add(column);
        }
        await RefreshGoalsAsync(day, end);
    }

    private async void SelectedDatePicker_SelectedDateChanged(object sender, SelectionChangedEventArgs e)
    {
        if (SelectedDatePicker.SelectedDate is not DateTime selected) return;
        _selectedDate = selected.Date;
        DateText.Text = _selectedDate.ToString("dddd, dd MMMM yyyy", CultureInfo.GetCultureInfo("ru-RU")).ToUpperInvariant();
        if (_tracker is not null) await RefreshSummaryAsync();
    }

    private void PopulateCategoryEditors()
    {
        UserCategoriesText.Text = string.Join(Environment.NewLine, _categoryConfiguration.UserCategories);
        CategoryRulesText.Text = string.Join(Environment.NewLine, _categoryConfiguration.Rules.Select(rule =>
            rule.TitleContains is null
                ? $"{rule.Process ?? "*"}|{rule.Category}|{rule.Priority}"
                : $"{rule.Process ?? "*"}|{rule.TitleContains}|{rule.Category}|{rule.Priority}"));
        ManualCategoriesText.Text = string.Join(Environment.NewLine, _categoryConfiguration.ManualCategories
            .OrderBy(x => x.Key).Select(x => $"{x.Key}|{x.Value}"));
        CategoriesStatusText.Text = $"{_categoryConfiguration.UserCategories.Count} custom categories, {_categoryConfiguration.Rules.Count} rules, {_categoryConfiguration.ManualCategories.Count} manual mappings.";
    }

    private async void SaveCategoriesButton_Click(object sender, RoutedEventArgs e)
    {
        try
        {
            var categories = UserCategoriesText.Text.Split(new[] { '\r', '\n' },
                StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries).ToArray();
            var rules = new List<CategoryRule>();
            foreach (var line in CategoryRulesText.Text.Split(new[] { '\r', '\n' },
                StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
            {
                var parts = line.Split('|').Select(x => x.Trim()).ToArray();
                if (parts.Length == 3 && int.TryParse(parts[2], out var priority))
                    rules.Add(new CategoryRule(parts[0] == "*" ? null : parts[0], null, parts[1], priority));
                else if (parts.Length == 4 && int.TryParse(parts[3], out priority))
                    rules.Add(new CategoryRule(parts[0] == "*" ? null : parts[0],
                        parts[1] == "*" ? null : parts[1], parts[2], priority));
                else throw new FormatException($"Некорректное правило категории: {line}");
            }
            var manual = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            foreach (var line in ManualCategoriesText.Text.Split(new[] { '\r', '\n' },
                StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
            {
                var parts = line.Split('|').Select(x => x.Trim()).ToArray();
                if (parts.Length != 2 || string.IsNullOrWhiteSpace(parts[0]) || string.IsNullOrWhiteSpace(parts[1]))
                    throw new FormatException($"Некорректная ручная категория: {line}");
                manual[Categorizer.Normalize(parts[0])] = parts[1];
            }
            var config = new CategoryConfiguration(categories, rules, manual);
            await _store.SaveCategoryConfigurationAsync(config);
            _categoryConfiguration = await _store.LoadCategoryConfigurationAsync();
            _categorizer = new Categorizer(_categoryConfiguration.Rules, _categoryConfiguration.ManualCategories);
            PopulateCategoryEditors();
            await RefreshSummaryAsync();
            CategoriesStatusText.Text = "Категории и правила сохранены.";
        }
        catch (Exception ex)
        {
            CategoriesStatusText.Text = $"Не удалось сохранить категории: {ex.Message}";
        }
    }

    private async void AddGoalButton_Click(object sender, RoutedEventArgs e)
    {
        try
        {
            var name = GoalNameText.Text.Trim();
            var metric = (GoalMetricCombo.SelectedItem as ComboBoxItem)?.Tag?.ToString() ?? "ActiveTime";
            var period = (GoalPeriodCombo.SelectedItem as ComboBoxItem)?.Tag?.ToString() ?? "Daily";
            var targetName = GoalTargetNameText.Text.Trim();
            if (string.IsNullOrWhiteSpace(name)) throw new FormatException("Введите название цели.");
            if (!long.TryParse(GoalMinutesText.Text, out var minutes) || minutes <= 0 || minutes > 525600)
                throw new FormatException("Цель должна быть от 1 до 525600 минут.");
            if (metric != "ActiveTime" && string.IsNullOrWhiteSpace(targetName))
                throw new FormatException("Укажите приложение или категорию для отслеживания.");
            _goals.Add(new ActivityGoal(name, metric, targetName, checked(minutes * 60), period));
            await _store.SaveGoalsAsync(_goals);
            GoalNameText.Clear();
            GoalTargetNameText.Clear();
            GoalMinutesText.Clear();
            GoalsStatusText.Text = "Цель сохранена.";
            await RefreshSummaryAsync();
        }
        catch (Exception ex)
        {
            GoalsStatusText.Text = $"Не удалось сохранить цель: {ex.Message}";
        }
    }

    private async Task RefreshGoalsAsync(DateTime day, DateTime dayEnd)
    {
        GoalsPanel.Children.Clear();
        if (_goals.Count == 0)
        {
            GoalsPanel.Children.Add(new TextBlock
            {
                Text = "Целей пока нет. Добавьте цель ниже, чтобы отслеживать прогресс.",
                Foreground = new SolidColorBrush(Color.FromRgb(154, 168, 199)),
                FontSize = 12
            });
            return;
        }
        var dailySegments = await _store.LoadSegmentsAsync(day.Date, dayEnd);
        var daily = StatsCalculator.Compute(dailySegments, day.Date, dayEnd,
            options: new StatsOptions(ExcludedProcesses: _excludedProcesses), categorizer: _categorizer);
        var weekStart = day.Date.AddDays(-(((int)day.DayOfWeek + 6) % 7));
        var weeklySegments = await _store.LoadSegmentsAsync(weekStart, dayEnd);
        var weekly = StatsCalculator.Compute(weeklySegments, weekStart, dayEnd,
            options: new StatsOptions(ExcludedProcesses: _excludedProcesses), categorizer: _categorizer);

        foreach (var goal in _goals.Where(x => x.IsEnabled))
        {
            var summary = goal.Period == "Weekly" ? weekly : daily;
            var actual = goal.Metric switch
            {
                "ApplicationTime" => summary.ByApp.GetValueOrDefault(goal.TargetName),
                "CategoryTime" => summary.ByCategory.GetValueOrDefault(goal.TargetName),
                _ => summary.Active
            };
            var percent = Math.Clamp(actual.TotalSeconds / goal.TargetSeconds * 100, 0, 100);
            var card = new StackPanel { Margin = new Thickness(0, 0, 0, 14) };
            var heading = new DockPanel();
            var label = new TextBlock
            {
                Text = $"{goal.Name} · {(goal.Period == "Weekly" ? "за неделю" : "за день")}",
                Foreground = new SolidColorBrush(Color.FromRgb(220, 228, 247)),
                FontSize = 12,
                FontWeight = FontWeights.SemiBold
            };
            var value = new TextBlock
            {
                Text = $"{FormatDuration(actual)} / {FormatDuration(TimeSpan.FromSeconds(goal.TargetSeconds))}",
                Foreground = new SolidColorBrush(Color.FromRgb(154, 168, 199)),
                FontSize = 11,
                HorizontalAlignment = HorizontalAlignment.Right
            };
            DockPanel.SetDock(value, Dock.Right);
            heading.Children.Add(value);
            heading.Children.Add(label);
            var bar = new ProgressBar
            {
                Minimum = 0,
                Maximum = 100,
                Value = percent,
                Height = 8,
                Margin = new Thickness(0, 7, 0, 0),
                Foreground = new SolidColorBrush(Color.FromRgb(112, 143, 255)),
                Background = new SolidColorBrush(Color.FromRgb(40, 54, 83))
            };
            card.Children.Add(heading);
            card.Children.Add(bar);
            GoalsPanel.Children.Add(card);
        }
    }

    private void Navigation_Click(object sender, RoutedEventArgs e)
    {
        if (sender is not Button button || !int.TryParse(button.Tag?.ToString(), out var index)) return;
        MainTabs.SelectedIndex = index;
        if (index == 2) _ = RefreshRunningProcessesAsync();
        PageTitleText.Text = index switch
        {
            0 => "Обзор",
            1 => "Приложения и сайты",
            2 => "Подробно",
            3 => "Хронология",
            4 => "Календарь",
            5 => "Аналитика",
            6 => "Настройки",
            _ => "Трекер активности"
        };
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
        if (window is not null && _excludedProcesses.Contains(Categorizer.Normalize(window.ProcessName)))
        {
            CurrentAppText.Text = "Приложение исключено";
            CurrentTitleText.Text = "Это приложение исключено в настройках конфиденциальности.";
            return;
        }
        CurrentAppText.Text = window?.ProcessName ?? "Нет активного окна";
        CurrentTitleText.Text = string.IsNullOrWhiteSpace(window?.Title) ? "Название окна не отображается" : window.Title;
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
                ? "Названия окон будут сохраняться локально."
                : "Названия окон не сохраняются.";
        }
        catch (Exception ex)
        {
            PrivacyStatusText.Text = $"Не удалось сохранить настройку: {ex.Message}";
        }
    }

    private async void PauseButton_Click(object sender, RoutedEventArgs e)
    {
        if (_tracker is null) return;
        var now = _clock.UtcNow;
        if (!_isPaused)
        {
            if (!_tracker.IsPaused) _tracker.Pause(now);
            await SavePendingAsync();
            _isPaused = true;
            PauseButton.Content = "Продолжить";
            if (_trayPauseItem is not null) _trayPauseItem.Text = "Продолжить";
            StatusText.Text = "Приостановлено";
            StatusDot.Fill = new SolidColorBrush(Color.FromRgb(255, 190, 92));
        }
        else
        {
            var rawWindow = WindowsActivityProbe.GetForegroundWindowInfo();
            _isExcludedWindow = IsExcluded(rawWindow);
            _lastWindow = ApplyPrivacy(rawWindow);
            _isPaused = false;
            if (!_isExcludedWindow)
            {
                if (_tracker.IsPaused) _tracker.ResumeTracking(now);
                _tracker.ForegroundChanged(_lastWindow, now);
            }
            PauseButton.Content = "Пауза";
            if (_trayPauseItem is not null) _trayPauseItem.Text = "Пауза";
            StatusText.Text = _isExcludedWindow ? "Приложение исключено" : "Запись активности";
            StatusDot.Fill = new SolidColorBrush(Color.FromRgb(110, 221, 187));
            UpdateCurrentWindow(rawWindow);
        }
    }

    private void Window_Closing(object? sender, System.ComponentModel.CancelEventArgs e)
    {
        if (_allowClose) return;
        e.Cancel = true;
        if (_trayIcon is null)
        {
            _ = ExitApplicationAsync();
            return;
        }
        Hide();
        _trayIcon.ShowBalloonTip(1800, "Трекер активности", "Запись активности продолжается в системном трее.", System.Windows.Forms.ToolTipIcon.Info);
    }

    private void InitializeTrayIcon()
    {
        _trayIcon = new System.Windows.Forms.NotifyIcon
        {
            Icon = System.Drawing.SystemIcons.Application,
            Text = "Трекер активности",
            Visible = true
        };
        var menu = new System.Windows.Forms.ContextMenuStrip();
        menu.Items.Add("Открыть трекер активности", null, (_, _) => ShowFromTray());
        menu.Items.Add(new System.Windows.Forms.ToolStripSeparator());
        _trayPauseItem = new System.Windows.Forms.ToolStripMenuItem("Пауза");
        _trayPauseItem.Click += (_, _) => PauseButton_Click(this, new RoutedEventArgs());
        menu.Items.Add(_trayPauseItem);
        menu.Items.Add("Выход", null, (_, _) => _ = ExitApplicationAsync());
        _trayIcon.ContextMenuStrip = menu;
        _trayIcon.DoubleClick += (_, _) => ShowFromTray();
    }

    private void ShowFromTray()
    {
        Show();
        WindowState = WindowState.Normal;
        Activate();
    }

    private async Task ExitApplicationAsync()
    {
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
            if (_trayIcon is not null)
            {
                _trayIcon.Visible = false;
                _trayIcon.Dispose();
                _trayIcon = null;
            }
            _allowClose = true;
            Close();
        }
        catch (Exception ex)
        {
            _isClosing = false;
            StatusText.Text = "Ошибка при выходе";
            DatabaseStatusText.Text = ex.Message;
        }
    }

    private async void ExportCsvButton_Click(object sender, RoutedEventArgs e)
    {
        try
        {
            var day = _selectedDate.Date;
            var now = DateTime.Now;
            var end = day == now.Date ? now.AddSeconds(1) : day.AddDays(1);
            var segments = await _store.LoadSegmentsAsync(day, end);
            var summary = StatsCalculator.Compute(segments, day, end,
                options: new StatsOptions(ExcludedProcesses: _excludedProcesses), categorizer: _categorizer);
            var dialog = new Microsoft.Win32.SaveFileDialog
            {
                Title = "Экспорт активности за день",
                Filter = "CSV file (*.csv)|*.csv",
                FileName = $"activity-{day:yyyy-MM-dd}.csv",
                DefaultExt = ".csv",
                AddExtension = true
            };
            if (dialog.ShowDialog(this) != true) return;
            CsvExporter.WriteFile(dialog.FileName, summary);
            DatabaseStatusText.Text = $"CSV-файл сохранён: {dialog.FileName}";
        }
        catch (Exception ex)
        {
            DatabaseStatusText.Text = $"Ошибка экспорта CSV: {ex.Message}";
        }
    }

    private async void BackupDatabaseButton_Click(object sender, RoutedEventArgs e)
    {
        try
        {
            var dialog = new Microsoft.Win32.SaveFileDialog
            {
                Title = "Резервная копия базы трекера активности",
                Filter = "SQLite database (*.db)|*.db",
                FileName = $"activity-backup-{DateTime.Now:yyyy-MM-dd-HHmm}.db",
                DefaultExt = ".db",
                AddExtension = true
            };
            if (dialog.ShowDialog(this) != true) return;
            await _store.BackupToAsync(dialog.FileName);
            DatabaseStatusText.Text = $"Резервная копия создана: {dialog.FileName}";
        }
        catch (Exception ex)
        {
            DatabaseStatusText.Text = $"Ошибка резервного копирования: {ex.Message}";
        }
    }

    private async void SaveExcludedProcessesButton_Click(object sender, RoutedEventArgs e)
    {
        try
        {
            var names = ExcludedProcessesText.Text
                .Split(new[] { ',', ';', '\r', '\n' }, StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries)
                .Select(Categorizer.Normalize)
                .Where(x => !string.IsNullOrWhiteSpace(x))
                .ToHashSet(StringComparer.OrdinalIgnoreCase);
            var serialized = JsonSerializer.Serialize(names.OrderBy(x => x).ToArray());
            await _store.SetSettingAsync("privacy.excludedProcesses", serialized);
            _excludedProcesses.Clear();
            foreach (var name in names) _excludedProcesses.Add(name);
            var rawWindow = WindowsActivityProbe.GetForegroundWindowInfo();
            _isExcludedWindow = IsExcluded(rawWindow);
            _lastWindow = ApplyPrivacy(rawWindow);
            if (_tracker is not null && !_isPaused)
            {
                if (_isExcludedWindow && !_tracker.IsPaused) _tracker.Pause(_clock.UtcNow);
                else if (!_isExcludedWindow)
                {
                    if (_tracker.IsPaused) _tracker.ResumeTracking(_clock.UtcNow);
                    _tracker.ForegroundChanged(_lastWindow, _clock.UtcNow);
                }
            }
            UpdateCurrentWindow(rawWindow);
            await RefreshSummaryAsync();
            ExcludedProcessesStatusText.Text = names.Count == 0
                ? "Нет исключённых приложений."
                : $"Исключено приложений: {names.Count}. Их время не учитывается в статистике.";
        }
        catch (Exception ex)
        {
            ExcludedProcessesStatusText.Text = $"Не удалось сохранить исключения: {ex.Message}";
        }
    }

    private void StartupCheck_Click(object sender, RoutedEventArgs e)
    {
        try
        {
            StartupManager.SetEnabled(StartupCheck.IsChecked == true);
            StartupStatusText.Text = StartupCheck.IsChecked == true
                ? "Запускается при входе в Windows."
                : "Автозапуск выключен.";
        }
        catch (Exception ex)
        {
            StartupCheck.IsChecked = !(StartupCheck.IsChecked == true);
            StartupStatusText.Text = ex.Message;
        }
    }

    private static string FormatDuration(TimeSpan value) =>
        value.TotalHours >= 1 ? $"{(int)value.TotalHours} ч {value.Minutes:D2} мин" : $"{value.Minutes} мин";
}