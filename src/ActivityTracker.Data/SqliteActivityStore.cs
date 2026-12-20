using ActivityTracker.Core;
using Microsoft.Data.Sqlite;

namespace ActivityTracker.Data;

/// <summary>Local SQLite history and settings store. All records remain on this device.</summary>
public sealed class SqliteActivityStore : IAsyncDisposable
{
    private readonly string _connectionString;
    private readonly SemaphoreSlim _gate = new(1, 1);
    private bool _initialized;
    private bool _disposed;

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
            Pooling = false
        }.ToString();
    }

    public static string DefaultDatabasePath =>
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
            "ActivityTracker", "activity.db");

    public async Task InitializeAsync(CancellationToken cancellationToken = default)
    {
        ThrowIfDisposed();
        await _gate.WaitAsync(cancellationToken).ConfigureAwait(false);
        try
        {
            if (_initialized) return;
            await using var connection = new SqliteConnection(_connectionString);
            await connection.OpenAsync(cancellationToken).ConfigureAwait(false);
            await using (var pragma = connection.CreateCommand())
            {
                pragma.CommandText = "PRAGMA journal_mode=WAL; PRAGMA foreign_keys=ON;";
                await pragma.ExecuteNonQueryAsync(cancellationToken).ConfigureAwait(false);
            }

            long version;
            await using (var versionCommand = connection.CreateCommand())
            {
                versionCommand.CommandText = "PRAGMA user_version;";
                version = (long)(await versionCommand.ExecuteScalarAsync(cancellationToken).ConfigureAwait(false) ?? 0L);
            }
            if (version > 1)
                throw new InvalidOperationException($"Database schema version {version} is newer than this application supports.");

            if (version == 0)
            {
                await using var transaction = await connection.BeginTransactionAsync(cancellationToken).ConfigureAwait(false);
                await using var migration = connection.CreateCommand();
                migration.Transaction = (SqliteTransaction)transaction;
                migration.CommandText = """
                    CREATE TABLE ActivitySegments (
                        Id INTEGER PRIMARY KEY AUTOINCREMENT,
                        StartUtc TEXT NOT NULL,
                        EndUtc TEXT NOT NULL,
                        State INTEGER NOT NULL CHECK (State BETWEEN 0 AND 3),
                        ProcessName TEXT NULL,
                        WindowTitle TEXT NULL,
                        CHECK (EndUtc > StartUtc)
                    );
                    CREATE INDEX IX_ActivitySegments_StartUtc ON ActivitySegments(StartUtc);
                    CREATE INDEX IX_ActivitySegments_EndUtc ON ActivitySegments(EndUtc);
                    CREATE TABLE AppSettings (
                        Key TEXT PRIMARY KEY,
                        Value TEXT NOT NULL,
                        UpdatedUtc TEXT NOT NULL
                    );
                    PRAGMA user_version=1;
                    """;
                await migration.ExecuteNonQueryAsync(cancellationToken).ConfigureAwait(false);
                await transaction.CommitAsync(cancellationToken).ConfigureAwait(false);
            }
            _initialized = true;
        }
        finally { _gate.Release(); }
    }

    public async Task SaveSegmentsAsync(IEnumerable<ActivitySegment> segments,
        CancellationToken cancellationToken = default)
    {
        ArgumentNullException.ThrowIfNull(segments);
        var batch = segments.ToArray();
        if (batch.Any(x => x is null))
            throw new ArgumentException("Segments cannot contain null entries.", nameof(segments));
        if (batch.Any(x => x.End <= x.Start))
            throw new ArgumentException("Every segment must have a positive duration.", nameof(segments));
        if (batch.Any(x => !Enum.IsDefined(x.State)))
            throw new ArgumentException("A segment contains an unknown activity state.", nameof(segments));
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
        if (toUtc <= fromUtc) throw new ArgumentOutOfRangeException(nameof(toUtc), "The period end must be later than its start.");
        await InitializeAsync(cancellationToken).ConfigureAwait(false);
        await _gate.WaitAsync(cancellationToken).ConfigureAwait(false);
        try
        {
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
                var state = reader.GetInt32(2);
                if (!Enum.IsDefined(typeof(ActivityState), state))
                    throw new InvalidDataException($"Unknown activity state value {state} in the local database.");
                result.Add(new ActivitySegment(
                    DateTime.Parse(reader.GetString(0), null, System.Globalization.DateTimeStyles.RoundtripKind).ToLocalTime(),
                    DateTime.Parse(reader.GetString(1), null, System.Globalization.DateTimeStyles.RoundtripKind).ToLocalTime(),
                    (ActivityState)state,
                    reader.IsDBNull(3) ? null : reader.GetString(3),
                    reader.IsDBNull(4) ? null : reader.GetString(4)));
            }
            return result;
        }
        finally { _gate.Release(); }
    }

    public async Task SetSettingAsync(string key, string value, CancellationToken cancellationToken = default)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(key);
        ArgumentNullException.ThrowIfNull(value);
        await InitializeAsync(cancellationToken).ConfigureAwait(false);
        await _gate.WaitAsync(cancellationToken).ConfigureAwait(false);
        try
        {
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
        finally { _gate.Release(); }
    }

    public async Task<string?> GetSettingAsync(string key, CancellationToken cancellationToken = default)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(key);
        await InitializeAsync(cancellationToken).ConfigureAwait(false);
        await _gate.WaitAsync(cancellationToken).ConfigureAwait(false);
        try
        {
            await using var connection = new SqliteConnection(_connectionString);
            await connection.OpenAsync(cancellationToken).ConfigureAwait(false);
            await using var command = connection.CreateCommand();
            command.CommandText = "SELECT Value FROM AppSettings WHERE Key=$key;";
            command.Parameters.AddWithValue("$key", key);
            return (string?)await command.ExecuteScalarAsync(cancellationToken).ConfigureAwait(false);
        }
        finally { _gate.Release(); }
    }

    public async Task DeleteSegmentsBeforeAsync(DateTime cutoffUtc, CancellationToken cancellationToken = default)
    {
        await InitializeAsync(cancellationToken).ConfigureAwait(false);
        await _gate.WaitAsync(cancellationToken).ConfigureAwait(false);
        try
        {
            await using var connection = new SqliteConnection(_connectionString);
            await connection.OpenAsync(cancellationToken).ConfigureAwait(false);
            await using var command = connection.CreateCommand();
            command.CommandText = "DELETE FROM ActivitySegments WHERE EndUtc < $cutoff;";
            command.Parameters.AddWithValue("$cutoff", cutoffUtc.ToUniversalTime().ToString("O"));
            await command.ExecuteNonQueryAsync(cancellationToken).ConfigureAwait(false);
        }
        finally { _gate.Release(); }
    }

    public async Task BackupToAsync(string destinationPath, CancellationToken cancellationToken = default)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(destinationPath);
        await InitializeAsync(cancellationToken).ConfigureAwait(false);
        var fullPath = Path.GetFullPath(destinationPath);
        if (string.Equals(fullPath, new SqliteConnectionStringBuilder(_connectionString).DataSource,
            OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal))
            throw new ArgumentException("Backup destination must differ from the active database.", nameof(destinationPath));
        Directory.CreateDirectory(Path.GetDirectoryName(fullPath)!);
        await _gate.WaitAsync(cancellationToken).ConfigureAwait(false);
        try
        {
            await using var source = new SqliteConnection(_connectionString);
            await source.OpenAsync(cancellationToken).ConfigureAwait(false);
            await using var destination = new SqliteConnection(new SqliteConnectionStringBuilder
            {
                DataSource = fullPath,
                Mode = SqliteOpenMode.ReadWriteCreate,
                Pooling = false
            }.ToString());
            await destination.OpenAsync(cancellationToken).ConfigureAwait(false);
            source.BackupDatabase(destination);
        }
        finally { _gate.Release(); }
    }

    private void ThrowIfDisposed()
    {
        ObjectDisposedException.ThrowIf(_disposed, this);
    }

    public async ValueTask DisposeAsync()
    {
        if (_disposed) return;
        await _gate.WaitAsync().ConfigureAwait(false);
        try { _disposed = true; }
        finally { _gate.Release(); _gate.Dispose(); }
    }
}