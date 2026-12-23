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

## Work status (current snapshot)

- [x] Repository inventory and baseline review.
- [x] Reconstruction branch and draft PR; `main` remains unchanged.
- [x] C++17 activity state machine and regression tests.
- [x] Win32 foreground-process sampler, idle detection and session/power notifications.
- [x] SQLite persistence with transactional writes, range reads, integrity checks and guarded schema versioning.
- [x] WebView2 host, local virtual origin, navigation/permission restrictions and versioned IPC allowlist.
- [x] Period summaries, hourly/daily aggregation, application ranking and recent timeline.
- [x] Native CSV export for timeline and application report.
- [x] HTML/CSS/JS data views, empty/error states and responsive layout.
- [ ] Complete parity with legacy .NET behavior beyond the now-persisted process exclusions and manual category overrides.
- [x] Add persisted retention preference and clear-all history command.
- [x] Add persisted process exclusions and manual category overrides to settings and analytics.
- [x] Add a Windows notification-area icon with restore, pause/resume and exit controls.
- [ ] Implement goals, selective deletion/backup, installer, updater and rollback.
- [ ] Add automated UI/integration tests and validate on real Windows hardware at 100–200% DPI.
- [x] Linux native CI and .NET Release build/tests pass after settings changes; Windows native CI is still running.

The checked items indicate code has been added to this branch; they do not imply release acceptance or successful testing on every commit. The current head `32e8eed4d2c6c92d5ee594a274c45a14f520351b` passed native C++ build/tests on Windows and Linux, UI JavaScript syntax checks on both platforms, and the .NET Release build/test workflow. Real-device validation remains outstanding.

## Progress update (2026-12-23)

Implemented in this branch:
- C++17 session state machine, including restart reset, case-insensitive process comparison, idle threshold boundaries, lock/sleep, pause/resume, flush and clock rollback tests.
- C++ process categorization with manual override, prioritized user rules and built-in categories.
- CSV escaping and formula-injection guard, including leading whitespace.
- Win32 foreground-process sampler and idle-time query. Window-title collection is disabled by default and opt-in only.
- Initial multi-page HTML/CSS/JS shell and versioned message protocol.
- CI checks JavaScript syntax and builds/tests the native core on Windows and Linux.
- Git ignore rules exclude local activity databases, logs, exports and build output.

The current branch head has passed its own Windows and Linux native build/test workflow and the .NET Release build/test workflow. The UI JavaScript syntax check also passed on both platforms. The UI has not yet been visually exercised inside a real WebView2 host.


## Desktop host implementation update (2026-12-23)

Added the first Windows desktop-host implementation slice on the reconstruction branch:
- Win32 application entry point with Per-Monitor V2 DPI awareness, minimum window bounds, and a one-second sampling loop.
- WebView2 host using a virtual HTTPS asset origin mapped to the packaged local UI directory.
- Navigation is restricted to the app asset origin; new windows are blocked; browser permissions are denied; developer tools and context menus are disabled.
- A version-1 JSON message bridge with a 16 KiB request limit, message-shape checks, explicit command allowlist, and structured unsupported-command errors.
- The bridge reads persisted SQLite segments for period totals, hourly/daily aggregation, application ranking, recent timeline rows and CSV export; it does not fabricate metrics.
- Pause/resume commands are connected to the native SessionTracker rather than merely changing a UI flag.
- Windows session lock/unlock and suspend/resume notifications are wired into the tracker.
- Window-title collection is now actually skipped unless explicitly enabled; process names remain the default tracking metadata.
- WebView2 SDK is pinned to Microsoft.Web.WebView2 1.0.4402.50 in the Windows CI setup; nlohmann-json is added through the vcpkg manifest.

Remaining limitations after the later analytics integration:
- The latest native CI run passed on the current branch head: Windows and Linux configure, build and test steps all succeeded.
- The UI is syntax-checked but still needs visual and interaction testing inside the actual WebView2 host.
- Session collection is timer-based (one-second sampling); missed very short foreground switches are possible. The current open segment is checkpointed to SQLite every 60 seconds and on statistics reads/shutdown, bounding normal crash-related loss to roughly one minute.
- Persistent user-defined category rules, exclusions, goals, retention/deletion, tray integration, installer and updater are not implemented.
- The WebView2 Runtime must be present on the target machine; no bootstrapper is included.

Treat this as an integration milestone under active validation, not a release-ready desktop application.


## Structural audit corrections (2026-12-23)

A full pass over the current branch found and corrected additional edge cases:
- SessionTracker now refreshes optional window metadata when the process remains the same, without splitting the process-duration segment; a repeated start closes the previous open interval instead of discarding it.
- SQLite initialization now reads `user_version`, refuses databases created by a newer application version, performs initial schema setup transactionally, and closes the handle if initialization fails.
- SQLite bind/reset results are checked rather than silently ignored.
- Calendar calculations explicitly ask the C runtime to resolve DST for each local date.
- Application totals and CSV reports merge process-name variants case-insensitively.
- WebView2 messages are checked against the local app origin and size limit before JSON parsing; request IDs are restricted to a small safe character set.
- WebView2 controller setup now checks security configuration and event-registration failures instead of leaving a blank or partially protected window.
- Sampling/database exceptions are contained at the Win32 message boundary; the timer is stopped, the UI is marked faulted and resume is disabled until restart.
- Native test assertions use a project-local check macro so Release builds do not compile the checks away.
- The SQLite compatibility test verifies that a newer schema version is rejected without being downgraded.
- CI now explicitly configures x64 on Windows and pins the x64 vcpkg triplets.
- The current head passed native C++ build/tests on Windows and Linux, UI JavaScript syntax checks on both platforms, and the .NET Release build/test workflow.
- Git ignore rules cover SQLite WAL/SHM sidecars and downloaded native dependency directories.
- Dashboard labels were corrected where the actual data is a daily total rather than a 7×24 heatmap; timeline count now distinguishes displayed rows from total rows.



## Analytics integration update (2026-12-23)

- Added the portable analytics calculator to the Windows host response.
- The report screen now renders category totals, a local weekday × hour activity heatmap, peak-hour data and active/productive percentage changes against the immediately preceding equal-duration interval.
- CSV report export now includes summary metrics, session statistics, category totals and application shares.
- The analytics module is covered by native tests for range clipping, exclusions, session grouping, category rules, manual category overrides, heatmap totals and percentage changes.
- These are in-memory/default-rule analytics only. User exclusions and category rules are not yet persisted or editable in the UI; goals, retention/deletion, installer, updater and real-device validation remain release blockers.


## Persistent history controls (2026-12-23)

- SQLite schema version 2 adds a small key/value settings table, migrated transactionally from schema version 1.
- The Settings screen now exposes a retention policy of 30, 90, 180 or 365 days, or unlimited retention. The preference is persisted locally.
- Old segments are pruned when statistics are refreshed and immediately when a shorter retention policy is saved.
- The Settings screen shows the stored segment count and offers a confirmation-gated clear-all history action. Clearing activity does not remove application settings.
- Database tests cover settings read/write, segment counting, clearing history and preserving settings.
- Selective range deletion, backup/restore, process exclusions and editable category rules remain outstanding.
