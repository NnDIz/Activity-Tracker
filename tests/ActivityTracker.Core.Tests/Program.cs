using ActivityTracker.Core;

int passed = 0, failed = 0;
void Test(string name, Action a)
{
    try { a(); passed++; Console.WriteLine("PASS " + name); }
    catch (Exception e) { failed++; Console.WriteLine("FAIL " + name + ": " + e.Message); }
}
void Eq<T>(T exp, T act, string? m = null)
{
    if (!EqualityComparer<T>.Default.Equals(exp, act)) throw new Exception($"expected {exp}, got {act} {m}");
}

var B = new DateTime(2026, 12, 20, 10, 0, 0); // воскресенье
DateTime M(int min) => B.AddMinutes(min);
WindowInfo W(string p, string t = "") => new(p, t);
(SessionTracker t, List<ActivitySegment> o) New(int idleMin = 5)
{
    var o = new List<ActivitySegment>();
    return (new SessionTracker(TimeSpan.FromMinutes(idleMin), o.Add), o);
}

// ---------- SessionTracker ----------
Test("title change is preserved as a separate detail segment", () =>
{
    var (t, o) = New();
    t.Start(M(0), W("chrome", "A"));
    t.ForegroundChanged(W("chrome", "B"), M(5));
    t.Stop(M(10));
    Eq(2, o.Count); Eq("A", o[0].Title); Eq("B", o[1].Title);
    Eq(TimeSpan.FromMinutes(10), o.Aggregate(TimeSpan.Zero, (total, segment) => total + segment.Duration));
});
Test("restarting tracker clears stale lock, sleep and idle flags", () =>
{
    var (t, o) = New();
    t.Start(M(0), W("old"));
    t.Locked(M(1));
    t.Suspending(M(2));
    t.Stop(M(3));
    t.Start(M(10), W("fresh"));
    t.Stop(M(12));
    Eq(4, o.Count);
    Eq(ActivityState.Sleep, o[2].State);
    Eq(ActivityState.Active, o[3].State);
    Eq("fresh", o[3].ProcessName);
    Eq(M(10), o[3].Start);
});
Test("app switch creates two segments", () =>
{
    var (t, o) = New();
    t.Start(M(0), W("chrome"));
    t.ForegroundChanged(W("code"), M(5));
    t.Stop(M(8));
    Eq(2, o.Count); Eq("chrome", o[0].ProcessName); Eq("code", o[1].ProcessName); Eq(M(5), o[1].Start);
});
Test("idle starts threshold after last input, ends at next input", () =>
{
    var (t, o) = New(5);
    t.Start(M(0), W("code"));
    t.Tick(M(3), TimeSpan.FromMinutes(1));
    t.Tick(M(8), TimeSpan.FromMinutes(6));   // последний ввод на 2-й минуте → простой с 7-й
    t.Tick(M(20), TimeSpan.Zero);            // ввод на 20-й
    t.Stop(M(25));
    Eq(3, o.Count);
    Eq(ActivityState.Active, o[0].State); Eq(M(7), o[0].End);
    Eq(ActivityState.Idle, o[1].State); Eq(M(7), o[1].Start); Eq(M(20), o[1].End);
    Eq(ActivityState.Active, o[2].State); Eq("code", o[2].ProcessName);
});
Test("lock and unlock", () =>
{
    var (t, o) = New();
    t.Start(M(0), W("code"));
    t.Locked(M(3)); t.Unlocked(M(10)); t.Stop(M(12));
    Eq(3, o.Count); Eq(ActivityState.Locked, o[1].State); Eq(M(3), o[1].Start); Eq(M(10), o[1].End);
});
Test("sleep and resume", () =>
{
    var (t, o) = New();
    t.Start(M(0), W("code"));
    t.Suspending(M(5)); t.Resumed(M(60));
    t.Tick(M(61), TimeSpan.FromSeconds(30));
    t.Stop(M(65));
    Eq(ActivityState.Sleep, o[1].State); Eq(TimeSpan.FromMinutes(55), o[1].Duration);
    Eq(3, o.Count); Eq(ActivityState.Active, o[2].State);
});
Test("idle while locked does not override lock", () =>
{
    var (t, o) = New();
    t.Start(M(0), W("code"));
    t.Locked(M(1));
    t.Tick(M(10), TimeSpan.FromMinutes(9));
    t.Unlocked(M(12));
    t.Stop(M(13));
    Eq(3, o.Count); Eq(ActivityState.Locked, o[1].State); Eq(M(12), o[1].End); Eq(ActivityState.Active, o[2].State);
});
Test("pause records nothing", () =>
{
    var (t, o) = New();
    t.Start(M(0), W("code"));
    t.Pause(M(4)); t.ResumeTracking(M(10)); t.Stop(M(12));
    Eq(2, o.Count); Eq(M(4), o[0].End); Eq(M(10), o[1].Start);
});
Test("clock going backwards is clamped", () =>
{
    var (t, o) = New();
    t.Start(M(0), W("a"));
    t.ForegroundChanged(W("b"), M(-1));
    t.Stop(M(5));
    Eq(1, o.Count); Eq("b", o[0].ProcessName); Eq(TimeSpan.FromMinutes(5), o[0].Duration);
});
Test("flush emits partial and continues", () =>
{
    var (t, o) = New();
    t.Start(M(0), W("a"));
    t.Flush(M(5)); t.Stop(M(8));
    Eq(2, o.Count); Eq(M(5), o[0].End); Eq(M(5), o[1].Start); Eq(M(8), o[1].End);
});

