[CmdletBinding()]
param(
    [switch]$SkipInstaller,
    [string]$Version,
    [ValidatePattern('^\d+\.\d+\.\d+\.\d+$')]
    [string]$FileVersion,
    [ValidateSet('release', 'debug')]
    [string]$Preset = 'release'
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

$Root      = $PSScriptRoot
$DistDir   = Join-Path $Root 'dist'
$RedistDir = Join-Path $Root 'redist'
$OutputDir = Join-Path $Root 'Output'

# The one WinFsp pin: the installer bundles this MSI, the build extracts its SDK when WinFsp
# is not installed, and setup installs it when the installed WinFsp is older than this version.
$WinFsp = @{
    Version = [version]'2.2'
    Url     = 'https://github.com/winfsp/winfsp/releases/download/v2.2/winfsp-2.2.26323.msi'
    Sha256  = '36CE01F9EEDBBE6842B7FB4BEDC79D7D4F71983E8ACEB6877B46A07B331C7E19'
}

function Step($m) { Write-Host "`n==> $m" -ForegroundColor Cyan }
function Info($m) { Write-Host "    $m" }

function Invoke-Tool([string]$Tool, [string[]]$Arguments) {
    & $Tool @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Tool failed with exit code $LASTEXITCODE." }
}

function Enter-DevShell {
    if (Get-Command cl.exe -ErrorAction SilentlyContinue) { return }
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = if (Test-Path $vswhere) {
        & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    }
    if (-not $vs) {
        throw 'Visual Studio or its Build Tools, with "Desktop development with C++", is required: https://visualstudio.microsoft.com/downloads'
    }
    Info "using $vs"
    Import-Module (Join-Path $vs 'Common7\Tools\Microsoft.VisualStudio.DevShell.dll')
    Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64' | Out-Null
}

function Find-Iscc {
    $found = Get-Command ISCC.exe -ErrorAction SilentlyContinue
    if ($found) { return $found.Source }
    foreach ($dir in "${env:ProgramFiles(x86)}", $env:ProgramFiles, "$env:LOCALAPPDATA\Programs") {
        $iscc = Join-Path $dir 'Inno Setup 6\ISCC.exe'
        if (Test-Path $iscc) { return $iscc }
    }
    throw 'Inno Setup 6 is required to build the installer: winget install JRSoftware.InnoSetup'
}

function Get-WinFspMsi {
    $msi = Join-Path $RedistDir 'winfsp.msi'
    if ((Test-Path $msi) -and (Get-FileHash $msi -Algorithm SHA256).Hash -eq $WinFsp.Sha256) { return }
    Info 'downloading the WinFsp installer'
    New-Item -ItemType Directory -Force -Path $RedistDir | Out-Null
    Invoke-WebRequest -Uri $WinFsp.Url -OutFile $msi -UseBasicParsing
    $actual = (Get-FileHash $msi -Algorithm SHA256).Hash
    if ($actual -ne $WinFsp.Sha256) { throw "SHA256 mismatch for $msi`: got $actual, expected $($WinFsp.Sha256)." }
}

# Headers and import library: $env:WINFSP, an installed WinFsp, or the pinned MSI extracted
function Find-WinFspSdk {
    $header = 'inc\winfsp\winfsp.h'
    if ($env:WINFSP -and (Test-Path (Join-Path $env:WINFSP $header))) { return }
    $installed = (Get-ItemProperty 'HKLM:\SOFTWARE\WOW6432Node\WinFsp' -ErrorAction SilentlyContinue).InstallDir
    if ($installed -and (Test-Path (Join-Path $installed $header))) { return }

    Get-WinFspMsi
    $extract = Join-Path $Root 'build\winfsp'
    $sdk = Join-Path $extract 'DYNAMIC'
    if (-not (Test-Path (Join-Path $sdk $header))) {
        Info 'extracting the WinFsp SDK'
        $msiArgs = @('/a', "`"$(Join-Path $RedistDir 'winfsp.msi')`"", "TARGETDIR=`"$extract`"", '/qn', '/norestart')
        $process = Start-Process msiexec.exe -Wait -PassThru -ArgumentList $msiArgs
        if ($process.ExitCode -ne 0) { throw "WinFsp MSI extraction failed with exit code $($process.ExitCode)." }
        if (-not (Test-Path (Join-Path $sdk $header))) { throw "WinFsp MSI extraction did not produce $header." }
    }
    $env:WINFSP = $sdk
}

if (-not $Version) {
    $Version = (Select-String -Path (Join-Path $Root 'CMakeLists.txt') -Pattern '^project\(WinLtfs VERSION (\S+)').Matches[0].Groups[1].Value
}
if (-not $FileVersion) {
    if ($Version -notmatch '^\d+\.\d+\.\d+$') { throw "Give -FileVersion for version '$Version'." }
    $FileVersion = "$Version.0"
}

$sw = [System.Diagnostics.Stopwatch]::StartNew()

Step "Building WinLtfs $Version"
Enter-DevShell
Find-WinFspSdk
Push-Location $Root
try {
    Invoke-Tool cmake @('--preset', $Preset, "-DWINLTFS_VERSION=$Version", "-DWINLTFS_FILE_VERSION=$FileVersion")
    Invoke-Tool cmake @('--build', '--preset', $Preset)

    Step 'Staging dist\'
    if (Test-Path $DistDir) { Remove-Item $DistDir -Recurse -Force }
    Invoke-Tool cmake @('--install', (Join-Path $Root "build\$Preset"), '--prefix', $DistDir)

    if ($SkipInstaller) {
        Step 'Skipping installer (-SkipInstaller)'
    } else {
        Step 'Building installer'
        $iscc = Find-Iscc
        Get-WinFspMsi
        Invoke-Tool $iscc @('/Q', "/DMyAppVersion=$Version", "/DMyAppFileVersion=$FileVersion",
            "/DWinFspMajor=$($WinFsp.Version.Major)", "/DWinFspMinor=$($WinFsp.Version.Minor)", (Join-Path $Root 'installer.iss'))
    }
} finally {
    Pop-Location
}

$sw.Stop()
Step ('Build complete in {0:n0}s' -f $sw.Elapsed.TotalSeconds)
$distMB = [math]::Round(((Get-ChildItem $DistDir -Recurse -File | Measure-Object Length -Sum).Sum) / 1MB, 1)
Write-Host ("    dist\        {0} MB (installed footprint)" -f $distMB) -ForegroundColor Green
if (-not $SkipInstaller) {
    Get-ChildItem $OutputDir -Filter "WinLtfs-$Version*" | ForEach-Object {
        Write-Host ("    {0,-12} {1} ({2:n1} MB)" -f $_.Extension.TrimStart('.'), $_.FullName, ($_.Length / 1MB)) -ForegroundColor Green
    }
}
