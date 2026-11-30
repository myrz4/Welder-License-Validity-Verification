using System.Text.RegularExpressions;
using Microsoft.AspNetCore.Mvc;

namespace Welding.Api;

[ApiController]
[Route("api")]
public sealed class WelderController(IWelderStore list, ILogger<WelderController> logger) : ControllerBase
{
    [HttpGet("welder/{employeeId}")]
    public Task<IActionResult> Employee(string employeeId, CancellationToken ct) =>
        Lookup("EmployeeID", employeeId, @"\A[A-Za-z0-9_-]{1,64}\z", ct);

    [HttpGet("card/{uid}")]
    public Task<IActionResult> Card(string uid, CancellationToken ct) =>
        Lookup("CardUID", uid, @"\A(?:[0-9A-F]{8}|[0-9A-F]{14})\z", ct);

    private async Task<IActionResult> Lookup(string column, string value, string pattern, CancellationToken ct)
    {
        if (!Regex.IsMatch(value, pattern, RegexOptions.CultureInvariant))
            return BadRequest(new { error = "INVALID_INPUT" });
        try
        {
            var record = await list.FindAsync(column, value, ct);
            if (record is null)
                return NotFound(new { error = "NOT_FOUND" });
            var zone = TimeZoneInfo.FindSystemTimeZoneById("Asia/Kuala_Lumpur");
            var today = DateOnly.FromDateTime(TimeZoneInfo.ConvertTime(DateTimeOffset.UtcNow, zone).DateTime);
            return Ok(LicenseValidator.Evaluate(record, today));
        }
        catch (OperationCanceledException) when (ct.IsCancellationRequested) { throw; }
        catch (Exception ex) when (ex is DataSourceException or InvalidRecordException or
                                   HttpRequestException or TaskCanceledException or System.Text.Json.JsonException or
                                   KeyNotFoundException or InvalidOperationException or FormatException)
        {
            logger.LogError("List lookup failed: {ErrorType}", ex.GetType().Name);
            return StatusCode(503, new { error = "DATABASE_ERROR" });
        }
    }
}
