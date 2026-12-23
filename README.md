# Activity Tracker

Windows-приложение для локальной аналитики использования компьютера.

## Текущая основа

- **Существующее ядро:** .NET 8 core с сегментами активности, категоризацией, статистикой, тепловой картой и CSV-экспортом; исходная реализация сохраняется до подтверждения полной parity-проверки C++.
- **Новая нативная ветка:** C++17 core с конечным автоматом активности, категоризацией и безопасным CSV-экранированием.
- **Windows sampler:** начальный read-only сбор foreground process/window metadata и idle duration через Win32 API. Системные события lock/sleep, постоянное хранение и orchestration ещё предстоит интегрировать.
- **Интерфейс:** HTML/CSS/JavaScript оболочка с разделами «Обзор», «Хронология», «Приложения», «Отчёты», «Цели» и «Настройки». Она не показывает выдуманные показатели.
- **UI bridge:** версия протокола и список сообщений описаны в [UI_PROTOCOL.md](docs/reconstruction/UI_PROTOCOL.md).

## Сборка и тесты

.NET baseline:
```powershell
dotnet build --configuration Release
dotnet run --no-build --configuration Release --project tests/ActivityTracker.Core.Tests
```

C++ core:
```powershell
cmake -S native -B build/native
cmake --build build/native --config Release
ctest --test-dir build/native -C Release --output-on-failure
```

## Реконструкция

План, архитектура, ограничения приватности и критерии приёмки находятся в [docs/reconstruction/PHASE_1.md](docs/reconstruction/PHASE_1.md).

**Важно:** эта ветка — незавершённая миграция. Она не заменяет production-версию и не должна использоваться как готовый релиз. Не сливать в `main`, пока не реализованы и не проверены сбор данных, SQLite, WebView2 host, IPC allowlist, экспорт, установщик и обновление.
