# Activity Tracker UI ↔ Native Protocol

Protocol version: **1**

The WebView UI and native host communicate using JSON messages. The native host is the authority for tracking state, data access, persistence and exports. The UI is presentation only.

## Envelope

Request:
```json
{
  "version": 1,
  "id": "42",
  "type": "stats.get",
  "payload": { "period": "today" }
}
```

Response:
```json
{
  "version": 1,
  "id": "42",
  "payload": { "active": "2 ч 14 мин", "idle": "18 мин", "appCount": 7 }
}
```

Error:
```json
{
  "version": 1,
  "id": "42",
  "error": "Readable error message"
}
```

## Current message names

- UI → host: `ui.ready`
- Host → UI: `host.ready` with `tracking` and `version`
- UI → host: `stats.get` with period `today | week | month`
  - Host response payload: `active`, `idle`, `appCount`, `averageSession`, `work` (time assigned to the built-in Work, Study and Programming categories), `locked`, `sleep`, `topApps[]`, `apps[]`, `hourly[]`, `daily[]`, `timeline[]`, `timelineCount`, `categoryBreakdown[]`, `heatmap[7][24]`, `peakHour`, and `comparison`.
  - `apps[]` contains process name, built-in category, active duration and share of active time.
  - `hourly[]` contains local-hour buckets for today; `daily[]` contains local-calendar-day buckets for the selected period. `heatmap` is indexed by local weekday (Sunday first) and local hour. `categoryBreakdown[]` contains category totals. `peakHour` is the busiest local hour or `null`.
  - `comparison.activePercent` and `comparison.productivePercent` are percentage changes against the immediately preceding interval of equal elapsed duration; values are `null` if the previous interval has no baseline. Previous totals are included as formatted strings.
  - `timeline[]` contains the latest 500 clipped segments; `timelineCount` is the full segment count for the selected period.
- UI → host: `tracking.pause`, `tracking.resume`; the native tray can also toggle collection and emits `tracking.state` to the UI.
- Host → UI: `tracking.state` with `tracking`; `faulted: true` means sampling stopped after a storage failure and requires an application restart.
- Host → UI: `host.error` for invalid/oversized messages and native sampling failures.
- UI → host: `export.timeline`, `export.report` with optional period `today | week | month`; both open a native CSV save dialog and write UTF-8-with-BOM semicolon-separated files.
- UI → host: `settings.get` returns `retentionDays`, `storedSegments`, `excludedProcesses[]` and `manualCategories` (process-to-category map).
- UI → host: `settings.update` accepts `retentionDays` of `30 | 90 | 180 | 365 | 0` (`0` means unlimited), `excludedProcesses[]` (up to 200 process names), and `manualCategories` (up to 200 process-to-category overrides). All values are persisted in SQLite. Excluded processes are removed from activity totals and timeline; manual categories override built-in categorization and are used in reports.
- UI → host: `history.clear` deletes all stored activity segments but preserves application settings; the UI must obtain explicit confirmation before sending this destructive command.
- UI → host: `categories.open`, `goals.create`

`ui.ready`, `stats.get`, `tracking.pause`, `tracking.resume`, `export.timeline`, `export.report`, `settings.get`, `settings.update` and `history.clear` are implemented. `categories.open` and `goals.create` remain unsupported and must return a structured error; the UI keeps these actions disabled until their native handlers exist. The host must never silently simulate success.

## Security requirements

1. Validate the protocol version, UTF-8 message size (before JSON parsing), request ID character set, command name and payload schema.
2. Accept WebView messages only from the local virtual HTTPS origin `https://appassets.local/`.
3. Expose a narrow allowlist of commands. Never expose arbitrary filesystem, process-launch, shell, PowerShell or registry execution to JavaScript.
4. Keep database access, process observation, exports and file paths inside the native process.
5. Do not send secrets, clipboard contents, typed input, screenshots or full command lines to the UI.
6. Treat window titles as potentially sensitive user data; support collection exclusions and retention controls.
7. Return structured errors without stack traces, local paths or secret values.
8. Apply a request timeout and reject stale/unknown responses in the UI.

## Rendering and DPI

- The WebView host must use per-monitor DPI awareness (prefer Per-Monitor V2).
- Do not use CSS transforms to scale text or the application root.
- Test at 100%, 125%, 150% and 200% Windows display scaling.
- Keep the system font stack and allow Windows text scaling to affect layout.
- The UI must remain usable with keyboard navigation and reduced-motion preferences.
