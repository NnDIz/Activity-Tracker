# Reconstruction — Phase 1: Activity Tracker

## Goal

Turn Activity Tracker into a complete Windows desktop application with a native C++ core and host, and an HTML/CSS/JavaScript interface. Preserve the behavior of the existing tested core while porting it; do not silently change tracking semantics.

## Repository baseline (audited 2026-12-23)

- The default branch contains a .NET 8 core library and a console-style test harness.
- Existing core features: activity segments, idle/locked/sleep/pause state transitions, process categorization, period statistics, heatmap, comparisons, exclusions, and CSV export.
- The README explicitly marks Win32 integration, SQLite persistence, desktop UI, charts, calendar, PDF/XLSX export, tray, goals, updater, and release CI as not implemented.
- Current CI builds the .NET solution and runs the existing core tests.
- No desktop UI project exists in the current repository tree.

## Target architecture

- **Native C++17/20 layer:** Windows session and foreground-window observation, idle detection, lifecycle events, SQLite persistence, secure IPC boundary, tray integration, installer/update integration.
- **HTML/CSS/JavaScript layer:** all visible screens, navigation, cards, charts, tables, dialogs, settings, onboarding, empty/loading/error states.
- **WebView2:** presentation host only. The UI must not directly access arbitrary filesystem paths or invoke unrestricted shell commands.
- **Contracts:** versioned JSON messages with validated commands and typed responses. Reject unknown commands and malformed payloads.
- **Time model:** store timestamps consistently (UTC internally, local timezone only for presentation); handle daylight-saving transitions and clock changes explicitly.
- **Data ownership:** SQLite is the source of truth. UI state is derived from persisted records and native responses, never from mock/demo values in production.

## Migration rules

1. Port the existing C# core behavior into C++ with parity tests before removing or bypassing the C# implementation.
2. Keep the existing .NET tests running until equivalent C++ tests cover the same edge cases.
3. No fake metrics or sample activity in production screens.
4. Tracking must have explicit pause/resume controls and a visible indicator when collection is paused or unavailable.
5. The app must not collect passwords, typed text, screenshots, clipboard contents, or browser page contents. Store only the minimum process/window metadata needed for the stated analytics.
6. Provide configurable exclusions and a clear way to delete local history.
7. Make all background workers stoppable and ensure shutdown flushes pending records safely.
8. Keep the UI responsive during indexing, statistics calculations, exports, and database maintenance.

## Visual and rendering quality

- Use system-aware DPI handling and test 100%, 125%, 150%, and 200% scaling.
- Use crisp text rendering; do not scale text using CSS transforms.
- Use a consistent local font stack with explicit font weights and line heights.
- Respect Windows text scaling and minimum window sizes.
- Use semantic HTML, keyboard navigation, visible focus, adequate contrast, and reduced-motion preferences.
- Animations must never delay or obscure data, controls, or status messages.

## Planned screens

1. Overview: today's active time, idle time, top applications, category breakdown, daily target, current tracking state.
2. Timeline: chronological activity segments with filters and detail inspection.
3. Applications: usage totals, categories, rules, manual overrides, exclusions.
4. Calendar and heatmap: day/week/month navigation and activity density.
5. Reports: period comparisons, trends, session statistics, CSV/PDF/XLSX export.
6. Goals: daily/weekly targets and progress.
7. Settings: idle threshold, startup behavior, privacy, storage, backup, theme, update channel.
8. History and maintenance: storage usage, data retention, export, delete selected range, clear all data with confirmation.

## Release gates

- C++ unit tests cover the full existing core behavior and edge cases.
- Integration tests cover Win32 event collection, persistence, pause/resume, crash recovery, and clean shutdown.
- UI tests cover navigation, keyboard operation, empty/loading/error states, and 100–200% DPI scaling.
- CI builds a clean x64 release from a fresh checkout and runs all tests.
- Installer/uninstaller preserve user data by default and provide an explicit data-removal option.
- Update mechanism verifies package integrity and supports rollback or safe recovery.
- No known critical/high security issue remains open at release.
- README, privacy explanation, changelog, versioning, and release artifacts are complete.

## Work status

- [x] Repository inventory and baseline review.
- [x] Phase 1 issue created.
- [x] Reconstruction branch created.
- [x] Add the first C++ session-tracking core slice and regression tests (full parity with all .NET stats behavior remains pending).
- [x] Add a read-only Win32 sampler for foreground process metadata and idle duration (session event integration and SQLite persistence remain pending).
- [x] Define the versioned UI/native IPC contract (WebView2 host implementation remains pending).
- [x] Add the initial HTML/CSS/JS interface shell (production data views and complete interactions remain pending).
- [ ] Port complete statistics and heatmap behavior; implement exports, tray, goals, installer and updater.
- [ ] Complete current CI on the latest commit and validate on real Windows hardware at 100–200% DPI.

This plan is a target specification, not a claim that the listed features are already implemented or tested.


## Progress update (2026-12-23)

Implemented in this branch:
- C++17 session state machine, including restart reset, case-insensitive process comparison, idle threshold boundaries, lock/sleep, pause/resume, flush and clock rollback tests.
- C++ process categorization with manual override, prioritized user rules and built-in categories.
- CSV escaping and formula-injection guard, including leading whitespace.
- Win32 foreground-process sampler and idle-time query. Window-title collection is disabled by default and opt-in only.
- Initial multi-page HTML/CSS/JS shell and versioned message protocol.
- CI checks JavaScript syntax and builds/tests the native core on Windows and Linux.
- Git ignore rules exclude local activity databases, logs, exports and build output.

The native core and sampler had successful Windows/Linux CI on earlier commits in this branch. The newest privacy and ignore-rule changes must still pass the latest workflow run. The UI has syntax validation but has not yet been visually exercised inside a real WebView2 host.


## Desktop host implementation update (2026-12-23)

Added the first Windows desktop-host implementation slice on the reconstruction branch:
- Win32 application entry point with Per-Monitor V2 DPI awareness, minimum window bounds, and a one-second sampling loop.
- WebView2 host using a virtual HTTPS asset origin mapped to the packaged local UI directory.
- Navigation is restricted to the app asset origin; new windows are blocked; browser permissions are denied; developer tools and context menus are disabled.
- A version-1 JSON message bridge with a 16 KiB request limit, message-shape checks, explicit command allowlist, and structured unsupported-command errors.
- The bridge now reads persisted SQLite segments to produce real period totals and top-application usage; it does not fabricate metrics.
- Pause/resume commands are connected to the native SessionTracker rather than merely changing a UI flag.
- Windows session lock/unlock and suspend/resume notifications are wired into the tracker.
- Window-title collection is now actually skipped unless explicitly enabled; process names remain the default tracking metadata.
- WebView2 SDK is pinned to Microsoft.Web.WebView2 1.0.4402.50 in the Windows CI setup; nlohmann-json is added through the vcpkg manifest.

Important limitations still open:
- The Windows WebView2 target has not yet passed CI or been launched on a real Windows machine.
- The UI currently receives summary metrics and top applications. Timeline rows, hourly chart, heatmap, category editing, goals, exports, and settings persistence still need implementation.
- Session collection is currently timer-based. More complete recovery, startup/shutdown edge cases, and battery/sleep validation are still required.
- The WebView2 Runtime must be present on the target machine; installer/bootstrapper work is not included in this slice.
- No installer or updater is produced by this milestone.

Treat this as an integration milestone under active validation, not a release-ready desktop application.
