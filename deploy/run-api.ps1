$root = Split-Path $PSScriptRoot
. "$PSScriptRoot\secrets.ps1"
$env:PATH = "$env:USERPROFILE\.dotnet;$env:PATH"
$env:Data__CsvPath = "$PSScriptRoot\welders.csv"
$env:ASPNETCORE_URLS = "https://0.0.0.0:8443"
$env:Kestrel__Certificates__Default__Path = "$PSScriptRoot\server.pfx"
$env:Kestrel__Certificates__Default__Password = $env:PFX_PASS
dotnet run --project "$root\backend\Welding.Api" -c Release
