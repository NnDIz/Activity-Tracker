# Activity-Tracker

Windows-приложение для локальной аналитики использования компьютера. Стек: .NET 8, WPF (UI — следующий крупный блок), SQLite.

## Текущая архитектура

- `ActivityTracker.Core` — доменная модель, сегментация сессий, категоризация, расчёт статистики и CSV.
- `ActivityTracker.Windows` — Win32-снимок активного окна и idle-времени. Не перехватывает нажатия клавиш и содержимое ввода.
- `ActivityTracker.Data` — SQLite-хранилище истории и настроек, WAL, пакетная запись в транзакции.
- `ActivityTracker.Core.UnitTests` — автоматические xUnit-тесты ядра и хранилища.
- `ActivityTracker.Core.Tests` — прежний консольный регрессионный набор; будет постепенно перенесён в xUnit.

## Сборка и тесты

```powershell
dotnet restore
dotnet build Activity-Tracker.sln --configuration Release
dotnet test Activity-Tracker.sln --configuration Release
dotnet run --project tests/ActivityTracker.Core.Tests --configuration Release
```

## Реализация продукта

| Блок | Статус |
|---|---|
| Ядро активности, простой, блокировка, сон, пауза | реализовано; регрессионные тесты |
| Статистика, категории, исключения, CSV | реализовано; регрессионные тесты |
| Win32: foreground process/title и idle duration | базовый probe реализован; интеграционный цикл и системные события впереди |
| SQLite: сегменты и настройки | базовое хранилище реализовано; миграции, резервные копии и retention впереди |
| WPF-интерфейс Neon Glass | впереди |
| Сборщик активности, трей, автозапуск, управление приватностью | впереди |
| Расширенная аналитика, календарь, цели и отчёты | впереди |
| Установщик, обновления, релизный CI | впереди |

## Приватность

Данные хранятся локально в `%LocalAppData%\ActivityTracker\activity.db`. Win32-слой получает только имя foreground-процесса, заголовок окна и время с последнего ввода; клавиши и текст ввода не записываются.