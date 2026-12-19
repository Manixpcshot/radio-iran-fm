param(
    [Parameter(Mandatory)] [string] $CompilerBin,
    [string] $PluginPath,
    [string] $OutputDirectory = (Join-Path $PSScriptRoot '../dist'),
    [switch] $Test
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$versionLine = Select-String -LiteralPath (Join-Path $root 'Cargo.toml') -Pattern '^version = "(\d+\.\d+\.\d+)"$' | Select-Object -First 1
if (-not $versionLine) { throw 'Could not read the package version.' }
$version = $versionLine.Matches[0].Groups[1].Value
$compilerBin = (Resolve-Path -LiteralPath $CompilerBin).Path
$cc = Join-Path $compilerBin 'x86_64-w64-mingw32-clang.exe'
$windres = Join-Path $compilerBin 'x86_64-w64-mingw32-windres.exe'
if (-not (Test-Path -LiteralPath $cc)) { $cc = Join-Path $compilerBin 'gcc.exe' }
if (-not (Test-Path -LiteralPath $windres)) { $windres = Join-Path $compilerBin 'windres.exe' }
if (!(Test-Path -LiteralPath $cc) -or !(Test-Path -LiteralPath $windres)) {
    throw 'Expected an x64 Windows LLVM-MinGW or w64devkit bin directory.'
}
if (-not $PluginPath) {
    cargo build --locked --release --manifest-path (Join-Path $root 'Cargo.toml')
    if ($LASTEXITCODE) { throw 'Radio plugin build failed.' }
    $PluginPath = Join-Path $root 'target/release/radio_iran_fm.dll'
}
$plugin = (Resolve-Path -LiteralPath $PluginPath).Path
$output = (New-Item -ItemType Directory -Force $OutputDirectory).FullName
$work = (New-Item -ItemType Directory -Force (Join-Path $root 'target/setup')).FullName
Copy-Item -LiteralPath $plugin -Destination (Join-Path $work 'payload.asi') -Force
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'setup.rc') -Destination $work -Force
Add-Type -AssemblyName System.Drawing
$image = [Drawing.Image]::FromFile((Join-Path $PSScriptRoot 'backdrop.jpg'))
try {
    $image.Save((Join-Path $work 'backdrop.bmp'), [Drawing.Imaging.ImageFormat]::Bmp)
} finally {
    $image.Dispose()
}
Push-Location $work
$originalPath = $env:PATH
try {
    $env:PATH = "$compilerBin;$originalPath"
    & $windres -i setup.rc -o setup-resource.o -O coff
    if ($LASTEXITCODE) { throw 'Installer resource compilation failed.' }
    $flags = @('-std=c17', '-DUNICODE', '-D_UNICODE', '-D_WIN32_WINNT=0x0601', '-municode', '-Wall', '-Wextra', '-O2')
    $libs = @('-lgdi32', '-luser32', '-lshell32', '-lole32', '-lcomdlg32', '-lcrypt32')
    $setup = Join-Path $output "Radio-Iran-FM-Setup-$version.exe"
    & $cc @flags -mwindows (Join-Path $PSScriptRoot 'setup.c') setup-resource.o @libs -o $setup
    if ($LASTEXITCODE) { throw 'Installer compilation failed.' }
    if ($Test) {
        & $cc @flags (Join-Path $PSScriptRoot 'test_setup.c') setup-resource.o @libs -o setup-test.exe
        if ($LASTEXITCODE) { throw 'Installer test compilation failed.' }
        & .\setup-test.exe
        if ($LASTEXITCODE) { throw 'Installer tests failed.' }
    }
    Get-Item -LiteralPath $setup
} finally {
    $env:PATH = $originalPath
    Pop-Location
}
