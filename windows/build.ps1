# Agent Redactor Build Script
# Builds WinUI 3 AgentRedactor and packages as MSIX (Microsoft Store)
# or, with -SelfRelease, as a Velopack installer (self-release channel).

param(
    [string]$Version = "1.0.0",
    [ValidateSet("x64", "ARM64")]
    [string]$Platform = "x64",
    [switch]$Clean,
    [switch]$SelfRelease
)

$ErrorActionPreference = "Stop"
$Platform = if ($Platform -ieq "ARM64") { "ARM64" } else { "x64" }
$root = $PSScriptRoot
$buildDir = "$root\build"
$outDir = "$buildDir\$Platform\Release"
$archLower = $Platform.ToLower()
$script:currentPhase = "Tool discovery"
$script:phaseStart = Get-Date
function Mark-BuildPhase([string]$Name) {
    $elapsed = [Math]::Round(((Get-Date) - $script:phaseStart).TotalSeconds, 3)
    Write-Host "CI_TIMING phase=$script:currentPhase elapsedSeconds=$elapsed"
    $script:currentPhase = $Name
    $script:phaseStart = Get-Date
}

# Both channels are versioned from version.txt unless -Version is given.
if (-not $PSBoundParameters.ContainsKey('Version')) {
    $versionFile = "$root\version.txt"
    if (Test-Path $versionFile) {
        $Version = (Get-Content $versionFile -Raw).Trim()
        Write-Host "Version from version.txt: $Version" -ForegroundColor Cyan
    }
}

# Stop any running instance (GUI and engine/CLI)
$proc = Get-Process -Name "AgentRedactorUI", "agentredactor" -ErrorAction SilentlyContinue
if ($proc) {
    Write-Host "Stopping running AgentRedactorUI.exe / agentredactor.exe..." -ForegroundColor Yellow
    Stop-Process -Name "AgentRedactorUI", "agentredactor" -Force -ErrorAction SilentlyContinue
    Start-Sleep -Seconds 2
}

# ============================================================================
# FIND TOOLS
# ============================================================================
function Find-Tool {
    param([string]$Name, [string[]]$Paths)
    foreach ($p in $Paths) {
        if (Test-Path $p) { return $p }
    }
    $inPath = Get-Command $Name -ErrorAction SilentlyContinue
    if ($inPath) { return $inPath.Source }
    return $null
}

$msbuild = Find-Tool "msbuild.exe" @(
    "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\MSBuild.exe",
    "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\Enterprise\MSBuild\Current\Bin\MSBuild.exe",
    "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\Professional\MSBuild\Current\Bin\MSBuild.exe",
    "${env:ProgramFiles}\Microsoft Visual Studio\2022\Enterprise\MSBuild\Current\Bin\MSBuild.exe"
)
if (-not $msbuild) {
    # Fall back to vswhere (present on all machines with any VS install,
    # including GitHub Actions runners where MSBuild is not on PATH)
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $msbuild = & $vswhere -latest -products * -requires Microsoft.Component.MSBuild -find "MSBuild\**\Bin\MSBuild.exe" | Select-Object -First 1
    }
}
if (-not $msbuild) { throw "Could not find msbuild.exe" }
Write-Host "Found MSBuild: $msbuild" -ForegroundColor Green

$nuget = Find-Tool "nuget.exe" @(
    "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\NuGet.exe",
    "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\Enterprise\MSBuild\Current\Bin\NuGet.exe",
    "${env:ProgramFiles}\NuGet\nuget.exe"
)
if (-not $nuget) {
    # Download nuget if not found
    $nuget = "$root\build\tools\nuget.exe"
    if (-not (Test-Path $nuget)) {
        New-Item -ItemType Directory -Force -Path "$root\build\tools" | Out-Null
        Write-Host "Downloading NuGet..." -ForegroundColor Cyan
        Invoke-WebRequest -Uri "https://dist.nuget.org/win-x86-commandline/latest/nuget.exe" -OutFile $nuget
    }
}
Write-Host "Found NuGet: $nuget" -ForegroundColor Green

