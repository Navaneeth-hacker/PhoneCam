$ErrorActionPreference = "Stop"
$WinDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$ReceiverExe = Join-Path $WinDir "phonecam-receiver.exe"
$ReceiverCpp = Join-Path $WinDir "phonecam-receiver.cpp"
$ShmH = Join-Path $WinDir "phonecam_shm.h"
$Port = if ($env:PHONECAM_PORT) { $env:PHONECAM_PORT } else { "47470" }
$ConfTarget = Join-Path $env:APPDATA "PhoneCam\target"
$ClsidKey = "Registry::HKEY_CLASSES_ROOT\CLSID\{7A4E9B21-6C3D-4F18-9A55-2B7E8F41C001}"

function Find-Exe($name, $extraPaths) {
    $cmd = Get-Command $name -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    foreach ($p in $extraPaths) {
        if (Test-Path $p) { return $p }
    }
    $wingetPkgs = "$env:LOCALAPPDATA\Microsoft\WinGet\Packages"
    if (Test-Path $wingetPkgs) {
        $found = Get-ChildItem -Path $wingetPkgs -Filter $name -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($found) { return $found.FullName }
    }
    return $null
}

function Ensure-AutoStartEntry($serviceExePath) {
    if (-not (Test-Path $serviceExePath)) { return }
    $noAutoMarker = Join-Path $env:APPDATA "PhoneCam\no-autostart"
    if (Test-Path $noAutoMarker) { return }

    $approvedKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run"
    if (Test-Path $approvedKey) {
        try {
            $val = (Get-ItemProperty -Path $approvedKey -Name "PhoneCam" -ErrorAction SilentlyContinue).PhoneCam
            if ($val -is [byte[]] -and $val.Length -ge 1 -and (($val[0] -band 1) -ne 0)) {
                return
            }
        } catch {}
    }

    $runKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run"
    if (-not (Test-Path $runKey)) {
        New-Item -Path $runKey -Force | Out-Null
    }
    $desired = "`"$serviceExePath`""
    $existing = (Get-ItemProperty -Path $runKey -Name "PhoneCam" -ErrorAction SilentlyContinue).PhoneCam
    if ($existing -ne $desired) {
        Set-ItemProperty -Path $runKey -Name "PhoneCam" -Value $desired -Type String
    }
}

$needBuild = -not (Test-Path $ReceiverExe)
if (-not $needBuild) {
    $exeTime = (Get-Item $ReceiverExe).LastWriteTimeUtc
    if (((Get-Item $ReceiverCpp).LastWriteTimeUtc -gt $exeTime) -or ((Get-Item $ShmH).LastWriteTimeUtc -gt $exeTime)) {
        $needBuild = $true
    }
}
if ($needBuild) {
    & (Join-Path $WinDir "build.ps1")
}

$isService = $false
$useUsb = $true
$showHelp = $false
$expectVal = $false
$rawArgs = @()

foreach ($a in $args) {
    if ([string]$a -eq "-Service" -or [string]$a -eq "--service") {
        $isService = $true
        continue
    }
    $rawArgs += $a
}

for ($i = 0; $i -lt $rawArgs.Count; $i++) {
    $arg = [string]$rawArgs[$i]
    if ($expectVal) {
        if ($prevFlag -eq "--port" -and $arg) { $Port = $arg }
        $expectVal = $false
        continue
    }
    switch ($arg) {
        "--ip" {
            $useUsb = $false
            $expectVal = $true
            $prevFlag = $arg
        }
        "--device" {
            $expectVal = $true
            $prevFlag = $arg
        }
        "--port" {
            $expectVal = $true
            $prevFlag = $arg
        }
        "--width" {
            $expectVal = $true
            $prevFlag = $arg
        }
        "--height" {
            $expectVal = $true
            $prevFlag = $arg
        }
        "--help" { $showHelp = $true }
        "-h" { $showHelp = $true }
        default {
            if (-not $arg.StartsWith("-")) {
                $useUsb = $false
            }
        }
    }
}

if ($isService) {
    Ensure-AutoStartEntry (Join-Path $WinDir "phonecam-service.exe")
} elseif (-not $showHelp) {
    Get-Process -Name "phonecam-service" -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    Get-Process -Name "phonecam-receiver" -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
}

if (-not $showHelp -and -not (Test-Path $ClsidKey)) {
    Write-Warning "PhoneCam DirectShow virtual camera is not registered yet. Run .\windows\setup.ps1 first."
}

$ffmpegExe = Find-Exe "ffmpeg.exe" @(
    "$env:LOCALAPPDATA\Microsoft\WinGet\Links\ffmpeg.exe",
    "$env:USERPROFILE\scoop\shims\ffmpeg.exe",
    "C:\ProgramData\chocolatey\bin\ffmpeg.exe",
    "C:\ffmpeg\bin\ffmpeg.exe"
)
if ($ffmpegExe -and -not $env:PHONECAM_FFMPEG) {
    $env:PHONECAM_FFMPEG = $ffmpegExe
}

$adbExe = Find-Exe "adb.exe" @(
    "$env:LOCALAPPDATA\Android\Sdk\platform-tools\adb.exe",
    "$env:LOCALAPPDATA\Microsoft\WinGet\Links\adb.exe",
    "$env:USERPROFILE\scoop\shims\adb.exe"
)

$extraArgs = @()
$didAdbForward = $false

if ($useUsb -and -not $showHelp) {
    $adbConnected = $false
    if ($adbExe) {
        $prevEap = $ErrorActionPreference
        $ErrorActionPreference = "Continue"
        $state = (& $adbExe get-state 2>$null) -join ""
        if ($LASTEXITCODE -eq 0 -and $state -match "device") {
            $adbConnected = $true
            $model = ((& $adbExe shell getprop ro.product.model 2>$null) -join "").Trim()
            Write-Host "Phone connected over USB: $model"
            & $adbExe forward "tcp:$Port" "tcp:$Port" | Out-Null
            if ($LASTEXITCODE -eq 0) { $didAdbForward = $true }
            & $adbExe shell am start -n dev.phonecam/dev.phonecam.MainActivity 2>$null | Out-Null
        }
        $ErrorActionPreference = $prevEap
    }

    if (-not $adbConnected -and (Test-Path $ConfTarget)) {
        $saved = (Get-Content -Path $ConfTarget -Raw -ErrorAction SilentlyContinue)
        if ($saved) { $saved = $saved.Trim() }
        if ($saved) {
            $useUsb = $false
            $extraArgs += $saved
        }
    }
}

$adbWatcherPs = $null
$adbWatcherHandle = $null
$adbWatcherStop = $null
if ($isService -and $useUsb -and -not $showHelp -and $adbExe) {
    $adbWatcherStop = New-Object System.Threading.ManualResetEventSlim($false)
    $adbWatcherPs = [PowerShell]::Create()
    [void]$adbWatcherPs.AddScript({
        param($adbPath, $portNum, $stopEv, $initiallyConnected)
        $wasConnected = [bool]$initiallyConnected
        while (-not $stopEv.IsSet) {
            [void]$stopEv.Wait(3000)
            if ($stopEv.IsSet) { break }
            try {
                $st = (& $adbPath get-state 2>$null) -join ""
                if ($LASTEXITCODE -eq 0 -and $st -match "device") {
                    if (-not $wasConnected) {
                        & $adbPath forward "tcp:$portNum" "tcp:$portNum" 2>$null | Out-Null
                        & $adbPath shell am start -n dev.phonecam/dev.phonecam.MainActivity 2>$null | Out-Null
                        $wasConnected = $true
                    }
                } else {
                    $wasConnected = $false
                }
            } catch {
                $wasConnected = $false
            }
        }
    }).AddArgument($adbExe).AddArgument($Port).AddArgument($adbWatcherStop).AddArgument($didAdbForward)
    $adbWatcherHandle = $adbWatcherPs.BeginInvoke()
}

try {
    $allArgs = @() + $rawArgs + $extraArgs
    $ErrorActionPreference = "Continue"
    & $ReceiverExe @allArgs
    exit $LASTEXITCODE
} finally {
    if ($adbWatcherStop) {
        $adbWatcherStop.Set()
        if ($adbWatcherPs -and $adbWatcherHandle) {
            try { $adbWatcherPs.EndInvoke($adbWatcherHandle) } catch {}
            $adbWatcherPs.Dispose()
        }
        $adbWatcherStop.Dispose()
    }
    if ($didAdbForward -and $adbExe) {
        $prevEap = $ErrorActionPreference
        $ErrorActionPreference = "Continue"
        & $adbExe forward --remove "tcp:$Port" 2>$null | Out-Null
        $ErrorActionPreference = $prevEap
    }
}
