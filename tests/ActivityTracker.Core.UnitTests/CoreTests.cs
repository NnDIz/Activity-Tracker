using ActivityTracker.Core;
using Xunit;

namespace ActivityTracker.Core.UnitTests;

public sealed class SessionTrackerTests
{
    private static readonly DateTime Base = new(2026, 12, 20, 10, 0, 0);
    private static DateTime At(int minutes) => Base.AddMinutes(minutes);
    private static WindowInfo Window(string process, string title = "") => new(process, title);

    private static (SessionTracker Tracker, List<ActivitySegment> Segments) Create(int idleMinutes = 5)
    {
        var segments = new List<ActivitySegment>();
        return (new SessionTracker(TimeSpan.FromMinutes(idleMinutes), segments.Add), segments);
    }

    [Fact]
    public void Start_resets_previous_lock_and_sleep_state()
    {
        var (tracker, segments) = Create();
        tracker.Start(At(0), Window("old"));
        tracker.Locked(At(1));
        tracker.Suspending(At(2));
        tracker.Stop(At(3));

        tracker.Start(At(10), Window("fresh"));
        tracker.Stop(At(12));

        Assert.Equal(ActivityState.Locked, segments[1].State);
        Assert.Equal(ActivityState.Sleep, segments[2].State);
        Assert.Equal(ActivityState.Active, segments[3].State);
        Assert.Equal("fresh", segments[3].ProcessName);
        Assert.Equal(At(10), segments[3].Start);
    }

    [Fact]
    public void Title_change_splits_segment_even_when_process_is_same()
    {
        var (tracker, segments) = Create();
        tracker.Start(At(0), Window("browser", "Page A"));
        tracker.ForegroundChanged(Window("browser", "Page B"), At(5));
        tracker.Stop(At(10));

        Assert.Equal(2, segments.Count);
        Assert.Equal("Page A", segments[0].Title);
        Assert.Equal("Page B", segments[1].Title);
        Assert.Equal(TimeSpan.FromMinutes(10), segments.Aggregate(TimeSpan.Zero, (total, segment) => total + segment.Duration));
    }

    [Fact]
    public void Backwards_wall_clock_is_clamped()
    {
        var (tracker, segments) = Create();
        tracker.Start(At(0), Window("first"));
        tracker.ForegroundChanged(Window("second"), At(-1));
        tracker.Stop(At(5));

        Assert.Single(segments);
        Assert.Equal("second", segments[0].ProcessName);
        Assert.Equal(TimeSpan.FromMinutes(5), segments[0].Duration);
    }

    [Fact]
    public void Idle_begins_at_threshold_and_ends_on_input()
    {
        var (tracker, segments) = Create();
        tracker.Start(At(0), Window("editor"));
        tracker.Tick(At(8), TimeSpan.FromMinutes(6));
        tracker.Tick(At(20), TimeSpan.Zero);
        tracker.Stop(At(25));

        Assert.Equal(3, segments.Count);
        Assert.Equal(ActivityState.Active, segments[0].State);
        Assert.Equal(At(7), segments[0].End);
        Assert.Equal(ActivityState.Idle, segments[1].State);
        Assert.Equal(At(7), segments[1].Start);
        Assert.Equal(At(20), segments[1].End);
        Assert.Equal(ActivityState.Active, segments[2].State);
    }

    [Fact]
    public void Pause_interval_is_not_recorded()
    {
        var (tracker, segments) = Create();
        tracker.Start(At(0), Window("editor"));
        tracker.Pause(At(4));
        tracker.ResumeTracking(At(10));
        tracker.Stop(At(12));

        Assert.Equal(2, segments.Count);
        Assert.Equal(At(4), segments[0].End);
        Assert.Equal(At(10), segments[1].Start);
    }
}

public sealed class StatsCalculatorTests
{
    private static readonly DateTime Base = new(2026, 12, 20, 10, 0, 0);
    private static DateTime At(int minutes) => Base.AddMinutes(minutes);

    [Fact]
    public void Computes_totals_top_app_and_hour_buckets()
    {
        ActivitySegment[] segments =
        [
            new(At(0), At(30), ActivityState.Active, "editor", "Code"),
            new(At(30), At(75), ActivityState.Active, "browser", "Docs"),
            new(At(75), At(90), ActivityState.Idle, null, null)
        ];

        var summary = StatsCalculator.Compute(segments, Base, Base.AddHours(2));

        Assert.Equal(TimeSpan.FromMinutes(75), summary.Active);
        Assert.Equal(TimeSpan.FromMinutes(15), summary.Idle);
        Assert.Equal("browser", summary.TopApp);
        Assert.Equal(TimeSpan.FromMinutes(60), summary.ByHour[10]);
        Assert.Equal(TimeSpan.FromMinutes(15), summary.ByHour[11]);
    }

    [Fact]
    public void Rejects_overlapping_segments()
    {
        ActivitySegment[] segments =
        [
            new(At(0), At(10), ActivityState.Active, "editor", null),
            new(At(5), At(15), ActivityState.Idle, null, null)
        ];

        Assert.Throws<ArgumentException>(() =>
            StatsCalculator.Compute(segments, Base, Base.AddHours(1)));
    }

    [Fact]
    public void Rejects_reversed_period()
    {
        Assert.Throws<ArgumentException>(() =>
            StatsCalculator.Compute([], Base.AddHours(1), Base));
    }

    [Fact]
    public void Clips_segments_to_requested_period()
    {
        ActivitySegment[] segments =
        [
            new(At(-10), At(20), ActivityState.Active, "editor", null)
        ];

        var summary = StatsCalculator.Compute(segments, At(0), At(10));

        Assert.Equal(TimeSpan.FromMinutes(10), summary.Active);
    }

    [Fact]
    public void Excluded_process_is_not_counted()
    {
        ActivitySegment[] segments =
        [
            new(At(0), At(10), ActivityState.Active, "browser", null),
            new(At(10), At(20), ActivityState.Active, "editor", null)
        ];

        var summary = StatsCalculator.Compute(
            segments, Base, Base.AddHours(1),
            new StatsOptions(ExcludedProcesses: new HashSet<string> { "BROWSER" }));

        Assert.Equal(TimeSpan.FromMinutes(10), summary.Active);
        Assert.Single(summary.ByApp);
        Assert.Contains("editor", summary.ByApp.Keys);
    }

    [Fact]
    public void Heatmap_uses_day_of_week_and_hour()
    {
        ActivitySegment[] segments =
        [
            new(At(0), At(30), ActivityState.Active, "editor", null)
        ];

        var heatmap = StatsCalculator.Heatmap(segments, Base, Base.AddHours(1));

        Assert.Equal(TimeSpan.FromMinutes(30), heatmap[(int)Base.DayOfWeek, Base.Hour]);
    }
}

public sealed class CategorizerTests
{
    [Fact]
    public void Manual_category_overrides_user_rule_and_builtin()
    {
        var rules = new[] { new CategoryRule("chrome", "video", Categories.Entertainment, 10) };
        var categorizer = new Categorizer(rules,
            new Dictionary<string, string> { ["chrome"] = Categories.Work });

        Assert.Equal(Categories.Work, categorizer.Categorize("chrome.exe", "Video"));
    }

    [Fact]
    public void User_rule_overrides_builtin_category()
    {
        var categorizer = new Categorizer(
            [new CategoryRule("chrome", "video", Categories.Entertainment, 10)]);

        Assert.Equal(Categories.Entertainment, categorizer.Categorize("chrome", "A video page"));
        Assert.Equal(Categories.Browsers, categorizer.Categorize("chrome", "Documentation"));
    }
}
