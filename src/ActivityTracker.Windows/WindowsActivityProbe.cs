using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;
using ActivityTracker.Core;

namespace ActivityTracker.Windows;

/// <summary>Безопасное чтение foreground-приложения и idle-интервала. Не перехватывает ввод.</summary>
public static class WindowsActivityProbe
{
    public static WindowInfo? GetForegroundWindowInfo()
    {
        EnsureWindows();
        var handle = GetForegroundWindow();
        if (handle == IntPtr.Zero) return null;

        _ = GetWindowThreadProcessId(handle, out var processId);
        if (processId == 0) return null;

        string processName;
        try
        {
            using var process = Process.GetProcessById((int)processId);
            processName = process.ProcessName;
        }
        catch (ArgumentException) { return null; }
        catch (InvalidOperationException) { return null; }
        catch (System.ComponentModel.Win32Exception) { return null; }

        var title = new StringBuilder(1024);
        _ = GetWindowText(handle, title, title.Capacity);
        return new WindowInfo(processName, title.ToString());
    }

    public static TimeSpan GetIdleDuration()
    {
        EnsureWindows();
        var info = new LastInputInfo { Size = (uint)Marshal.SizeOf<LastInputInfo>() };
        if (!GetLastInputInfo(ref info)) return TimeSpan.Zero;

        // TickCount64 and the 32-bit tick value share the same uptime clock.
        var now = unchecked((uint)Environment.TickCount);
        var elapsedMilliseconds = unchecked(now - info.Time);
        return TimeSpan.FromMilliseconds(elapsedMilliseconds);
    }

    private static void EnsureWindows()
    {
        if (!OperatingSystem.IsWindows())
            throw new PlatformNotSupportedException("ActivityTracker.Windows доступен только в Windows.");
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct LastInputInfo
    {
        public uint Size;
        public uint Time;
    }

    [DllImport("user32.dll")] private static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern int GetWindowText(IntPtr handle, StringBuilder text, int maxCount);
    [DllImport("user32.dll")]
    private static extern uint GetWindowThreadProcessId(IntPtr handle, out uint processId);
    [DllImport("user32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetLastInputInfo(ref LastInputInfo info);
}