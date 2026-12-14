param(
    [Parameter(Position = 0)]
    [string]$Target = "",
    [switch]$NoAutoStart,
    [switch]$ForceRebuild
)

$ErrorActionPreference = "Stop"
$WinDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$RootDir = Split-Path -Parent $WinDir
$ApkPath = Join-Path $RootDir "android\app\build\outputs\apk\release\app-release.apk"
$BinDir = Join-Path $env:LOCALAPPDATA "PhoneCam\bin"
$ConfDir = Join-Path $env:APPDATA "PhoneCam"
$VcamDir = Join-Path $env:ProgramFiles "PhoneCam"
$VcamDll = Join-Path $VcamDir "PhoneCamFilter.dll"
$ClsidKey = "Registry::HKEY_CLASSES_ROOT\CLSID\{7A4E9B21-6C3D-4F18-9A55-2B7E8F41C001}"

function Refresh-SessionPath {
    $machine = [System.Environment]::GetEnvironmentVariable("Path", "Machine")
    $user = [System.Environment]::GetEnvironmentVariable("Path", "User")
    $combined = @($machine, $user) -join ";"
    if ($combined) {
        $env:Path = $combined
    }
    $sdkPt = Join-Path $env:LOCALAPPDATA "Android\Sdk\platform-tools"
    if ((Test-Path $sdkPt) -and ($env:Path -notlike "*$sdkPt*")) {
        $env:Path = "$sdkPt;$env:Path"
    }
}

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

function Ensure-WingetPackage($exeName, $wingetId, $displayName, $extraPaths) {
    $found = Find-Exe $exeName $extraPaths
    if ($found) { return $found }
    $wg = Get-Command "winget" -ErrorAction SilentlyContinue
    if (-not $wg) {
        throw "$displayName ($exeName) is required and winget is not available. Please install $displayName manually and re-run setup.ps1."
    }
    Write-Host "Installing $displayName via winget ($wingetId)..."
    & winget install -e --id $wingetId --accept-package-agreements --accept-source-agreements
    Refresh-SessionPath
    $found = Find-Exe $exeName $extraPaths
    if (-not $found) {
        throw "Installed $displayName, but $exeName was not found on PATH yet. Open a new terminal and re-run setup.ps1."
    }
    return $found
}

function Test-CompilerAvailable {
    if (Find-Exe "g++.exe" @(
        "$env:LOCALAPPDATA\Microsoft\WinGet\Links\g++.exe",
        "$env:USERPROFILE\scoop\shims\g++.exe",
        "C:\msys64\ucrt64\bin\g++.exe",
        "C:\msys64\mingw64\bin\g++.exe",
        "C:\mingw64\bin\g++.exe"
    )) { return $true }
    if (Get-Command "cl.exe" -ErrorAction SilentlyContinue) { return $true }
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
        if ($vsPath) { return $true }
    }
    return $false
}

