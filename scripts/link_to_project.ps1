param(
    [Parameter(Mandatory = $true)]
    [string]$ProjectDir
)

$ErrorActionPreference = "Stop"

$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$PluginSource = Join-Path $RepoRoot "Plugin"
$ResolvedProject = (Resolve-Path $ProjectDir).Path
$PluginsDir = Join-Path $ResolvedProject "Plugins"
$LinkPath = Join-Path $PluginsDir "UE427AgentBridge"

if (-not (Test-Path (Join-Path $PluginSource "UE427AgentBridge.uplugin"))) {
    throw "Plugin source not found at: $PluginSource"
}

New-Item -ItemType Directory -Force -Path $PluginsDir | Out-Null

if (Test-Path $LinkPath) {
    $item = Get-Item $LinkPath -Force
    if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        Write-Host "Junction already exists: $LinkPath -> $($item.Target)"
    } else {
        throw "Path already exists and is not a junction: $LinkPath"
    }
} else {
    New-Item -ItemType Junction -Path $LinkPath -Target $PluginSource | Out-Null
    Write-Host "Created junction: $LinkPath -> $PluginSource"
}

# Add local git exclude so target repository stays 100% clean without modifying .gitignore
$GitExclude = Join-Path $ResolvedProject ".git\info\exclude"
if (Test-Path $GitExclude) {
    $entry = "/Plugins/UE427AgentBridge"
    $content = Get-Content $GitExclude -Raw -ErrorAction SilentlyContinue
    if ($null -eq $content -or ($content -notmatch [regex]::Escape($entry))) {
        Add-Content -Path $GitExclude -Value "`n# Local UE427-AgentBridge junction (untracked)`n$entry"
        Write-Host "Added $entry to $GitExclude"
    } else {
        Write-Host "$entry already present in $GitExclude"
    }
}

Write-Host "Done. Next: rebuild Editor target or open the UE 4.27 project."
