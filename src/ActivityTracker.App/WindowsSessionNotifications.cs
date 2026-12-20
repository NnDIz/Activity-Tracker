using System.Runtime.InteropServices;
using System.Windows.Interop;

namespace ActivityTracker.App;

/// <summary>Receives Windows lock/unlock and suspend/resume notifications for a WPF window.</summary>
public sealed class WindowsSessionNotifications : IDisposable
{
    private const int WmPowerBroadcast = 0x0218;
    private const int WmWtsSessionChange = 0x02B1;
    private const int PbtApmSuspend = 0x0004;
    private const int PbtApmResumeSuspend = 0x0007;
    private const int PbtApmResumeCritical = 0x0006;
    private const int PbtApmResumeAutomatic = 0x0012;
    private const int WtsSessionLock = 0x7;
    private const int WtsSessionUnlock = 0x8;
    private const int NotifyForThisSession = 0;

    private readonly HwndSource _source;
    private readonly Func<DateTime> _utcNow;
    private readonly Action<DateTime> _locked;
    private readonly Action<DateTime> _unlocked;
    private readonly Action<DateTime> _suspending;
    private readonly Action<DateTime> _resumed;
    private bool _registered;
    private bool _disposed;

    public bool SessionNotificationsAvailable => _registered;

    public WindowsSessionNotifications(IntPtr windowHandle, Func<DateTime> utcNow, Action<DateTime> locked,
        Action<DateTime> unlocked, Action<DateTime> suspending, Action<DateTime> resumed)
    {
        if (!OperatingSystem.IsWindows())
            throw new PlatformNotSupportedException("Windows session notifications require Windows.");
        _utcNow = utcNow ?? throw new ArgumentNullException(nameof(utcNow));
        _locked = locked ?? throw new ArgumentNullException(nameof(locked));
        _unlocked = unlocked ?? throw new ArgumentNullException(nameof(unlocked));
        _suspending = suspending ?? throw new ArgumentNullException(nameof(suspending));
        _resumed = resumed ?? throw new ArgumentNullException(nameof(resumed));
        _source = HwndSource.FromHwnd(windowHandle)
            ?? throw new ArgumentException("The window handle is not attached to a WPF HwndSource.", nameof(windowHandle));
        _source.AddHook(WindowProc);
        _registered = WTSRegisterSessionNotification(windowHandle, NotifyForThisSession);
    }

    private IntPtr WindowProc(IntPtr hwnd, int message, IntPtr wParam, IntPtr lParam, ref bool handled)
    {
        var now = _utcNow();
        if (message == WmWtsSessionChange)
        {
            var reason = unchecked((int)wParam.ToInt64());
            if (reason == WtsSessionLock) _locked(now);
            else if (reason == WtsSessionUnlock) _unlocked(now);
        }
        else if (message == WmPowerBroadcast)
        {
            var reason = unchecked((int)wParam.ToInt64());
            if (reason == PbtApmSuspend) _suspending(now);
            else if (reason is PbtApmResumeSuspend or PbtApmResumeCritical or PbtApmResumeAutomatic)
                _resumed(now);
        }
        return IntPtr.Zero;
    }

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        _source.RemoveHook(WindowProc);
        if (_registered)
        {
            _ = WTSUnRegisterSessionNotification(_source.Handle);
            _registered = false;
        }
    }

    [DllImport("wtsapi32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool WTSRegisterSessionNotification(IntPtr hWnd, int flags);

    [DllImport("wtsapi32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool WTSUnRegisterSessionNotification(IntPtr hWnd);
}