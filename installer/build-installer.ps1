param(
    [string]$Zig = "zig",
    [string]$Iscc = "",
    [string]$PrereqCacheDir = ""
)

$ErrorActionPreference = "Stop"
$RepoRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot ".."))
$BuildDir = Join-Path $RepoRoot "build"
$PrereqDir = Join-Path $BuildDir "prerequisites"

$Prereqs = @(
    @{
        Name   = "HidHide_1.5.230_x64.exe"
        Sha256 = "F4BBBCB82E6258641B887C74BC81C4C5F66E4AA811808DFC304347687B7605F6"
        Url    = "https://github.com/nefarius/HidHide/releases/download/v1.5.230.0/HidHide_1.5.230_x64.exe"
    },
    @{
        Name   = "USBip-0.9.8.0-x64.exe"
        Sha256 = "81F426741F7EE2ED991FEBE24A22DACA8400B6AE2F171054E3FB404897E15D39"
        Url    = "https://github.com/OSSign/vadimgrn--usbip-win2/releases/download/v.0.9.8.0/USBip-0.9.8.0-x64.exe"
    }
)

Push-Location -LiteralPath $RepoRoot
try {
    # 1. Build BeitongSenseBridge.exe and run unit tests
    & (Join-Path $RepoRoot "build.ps1") -Zig $Zig -RunTests

    # 2. Ensure verified official signed driver installers are staged in build/prerequisites
    New-Item -ItemType Directory -Force -Path $PrereqDir | Out-Null
    foreach ($p in $Prereqs) {
        $dest = Join-Path $PrereqDir $p.Name
        if ((Test-Path -LiteralPath $dest) -and
            ((Get-FileHash -LiteralPath $dest -Algorithm SHA256).Hash -eq $p.Sha256)) {
            Write-Host "Prerequisite OK (cached): $($p.Name)"
            continue
        }
        if ($PrereqCacheDir) {
            $cached = Join-Path $PrereqCacheDir $p.Name
            if ((Test-Path -LiteralPath $cached) -and
                ((Get-FileHash -LiteralPath $cached -Algorithm SHA256).Hash -eq $p.Sha256)) {
                Copy-Item -LiteralPath $cached -Destination $dest -Force
                Write-Host "Prerequisite copied from cache: $($p.Name)"
                continue
            }
        }
        Write-Host "Downloading $($p.Name)..."
        & curl.exe --location --fail --retry 3 --output $dest $p.Url
        if ($LASTEXITCODE -ne 0) { throw "Failed to download $($p.Url)" }
        $hash = (Get-FileHash -LiteralPath $dest -Algorithm SHA256).Hash
        if ($hash -ne $p.Sha256) {
            Remove-Item -LiteralPath $dest -Force -ErrorAction SilentlyContinue
            throw "SHA-256 mismatch for $($p.Name): expected $($p.Sha256), got $hash"
        }
        Write-Host "Prerequisite verified: $($p.Name)"
    }

    # 3. Locate Inno Setup 6 ISCC.exe
    if ([string]::IsNullOrWhiteSpace($Iscc)) {
        $candidates = @(
            (Get-Command iscc.exe -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source -ErrorAction SilentlyContinue),
            "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
            "$env:ProgramFiles\Inno Setup 6\ISCC.exe",
            "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe"
        )
        foreach ($c in $candidates) {
            if ($c -and (Test-Path -LiteralPath $c)) { $Iscc = $c; break }
        }
    }
    if (-not $Iscc -or -not (Test-Path -LiteralPath $Iscc)) {
        throw "Inno Setup 6 (ISCC.exe) not found. Install Inno Setup 6 or pass -Iscc path\to\ISCC.exe."
    }

    # 4. Compile single self-contained Setup.exe
    $iss = Join-Path $RepoRoot "installer\BeitongSenseBridge.iss"
    Write-Host "Compiling installer with $Iscc..."
    & $Iscc "/DSourceRoot=$RepoRoot" "/DBuildDir=$BuildDir" "/DPrereqDir=$PrereqDir" $iss
    if ($LASTEXITCODE -ne 0) { throw "Inno Setup compilation failed." }

    $setup = Get-ChildItem -LiteralPath $BuildDir -Filter "BeitongSenseBridge-Setup-*.exe" |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if ($setup) {
        Write-Host ("Built {0} ({1:N2} MB)" -f $setup.FullName, ($setup.Length / 1MB))
    }
}
finally {
    Pop-Location
}