function Test-IsAdmin {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = New-Object Security.Principal.WindowsPrincipal($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

Refresh-SessionPath

Write-Host "=== 1/5 Checking dependencies & building PhoneCam ==="
$ffmpegExe = Ensure-WingetPackage "ffmpeg.exe" "Gyan.FFmpeg" "FFmpeg" @(
    "$env:LOCALAPPDATA\Microsoft\WinGet\Links\ffmpeg.exe",
    "$env:USERPROFILE\scoop\shims\ffmpeg.exe",
    "C:\ProgramData\chocolatey\bin\ffmpeg.exe",
    "C:\ffmpeg\bin\ffmpeg.exe"
)
Write-Host "Found FFmpeg: $ffmpegExe"

$adbExe = Find-Exe "adb.exe" @(
    "$env:LOCALAPPDATA\Android\Sdk\platform-tools\adb.exe",
    "$env:LOCALAPPDATA\Microsoft\WinGet\Links\adb.exe",
    "$env:USERPROFILE\scoop\shims\adb.exe"
)
if (-not $adbExe) {
    $wg = Get-Command "winget" -ErrorAction SilentlyContinue
    if ($wg) {
        Write-Host "Installing Android Platform Tools (adb) via winget..."
        & winget install -e --id Google.PlatformTools --accept-package-agreements --accept-source-agreements
        Refresh-SessionPath
        $adbExe = Find-Exe "adb.exe" @(
            "$env:LOCALAPPDATA\Android\Sdk\platform-tools\adb.exe",
            "$env:LOCALAPPDATA\Microsoft\WinGet\Links\adb.exe"
        )
    }
}
if ($adbExe) {
    Write-Host "Found ADB: $adbExe"
} else {
    Write-Host "Warning: adb not found (Wi-Fi mode works; install Android Platform Tools for USB mode)."
}

$needBuild = $ForceRebuild -or -not (Test-Path (Join-Path $WinDir "PhoneCamFilter.dll")) -or -not (Test-Path (Join-Path $WinDir "phonecam-receiver.exe")) -or -not (Test-Path (Join-Path $WinDir "phonecam-service.exe"))
if ($needBuild -and -not (Test-CompilerAvailable)) {
    [void](Ensure-WingetPackage "g++.exe" "BrechtSanders.WinLibs.POSIX.UCRT" "MinGW-w64 (WinLibs)" @(
        "$env:LOCALAPPDATA\Microsoft\WinGet\Links\g++.exe",
        "$env:USERPROFILE\scoop\shims\g++.exe"
    ))
}

Get-Process -Name "phonecam-service" -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Get-Process -Name "phonecam-receiver" -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue

if ($ForceRebuild) {
    & (Join-Path $WinDir "build.ps1") -Force
} else {
    & (Join-Path $WinDir "build.ps1")
}

Write-Host "=== 2/5 Registering 'PhoneCam' DirectShow Virtual Camera ==="
$srcDll = Join-Path $WinDir "PhoneCamFilter.dll"
$srcDllEsc = $srcDll.Replace("'", "''")
$vcamDirEsc = $VcamDir.Replace("'", "''")
$vcamDllEsc = $VcamDll.Replace("'", "''")
$regScript = @"
`$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force -Path '$vcamDirEsc' | Out-Null
Copy-Item -Force -Path '$srcDllEsc' -Destination '$vcamDllEsc'
`$p = Start-Process -FilePath 'regsvr32.exe' -ArgumentList '/s', '"$vcamDllEsc"' -Wait -PassThru
if (`$p.ExitCode -ne 0) { exit `$p.ExitCode }
"@

if (Test-IsAdmin) {
    Invoke-Expression $regScript
} else {
    Write-Host "Requesting Administrator approval to install and register PhoneCamFilter.dll..."
    $encoded = [Convert]::ToBase64String([System.Text.Encoding]::Unicode.GetBytes($regScript))
    $proc = Start-Process -FilePath "powershell.exe" -ArgumentList "-NoProfile", "-ExecutionPolicy", "Bypass", "-EncodedCommand", $encoded -Verb RunAs -Wait -PassThru
    if ($proc.ExitCode -ne 0) {
        throw "Virtual camera registration failed with exit code $($proc.ExitCode)."
    }
}

if (-not (Test-Path $ClsidKey)) {
    throw "PhoneCamFilter.dll registration check failed ($ClsidKey not found)."
}
Write-Host "Registered 'PhoneCam' virtual camera at $VcamDll"

Write-Host "=== 3/5 Installing 'phonecam' CLI command ==="
New-Item -ItemType Directory -Force -Path $BinDir | Out-Null
$startPs1 = Join-Path $WinDir "start.ps1"
$cmdShim = "@echo off`r`npowershell.exe -NoProfile -ExecutionPolicy Bypass -File `"$startPs1`" %*`r`n"
Set-Content -Path (Join-Path $BinDir "phonecam.cmd") -Value $cmdShim -Encoding ASCII

$userPath = [System.Environment]::GetEnvironmentVariable("Path", "User")
$pathParts = @()
if ($userPath) { $pathParts = $userPath -split ";" | Where-Object { $_ -ne "" } }
if ($pathParts -notcontains $BinDir) {
    $newUserPath = (@($pathParts) + $BinDir) -join ";"
    [System.Environment]::SetEnvironmentVariable("Path", $newUserPath, "User")
    $env:Path = "$BinDir;$env:Path"
    Write-Host "Added $BinDir to User PATH."
} else {
    Write-Host "$BinDir is already in User PATH."
}

Write-Host "=== 4/5 Installing Windows service & auto-start entry ==="
New-Item -ItemType Directory -Force -Path $ConfDir | Out-Null
if ($Target -ne "") {
    Set-Content -Path (Join-Path $ConfDir "target") -Value $Target.Trim() -Encoding UTF8
    Write-Host "Saved default target '$($Target.Trim())' to $ConfDir\target"
}

$ServiceExe = Join-Path $WinDir "phonecam-service.exe"
$NoAutoMarker = Join-Path $ConfDir "no-autostart"
$RunKeyPath = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run"

if ($NoAutoStart) {
    Set-Content -Path $NoAutoMarker -Value "1" -Encoding ASCII
    Remove-ItemProperty -Path $RunKeyPath -Name "PhoneCam" -ErrorAction SilentlyContinue
} else {
    Remove-Item -Path $NoAutoMarker -ErrorAction SilentlyContinue
    if (-not (Test-Path $RunKeyPath)) {
        New-Item -Path $RunKeyPath -Force | Out-Null
    }
    Set-ItemProperty -Path $RunKeyPath -Name "PhoneCam" -Value "`"$ServiceExe`"" -Type String
    Write-Host "Placed 'PhoneCam' in Windows Startup auto-start list."
}

try {
    $action = New-ScheduledTaskAction -Execute $ServiceExe
    $trigger = New-ScheduledTaskTrigger -AtLogOn -User $env:USERNAME
    $settings = New-ScheduledTaskSettingsSet `
        -AllowStartIfOnBatteries `
        -DontStopIfGoingOnBatteries `
        -ExecutionTimeLimit (New-TimeSpan -Days 0) `
        -RestartCount 999 `
        -RestartInterval (New-TimeSpan -Minutes 1) `
        -MultipleInstances IgnoreNew
    Register-ScheduledTask -TaskName "PhoneCam" -Action $action -Trigger $trigger -Settings $settings -Force | Out-Null
    if ($NoAutoStart) {
        Disable-ScheduledTask -TaskName "PhoneCam" | Out-Null
        Write-Host "Scheduled Task 'PhoneCam' installed (disabled via -NoAutoStart)."
    } else {
        Enable-ScheduledTask -TaskName "PhoneCam" | Out-Null
        Start-Process -FilePath $ServiceExe
        Write-Host "Started 'PhoneCam' background service and enabled auto-start."
    }
} catch {
    Write-Host "Note: Could not register Scheduled Task ($($_.Exception.Message))."
    if (-not $NoAutoStart) {
        Start-Process -FilePath $ServiceExe
        Write-Host "Started 'PhoneCam' background service via Startup auto-start list."
    }
}

Write-Host "=== 5/5 Checking Android app (if phone connected via ADB) ==="
if ($adbExe) {
    $prevEap = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    $state = (& $adbExe get-state 2>$null) -join ""
    $adbOk = ($LASTEXITCODE -eq 0 -and $state -match "device")
    $ErrorActionPreference = $prevEap
    if ($adbOk) {
        if (-not (Test-Path $ApkPath)) {
            $gradlew = Join-Path $RootDir "android\gradlew.bat"
            if ((Test-Path $gradlew) -and (Get-Command "java.exe" -ErrorAction SilentlyContinue)) {
                Write-Host "Building Android release APK..."
                Push-Location (Join-Path $RootDir "android")
                try {
                    & $gradlew assembleRelease
                } finally {
                    Pop-Location
                }
            }
        }
        if (Test-Path $ApkPath) {
            $prevEap = $ErrorActionPreference
            $ErrorActionPreference = "Continue"
            & $adbExe install -r $ApkPath
            if ($LASTEXITCODE -ne 0) {
                & $adbExe uninstall dev.phonecam 2>$null
                & $adbExe install $ApkPath
            }
            & $adbExe shell am start -n dev.phonecam/dev.phonecam.MainActivity 2>$null | Out-Null
            $ErrorActionPreference = $prevEap
        } else {
            Write-Host "ADB device connected, but release APK not built yet at $ApkPath."
        }
    } else {
        Write-Host "No ADB device connected (Wi-Fi mode works directly)."
    }
} else {
    Write-Host "No ADB tool found (Wi-Fi mode works directly)."
}

Write-Host ""
Write-Host "Done! Virtual camera 'PhoneCam' is registered and ready (side-by-side with OBS Virtual Camera)."
Write-Host "PhoneCam background service is running and placed in Windows Startup (Task Manager -> Startup apps)."
Write-Host "You can also run 'phonecam' (or '.\windows\start.ps1') directly in any terminal."
