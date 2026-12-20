namespace ActivityTracker.Core;

public static class Categories
{
    public const string Work = "Работа";
    public const string Study = "Учёба";
    public const string Programming = "Программирование";
    public const string Communication = "Общение";
    public const string Entertainment = "Развлечения";
    public const string Games = "Игры";
    public const string Multimedia = "Мультимедиа";
    public const string Browsers = "Браузеры";
    public const string System = "Системные приложения";
    public const string Other = "Другое";

    public static readonly IReadOnlyList<string> Builtin =
        [Work, Study, Programming, Communication, Entertainment, Games, Multimedia, Browsers, System, Other];
}

/// <summary>Пользовательское правило: совпадение по процессу и/или подстроке заголовка.</summary>
public sealed record CategoryRule(string? Process, string? TitleContains, string Category, int Priority = 0);

/// <summary>Порядок: ручное назначение процесса → правила пользователя (по приоритету) → встроенные → «Другое».</summary>
public sealed class Categorizer
{
    private static readonly Dictionary<string, string> Defaults = Build();

    private readonly List<CategoryRule> _rules;
    private readonly Dictionary<string, string> _manual;

    public Categorizer(IEnumerable<CategoryRule>? userRules = null, IReadOnlyDictionary<string, string>? manual = null)
    {
        _rules = (userRules ?? []).OrderByDescending(r => r.Priority).ToList();
        _manual = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        if (manual != null)
            foreach (var (k, v) in manual) _manual[Normalize(k)] = v;
    }

    public static string Normalize(string process)
    {
        var p = process.Trim();
        if (p.EndsWith(".exe", StringComparison.OrdinalIgnoreCase)) p = p[..^4];
        return p.ToLowerInvariant();
    }

    public string Categorize(string? process, string? title)
    {
        if (string.IsNullOrWhiteSpace(process)) return Categories.Other;
        var key = Normalize(process);
        if (_manual.TryGetValue(key, out var m)) return m;
        foreach (var r in _rules)
        {
            if (r.Process is null && r.TitleContains is null) continue;
            if (r.Process != null && Normalize(r.Process) != key) continue;
            if (r.TitleContains != null &&
                (title is null || !title.Contains(r.TitleContains, StringComparison.OrdinalIgnoreCase))) continue;
            return r.Category;
        }
        return Defaults.TryGetValue(key, out var d) ? d : Categories.Other;
    }

    private static Dictionary<string, string> Build()
    {
        var d = new Dictionary<string, string>();
        void Add(string cat, params string[] procs) { foreach (var p in procs) d[p] = cat; }
        Add(Categories.Programming, "code", "devenv", "rider64", "idea64", "pycharm64", "webstorm64",
            "sublime_text", "notepad++", "windowsterminal", "cmd", "powershell", "pwsh", "githubdesktop");
        Add(Categories.Browsers, "chrome", "msedge", "firefox", "opera", "brave", "vivaldi", "yandex");
        Add(Categories.Communication, "telegram", "discord", "slack", "teams", "ms-teams", "skype", "whatsapp", "zoom");
        Add(Categories.Multimedia, "vlc", "spotify", "mpv", "potplayer", "wmplayer");
        Add(Categories.Games, "steam", "epicgameslauncher");
        Add(Categories.Work, "winword", "excel", "powerpnt", "outlook", "onenote", "notion", "obsidian");
        Add(Categories.Study, "anki");
        Add(Categories.System, "explorer", "taskmgr", "mmc", "regedit", "systemsettings", "searchhost",
            "shellexperiencehost", "lockapp", "applicationframehost");
        return d;
    }
}
