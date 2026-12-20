# Activity-Tracker

Локальное Windows-приложение для аналитики использования компьютера. Стек: .NET 8, WPF, Win32, SQLite.

## Архитектура

- `ActivityTracker.Core` — доменная модель, сегментация сессий, категоризация, статистика и CSV.
- `ActivityTracker.Windows` — чтение foreground-процесса/заголовка и idle-времени через Win32.
- `ActivityTracker.Data` — локальное SQLite-хранилище сегментов и настроек, WAL и пакетные транзакции.
- `ActivityTracker.App` — первый WPF desktop shell в стиле Neon Glass; фоновый сбор, пауза, автосохранение и сводка за сегодня.
- `ActivityTracker.Core.UnitTests` — xUnit-тесты ядра и SQLite.
- `ActivityTracker.Core.Tests` — legacy-регрессионный набор; перенос в xUnit продолжается.

## Сборка

```powershell
dotnet restore
dotnet build Activity-Tracker.sln --configuration Release
dotnet test Activity-Tracker.sln --configuration Release
dotnet run --project src/ActivityTracker.App --configuration Release
```

## Статус разработки

| Область | Состояние |
|---|---|
| Ядро активности, простой, пауза, сегменты, статистика | реализовано; CI-тесты |
| Win32 foreground + idle probe | базовая реализация; системные lock/sleep события впереди |
| SQLite: история и настройки | базовая реализация; миграции, retention и backup впереди |
| WPF Neon Glass dashboard | первый рабочий shell; разделы, графики и timeline впереди |
| Сборщик сессий и периодическое сохранение | базовая интеграция в приложении |
| Категории, пользовательские правила и приватность UI | следующий блок |
| Трей, автозапуск, календарь, цели и расширенные отчёты | впереди |
| Установщик, обновления, release CI и подпись | впереди |

## Приватность

Данные хранятся локально: `%LocalAppData%\ActivityTracker\activity.db`. Приложение получает имя активного процесса, заголовок окна и время с последнего ввода. Оно не перехватывает клавиши, не записывает текст ввода и не отправляет историю на сервер.

**Статус:** ранняя рабочая сборка разработки, не официальный релиз.