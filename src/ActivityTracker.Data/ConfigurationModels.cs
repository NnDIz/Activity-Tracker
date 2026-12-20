using ActivityTracker.Core;

namespace ActivityTracker.Data;

public sealed record CategoryConfiguration(
    IReadOnlyList<string> UserCategories,
    IReadOnlyList<CategoryRule> Rules,
    IReadOnlyDictionary<string, string> ManualCategories);

public sealed record ActivityGoal(
    string Name,
    string Metric,
    string TargetName,
    long TargetSeconds,
    string Period,
    bool IsEnabled = true);
