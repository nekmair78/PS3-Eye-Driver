<#
    Installs the self-signed PS3 Eye WinUSB driver package.

    What it does:
      1. Relaunches itself elevated (UAC prompt) when needed.
      2. Trusts driver/ps3eye_driver.cer in LocalMachine\Root and
         LocalMachine\TrustedPublisher (old "PS3 Eye WinUSB" certs are removed).
      3. Installs driver/ps3eye_winusb.inf for USB\VID_1415&PID_2000&MI_00.
         winusb.sys itself is the Microsoft-signed inbox driver.

    The audio interface (MI_01) is a standard USB Audio device and is not
    modified.

    Usage:
        powershell -ExecutionPolicy Bypass -File .\scripts\install-driver.ps1
#>
[CmdletBinding()]
param(
    [string]$DriverDir
)

$ErrorActionPreference = 'Stop'
if (-not $DriverDir) {
    $scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
    $DriverDir = Join-Path $scriptDir '..\driver'
}
$DriverDir = (Resolve-Path -LiteralPath $DriverDir).Path

$principal = New-Object Security.Principal.WindowsPrincipal(
    [Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host 'Requesting administrator rights (UAC)...'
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

$log = Join-Path $env:TEMP 'ps3eye-driver-install.log'
Start-Transcript -Path $log -Force | Out-Null
$exitCode = 0
try {
    $inf = Join-Path $DriverDir 'ps3eye_winusb.inf'
    $cat = Join-Path $DriverDir 'ps3eye_winusb.cat'
    $cer = Join-Path $DriverDir 'ps3eye_driver.cer'
    foreach ($file in $inf, $cat, $cer) {
        if (-not (Test-Path -LiteralPath $file)) {
            throw "Missing driver package file: $file"
        }
    }

    $certificate = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2($cer)
    Write-Host "Using driver signing certificate: $($certificate.Subject) [$($certificate.Thumbprint)]"

    Write-Host 'Updating trusted certificate stores...'
    foreach ($store in 'Root', 'TrustedPublisher') {
        Get-ChildItem "Cert:\LocalMachine\$store" |
            Where-Object { $_.Subject -match 'PS3 Eye WinUSB' } |
            ForEach-Object { Remove-Item $_.PSPath -Force }
        Import-Certificate -FilePath $cer -CertStoreLocation "Cert:\LocalMachine\$store" | Out-Null
    }

    Write-Host 'Installing WinUSB driver package for USB\VID_1415&PID_2000&MI_00...'
    $pnputilOutput = & pnputil.exe /add-driver $inf /install 2>&1
    $pnputilOutput | ForEach-Object { Write-Host $_ }
    $code = $LASTEXITCODE
    if ($code -ne 0 -and $code -ne 259) {
        throw "pnputil failed with exit code $code"
    }

    $device = Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue |
        Where-Object { $_.InstanceId -like 'USB\VID_1415&PID_2000&MI_00*' } |
        Select-Object -First 1
    if ($device) {
        Write-Host "Video interface: status=$($device.Status), class=$($device.Class), driver=$($device.Driver)"
        if ($device.Status -ne 'OK') {
            Write-Warning "Driver package is installed, but the camera reports status '$($device.Status)'. Try unplugging and reconnecting it."
            $exitCode = 1
        } else {
            Write-Host 'Success: the PS3 Eye video interface is bound to WinUSB.'
        }
    } else {
        Write-Warning 'Driver package installed, but the camera is not connected right now. It will be picked up when connected.'
    }
    Write-Host "Log: $log"
}
catch {
    Write-Error $_
    $exitCode = 1
}
finally {
    Stop-Transcript | Out-Null
}
exit $exitCode
