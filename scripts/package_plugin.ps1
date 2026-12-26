param(
    [string]$OutputDir = "",
    [string]$EngineRoot = ""
)

$ErrorActionPreference = "Stop"

$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$PluginDescriptor = Join-Path $RepoRoot "Plugin\UE427AgentBridge.uplugin"
if ([string]::IsNullOrWhiteSpace($OutputDir)) {
    $OutputDir = Join-Path $RepoRoot "Packaged\UE427AgentBridge"
}

if ([string]::IsNullOrWhiteSpace($EngineRoot)) {
    if ($env:UE4_27_ROOT) {
        $EngineRoot = $env:UE4_27_ROOT
    } elseif (Test-Path "C:\ProgramData\Epic\UnrealEngineLauncher\LauncherInstalled.dat") {
        $manifest = Get-Content "C:\ProgramData\Epic\UnrealEngineLauncher\LauncherInstalled.dat" -Raw | ConvertFrom-Json
        $ue427 = $manifest.InstallationList | Where-Object { $_.ArtifactId -eq "UE_4.27" -or $_.AppName -eq "UE_4.27" } | Select-Object -First 1
        if ($ue427) { $EngineRoot = $ue427.InstallLocation }
    }
}

$RunUAT = Join-Path $EngineRoot "Engine\Build\BatchFiles\RunUAT.bat"
if (-not (Test-Path $RunUAT)) {
    throw "Could not find RunUAT.bat. Specify -EngineRoot or set UE4_27_ROOT."
}

Write-Host "Packaging UE427AgentBridge -> $OutputDir"
& $RunUAT BuildPlugin -Plugin="$PluginDescriptor" -Package="$OutputDir" -TargetPlatforms=Win64 -Rocket
if ($LASTEXITCODE -ne 0) {
    throw "RunUAT BuildPlugin failed with exit code $LASTEXITCODE"
}
Write-Host "Packaged successfully: $OutputDir"
