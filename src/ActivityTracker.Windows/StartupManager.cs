using Microsoft.Win32;
using System.Reflection;

namespace ActivityTracker.Windows;

/// <summary>Per-user Windows startup registration. No administrator rights are required.</summary>
public static class StartupManager
{
    private const string RunKey = @"Software\Microsoft\Windows\CurrentVersion\Run";
    private const string ValueName = "ActivityTracker";

    public static bool IsEnabled
    {
        get
        {
            using var key = Registry.CurrentUser.OpenSubKey(RunKey, writable: false);
            var registered = key?.GetValue(ValueName) as string;
            return string.Equals(registered, GetLaunchCommand(), StringComparison.OrdinalIgnoreCase);
        }
    }

    public static void SetEnabled(bool enabled)
    {
        using var key = Registry.CurrentUser.CreateSubKey(RunKey, writable: true)
            ?? throw new InvalidOperationException("Could not open the current-user startup registry key.");
        if (!enabled)
        {
            key.DeleteValue(ValueName, throwOnMissingValue: false);
            return;
        }

        key.SetValue(ValueName, GetLaunchCommand(), RegistryValueKind.String);
    }

    private static string GetLaunchCommand()
    {
        var processPath = Environment.ProcessPath
            ?? throw new InvalidOperationException("The application executable path is unavailable.");
        var processName = Path.GetFileNameWithoutExtension(processPath);
        if (string.Equals(processName, "dotnet", StringComparison.OrdinalIgnoreCase))
        {
            var assemblyPath = Assembly.GetEntryAssembly()?.Location;
            if (string.IsNullOrWhiteSpace(assemblyPath))
                throw new InvalidOperationException("The application assembly path is unavailable.");
            return $"\"{processPath}\" \"{assemblyPath}\" --background";
        }
        return $"\"{processPath}\" --background";
    }
}