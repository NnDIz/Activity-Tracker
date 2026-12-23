# Activity Tracker

Windows desktop application for private, local-first analysis of computer activity.

> **Status: active reconstruction, not a release build.** The current desktop implementation lives on the `reconstruction/phase-1-desktop-shell` branch. It has not yet been accepted as a replacement for the existing .NET baseline or validated on a real Windows installation.

## Architecture

- **Native C++17 core:** activity state machine, process categorization, SQLite persistence and CSV safety.
- **Win32 host:** foreground-process sampling, idle detection, session lock/unlock and suspend/resume events.
- **WebView2:** hosts the local HTML/CSS/JavaScript interface on a virtual HTTPS origin. External navigation, new windows and browser permissions are blocked.
- **UI:** overview, timeline, applications, reports, goals and settings screens. Implemented views use native data; no demo activity is fabricated.
- **Local storage:** SQLite database under `%LOCALAPPDATA%\ActivityTracker\activity.sqlite3`. Window-title collection is disabled by default.

## Implemented in the reconstruction branch

- C++17 tracking state machine with active/idle/locked/sleep/pause transitions.
- Read-only Win32 foreground-process and idle-time sampling, with periodic 60-second checkpoints to limit data loss after an unexpected exit.
- SQLite schema versioning, transactional batch writes, range reads and integrity checks.
- Period summaries for today, the last 7 days and the last 30 days.
- Daily and hourly activity aggregation, a 7×24 weekday/hour heatmap, category breakdown, peak-hour detection, application ranking and recent timeline.
- Comparison against the immediately preceding equal-duration interval for active and categorized work/study/programming time.
- Expanded CSV reports with session averages, category totals, peak hour, application rankings and usage shares.
- Native CSV export for timeline and application report.
- Versioned WebView2 message bridge with a command allowlist, origin checks, request-size limits and structured errors.
- Persistent application exclusions and manual per-process category overrides, applied to analytics and timeline.
- Windows notification-area icon with restore, pause/resume collection and explicit exit actions.
- Responsive HTML/CSS/JS dashboard and explicit empty/error states.

## Not implemented yet

- Full parity with all legacy .NET behavior (including title-based editable category rules and remaining saved settings).
- Installer, uninstaller, auto-start configuration and update/rollback mechanism.
- Configurable local history retention (30/90/180/365 days or unlimited) and clear-all history control; selective deletion and backup/restore remain unimplemented.
- PDF/XLSX exports; previous-period comparisons are now available in the dashboard for active and categorized work/study/programming time.
- Automated UI/integration tests and real-device validation at 100%, 125%, 150% and 200% DPI.
- Final privacy settings screen and user-facing control over title collection.

The disabled Goals and category-rule controls are intentionally not presented as working features. The dashboard includes comparison indicators for active and categorized work/study/programming time; dedicated comparison charts are not implemented.

## Existing .NET baseline

The `.NET 8` projects in `src/` and `tests/` are retained as a legacy/reference implementation while parity is verified. They are still built by `Activity-Tracker.sln` and the baseline CI workflow. They are not the host for the new WebView2 desktop interface.

## Build and test

### .NET baseline

```powershell
dotnet build --configuration Release
dotnet run --no-build --configuration Release --project tests/ActivityTracker.Core.Tests
```

### Native core and Windows desktop app

Install CMake, a C++17 compiler, vcpkg dependencies from `vcpkg.json`, and the pinned Microsoft WebView2 SDK (Windows only).

```powershell
cmake -S native -B build/native -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" -DVCPKG_MANIFEST_DIR="$PWD" -DVCPKG_INSTALLED_DIR="$PWD/vcpkg_installed" -DWEBVIEW2_SDK_DIR="$PWD/packages/Microsoft.Web.WebView2/build/native"
cmake --build build/native --config Release
ctest --test-dir build/native -C Release --output-on-failure
```

Linux CI builds and tests the portable core only. The Windows CI additionally compiles the Win32/WebView2 desktop host.

## Project documentation

- [Phase 1 reconstruction plan and acceptance gates](docs/reconstruction/PHASE_1.md)
- [UI ↔ native protocol and security boundary](docs/reconstruction/UI_PROTOCOL.md)

## Data and privacy

Activity data is stored locally. The collector records the foreground process name and idle/system state; window titles are opt-in and disabled in the current Windows host. It does not install keyboard hooks, capture typed input, read the clipboard, take screenshots or inspect browser page contents.

Do not commit local databases, exported reports, logs, build directories or user data.
