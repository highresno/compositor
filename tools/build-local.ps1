# Builds the app on this PC and starts it. The first run sets everything up (a few minutes to a quarter of an hour);
# after that only what changed is compiled again, usually in seconds. Started by bygg.bat in the repository's root.
#
#   bygg.bat                         the branch you're on, updated from GitHub
#   bygg.bat claude/some-branch      that branch (an AI pull request's branch, for example)
#   bygg.bat -Clean                  set the build up again from scratch
#   bygg.bat -NoRun                  build only
#   bygg.bat -NoPull                 don't fetch anything from GitHub
#   bygg.bat -Config debug           a debug build (slower app, with the Direct3D debug layer)
param(
    [Parameter(Position = 0)][string]$Branch,
    [switch]$Clean,
    [switch]$NoRun,
    [switch]$NoPull,
    [ValidateSet('release', 'debug')][string]$Config = 'release'
)

$ErrorActionPreference = 'Stop'
$QtVersion = '6.8.3'
$QtModules = @('qtshadertools', 'qtimageformats', 'qtpdf', 'qtmultimedia')
$OnnxVersion = '1.20.1'

$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
$deps = Join-Path $root '.deps'
$buildDir = Join-Path $root "build\$Config"

function Step($text) { Write-Host "`n== $text" -ForegroundColor Cyan }
function Fail($text) { Write-Host "`n$text" -ForegroundColor Red; exit 1 }

# --- The code: the branch asked for, up to date with GitHub ---------------------------------------------------------
if (-not $NoPull -and (Get-Command git -ErrorAction SilentlyContinue) -and (Test-Path (Join-Path $root '.git'))) {
    $dirty = git status --porcelain --untracked-files=no
    if ($dirty) {
        Write-Host 'You have changes that are not committed, so nothing is fetched from GitHub.' -ForegroundColor Yellow
    } else {
        if ($Branch) {
            Step "Fetching $Branch"
            git fetch origin $Branch
            if ($LASTEXITCODE -ne 0) { Fail "The branch $Branch wasn't found on GitHub." }
            git checkout $Branch
            if ($LASTEXITCODE -ne 0) { Fail "Could not switch to $Branch." }
            git pull --ff-only origin $Branch
            if ($LASTEXITCODE -ne 0) { Write-Host 'Could not update; building what is here.' -ForegroundColor Yellow }
        } else {
            Step "Updating $(git rev-parse --abbrev-ref HEAD)"
            git pull --ff-only
            if ($LASTEXITCODE -ne 0) { Write-Host 'Could not update; building what is here.' -ForegroundColor Yellow }
        }
    }
}

# --- Visual Studio's compiler, CMake and Ninja -------------------------------------------------------------------------
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = if (Test-Path $vswhere) {
        & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    }
    if (-not $vs) {
        Fail @'
Visual Studio's C++ compiler is missing. Install it (free) with this command in PowerShell, then run bygg.bat again:

  winget install Microsoft.VisualStudio.2022.BuildTools --override "--passive --wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
'@
    }
    Step 'Setting up Visual Studio'
    $vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
    cmd /c "`"$vcvars`" >nul && set" | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') { Set-Item "env:$($Matches[1])" $Matches[2] }
    }
}
foreach ($tool in 'cmake', 'ninja') {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
        Fail "$tool is missing. In the Visual Studio Installer, add 'C++ CMake tools for Windows' to the C++ workload."
    }
}

# --- Qt ---------------------------------------------------------------------------------------------------------------
function Find-Qt {
    $candidates = @()
    if ($env:PE_QT_DIR) { $candidates += $env:PE_QT_DIR }
    $candidates += Join-Path $deps "Qt\$QtVersion\msvc2022_64"
    $candidates += "C:\Qt\$QtVersion\msvc2022_64"
    if (Test-Path 'C:\Qt') {
        $candidates += Get-ChildItem 'C:\Qt' -Directory -Filter '6.*' | Sort-Object { try { [version]$_.Name } catch { [version]'0.0' } } -Descending |
            ForEach-Object { Join-Path $_.FullName 'msvc2022_64' }
    }
    $candidates | Where-Object { Test-Path (Join-Path $_ 'lib\cmake\Qt6\Qt6Config.cmake') } | Select-Object -First 1
}
$qt = Find-Qt
if (-not $qt) {
    $python = Get-Command py, python -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $python) {
        Fail @"
Qt $QtVersion wasn't found. Either install Python (winget install Python.Python.3.12) and run bygg.bat again, and it
installs Qt by itself, or install Qt $QtVersion for 'MSVC 2022 64-bit' with the Qt installer (with Qt Shader Tools,
Qt Image Formats, Qt PDF and Qt Multimedia) and set PE_QT_DIR to its msvc2022_64 folder.
"@
    }
    Step "Installing Qt $QtVersion (once, a few minutes)"
    & $python.Source -m pip install --user --quiet --upgrade aqtinstall
    & $python.Source -m aqt install-qt windows desktop $QtVersion win64_msvc2022_64 -m @QtModules -O (Join-Path $deps 'Qt')
    if ($LASTEXITCODE -ne 0) { Fail 'Qt could not be installed.' }
    $qt = Find-Qt
    if (-not $qt) { Fail 'Qt was installed, but not where it was expected.' }
}
Write-Host "Qt: $qt"

# --- ONNX Runtime (the AI models) -------------------------------------------------------------------------------------
$onnx = Join-Path $deps "onnxruntime-$OnnxVersion"
if (-not (Test-Path (Join-Path $onnx 'build\native\include'))) {
    Step 'Fetching ONNX Runtime (once)'
    New-Item -ItemType Directory -Force $deps | Out-Null
    $zip = Join-Path $deps 'onnxruntime.zip'
    Invoke-WebRequest "https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime/$OnnxVersion/microsoft.ml.onnxruntime.$OnnxVersion.nupkg" -OutFile $zip
    Expand-Archive $zip -DestinationPath $onnx -Force
    Remove-Item $zip
}

# --- Configure (first time only; later builds notice changes to CMakeLists.txt by themselves) -------------------------
if ($Clean -and (Test-Path $buildDir)) {
    Step 'Removing the old build'
    Remove-Item -Recurse -Force $buildDir
}
if (-not (Test-Path (Join-Path $buildDir 'build.ninja'))) {
    Step 'Setting up the build (first time)'
    $extra = @()
    if (Get-Command sccache -ErrorAction SilentlyContinue) {
        $extra += '-DCMAKE_C_COMPILER_LAUNCHER=sccache', '-DCMAKE_CXX_COMPILER_LAUNCHER=sccache'
    }
    cmake --preset "windows-$Config" "-DCMAKE_PREFIX_PATH=$qt" "-DPE_ONNXRUNTIME_DIR=$onnx" @extra
    if ($LASTEXITCODE -ne 0) { Fail 'Setting up the build failed (see above).' }
}

# --- Build ------------------------------------------------------------------------------------------------------------
Step 'Building'
$watch = [Diagnostics.Stopwatch]::StartNew()
cmake --build $buildDir --target PhotoEditor photoeditor-mcp
if ($LASTEXITCODE -ne 0) { Fail 'The build failed (see above).' }
Write-Host ("Built in {0:N0} s" -f $watch.Elapsed.TotalSeconds) -ForegroundColor Green

# --- Start ------------------------------------------------------------------------------------------------------------
if (-not $NoRun) {
    $env:PATH = "$qt\bin;$env:PATH"
    $env:QT_PLUGIN_PATH = "$qt\plugins"
    Start-Process (Join-Path $buildDir 'PhotoEditor.exe')
}