// ---------- StatsCalculator ----------
var segs = new[]
{
    new ActivitySegment(M(0), M(30), ActivityState.Active, "code", "x"),
    new ActivitySegment(M(30), M(75), ActivityState.Active, "chrome", "y"),
    new ActivitySegment(M(75), M(90), ActivityState.Idle, null, null),
};
Test("summary totals, hours, top app", () =>
{
    var s = StatsCalculator.Compute(segs, B, B.AddHours(2));
    Eq(TimeSpan.FromMinutes(75), s.Active); Eq(TimeSpan.FromMinutes(15), s.Idle);
    Eq(2, s.AppCount); Eq(2, s.Sessions); Eq("chrome", s.TopApp);
    Eq(TimeSpan.FromMinutes(60), s.ByHour[10]); Eq(TimeSpan.FromMinutes(15), s.ByHour[11]); Eq(10, s.PeakHour);
    Eq(TimeSpan.FromMinutes(37.5), s.AverageSession);
});
Test("idle counted as work by option", () =>
{
    var s = StatsCalculator.Compute(segs, B, B.AddHours(2), new StatsOptions(CountIdleAsWork: true));
    Eq(TimeSpan.FromMinutes(90), s.Work);
});
Test("excluded apps removed", () =>
{
    var s = StatsCalculator.Compute(segs, B, B.AddHours(2), new StatsOptions(ExcludedProcesses: new HashSet<string> { "CHROME" }));
    Eq(TimeSpan.FromMinutes(30), s.Active); Eq(1, s.AppCount);
});
Test("period clipping", () =>
{
    var s = StatsCalculator.Compute(segs, M(15), B.AddHours(2));
    Eq(TimeSpan.FromMinutes(60), s.Active);
});
Test("contiguous same-app segments form one session", () =>
{
    var two = new[]
    {
        new ActivitySegment(M(0), M(5), ActivityState.Active, "chrome", null),
        new ActivitySegment(M(5), M(9), ActivityState.Active, "chrome", null),
    };
    var s = StatsCalculator.Compute(two, B, B.AddHours(1));
    Eq(1, s.Sessions); Eq(TimeSpan.FromMinutes(9), s.AverageSession);
});
Test("overlapping input segments are rejected", () =>
{
    var overlapping = new[]
    {
        new ActivitySegment(M(0), M(10), ActivityState.Active, "a", null),
        new ActivitySegment(M(5), M(15), ActivityState.Idle, null, null)
    };
    try { StatsCalculator.Compute(overlapping, B, B.AddHours(1)); }
    catch (ArgumentException) { return; }
    throw new Exception("expected overlap validation");
});
Test("invalid period is rejected", () =>
{
    try { StatsCalculator.Compute(segs, B.AddHours(2), B); }
    catch (ArgumentException) { return; }
    throw new Exception("expected invalid period validation");
});
Test("percent change", () =>
{
    Eq(100.0, StatsCalculator.PercentChange(TimeSpan.FromMinutes(60), TimeSpan.FromMinutes(30))!.Value);
    Eq<double?>(null, StatsCalculator.PercentChange(TimeSpan.FromMinutes(5), TimeSpan.Zero));
});
Test("heatmap uses weekday and hour", () =>
{
    var map = StatsCalculator.Heatmap(segs, B, B.AddHours(2));
    Eq(TimeSpan.FromMinutes(60), map[(int)DayOfWeek.Sunday, 10]);
});
Test("empty data gives empty summary", () =>
{
    var s = StatsCalculator.Compute([], B, B.AddHours(1));
    Eq(0, s.AppCount); Eq<string?>(null, s.TopApp); Eq<int?>(null, s.PeakHour);
});

// ---------- Categorizer ----------
Test("builtin, normalization and fallback", () =>
{
    var c = new Categorizer();
    Eq(Categories.Browsers, c.Categorize("Chrome.exe", null));
    Eq(Categories.Programming, c.Categorize("code", null));
    Eq(Categories.Other, c.Categorize("unknownapp", null));
});
Test("priority: manual > user rule > builtin", () =>
{
    var rules = new[] { new CategoryRule("chrome", "youtube", Categories.Entertainment, 5) };
    var c = new Categorizer(rules);
    Eq(Categories.Entertainment, c.Categorize("chrome", "Cats - YouTube"));
    Eq(Categories.Browsers, c.Categorize("chrome", "Docs"));
    var m = new Categorizer(rules, new Dictionary<string, string> { ["chrome"] = Categories.Work });
    Eq(Categories.Work, m.Categorize("chrome", "Cats - YouTube"));
});

// ---------- CSV ----------
Test("csv escaping and formula-injection guard", () =>
{
    Eq("\"a;b\"", CsvExporter.Escape("a;b"));
    Eq("\"say \"\"hi\"\"\"", CsvExporter.Escape("say \"hi\""));
    Eq("'=cmd", CsvExporter.Escape("=cmd"));
    Eq("  '=cmd", CsvExporter.Escape("  =cmd"));
    var csv = CsvExporter.Export(StatsCalculator.Compute(segs, B, B.AddHours(2)));
    if (!csv.Contains("chrome;2700;0:45:00")) throw new Exception("missing app row:\n" + csv);
});

Console.WriteLine($"\n{passed} passed, {failed} failed");
return failed == 0 ? 0 : 1;
