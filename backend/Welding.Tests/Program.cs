using System.Net;
using System.Text;
using Microsoft.AspNetCore.Mvc;
using Microsoft.Extensions.Configuration;
using Microsoft.Extensions.Logging.Abstractions;
using Welding.Api;

var today = new DateOnly(2026, 11, 19);
var valid = new WelderRecord("W12345", "Ali Ahmad", today.AddYears(-1), today.AddDays(91), today.AddDays(-183));
void Expect(string expected, WelderRecord record)
{
    string actual = LicenseValidator.Evaluate(record, today).Status;
    if (actual != expected) throw new Exception($"Expected {expected}; got {actual}");
}
Expect("VALID", valid);
Expect("INVALID_CONTINUITY", valid with { LastWeldDate = today.AddDays(-184) });
Expect("EXPIRING_SOON", valid with { CertificateExpiryDate = today.AddDays(90) });
Expect("EXPIRING_SOON", valid with { CertificateExpiryDate = today });
Expect("EXPIRED", valid with { CertificateExpiryDate = today.AddDays(-1), LastWeldDate = today.AddDays(-184) });
Expect("INVALID_CONTINUITY", valid with { CertificateExpiryDate = today.AddDays(90), LastWeldDate = today.AddDays(-184) });
try
{
    LicenseValidator.Evaluate(valid with { LastWeldDate = today.AddDays(1) }, today);
    throw new Exception("Future activity must fail");
}
catch (InvalidRecordException) { }
try
{
    LicenseValidator.Evaluate(valid with { CertificateIssueDate = today.AddDays(1) }, today);
    throw new Exception("Future issue date must fail");
}
catch (InvalidRecordException) { }

var settings = new ConfigurationBuilder().AddInMemoryCollection(new Dictionary<string, string?>
{
    ["Graph:SiteId"] = "site",
    ["Graph:ListId"] = "list",
    ["Graph:TenantId"] = "tenant",
    ["Graph:ClientId"] = "client",
    ["Graph:ClientSecret"] = "secret"
}).Build();
const string fields = """
  {"fields":{"EmployeeID":"W12345","WelderName":"Ali Ahmad","CertificateIssueDate":"2025-11-19T00:00:00Z","CertificateExpiryDate":"2027-02-18","LastWeldDate":"2026-11-05"}}
  """;
var handler = new FakeHandler { ListJson = "{\"value\":[" + fields + "]}" };
var service = new GraphListService(new HttpClient(handler), settings);
var record = await service.FindAsync("CardUID", "01020304", CancellationToken.None);
if (record?.EmployeeId != "W12345" || record.CertificateExpiryDate != new DateOnly(2027, 2, 18))
    throw new Exception("Graph record mapping failed");
if (!handler.LastQuery.Contains("CardUID", StringComparison.Ordinal))
    throw new Exception("Card filter missing");
handler.ListJson = "{\"value\":[]}";
if (await service.FindAsync("CardUID", "01020304", CancellationToken.None) is not null)
    throw new Exception("Unknown card must not return a record");
if (handler.TokenRequests != 1) throw new Exception("Token cache was not reused");
handler.ListJson = "{\"value\":[" + fields + "," + fields + "]}";
await ExpectInvalidRecord();
handler.ListJson = "{\"value\":[" + fields + "],\"@odata.nextLink\":\"next\"}";
await ExpectInvalidRecord();
handler.ListJson = "{\"value\":[" + fields.Replace("2025-11-19T00:00:00Z", "2025-11-19T08:00:00Z") + "]}";
await ExpectInvalidRecord();
handler.ListJson = "{\"value\":[" + fields.Replace("2025-11-19T00:00:00Z", "2025-11-19T00:00:00") + "]}";
await ExpectInvalidRecord();
handler.ListJson = "{\"value\":[{\"fields\":{\"EmployeeID\":\"W12345\"}}]}";
await ExpectInvalidRecord();
var controller = new WelderController(service, NullLogger<WelderController>.Instance);
if (await controller.Card("not-a-uid", CancellationToken.None) is not BadRequestObjectResult)
    throw new Exception("Malformed UID must return 400");
handler.ListJson = "{\"value\":[]}";
if (await controller.Card("01020304", CancellationToken.None) is not NotFoundObjectResult)
    throw new Exception("Unknown card must return 404");
handler.ListJson = "{\"value\":[" + fields + "," + fields + "]}";
if (await controller.Card("01020304", CancellationToken.None) is not ObjectResult { StatusCode: 503 })
    throw new Exception("Ambiguous records must return 503");
handler.ListJson = "{\"value\":[" + fields + "]}";
if (await controller.Card("01020304", CancellationToken.None) is not OkObjectResult { Value: WelderResponse })
    throw new Exception("Valid card must return a welder response");
Console.WriteLine("All validation and Graph mapping tests passed.");

async Task ExpectInvalidRecord()
{
    try
    {
        await service.FindAsync("CardUID", "01020304", CancellationToken.None);
        throw new Exception("Invalid or ambiguous records must fail");
    }
    catch (InvalidRecordException) { }
}

sealed class FakeHandler : HttpMessageHandler
{
    public string ListJson { get; set; } = "";
    public string LastQuery { get; private set; } = "";
    public int TokenRequests { get; private set; }
    protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken ct)
    {
        bool token = request.RequestUri!.Host == "login.microsoftonline.com";
        if (token) TokenRequests++;
        else LastQuery = request.RequestUri.Query;
        var json = token ? "{\"access_token\":\"test-token\",\"expires_in\":3600}" : ListJson;
        return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK)
        {
            Content = new StringContent(json, Encoding.UTF8, "application/json")
        });
    }
}
