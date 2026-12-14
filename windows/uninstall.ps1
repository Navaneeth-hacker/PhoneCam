param(
    [switch]$KeepConfig
)

$ErrorActionPreference = "Stop"
$BinDir = Join-Path $env:LOCALAPPDATA "PhoneCam"
$ConfDir = Join-Path $env:APPDATA "PhoneCam"
$VcamDir = Join-Path $env:ProgramFiles "PhoneCam"
$VcamDll = Join-Path $VcamDir "PhoneCamFilter.dll"

function Test-IsAdmin {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = New-Object Security.Principal.WindowsPrincipal($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

Write-Host "=== Uninstalling PhoneCam ==="
Get-Process -Name "phonecam-service" -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Get-Process -Name "phonecam-receiver" -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue

Remove-ItemProperty -Path "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run" -Name "PhoneCam" -ErrorAction SilentlyContinue
Remove-ItemProperty -Path "HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run" -Name "PhoneCam" -ErrorAction SilentlyContinue

try {
    $task = Get-ScheduledTask -TaskName "PhoneCam" -ErrorAction SilentlyContinue
    if ($task) {
        Stop-ScheduledTask -TaskName "PhoneCam" -ErrorAction SilentlyContinue
        Unregister-ScheduledTask -TaskName "PhoneCam" -Confirm:$false
        Write-Host "Removed Scheduled Task 'PhoneCam'."
    }
} catch {}

if (Test-Path $VcamDll) {
    $vcamDllEsc = $VcamDll.Replace("'", "''")
    $vcamDirEsc = $VcamDir.Replace("'", "''")
    $unregScript = @"
`$ErrorActionPreference = 'Continue'
Start-Process -FilePath 'regsvr32.exe' -ArgumentList '/u', '/s', '"$vcamDllEsc"' -Wait | Out-Null
Remove-Item -Recurse -Force -Path '$vcamDirEsc' -ErrorAction SilentlyContinue
"@
    if (Test-IsAdmin) {
        Invoke-Expression $unregScript
    } else {
        Write-Host "Requesting Administrator approval to unregister PhoneCamFilter.dll..."
        $encoded = [Convert]::ToBase64String([System.Text.Encoding]::Unicode.GetBytes($unregScript))
        Start-Process -FilePath "powershell.exe" -ArgumentList "-NoProfile", "-ExecutionPolicy", "Bypass", "-EncodedCommand", $encoded -Verb RunAs -Wait | Out-Null
    }
    Write-Host "Unregistered PhoneCam virtual camera."
}

$binSubDir = Join-Path $BinDir "bin"
$userPath = [System.Environment]::GetEnvironmentVariable("Path", "User")
if ($userPath) {
    $filtered = ($userPath -split ";" | Where-Object { $_ -ne "" -and $_ -ne $binSubDir }) -join ";"
    [System.Environment]::SetEnvironmentVariable("Path", $filtered, "User")
}

if (Test-Path $BinDir) {
    Remove-Item -Recurse -Force -Path $BinDir -ErrorAction SilentlyContinue
}
if (-not $KeepConfig -and (Test-Path $ConfDir)) {
    Remove-Item -Recurse -Force -Path $ConfDir -ErrorAction SilentlyContinue
}

Write-Host "PhoneCam uninstalled."
