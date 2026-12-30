param(
    [Parameter(Mandatory = $true)]
    [string]$PluginDirectory,
    [ValidateSet('MinSizeRel', 'Debug')]
    [string]$Configuration = 'MinSizeRel'
)

$ErrorActionPreference = 'Stop'
$dll = Join-Path $PSScriptRoot "bin\$Configuration\AyuAuroraShowcase.dll"
if (-not (Test-Path $dll)) {
    throw "DLL not found: $dll. Build it first with Build.ps1."
}
if (-not (Test-Path $PluginDirectory)) {
    New-Item -ItemType Directory -Path $PluginDirectory | Out-Null
}
$target = Join-Path $PluginDirectory 'AyuAuroraShowcase.dll'
if (Test-Path $target) {
    $backup = Join-Path (Split-Path $PluginDirectory -Parent) ("AyuAuroraShowcase.backup." + (Get-Date -Format 'yyyyMMdd-HHmmss') + ".dll")
    Move-Item $target $backup
    Write-Host "Previous DLL backed up to $backup"
}
Copy-Item $dll $target
Write-Host "Installed $target. Close the client before replacing a DLL it has loaded."