$makeappx = Find-Tool "MakeAppx.exe" @(
    "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.0.26100.0\x64\MakeAppx.exe",
    "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.0.22621.0\x64\MakeAppx.exe",
    "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.0.22000.0\x64\MakeAppx.exe",
    "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.0.19041.0\x64\MakeAppx.exe"
)
if (-not $makeappx) {
    # Search for any MakeAppx.exe
    $makeappx = Get-ChildItem -Path "${env:ProgramFiles(x86)}\Windows Kits" -Filter "MakeAppx.exe" -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty FullName
}
if (-not $makeappx) { throw "Could not find MakeAppx.exe" }
Write-Host "Found MakeAppx: $makeappx" -ForegroundColor Green

$makepri = Find-Tool "makepri.exe" @(
    "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.0.26100.0\x64\makepri.exe",
    "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.0.22621.0\x64\makepri.exe",
    "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.0.22000.0\x64\makepri.exe",
    "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.0.19041.0\x64\makepri.exe"
)
if (-not $makepri) {
    $makepri = Get-ChildItem -Path "${env:ProgramFiles(x86)}\Windows Kits" -Filter "makepri.exe" -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty FullName
}
if (-not $makepri) { throw "Could not find makepri.exe" }
Write-Host "Found MakePRI: $makepri" -ForegroundColor Green

# ============================================================================
# CLEAN
# ============================================================================
if ($Clean -and (Test-Path $buildDir)) {
    Write-Host "Cleaning build directory..." -ForegroundColor Yellow
    $proc = Get-Process -Name "AgentRedactor" -ErrorAction SilentlyContinue
    if ($proc) {
        Stop-Process -Name "AgentRedactor" -Force -ErrorAction SilentlyContinue
        Start-Sleep -Seconds 2
    }
    try {
        $empty = "$env:TEMP\empty_agentredactor"
        New-Item -ItemType Directory -Force -Path $empty | Out-Null
        robocopy $empty $buildDir /MIR /R:3 /W:1 | Out-Null
        Remove-Item -Recurse -Force $buildDir -ErrorAction SilentlyContinue
        Remove-Item -Recurse -Force $empty -ErrorAction SilentlyContinue
    } catch {
        Write-Warning "Could not fully clean build directory. Continuing anyway..."
    }
    # The clean wiped build\tools\nuget.exe (our fallback NuGet location)
    # after it was already resolved above — re-download if it's gone.
    if (-not (Test-Path $nuget)) {
        New-Item -ItemType Directory -Force -Path "$root\build\tools" | Out-Null
        Write-Host "Re-downloading NuGet (clean removed it)..." -ForegroundColor Cyan
        Invoke-WebRequest -Uri "https://dist.nuget.org/win-x86-commandline/latest/nuget.exe" -OutFile $nuget
    }
}

# ============================================================================
# BUILD
# ============================================================================
Mark-BuildPhase "NuGet restore"
Write-Host ""
Write-Host "========================================" -ForegroundColor Cyan
Write-Host "Restoring NuGet packages..." -ForegroundColor Cyan
Write-Host "========================================" -ForegroundColor Cyan
& $nuget restore "$root\AgentRedactor.vcxproj" -PackagesDirectory "$root\packages"
if ($LASTEXITCODE -ne 0) { throw "NuGet restore failed" }
Mark-BuildPhase "GUI compile"

