namespace Welding.Api;

public sealed record WelderRecord(
    string EmployeeId, string WelderName, DateOnly CertificateIssueDate,
    DateOnly CertificateExpiryDate, DateOnly LastWeldDate);

public sealed record WelderResponse(
    string EmployeeId, string WelderName, DateOnly CertificateExpiryDate,
    DateOnly LastWeldDate, string Status, int DaysUntilExpiry);

public static class LicenseValidator
{
    public static WelderResponse Evaluate(WelderRecord record, DateOnly today)
    {
        if (string.IsNullOrWhiteSpace(record.EmployeeId) ||
            string.IsNullOrWhiteSpace(record.WelderName) ||
            record.CertificateIssueDate > today ||
            record.CertificateExpiryDate < record.CertificateIssueDate ||
            record.LastWeldDate > today)
            throw new InvalidRecordException();

        int remaining = record.CertificateExpiryDate.DayNumber - today.DayNumber;
        int inactivity = today.DayNumber - record.LastWeldDate.DayNumber;
        string status = remaining < 0 ? "EXPIRED"
            : inactivity > 183 ? "INVALID_CONTINUITY"
            : remaining <= 90 ? "EXPIRING_SOON"
            : "VALID";
        return new(record.EmployeeId, record.WelderName, record.CertificateExpiryDate,
            record.LastWeldDate, status, remaining);
    }
}

public sealed class InvalidRecordException : Exception;
public sealed class DataSourceException : Exception;
