using ActivityTracker.Core;
using Microsoft.Data.Sqlite;

namespace ActivityTracker.Data;

/// <summary>Локальное хранилище истории. База создаётся в LocalAppData и не требует сервера.</summary>
public sealed class SqliteActivityStore : IAsyncDisposable
{
    private readonly string _connectionString;
    private readonly SemaphoreSlim _gate = new(1, 1);
    private bool _initialized;

    public SqliteActivityStore(string databasePath)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(databasePath);
        var fullPath = Path.GetFullPath(databasePath);
        Directory.CreateDirectory(Path.GetDirectoryName(fullPath)!);
        _connectionString = new SqliteConnectionStringBuilder
        {
            DataSource = fullPath,
            Mode = SqliteOpenMode.ReadWriteCreate,
            Cache = SqliteCacheMode.Shared,
            Pooling = true
        }.ToString();
    }

    public static string DefaultDatabasePath =>
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
            "ActivityTracker", "activity.db");

    public async Task InitializeAsync(CancellationToken cancellationToken = default)
    {
        await _gate.WaitAsync(cancellationToken).ConfigureAwait(false);
        try
        {
            if (_initialized) return;
            await using var connection = new SqliteConnection(_connectionString);
            await connection.OpenAsync(cancellationToken).ConfigureAwait(false);
            await using var command = connection.CreateCommand();
            command.CommandText = """
                PRAGMA journal_mode=WAL;
                PRAGMA foreign_keys=ON;
                CREATE TABLE IF NOT EXISTS ActivitySegments (
                    Id INTEGER PRIMARY KEY AUTOINCREMENT,
                    StartUtc TEXT NOT NULL,
                    EndUtc TEXT NOT NULL,
                    State INTEGER NOT NULL,
                    ProcessName TEXT NULL,
                    WindowTitle TEXT NULL,
                    CHECK (EndUtc > StartUtc)
                );
                CREATE INDEX IF NOT EXISTS IX_ActivitySegments_StartUtc
                    ON ActivitySegments(StartUtc);
                CREATE TABLE IF NOT EXISTS AppSettings (
                    Key TEXT PRIMARY KEY,
                    Value TEXT NOT NULL,
                    UpdatedUtc TEXT NOT NULL
                );
                PRAGMA user_version=1;
                """;
            await command.ExecuteNonQueryAsync(cancellationToken).ConfigureAwait(false);
            _initialized = true;
        }
        finally { _gate.Release(); }
    }

    public async Task SaveSegmentsAsync(IEnumerable<ActivitySegment> segments,
        CancellationToken cancellationToken = default)
    {
        ArgumentNullException.ThrowIfNull(segments);
        var batch = segments.Where(x => x.End > x.Start).ToArray();
        if (batch.Length == 0) return;
        await InitializeAsync(cancellationToken).ConfigureAwait(false);
        await _gate.WaitAsync(cancellationToken).ConfigureAwait(false);
        try
        {
            await using var connection = new SqliteConnection(_connectionString);
            await connection.OpenAsync(cancellationToken).ConfigureAwait(false);
            await using var transaction = await connection.BeginTransactionAsync(cancellationToken).ConfigureAwait(false);
            await using var command = connection.CreateCommand();
            command.Transaction = (SqliteTransaction)transaction;
            command.CommandText = """
                INSERT INTO ActivitySegments (StartUtc, EndUtc, State, ProcessName, WindowTitle)
                VALUES ($start, $end, $state, $process, $title);
                """;
            var start = command.Parameters.Add("$start", SqliteType.Text);
            var end = command.Parameters.Add("$end", SqliteType.Text);
            var state = command.Parameters.Add("$state", SqliteType.Integer);
            var process = command.Parameters.Add("$process", SqliteType.Text);
            var title = command.Parameters.Add("$title", SqliteType.Text);
            foreach (var segment in batch)
            {
                start.Value = segment.Start.ToUniversalTime().ToString("O");
                end.Value = segment.End.ToUniversalTime().ToString("O");
                state.Value = (int)segment.State;
                process.Value = (object?)segment.ProcessName ?? DBNull.Value;
                title.Value = (object?)segment.Title ?? DBNull.Value;
                await command.ExecuteNonQueryAsync(cancellationToken).ConfigureAwait(false);
            }
            await transaction.CommitAsync(cancellationToken).ConfigureAwait(false);
        }
        finally { _gate.Release(); }
    }

    public async Task<IReadOnlyList<ActivitySegment>> LoadSegmentsAsync(DateTime fromUtc, DateTime toUtc,
        CancellationToken cancellationToken = default)
    {
        if (toUtc <= fromUtc) throw new ArgumentOutOfRangeException(nameof(toUtc), "Конец периода должен быть позже начала.");
        await InitializeAsync(cancellationToken).ConfigureAwait(false);
        await using var connection = new SqliteConnection(_connectionString);
        await connection.OpenAsync(cancellationToken).ConfigureAwait(false);
        await using var command = connection.CreateCommand();
        command.CommandText = """
            SELECT StartUtc, EndUtc, State, ProcessName, WindowTitle
            FROM ActivitySegments
            WHERE EndUtc > $from AND StartUtc < $to
            ORDER BY StartUtc;
            """;
        command.Parameters.AddWithValue("$from", fromUtc.ToUniversalTime().ToString("O"));
        command.Parameters.AddWithValue("$to", toUtc.ToUniversalTime().ToString("O"));
        var result = new List<ActivitySegment>();
        await using var reader = await command.ExecuteReaderAsync(cancellationToken).ConfigureAwait(false);
        while (await reader.ReadAsync(cancellationToken).ConfigureAwait(false))
        {
            result.Add(new ActivitySegment(
                DateTime.Parse(reader.GetString(0), null, System.Globalization.DateTimeStyles.RoundtripKind).ToLocalTime(),
                DateTime.Parse(reader.GetString(1), null, System.Globalization.DateTimeStyles.RoundtripKind).ToLocalTime(),
                (ActivityState)reader.GetInt32(2),
                reader.IsDBNull(3) ? null : reader.GetString(3),
                reader.IsDBNull(4) ? null : reader.GetString(4)));
        }
        return result;
    }

    public async Task SetSettingAsync(string key, string value, CancellationToken cancellationToken = default)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(key);
        ArgumentNullException.ThrowIfNull(value);
        await InitializeAsync(cancellationToken).ConfigureAwait(false);
        await using var connection = new SqliteConnection(_connectionString);
        await connection.OpenAsync(cancellationToken).ConfigureAwait(false);
        await using var command = connection.CreateCommand();
        command.CommandText = """
            INSERT INTO AppSettings (Key, Value, UpdatedUtc) VALUES ($key, $value, $updated)
            ON CONFLICT(Key) DO UPDATE SET Value=excluded.Value, UpdatedUtc=excluded.UpdatedUtc;
            """;
        command.Parameters.AddWithValue("$key", key);
        command.Parameters.AddWithValue("$value", value);
        command.Parameters.AddWithValue("$updated", DateTime.UtcNow.ToString("O"));
        await command.ExecuteNonQueryAsync(cancellationToken).ConfigureAwait(false);
    }

    public async Task<string?> GetSettingAsync(string key, CancellationToken cancellationToken = default)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(key);
        await InitializeAsync(cancellationToken).ConfigureAwait(false);
        await using var connection = new SqliteConnection(_connectionString);
        await connection.OpenAsync(cancellationToken).ConfigureAwait(false);
        await using var command = connection.CreateCommand();
        command.CommandText = "SELECT Value FROM AppSettings WHERE Key=$key;";
        command.Parameters.AddWithValue("$key", key);
        return (string?)await command.ExecuteScalarAsync(cancellationToken).ConfigureAwait(false);
    }

    public async ValueTask DisposeAsync()
    {
        await _gate.WaitAsync().ConfigureAwait(false);
        try { SqliteConnection.ClearAllPools(); }
        finally { _gate.Release(); _gate.Dispose(); }
    }
}