Write-Host ""
Write-Host "========================================" -ForegroundColor Cyan
Write-Host "Building AgentRedactor (Release|$Platform)..." -ForegroundColor Cyan
Write-Host "========================================" -ForegroundColor Cyan
$msbuildArgs = @(
    "$root\AgentRedactor.vcxproj",
    "-p:Configuration=Release",
    "-p:Platform=$Platform",
    "-p:RestorePackages=false",
    # Version identity for BOTH channels (AR_VERSION_STRING / VERSIONINFO):
    # `agentredactor status` then reports the real version, and the exe's
    # file version identifies which build is installed.
    "-p:AppVersion=$Version"
)
# 4-part comma form for the VERSIONINFO resource (AR_VERSION_QUAD); the rc
# preprocessor cannot split strings, so the quad is computed here. Embedded
# quotes: without them PowerShell's native-argument passing splits the
# comma-separated value into separate msbuild arguments (MSB1006).
$versionCore = ($Version -split '[-+]')[0]
$appVersionQuad = ($versionCore -replace '\.', ',') + ',0'
$msbuildArgs += "-p:AppVersionQuad=`"$appVersionQuad`""
if ($Platform -eq "ARM64") {
    # The default HostX86\arm64 cross-compiler is a 32-bit process and runs
    # out of address space on the WinUI-sized PCH (C3859/C1076); force the
    # 64-bit host tools (engine build further down gets the same flag).
    $msbuildArgs += "-p:PreferredToolArchitecture=x64"
}
if ($SelfRelease) {
    # Stamps AGENTREDACTOR_SELFRELEASE (update manager + Velo lifecycle)
    $msbuildArgs += "-p:SelfRelease=true"
}
# Multi-core compile: the vcxproj leaves MultiProcessorCompilation off, so
# without these MSBuild compiles roughly one file at a time. -m parallelizes
# the build nodes and the property adds cl /MP (per-project file parallelism).
# x64 target ONLY: /MP-compiled ARM64 binaries deterministically hang the
# support report's synchronous submission in the ARM64 GUI suite (reproduced
# 3x after PR #97 introduced /m; the pre-/MP ARM64 build passes). Bisected on
# fix/arm64-revert-mp: same sources without /m -> arm64 GUI green.
if ($Platform -ne "ARM64") {
    $msbuildArgs += "-m"
    $msbuildArgs += "-p:MultiProcessorCompilation=true"
}
& $msbuild @msbuildArgs
if ($LASTEXITCODE -ne 0) { throw "Build failed" }
Mark-BuildPhase "Engine compile"

# --- Build the engine (headless proxy process, no NuGet) ---------------------
Write-Host ""
Write-Host "========================================" -ForegroundColor Cyan
Write-Host "Building AgentRedactorEngine (Release|$Platform)..." -ForegroundColor Cyan
Write-Host "========================================" -ForegroundColor Cyan
$engineBuildArgs = @(
    "$root\AgentRedactorEngine.vcxproj",
    "-p:Configuration=Release",
    "-p:Platform=$Platform",
    "-p:AppVersion=$Version"
)
if ($Platform -eq "ARM64") {
    # See the GUI build above: force 64-bit host tools for ARM64.
    $engineBuildArgs += "-p:PreferredToolArchitecture=x64"
}
if ($SelfRelease) {
    $engineBuildArgs += "-p:SelfRelease=true"
}
if ($Platform -ne "ARM64") {
    $engineBuildArgs += "-m"
    $engineBuildArgs += "-p:MultiProcessorCompilation=true"
}
& $msbuild @engineBuildArgs
if ($LASTEXITCODE -ne 0) { throw "Engine build failed" }
Mark-BuildPhase "Notices and model staging"
Copy-Item "$root\..\third_party\hf_tokenizer\LICENSE.tokenizers" "$outDir\LICENSE.tokenizers.txt" -Force

$vcpkgRoot = if ($env:VCPKG_ROOT) { $env:VCPKG_ROOT } else { [IO.Path]::GetFullPath("$root\..\..\vcpkg") }
$vcpkgTriplet = if ($Platform -eq "ARM64") { "arm64-windows" } else { "x64-windows" }
$noticeArgs = @(
    "$root\..\scripts\package_third_party_notices.py",
    "--platform", "windows",
    "--output", "$outDir\THIRD_PARTY_NOTICES.txt",
    "--onnxruntime-root", "$vcpkgRoot\installed\$vcpkgTriplet",
    "--packages-dir", "$root\packages"
)
if ($SelfRelease) { $noticeArgs += "--selfrelease" }
& python @noticeArgs
if ($LASTEXITCODE -ne 0) { throw "Third-party notice generation failed" }

# ============================================================================
# VERIFY FRESH OUTPUTS
# ============================================================================
# Guard against a stale incremental build: MSBuild skips TUs whose source
# timestamps are older than the outputs (e.g. after a git checkout that
# restores old mtimes), which would silently package yesterday's code. The
# produced exes must be newer than every source file.
$newestSource = Get-ChildItem -Path "$root", "$root\..\core" -Recurse -File -ErrorAction SilentlyContinue |
    Where-Object { $_.FullName -notmatch '\\(build|packages|\.git|\.vs)\\' -and $_.Extension -in @('.cpp', '.h', '.hpp', '.idl', '.xaml', '.vcxproj', '.resw', '.rc', '.txt', '.manifest') } |
    Sort-Object LastWriteTime -Descending | Select-Object -First 1
foreach ($c in @(
        @{ Path = "$outDir\AgentRedactorUI.exe"; Label = "GUI" },
        @{ Path = "$outDir\agentredactor.exe"; Label = "engine" })) {
    if (-not (Test-Path $c.Path)) { throw "Build did not produce $($c.Label): $($c.Path)" }
    $exeTime = (Get-Item $c.Path).LastWriteTime
    if ($newestSource -and $exeTime -lt $newestSource.LastWriteTime) {
        throw "STALE $($c.Label) build: $($c.Path) ($exeTime) is older than source $($newestSource.FullName) ($($newestSource.LastWriteTime)). Rerun with -Clean."
    }
    Write-Host "$($c.Label) built fresh: $($c.Path) @ $exeTime" -ForegroundColor Green
}

# Copy models and resources
if (Test-Path "$root\models") {
    Write-Host "Copying model files..." -ForegroundColor Cyan
    if (-not (Test-Path "$outDir\models")) {
        New-Item -ItemType Directory -Force -Path "$outDir\models" | Out-Null
    }
    if ($SelfRelease) {
        # The 1.6 GB weight file (model_quantized.onnx_data) is NOT shipped in
        # the self-release installer; the app downloads it on first run from
        # the Cloudflare R2 endpoint (see src/model_downloader.cpp). The tiny
        # model graph (.onnx) and the companion files still ship.
        robocopy "$root\models" "$outDir\models" /E /XF *.onnx_data /R:3 /W:1 | Out-Null
        # robocopy /E does not purge: remove weight files left behind by
        # earlier non-SelfRelease (MSIX) builds of the same output folder,
        # which would otherwise bloat the installer to ~1.8 GB.
        Remove-Item "$outDir\models\*.onnx_data", "$outDir\models\onnx\*.onnx_data" -Force -ErrorAction SilentlyContinue
    } else {
        robocopy "$root\models" "$outDir\models" /E /R:3 /W:1 | Out-Null
    }
}

$icoFiles = @("app.ico", "fox_grey.ico", "fox_warning.ico")
foreach ($ico in $icoFiles) {
    if (Test-Path "$root\resources\$ico") {
        Copy-Item "$root\resources\$ico" "$outDir\$ico" -Force
    }
}

# ============================================================================
# GENERATE RESOURCES.PRI
# ============================================================================
Write-Host ""
Mark-BuildPhase "Resource generation"
Write-Host "========================================" -ForegroundColor Cyan
Write-Host "Generating resources.pri..." -ForegroundColor Cyan
Write-Host "========================================" -ForegroundColor Cyan

# Mirror Strings folder to output so renamed/removed locales don't linger
# (MSBuild Content copy may be skipped in BuildTools)
Write-Host "Copying Strings to output..." -ForegroundColor DarkGray
New-Item -ItemType Directory -Force -Path "$outDir\Strings" | Out-Null
robocopy "$root\Strings" "$outDir\Strings" /MIR /R:3 /W:1 | Out-Null

$priStage = "$outDir\pri_staging"
if (Test-Path $priStage) { Remove-Item -Recurse -Force $priStage }
New-Item -ItemType Directory -Force -Path "$priStage\Strings" | Out-Null
robocopy "$outDir\Strings" "$priStage\Strings" /E /R:3 /W:1 | Out-Null
Copy-Item "$root\Package.appxmanifest" "$priStage\AppxManifest.xml" -Force

$priConfig = "$priStage\priconfig.xml"
$langs = @('en','de','es','fr','pt','it','da','nl','sv','lb','nb','fi','ru','hr','el','sl','sr-Latn','uk','sq','lv','hy','cs','et','sk','bg','ka','hu','pl','ro','lt','is','zh-CN','zh-TW','ja','ko','mt','hi','ta','vi','sw','af','he','id','fil','ig-NG','th','tr','ur','ar','ms','az-Latn','kk','ha-Latn')
& $makepri createconfig /cf $priConfig /dq ($langs -join '_') /pv 10.0.0 /o
if ($LASTEXITCODE -ne 0) { throw "makepri createconfig failed" }

& $makepri new /pr $priStage /cf $priConfig /of "$outDir\resources.pri" /o
if ($LASTEXITCODE -ne 0) { throw "makepri new failed" }

Write-Host "Generated resources.pri" -ForegroundColor Green

# Remove temporary staging directory and any dumped PRI XML files not needed in the installer/package
Remove-Item -Path $priStage -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item -Path "$outDir\resources.pri.xml" -Force -ErrorAction SilentlyContinue
Remove-Item -Path "$outDir\resources.language-*.pri.xml" -Force -ErrorAction SilentlyContinue
Mark-BuildPhase "Packaging"

# ============================================================================
# MSIX (Store channel only)
# ============================================================================
if ($SelfRelease) {
    # ========================================================================
    # VELOPACK PACK (self-release channel)
    # ========================================================================
    Write-Host ""
    Write-Host "========================================" -ForegroundColor Cyan
    Write-Host "Packing Velopack release v$Version..." -ForegroundColor Cyan
    Write-Host "========================================" -ForegroundColor Cyan

    # vpk resolution: PATH first, then the dotnet global-tools shim dir.
    # `dotnet tool install -g vpk` drops vpk.exe in ~/.dotnet/tools, which is
    # NOT on PATH in shells started before the install — so check the shim
    # path directly both before installing (a previous shell may have
    # installed it) and after, instead of relying on PATH alone.
    $dotnetToolsVpk = "$env:USERPROFILE\.dotnet\tools\vpk.exe"
    $vpkCmd = Get-Command vpk -ErrorAction SilentlyContinue
    $vpk = if ($vpkCmd) { $vpkCmd.Source } elseif (Test-Path $dotnetToolsVpk) { $dotnetToolsVpk } else { $null }
    if (-not $vpk) {
        Write-Host "vpk (Velopack CLI) not found; installing via dotnet tool..." -ForegroundColor Yellow
        & dotnet tool install -g vpk
        if ($LASTEXITCODE -ne 0) { throw "Failed to install vpk (is the .NET SDK installed?)" }
        $vpkCmd = Get-Command vpk -ErrorAction SilentlyContinue
        $vpk = if ($vpkCmd) { $vpkCmd.Source } elseif (Test-Path $dotnetToolsVpk) { $dotnetToolsVpk } else { $null }
        if (-not $vpk) { throw "vpk is still missing after install (expected at $dotnetToolsVpk)" }
    }
    Write-Host "Found vpk: $vpk" -ForegroundColor Green

    # Channel/runtime per arch (vpk pack -r/-c, vpk 1.2.0): x64 keeps the
    # original 'win' channel (feed URLs already deployed), ARM64 gets its own
    # 'win-arm64' channel. ARM64 packs into a SEPARATE output folder —
    # two channels in one folder would mix their releases.<channel>.json feeds.
    $rid = if ($Platform -eq "ARM64") { "win-arm64" } else { "win-x64" }
    $channel = if ($Platform -eq "ARM64") { "win-arm64" } else { "win" }
    $velopackOut = if ($Platform -eq "ARM64") { "$buildDir\velopack-arm64" } else { "$buildDir\velopack" }
    # -s: language-neutral splash shown by Setup.exe during install (fox logo
    # on dark background, no text — Velopack's own Setup UI text is English).
    & $vpk pack -u AgentRedactor -v $Version -p $outDir -e AgentRedactorUI.exe `
        -r $rid -c $channel `
        --packTitle "Agent Redactor" -i "$root\resources\app.ico" `
        -s "$root\resources\splash.png" -o $velopackOut
    if ($LASTEXITCODE -ne 0) { throw "vpk pack failed" }

    Write-Host ""
    Write-Host "========================================" -ForegroundColor Green
    Write-Host "Self-release build complete!" -ForegroundColor Green
    Write-Host "EXE output: $outDir\AgentRedactorUI.exe" -ForegroundColor Green
    Write-Host "Velopack output: $velopackOut" -ForegroundColor Green
    Write-Host "========================================" -ForegroundColor Green
    Mark-BuildPhase "Complete"
    return
}

