param(
    [switch]$Force
)

$ErrorActionPreference = "Stop"
$WinDir = Split-Path -Parent $MyInvocation.MyCommand.Path

function Refresh-SessionPath {
    $machine = [System.Environment]::GetEnvironmentVariable("Path", "Machine")
    $user = [System.Environment]::GetEnvironmentVariable("Path", "User")
    $combined = @($machine, $user) -join ";"
    if ($combined) {
        $env:Path = $combined
    }
}

function Find-MinGWCompiler {
    $cmd = Get-Command "g++" -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }

    $candidates = @(
        "$env:LOCALAPPDATA\Microsoft\WinGet\Links\g++.exe",
        "$env:USERPROFILE\scoop\shims\g++.exe",
        "C:\msys64\ucrt64\bin\g++.exe",
        "C:\msys64\mingw64\bin\g++.exe",
        "C:\mingw64\bin\g++.exe"
    )
    foreach ($p in $candidates) {
        if (Test-Path $p) { return $p }
    }

    $wingetPkgs = "$env:LOCALAPPDATA\Microsoft\WinGet\Packages"
    if (Test-Path $wingetPkgs) {
        $found = Get-ChildItem -Path $wingetPkgs -Filter "g++.exe" -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($found) { return $found.FullName }
    }
    return $null
}

function Find-VsDevCmd {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
        if ($vsPath) {
            $devCmd = Join-Path $vsPath "Common7\Tools\VsDevCmd.bat"
            if (Test-Path $devCmd) { return $devCmd }
        }
    }
    return $null
}

function Need-Rebuild($target, $sources) {
    if ($Force -or -not (Test-Path $target)) { return $true }
    $tTime = (Get-Item $target).LastWriteTimeUtc
    foreach ($s in $sources) {
        if ((Test-Path $s) -and (Get-Item $s).LastWriteTimeUtc -gt $tTime) {
            return $true
        }
    }
    return $false
}

Refresh-SessionPath

$filterDll = Join-Path $WinDir "PhoneCamFilter.dll"
$receiverExe = Join-Path $WinDir "phonecam-receiver.exe"
$serviceExe = Join-Path $WinDir "phonecam-service.exe"
$shmH = Join-Path $WinDir "phonecam_shm.h"
$filterCpp = Join-Path $WinDir "PhoneCamFilter.cpp"
$filterDef = Join-Path $WinDir "PhoneCamFilter.def"
$receiverCpp = Join-Path $WinDir "phonecam-receiver.cpp"
$serviceCpp = Join-Path $WinDir "phonecam-service.cpp"
$serviceRc = Join-Path $WinDir "PhoneCamService.rc"
$serviceRes = Join-Path $WinDir "PhoneCamService.res"

$needFilter = Need-Rebuild $filterDll @($filterCpp, $filterDef, $shmH)
$needReceiver = Need-Rebuild $receiverExe @($receiverCpp, $shmH)
$needService = Need-Rebuild $serviceExe @($serviceCpp, $serviceRc)

if (-not $needFilter -and -not $needReceiver -and -not $needService) {
    Write-Host "Windows binaries are up to date."
    exit 0
}

