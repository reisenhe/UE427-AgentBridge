param(
    [Parameter(Mandatory = $true)]
    [string]$ProjectDir
)

$ErrorActionPreference = "Stop"

$ResolvedProject = (Resolve-Path $ProjectDir).Path
$LinkPath = Join-Path $ResolvedProject "Plugins\UE427AgentBridge"

if (Test-Path $LinkPath) {
    $item = Get-Item $LinkPath -Force
    if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        cmd /c rmdir "`"$LinkPath`""
        Write-Host "Removed junction: $LinkPath"
    } else {
        throw "Refusing to remove non-junction directory: $LinkPath"
    }
} else {
    Write-Host "No junction found at: $LinkPath"
}
