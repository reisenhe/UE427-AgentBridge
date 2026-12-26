param(
    [string]$TargetSkillsRoot = (Join-Path $env:USERPROFILE ".gemini\config\skills"),
    [switch]$Uninstall
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
$SourceSkillsRoot = Join-Path $RepoRoot "skills"

if (-not (Test-Path $SourceSkillsRoot)) {
    throw "Source skills directory not found: $SourceSkillsRoot"
}

$SkillDirs = Get-ChildItem -Path $SourceSkillsRoot -Directory
if (-not $Uninstall -and -not (Test-Path $TargetSkillsRoot)) {
    New-Item -ItemType Directory -Path $TargetSkillsRoot -Force | Out-Null
}

foreach ($Skill in $SkillDirs) {
    $Dest = Join-Path $TargetSkillsRoot $Skill.Name
    if ($Uninstall) {
        if (Test-Path $Dest) {
            cmd /c rmdir "$Dest"
            if ($LASTEXITCODE -ne 0) {
                throw "Failed to remove skill junction: $Dest"
            }
            Write-Host "Removed skill link: $Dest"
        } else {
            Write-Host "Not installed: $Dest"
        }
        continue
    }

    if (Test-Path $Dest) {
        $item = Get-Item $Dest -Force
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
            Write-Host "Already linked: $Dest -> $($Skill.FullName)"
            continue
        }
        throw "Target path already exists and is not a junction: $Dest"
    }

    cmd /c mklink /J "$Dest" "$($Skill.FullName)" | Out-Null
    if ($LASTEXITCODE -ne 0) {
        throw "Failed to create directory junction: $Dest -> $($Skill.FullName)"
    }
    Write-Host "Linked skill: $Dest -> $($Skill.FullName)"
}
