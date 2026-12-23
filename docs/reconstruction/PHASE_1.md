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
- [ ] Port core and add C++ parity tests.
- [ ] Implement native Windows collector and SQLite persistence.
- [ ] Implement WebView2 host and versioned IPC.
- [ ] Build production HTML/CSS/JS interface.
- [ ] Add reports, exports, tray, goals, installer, updater.
- [ ] Validate on Windows CI and real Windows hardware at multiple DPI settings.

This plan is a target specification, not a claim that the listed features are already implemented or tested.
