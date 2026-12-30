param(
    [ValidateSet('Debug', 'MinSizeRel')]
    [string]$Configuration = 'MinSizeRel'
)

$ErrorActionPreference = 'Stop'
$cmakeExecutable = 'M:\apps\cmake\bin\cmake.exe'
$msbuildExecutable = 'L:\VS\MSBuild\Current\Bin\amd64\MSBuild.exe'
$buildDirectory = Join-Path $PSScriptRoot 'vs'

& $cmakeExecutable -S $PSScriptRoot -B $buildDirectory -G 'Visual Studio 17 2022' -A x64 '-DCMAKE_GENERATOR_INSTANCE=L:/VS'
if ($LASTEXITCODE -ne 0) { throw 'CMake configuration failed.' }

& $msbuildExecutable (Join-Path $buildDirectory 'AyuAuroraShowcase.sln') /t:Build "/p:Configuration=$Configuration" /p:Platform=x64 /m:2 /nr:false /v:minimal
if ($LASTEXITCODE -ne 0) { throw 'Showcase build failed.' }

Write-Host (Join-Path $PSScriptRoot "bin\$Configuration\AyuAuroraShowcase.dll")
