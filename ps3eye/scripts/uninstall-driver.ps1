<#
    Removes the PS3 Eye WinUSB driver package and its self-signed certificate.
    The audio interface (MI_01) is not touched.

    Usage:
        powershell -ExecutionPolicy Bypass -File .\scripts\uninstall-driver.ps1
#>
[CmdletBinding()]
param(
    [string]$DriverDir
)

$ErrorActionPreference = 'Continue'
if (-not $DriverDir) {
    $scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
    $DriverDir = Join-Path $scriptDir '..\driver'
}
$DriverDir = (Resolve-Path -LiteralPath $DriverDir).Path

$principal = New-Object Security.Principal.WindowsPrincipal(
    [Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    $arguments = '-NoProfile -ExecutionPolicy Bypass -File "' + $PSCommandPath +
                 '" -DriverDir "' + $DriverDir + '"'
    try {
        $process = Start-Process -FilePath 'powershell.exe' -Verb RunAs `
            -ArgumentList $arguments -Wait -PassThru
        exit $process.ExitCode
    }
    catch {
        Write-Error "Elevation was cancelled or failed: $($_.Exception.Message)"
        exit 1
    }
}

Write-Host 'Removing WinUSB driver package...'
$output = (& pnputil.exe /enum-drivers 2>&1) -join "`n"
$removed = $false
foreach ($block in ($output -split "`r?`n\s*`r?`n")) {
    if ($block -match 'ps3eye_winusb\.inf' -and $block -match '(oem\d+\.inf)') {
        $published = $Matches[1]
        Write-Host "Deleting driver package $published..."
        & pnputil.exe /delete-driver $published /uninstall /force 2>&1 |
            ForEach-Object { Write-Host $_ }
        $removed = $true
    }
}
if (-not $removed) {
    Write-Host 'No published ps3eye_winusb.inf package found; trying the source INF...'
    & pnputil.exe /delete-driver (Join-Path $DriverDir 'ps3eye_winusb.inf') /uninstall /force 2>&1 |
        ForEach-Object { Write-Host $_ }
}

Write-Host 'Removing self-signed certificates...'
foreach ($store in 'Root', 'TrustedPublisher') {
    Get-ChildItem "Cert:\LocalMachine\$store" -ErrorAction SilentlyContinue |
        Where-Object { $_.Subject -match 'PS3 Eye WinUSB' } |
        ForEach-Object {
            Remove-Item $_.PSPath -Force
            Write-Host "Removed certificate from $store [$($_.Thumbprint)]"
        }
}
Write-Host 'Done. The camera video interface will return to its previous (unknown device) state.'
