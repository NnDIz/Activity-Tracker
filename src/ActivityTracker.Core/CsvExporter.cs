using System.Text;

namespace ActivityTracker.Core;

public static class CsvExporter
{
    private const char Sep = ';';

    public static string Export(PeriodSummary s)
    {
        ArgumentNullException.ThrowIfNull(s);
        var sb = new StringBuilder();
        void Row(params string[] cells) => sb.Append(string.Join(Sep, cells.Select(Escape))).Append("\r\n");

        Row("Показатель", "Значение");
        Row("Активное время", Fmt(s.Active));
        Row("Время работы", Fmt(s.Work));
        Row("Бездействие", Fmt(s.Idle));
        Row("Блокировка", Fmt(s.Locked));
        Row("Сон", Fmt(s.Sleep));
        Row("Приложений", s.AppCount.ToString());
        Row("Сессий", s.Sessions.ToString());
        Row("Средняя сессия", Fmt(s.AverageSession));
        Row("Самый активный час", s.PeakHour?.ToString() ?? "");
        sb.Append("\r\n");
        Row("Приложение", "Секунды", "Время");
        foreach (var (app, t) in s.ByApp.OrderByDescending(x => x.Value))
            Row(app, ((long)t.TotalSeconds).ToString(), Fmt(t));
        if (s.ByCategory.Count > 0)
        {
            sb.Append("\r\n");
            Row("Категория", "Секунды", "Время");
            foreach (var (cat, t) in s.ByCategory.OrderByDescending(x => x.Value))
                Row(cat, ((long)t.TotalSeconds).ToString(), Fmt(t));
        }
        return sb.ToString();
    }

    public static void WriteFile(string path, PeriodSummary s) =>
        File.WriteAllText(path, Export(s), new UTF8Encoding(encoderShouldEmitUTF8Identifier: true));

    public static string Fmt(TimeSpan t) => $"{(int)t.TotalHours}:{t.Minutes:00}:{t.Seconds:00}";

    /// <summary>Экранирование + защита от CSV-инъекции, включая пробелы перед формулой.</summary>
    public static string Escape(string v)
    {
        ArgumentNullException.ThrowIfNull(v);
        var i = 0;
        while (i < v.Length && (char.IsWhiteSpace(v[i]) || v[i] == '\uFEFF')) i++;
        if (i < v.Length && "=+-@".Contains(v[i])) v = v.Insert(i, "'");
        return v.IndexOfAny([Sep, '"', '\n', '\r']) >= 0 ? "\"" + v.Replace("\"", "\"\"") + "\"" : v;
    }
}