namespace ActivityTracker.Core;

public sealed record StatsOptions(bool CountIdleAsWork = false, IReadOnlySet<string>? ExcludedProcesses = null);

public sealed record PeriodSummary(
    TimeSpan Active, TimeSpan Idle, TimeSpan Locked, TimeSpan Sleep, TimeSpan Work,
    int AppCount, int Sessions, string? TopApp, TimeSpan TopAppTime, int? PeakHour, TimeSpan AverageSession,
    IReadOnlyDictionary<string, TimeSpan> ByApp, IReadOnlyDictionary<string, TimeSpan> ByCategory,
    TimeSpan[] ByHour);

public static class StatsCalculator
{
    public static PeriodSummary Compute(IEnumerable<ActivitySegment> segments, DateTime from, DateTime to,
        StatsOptions? options = null, Categorizer? categorizer = null)
    {
        options ??= new StatsOptions();
        var list = Clip(segments, from, to, options);

        TimeSpan active = default, idle = default, locked = default, sleep = default;
        var byApp = new Dictionary<string, TimeSpan>(StringComparer.OrdinalIgnoreCase);
        var byCat = new Dictionary<string, TimeSpan>(StringComparer.Ordinal);
        var byHour = new TimeSpan[24];
        var sessions = new List<TimeSpan>();

        string? sessProc = null; DateTime sessEnd = default; TimeSpan sessLen = default;
        void FlushSession()
        {
            if (sessProc != null) sessions.Add(sessLen);
            sessProc = null; sessLen = default;
        }

        foreach (var s in list)
        {
            var d = s.Duration;
            switch (s.State)
            {
                case ActivityState.Idle: idle += d; FlushSession(); continue;
                case ActivityState.Locked: locked += d; FlushSession(); continue;
                case ActivityState.Sleep: sleep += d; FlushSession(); continue;
            }
            active += d;
            ForEachHourPiece(s.Start, s.End, (cur, e) => byHour[cur.Hour] += e - cur);
            if (s.ProcessName is null) { FlushSession(); continue; }

            byApp[s.ProcessName] = byApp.GetValueOrDefault(s.ProcessName) + d;
            if (categorizer != null)
            {
                var cat = categorizer.Categorize(s.ProcessName, s.Title);
                byCat[cat] = byCat.GetValueOrDefault(cat) + d;
            }
            if (sessProc != null && string.Equals(sessProc, s.ProcessName, StringComparison.OrdinalIgnoreCase) && s.Start == sessEnd)
                sessLen += d;
            else { FlushSession(); sessProc = s.ProcessName; sessLen = d; }
            sessEnd = s.End;
        }
        FlushSession();

        var top = byApp.OrderByDescending(kv => kv.Value).Cast<KeyValuePair<string, TimeSpan>?>().FirstOrDefault();
        int? peak = null; var max = TimeSpan.Zero;
        for (int h = 0; h < 24; h++) if (byHour[h] > max) { max = byHour[h]; peak = h; }
        var avg = sessions.Count == 0 ? TimeSpan.Zero : TimeSpan.FromTicks(sessions.Sum(x => x.Ticks) / sessions.Count);

        return new PeriodSummary(active, idle, locked, sleep, options.CountIdleAsWork ? active + idle : active,
            byApp.Count, sessions.Count, top?.Key, top?.Value ?? TimeSpan.Zero, peak, avg, byApp, byCat, byHour);
    }

    public static TimeSpan[,] Heatmap(IEnumerable<ActivitySegment> segments, DateTime from, DateTime to, StatsOptions? options = null)
    {
        var map = new TimeSpan[7, 24];
        foreach (var s in Clip(segments, from, to, options ?? new StatsOptions()).Where(x => x.State == ActivityState.Active))
            ForEachHourPiece(s.Start, s.End, (cur, e) => map[(int)cur.DayOfWeek, cur.Hour] += e - cur);
        return map;
    }

    public static double? PercentChange(TimeSpan current, TimeSpan previous) =>
        previous <= TimeSpan.Zero ? null : (current - previous).TotalSeconds / previous.TotalSeconds * 100.0;

    private static List<ActivitySegment> Clip(IEnumerable<ActivitySegment> segments, DateTime from, DateTime to, StatsOptions options)
    {
        ArgumentNullException.ThrowIfNull(segments);
        if (to < from) throw new ArgumentException("Конец периода не может быть раньше начала.", nameof(to));

        var result = new List<ActivitySegment>();
        foreach (var s in segments)
        {
            if (s is null) throw new ArgumentException("Список содержит пустой сегмент.", nameof(segments));
            if (s.End < s.Start) throw new ArgumentException("Сегмент имеет отрицательную длительность.", nameof(segments));
            if (s.End == s.Start) continue;
            if (s.State == ActivityState.Active && s.ProcessName != null && options.ExcludedProcesses != null &&
                options.ExcludedProcesses.Contains(s.ProcessName, StringComparer.OrdinalIgnoreCase)) continue;
            var start = s.Start < from ? from : s.Start;
            var end = s.End > to ? to : s.End;
            if (end > start) result.Add(s with { Start = start, End = end });
        }

        result.Sort((a, b) => a.Start.CompareTo(b.Start));
        for (int i = 1; i < result.Count; i++)
            if (result[i].Start < result[i - 1].End)
                throw new ArgumentException("Сегменты активности пересекаются; статистика не может безопасно суммировать такие данные.", nameof(segments));
        return result;
    }

    private static void ForEachHourPiece(DateTime start, DateTime end, Action<DateTime, DateTime> piece)
    {
        var cur = start;
        while (cur < end)
        {
            var next = new DateTime(cur.Year, cur.Month, cur.Day, cur.Hour, 0, 0, cur.Kind).AddHours(1);
            var e = next < end ? next : end;
            piece(cur, e);
            cur = e;
        }
    }
}