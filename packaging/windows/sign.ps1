<#
.SYNOPSIS
    Signs the CarrierWave binaries and installer with an Authenticode certificate.

.DESCRIPTION
    Broadcasters routinely run application allow-listing, and an unsigned
    installer is simply refused on those machines, so signing is part of the
    release build rather than an afterthought.

    Required environment variables (repository secrets in CI):
      WINDOWS_CERTIFICATE      base64 of the code-signing .pfx
      WINDOWS_CERTIFICATE_PWD  password for that .pfx
#>
param(
    [Parameter(Position = 0)]
    [string]$BuildDir = "build"
)

$ErrorActionPreference = "Stop"

if (-not $env:WINDOWS_CERTIFICATE) {
    Write-Host "WINDOWS_CERTIFICATE is not set; skipping signing."
    exit 0
}

$certPath = Join-Path $env:RUNNER_TEMP "carrierwave.pfx"
[IO.File]::WriteAllBytes($certPath, [Convert]::FromBase64String($env:WINDOWS_CERTIFICATE))

$signtool = Get-ChildItem -Path "${env:ProgramFiles(x86)}\Windows Kits\10\bin" `
    -Recurse -Filter signtool.exe -ErrorAction SilentlyContinue |
    Where-Object { $_.FullName -match "x64" } |
    Select-Object -First 1 -ExpandProperty FullName

if (-not $signtool) { throw "signtool.exe was not found on this agent" }

$targets = @()
$targets += Get-ChildItem -Path (Join-Path $BuildDir "bin") -Filter *.exe -ErrorAction SilentlyContinue
$targets += Get-ChildItem -Path (Join-Path $BuildDir "bin") -Filter *.dll -ErrorAction SilentlyContinue
$targets += Get-ChildItem -Path $BuildDir -Filter "*.exe" -ErrorAction SilentlyContinue

foreach ($target in $targets) {
    Write-Host "signing $($target.FullName)"
    & $signtool sign `
        /f $certPath /p $env:WINDOWS_CERTIFICATE_PWD `
        /fd SHA256 /tr http://timestamp.digicert.com /td SHA256 `
        $target.FullName
    if ($LASTEXITCODE -ne 0) { throw "signtool failed for $($target.FullName)" }
}

Remove-Item $certPath -Force
Write-Host "signing complete"
