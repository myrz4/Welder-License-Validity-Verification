using System.Security.Cryptography;
using System.Text;
using System.Threading.RateLimiting;
using Welding.Api;

var builder = WebApplication.CreateBuilder(args);
bool useCsv = !string.IsNullOrWhiteSpace(builder.Configuration["Data:CsvPath"]);
var required = useCsv
    ? new[] { "ApiKey" }
    : new[] { "Graph:TenantId", "Graph:ClientId", "Graph:ClientSecret", "Graph:SiteId", "Graph:ListId", "ApiKey" };
foreach (string key in required)
    if (string.IsNullOrWhiteSpace(builder.Configuration[key]))
        throw new InvalidOperationException($"Missing configuration: {key}");
if (Encoding.UTF8.GetByteCount(builder.Configuration["ApiKey"]!) < 32 ||
    (!useCsv && (!Guid.TryParse(builder.Configuration["Graph:TenantId"], out _) ||
                 !Guid.TryParse(builder.Configuration["Graph:ClientId"], out _))))
    throw new InvalidOperationException("Invalid tenant/client ID or API key (minimum 32 bytes).");
_ = TimeZoneInfo.FindSystemTimeZoneById("Asia/Kuala_Lumpur");
builder.Services.AddControllers();
if (useCsv)
{
    builder.Services.AddSingleton<IWelderStore>(new CsvWelderStore(builder.Configuration["Data:CsvPath"]!));
}
else
{
    builder.Services.AddHttpClient("graph", client => client.Timeout = TimeSpan.FromSeconds(15));
    builder.Services.AddSingleton<IWelderStore>(sp => new GraphListService(
        sp.GetRequiredService<IHttpClientFactory>().CreateClient("graph"),
        sp.GetRequiredService<IConfiguration>()));
}
builder.Services.AddRateLimiter(options =>
{
    options.RejectionStatusCode = StatusCodes.Status429TooManyRequests;
    options.GlobalLimiter = PartitionedRateLimiter.Create<HttpContext, string>(context =>
        RateLimitPartition.GetFixedWindowLimiter(context.Connection.RemoteIpAddress?.ToString() ?? "unknown",
            _ => new FixedWindowRateLimiterOptions { PermitLimit = 60, Window = TimeSpan.FromMinutes(1), QueueLimit = 0 }));
});
var app = builder.Build();
byte[] expected = SHA256.HashData(Encoding.UTF8.GetBytes(builder.Configuration["ApiKey"]!));
app.UseRateLimiter();
app.Use(async (context, next) =>
{
    context.Response.Headers.CacheControl = "no-store";
    if (!context.Request.Headers.TryGetValue("X-API-Key", out var supplied) || supplied.Count != 1 ||
        !CryptographicOperations.FixedTimeEquals(expected, SHA256.HashData(Encoding.UTF8.GetBytes(supplied.ToString()))))
    {
        context.Response.StatusCode = StatusCodes.Status401Unauthorized;
        return;
    }
    await next();
});
app.MapControllers();
app.Run();

public partial class Program;