Write-Host ""
Write-Host "========================================" -ForegroundColor Cyan
Write-Host "Creating MSIX package..." -ForegroundColor Cyan
Write-Host "========================================" -ForegroundColor Cyan

$msixStage = "$buildDir\msix_stage_$archLower"
if (Test-Path $msixStage) { Remove-Item -Recurse -Force $msixStage }
New-Item -ItemType Directory -Force -Path $msixStage | Out-Null

# Copy build output
robocopy $outDir $msixStage /E /R:3 /W:1 | Out-Null

# Never ship stale runtime logs inside the package (a packaged debug.log in the
# read-only install folder crashes wWinMain on startup)
Remove-Item "$msixStage\debug.log", "$msixStage\startup_debug.log" -Force -ErrorAction SilentlyContinue

# Copy manifest and assets
# Replace x-generate with actual languages because MakeAppx.exe does not expand it.
# Also stamp the package architecture for this build (source manifest stays x64).
$manifestXml = [xml](Get-Content "$root\Package.appxmanifest")
$ns = $manifestXml.Package.NamespaceURI
$manifestXml.Package.Identity.SetAttribute('ProcessorArchitecture', $archLower)
# Stamp the package version from version.txt — the single version source of
# truth for BOTH channels (Store MSIX and Velopack self-release). The Store
# requires a 4-part version, so a 3-part version.txt gets ".0" appended. The
# hardcoded Identity Version in Package.appxmanifest is only a fallback for
# builds where version.txt is absent (e.g. a Visual Studio build).
$versionFile = "$root\version.txt"
if (Test-Path $versionFile) {
    $msixVersion = (Get-Content $versionFile -Raw).Trim()
    if ($msixVersion -match '^\d+\.\d+\.\d+$') {
        $msixVersion = "$msixVersion.0"
    }
    if ($msixVersion -match '^\d+\.\d+\.\d+\.\d+$') {
        $manifestXml.Package.Identity.SetAttribute('Version', $msixVersion)
        Write-Host "MSIX package version from version.txt: $msixVersion" -ForegroundColor Cyan
    } else {
        Write-Warning "version.txt contains '$msixVersion' (expected x.y.z); keeping the manifest's Identity Version."
    }
    # Sideload installs of the SAME version are rejected by Add-AppxPackage,
    # so the running app would silently stay on the previous build. Warn so a
    # "same version" build cannot masquerade as a fresh install.
    $installed = Get-AppxPackage -Name "NegativeStarInnovators.AgentRedactor" -ErrorAction SilentlyContinue
    if ($installed -and $installed.Version -eq $msixVersion) {
        # NOTE: keep this string ASCII-only. The file is UTF-8 without BOM,
        # which PowerShell 5.1 reads as ANSI; a non-ASCII char here (e.g. an
        # em-dash) decodes to a curly quote byte and terminates the string.
        Write-Warning "Version $msixVersion is already installed - sideloading this MSIX will be REJECTED and the old build stays active. Bump version.txt before installing."
    }
}
$resourcesNode = $manifestXml.Package.Resources
$resourcesNode.RemoveAll()
foreach ($lang in $langs) {
    $resource = $manifestXml.CreateElement('Resource', $ns)
    $resource.SetAttribute('Language', $lang)
    $resourcesNode.AppendChild($resource) | Out-Null
}
$manifestXml.Save("$msixStage\AppxManifest.xml")

if (Test-Path "$root\resources\assets") {
    if (-not (Test-Path "$msixStage\resources\assets")) {
        New-Item -ItemType Directory -Force -Path "$msixStage\resources\assets" | Out-Null
    }
    robocopy "$root\resources\assets" "$msixStage\resources\assets" /E /R:3 /W:1 | Out-Null
}

$msixPath = "$buildDir\AgentRedactor-$archLower.msix"
if (-not (Test-Path "$msixStage\resources.pri")) {
    Write-Warning "resources.pri not found in MSIX stage. Localization may not work."
}
& $makeappx pack /d $msixStage /p $msixPath /o
if ($LASTEXITCODE -ne 0) { throw "MakeAppx failed" }
Write-Host "MSIX created: $msixPath" -ForegroundColor Green

# ============================================================================
# DONE
# ============================================================================
Write-Host ""
Write-Host "========================================" -ForegroundColor Green
Write-Host "Build complete!" -ForegroundColor Green
Write-Host "EXE output: $outDir\AgentRedactorUI.exe" -ForegroundColor Green
Write-Host "MSIX output: $msixPath" -ForegroundColor Green
Write-Host "========================================" -ForegroundColor Green
Mark-BuildPhase "Complete"
