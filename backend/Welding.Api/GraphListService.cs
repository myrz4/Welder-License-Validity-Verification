using System.Globalization;
using System.Net.Http.Headers;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace Welding.Api;

public sealed class GraphListService : IWelderStore
{
    private readonly HttpClient _http;
    private readonly IConfiguration _configuration;
    private readonly SemaphoreSlim _tokenLock = new(1, 1);
    private string? _token;
    private DateTimeOffset _tokenExpires;

    public GraphListService(HttpClient http, IConfiguration configuration)
    {
        _http = http;
        _configuration = configuration;
    }

    public async Task<WelderRecord?> FindAsync(string column, string value, CancellationToken ct)
    {
        if (column is not ("CardUID" or "EmployeeID"))
            throw new ArgumentException("Unsupported lookup column.", nameof(column));

        string site = Uri.EscapeDataString(_configuration["Graph:SiteId"]!);
        string list = Uri.EscapeDataString(_configuration["Graph:ListId"]!);
        string filter = Uri.EscapeDataString($"fields/{column} eq '{value}'");
        var uri = $"https://graph.microsoft.com/v1.0/sites/{site}/lists/{list}/items?$expand=fields&$filter={filter}&$top=2";
        using var request = new HttpRequestMessage(HttpMethod.Get, uri);
        request.Headers.Authorization = new AuthenticationHeaderValue("Bearer", await GetTokenAsync(ct));
        using var response = await _http.SendAsync(request, ct);
        if (!response.IsSuccessStatusCode)
            throw new DataSourceException();
        using var json = JsonDocument.Parse(await response.Content.ReadAsStreamAsync(ct));
        var root = json.RootElement;
        var items = root.GetProperty("value");
        if (items.GetArrayLength() > 1 || root.TryGetProperty("@odata.nextLink", out _))
            throw new InvalidRecordException();
        if (items.GetArrayLength() == 0)
            return null;
        var fields = items[0].GetProperty("fields");
        var record = new WelderRecord(Text(fields, "EmployeeID"), Text(fields, "WelderName"),
            Date(fields, "CertificateIssueDate"), Date(fields, "CertificateExpiryDate"),
            Date(fields, "LastWeldDate"));
        if (!Regex.IsMatch(record.EmployeeId, @"\A[A-Za-z0-9_-]{1,64}\z") ||
            record.WelderName.Length > 80)
            throw new InvalidRecordException();
        return record;
    }

    private static string Text(JsonElement fields, string name)
    {
        if (!fields.TryGetProperty(name, out var item) || item.ValueKind != JsonValueKind.String ||
            string.IsNullOrWhiteSpace(item.GetString()))
            throw new InvalidRecordException();
        return item.GetString()!.Trim();
    }

    private static DateOnly Date(JsonElement fields, string name)
    {
        string value = Text(fields, name);
        if (value.Length < 10 ||
            (value.Length != 10 && (value.Length < 20 || value[10] != 'T')) ||
            !DateOnly.TryParseExact(value[..10], "yyyy-MM-dd", CultureInfo.InvariantCulture,
                DateTimeStyles.None, out var date))
            throw new InvalidRecordException();
        // Graph date-only fields are returned as midnight UTC. Do not truncate arbitrary timestamps.
        if (value.Length != 10 &&
            (!(value.EndsWith("Z", StringComparison.Ordinal) || value.EndsWith("+00:00", StringComparison.Ordinal)) ||
             !DateTimeOffset.TryParse(value, CultureInfo.InvariantCulture, DateTimeStyles.None, out var timestamp) ||
             timestamp.Offset != TimeSpan.Zero || timestamp.TimeOfDay != TimeSpan.Zero))
            throw new InvalidRecordException();
        return date;
    }

    private async Task<string> GetTokenAsync(CancellationToken ct)
    {
        await _tokenLock.WaitAsync(ct);
        try
        {
            if (_token is not null && DateTimeOffset.UtcNow < _tokenExpires)
                return _token;
            string tenant = _configuration["Graph:TenantId"]!;
            using var request = new HttpRequestMessage(HttpMethod.Post,
                $"https://login.microsoftonline.com/{tenant}/oauth2/v2.0/token");
            request.Content = new FormUrlEncodedContent(new Dictionary<string, string>
            {
                ["client_id"] = _configuration["Graph:ClientId"]!,
                ["client_secret"] = _configuration["Graph:ClientSecret"]!,
                ["scope"] = "https://graph.microsoft.com/.default",
                ["grant_type"] = "client_credentials"
            });
            using var response = await _http.SendAsync(request, ct);
            if (!response.IsSuccessStatusCode)
                throw new DataSourceException();
            using var json = JsonDocument.Parse(await response.Content.ReadAsStreamAsync(ct));
            string token = json.RootElement.GetProperty("access_token").GetString()
                ?? throw new DataSourceException();
            int seconds = json.RootElement.GetProperty("expires_in").GetInt32();
            if (string.IsNullOrWhiteSpace(token) || seconds <= 60)
                throw new DataSourceException();
            _token = token;
            _tokenExpires = DateTimeOffset.UtcNow.AddSeconds(seconds - 60);
            return token;
        }
        finally { _tokenLock.Release(); }
    }
}
