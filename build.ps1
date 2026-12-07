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

# The one LLVM pin: clang-cl, lld-link and llvm-rc of this version build every release, and
# are extracted from this MSI when no copy of this version is installed.
$Llvm = @{
    Version = '23.1.7'
    Url     = 'https://github.com/llvm/llvm-project/releases/download/llvmorg-23.1.7/LLVM-23.1.7-win64.msi'
    Sha256  = 'CD0B22824B56C238F1049D87D62E849469B1CC8E8101B594E1D96D66D12DDBAC'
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

function Save-Pinned($Pin, [string]$Path) {
    if ((Test-Path $Path) -and (Get-FileHash $Path -Algorithm SHA256).Hash -eq $Pin.Sha256) { return }
    Info "downloading $($Pin.Url)"
    New-Item -ItemType Directory -Force -Path (Split-Path $Path) | Out-Null
    Invoke-WebRequest -Uri $Pin.Url -OutFile $Path -UseBasicParsing
    $actual = (Get-FileHash $Path -Algorithm SHA256).Hash
    if ($actual -ne $Pin.Sha256) { throw "SHA256 mismatch for $Path`: got $actual, expected $($Pin.Sha256)." }
}

function Expand-Msi([string]$Msi, [string]$Target) {
    $msiArgs = @('/a', "`"$Msi`"", "TARGETDIR=`"$Target`"", '/qn', '/norestart')
    $process = Start-Process msiexec.exe -Wait -PassThru -ArgumentList $msiArgs
    if ($process.ExitCode -ne 0) { throw "Extracting $Msi failed with exit code $($process.ExitCode)." }
}

function Get-WinFspMsi { Save-Pinned $WinFsp (Join-Path $RedistDir 'winfsp.msi') }

function Get-ClangVersion([string]$Bin) {
    $clang = Join-Path $Bin 'clang-cl.exe'
    if ((Test-Path $clang) -and ((& $clang --version | Select-Object -First 1) -match 'clang version (\S+)')) { $Matches[1] }
}

# The pinned LLVM, put first on PATH: from PATH, an installed LLVM, or the pinned MSI extracted
function Find-Llvm {
    $extract = Join-Path $Root 'build\llvm'
    $search = { Get-ChildItem $extract -Recurse -Filter clang-cl.exe -ErrorAction SilentlyContinue | ForEach-Object DirectoryName }
    $bin = @((Get-Command clang-cl.exe -ErrorAction SilentlyContinue | ForEach-Object { Split-Path $_.Source }),
        (Join-Path $env:ProgramFiles 'LLVM\bin')) + (& $search) |
        Where-Object { $_ -and (Get-ClangVersion $_) -eq $Llvm.Version } | Select-Object -First 1
    if (-not $bin) {
        $msi = Join-Path $Root 'build\llvm.msi'
        Save-Pinned $Llvm $msi
        Info "extracting LLVM $($Llvm.Version)"
        Expand-Msi $msi $extract
        Remove-Item $msi
        $bin = & $search | Where-Object { (Get-ClangVersion $_) -eq $Llvm.Version } | Select-Object -First 1
        if (-not $bin) { throw "The LLVM MSI did not hold clang-cl $($Llvm.Version)." }
    }
    Info "using LLVM $($Llvm.Version) from $bin"
    $env:PATH = "$bin;$env:PATH"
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
        Expand-Msi (Join-Path $RedistDir 'winfsp.msi') $extract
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
Find-Llvm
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