$gpp = Find-MinGWCompiler
if ($gpp) {
    $gppDir = Split-Path -Parent $gpp
    if ($env:Path -notlike "*$gppDir*") {
        $env:Path = "$gppDir;$env:Path"
    }
    Write-Host "Building with MinGW g++ ($gpp)..."

    if ($needFilter) {
        & $gpp -O2 -Wall -Wextra -std=c++17 -fno-exceptions -fno-rtti -shared `
            -o $filterDll $filterCpp $filterDef `
            -static -static-libgcc -static-libstdc++ `
            -lole32 -loleaut32 -lstrmiids -luuid -ladvapi32
        if ($LASTEXITCODE -ne 0) { throw "Failed to compile PhoneCamFilter.dll" }
    }

    if ($needReceiver) {
        & $gpp -O2 -Wall -Wextra -std=c++17 `
            -o $receiverExe $receiverCpp `
            -static -static-libgcc -static-libstdc++ `
            -lws2_32 -ladvapi32
        if ($LASTEXITCODE -ne 0) { throw "Failed to compile phonecam-receiver.exe" }
    }

    if ($needService) {
        $serviceInputs = @($serviceCpp)
        $windres = Join-Path $gppDir "windres.exe"
        if (-not (Test-Path $windres)) {
            $wrCmd = Get-Command "windres.exe" -ErrorAction SilentlyContinue
            if ($wrCmd) { $windres = $wrCmd.Source } else { $windres = $null }
        }
        if ($windres -and (Test-Path $serviceRc)) {
            & $windres $serviceRc -O coff -o $serviceRes
            if ($LASTEXITCODE -eq 0 -and (Test-Path $serviceRes)) {
                $serviceInputs += $serviceRes
            }
        }
        & $gpp -O2 -Wall -Wextra -std=c++17 -mwindows `
            -o $serviceExe @serviceInputs `
            -static -static-libgcc -static-libstdc++ `
            -ladvapi32
        $rc = $LASTEXITCODE
        Remove-Item -Path $serviceRes -ErrorAction SilentlyContinue
        if ($rc -ne 0) { throw "Failed to compile phonecam-service.exe" }
    }
    Write-Host "Built PhoneCamFilter.dll, phonecam-receiver.exe, and phonecam-service.exe successfully."
    exit 0
}

$cl = Get-Command "cl.exe" -ErrorAction SilentlyContinue
if ($cl) {
    Write-Host "Building with MSVC cl.exe..."
    Push-Location $WinDir
    try {
        if ($needFilter) {
            & cl.exe /nologo /O2 /W3 /D_CRT_SECURE_NO_WARNINGS /MT /LD /Fe:"$filterDll" "$filterCpp" "$filterDef" /link ole32.lib oleaut32.lib strmiids.lib uuid.lib advapi32.lib
            if ($LASTEXITCODE -ne 0) { throw "Failed to compile PhoneCamFilter.dll" }
        }
        if ($needReceiver) {
            & cl.exe /nologo /O2 /W3 /D_CRT_SECURE_NO_WARNINGS /MT /Fe:"$receiverExe" "$receiverCpp" /link ws2_32.lib advapi32.lib
            if ($LASTEXITCODE -ne 0) { throw "Failed to compile phonecam-receiver.exe" }
        }
        if ($needService) {
            $svcInputs = @("$serviceCpp")
            $rcExe = Get-Command "rc.exe" -ErrorAction SilentlyContinue
            if ($rcExe -and (Test-Path $serviceRc)) {
                & $rcExe.Source /nologo /fo "$serviceRes" "$serviceRc"
                if ($LASTEXITCODE -eq 0 -and (Test-Path $serviceRes)) {
                    $svcInputs += "$serviceRes"
                }
            }
            & cl.exe /nologo /O2 /W3 /D_CRT_SECURE_NO_WARNINGS /MT /Fe:"$serviceExe" @svcInputs /link /SUBSYSTEM:WINDOWS user32.lib advapi32.lib
            if ($LASTEXITCODE -ne 0) { throw "Failed to compile phonecam-service.exe" }
        }
        Remove-Item -Path (Join-Path $WinDir "*.obj"), (Join-Path $WinDir "*.exp"), (Join-Path $WinDir "*.lib"), $serviceRes -ErrorAction SilentlyContinue
    } finally {
        Pop-Location
    }
    Write-Host "Built PhoneCamFilter.dll, phonecam-receiver.exe, and phonecam-service.exe successfully."
    exit 0
}

$vsDevCmd = Find-VsDevCmd
if ($vsDevCmd) {
    Write-Host "Building with Visual Studio Build Tools ($vsDevCmd)..."
    $batCmd = "call `"$vsDevCmd`" -arch=amd64 -host_arch=amd64 >nul && cd /d `"$WinDir`""
    if ($needFilter) {
        $batCmd += " && cl.exe /nologo /O2 /W3 /D_CRT_SECURE_NO_WARNINGS /MT /LD /Fe:`"$filterDll`" `"$filterCpp`" `"$filterDef`" /link ole32.lib oleaut32.lib strmiids.lib uuid.lib advapi32.lib"
    }
    if ($needReceiver) {
        $batCmd += " && cl.exe /nologo /O2 /W3 /D_CRT_SECURE_NO_WARNINGS /MT /Fe:`"$receiverExe`" `"$receiverCpp`" /link ws2_32.lib advapi32.lib"
    }
    if ($needService) {
        $batCmd += " && rc.exe /nologo /fo `"$serviceRes`" `"$serviceRc`" && cl.exe /nologo /O2 /W3 /D_CRT_SECURE_NO_WARNINGS /MT /Fe:`"$serviceExe`" `"$serviceCpp`" `"$serviceRes`" /link /SUBSYSTEM:WINDOWS user32.lib advapi32.lib"
    }
    $batCmd += " && del /q *.obj *.exp *.lib *.res 2>nul"
    & cmd.exe /c $batCmd
    if ($LASTEXITCODE -ne 0) { throw "MSVC build failed." }
    Write-Host "Built PhoneCamFilter.dll, phonecam-receiver.exe, and phonecam-service.exe successfully."
    exit 0
}

throw "No C++ compiler found (MinGW g++ or MSVC cl.exe). Run setup.ps1 to install dependencies automatically."
