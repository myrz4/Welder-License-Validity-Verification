using System.Globalization;
using System.Text.RegularExpressions;

namespace Welding.Api;

public interface IWelderStore
{
    Task<WelderRecord?> FindAsync(string column, string value, CancellationToken ct);
}

// Reads a UTF-8 CSV with the headers CardUID, WelderID, WelderName, WOQTIssueDate, ExpiryDate and
// LastWeldDate. Dates are yyyy-MM-dd. The file is re-read when it changes; commas inside quoted
// fields are supported, line breaks inside fields are not.
public sealed class CsvWelderStore(string path) : IWelderStore
{
    private static readonly string[] Headers =
        ["CardUID", "WelderID", "WelderName", "WOQTIssueDate", "ExpiryDate", "LastWeldDate"];

    private readonly object _lock = new();
    private DateTime _loadedWriteTime;
    private List<(string CardUid, WelderRecord Record)> _rows = [];

    public Task<WelderRecord?> FindAsync(string column, string value, CancellationToken ct)
    {
        if (column is not ("CardUID" or "EmployeeID"))
            throw new ArgumentException("Unsupported lookup column.", nameof(column));

        List<(string CardUid, WelderRecord Record)> rows = Load();
        var matches = column == "CardUID"
            ? rows.Where(r => r.CardUid == value).ToList()
            : rows.Where(r => r.Record.EmployeeId == value).ToList();
        if (matches.Count > 1)
            throw new InvalidRecordException();
        return Task.FromResult(matches.Count == 0 ? null : matches[0].Record);
    }

    private List<(string CardUid, WelderRecord Record)> Load()
    {
        lock (_lock)
        {
            DateTime writeTime;
            try { writeTime = File.GetLastWriteTimeUtc(path); }
            catch (IOException) { throw new DataSourceException(); }
            if (!File.Exists(path))
                throw new DataSourceException();
            if (writeTime == _loadedWriteTime)
                return _rows;

            string[] lines;
            try { lines = File.ReadAllLines(path); }
            catch (IOException) { throw new DataSourceException(); }
            if (lines.Length == 0)
                throw new InvalidRecordException();

            string[] header = Split(lines[0].TrimStart('\uFEFF'));
            int[] index = Headers.Select(h => Array.FindIndex(header, c => c.Equals(h, StringComparison.OrdinalIgnoreCase))).ToArray();
            if (index.Any(i => i < 0))
                throw new InvalidRecordException();

            var rows = new List<(string, WelderRecord)>();
            foreach (string line in lines.Skip(1).Where(l => !string.IsNullOrWhiteSpace(l)))
            {
                string[] cells = Split(line);
                if (cells.Length <= index.Max())
                    throw new InvalidRecordException();
                string uid = cells[index[0]].Trim().ToUpperInvariant();
                string id = cells[index[1]].Trim();
                string name = cells[index[2]].Trim();
                if (!Regex.IsMatch(uid, @"\A(?:[0-9A-F]{8}|[0-9A-F]{14})\z") ||
                    !Regex.IsMatch(id, @"\A[A-Za-z0-9_-]{1,64}\z") ||
                    name.Length is 0 or > 80)
                    throw new InvalidRecordException();
                rows.Add((uid, new WelderRecord(id, name, Date(cells[index[3]]), Date(cells[index[4]]), Date(cells[index[5]]))));
            }
            if (rows.Select(r => r.Item1).Distinct().Count() != rows.Count ||
                rows.Select(r => r.Item2.EmployeeId).Distinct().Count() != rows.Count)
                throw new InvalidRecordException();

            _rows = rows;
            _loadedWriteTime = writeTime;
            return _rows;
        }
    }

    private static DateOnly Date(string value) =>
        DateOnly.TryParseExact(value.Trim(), "yyyy-MM-dd", CultureInfo.InvariantCulture, DateTimeStyles.None, out var date)
            ? date
            : throw new InvalidRecordException();

    private static string[] Split(string line)
    {
        var cells = new List<string>();
        var current = new System.Text.StringBuilder();
        bool quoted = false;
        for (int i = 0; i < line.Length; i++)
        {
            char c = line[i];
            if (quoted && c == '"' && i + 1 < line.Length && line[i + 1] == '"') { current.Append('"'); i++; }
            else if (c == '"') quoted = !quoted;
            else if (c == ',' && !quoted) { cells.Add(current.ToString()); current.Clear(); }
            else current.Append(c);
        }
        cells.Add(current.ToString());
        return cells.ToArray();
    }
}
