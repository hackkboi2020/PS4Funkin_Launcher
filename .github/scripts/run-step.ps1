# Runs one of the project's PowerShell scripts, keeps its full output in logs\<name>.log,
# and when it fails puts the last lines of the output into the run's error banner and
# summary, so the cause is visible without opening the raw log.
#
# Usage: run-step.ps1 <name> <script> [-Param value ...] [-Switch ...]
# Extra arguments are passed on to the script by name.

$Name = $args[0]
$Script = $args[1]
$Rest = @()
if ($args.Count -gt 2) { $Rest = $args[2..($args.Count - 1)] }

$LogDir = Join-Path $env:GITHUB_WORKSPACE "logs"
New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
$Log = Join-Path $LogDir "$Name.log"

# Turn "-Msys C:\msys64 -Gnm" into @{ Msys = "C:\msys64"; Gnm = $true } so it can be splatted.
$named = @{}
for ($i = 0; $i -lt $Rest.Count; $i++) {
    $token = [string]$Rest[$i]
    if ($token.StartsWith("-")) {
        $key = $token.TrimStart("-")
        $hasValue = ($i + 1 -lt $Rest.Count) -and (-not ([string]$Rest[$i + 1]).StartsWith("-"))
        if ($hasValue) { $named[$key] = [string]$Rest[$i + 1]; $i++ } else { $named[$key] = $true }
    }
}

Write-Host "=== $Name : $Script $($Rest -join ' ')"
$exitCode = 0
try {
    & $Script @named *>&1 | Tee-Object -FilePath $Log | ForEach-Object { Write-Host $_ }
    if ($LASTEXITCODE -ne $null -and $LASTEXITCODE -ne 0) { $exitCode = $LASTEXITCODE }
    elseif (-not $?) { $exitCode = 1 }
} catch {
    $_ | Out-String | Tee-Object -FilePath $Log -Append | Write-Host
    $exitCode = 1
}

if ($exitCode -ne 0) {
    $tail = @(Get-Content -LiteralPath $Log -Tail 25 -ErrorAction SilentlyContinue)
    # Lines that usually name the real cause, wherever they are in the output.
    $pattern = 'Uncaught exception|Type not found|Could not find|not found|No such file|cannot open|fatal error|error:|Error:|Exception|is missing|failed'
    $causes = @(Select-String -LiteralPath $Log -Pattern $pattern -ErrorAction SilentlyContinue |
        ForEach-Object { $_.Line.Trim() } | Where-Object { $_ -notmatch 'Called from here' } | Select-Object -Unique -First 12)
    $text = "Likely cause:`n" + ($causes -join "`n") + "`n`nLast lines:`n" + ($tail -join "`n")
    if ($text.Length -gt 3500) { $text = $text.Substring(0, 3500) }
    $encoded = $text.Replace("%", "%25").Replace("`r", "").Replace("`n", "%0A")
    Write-Host "::error title=$Name failed (exit code $exitCode)::$encoded"
    if ($env:GITHUB_STEP_SUMMARY) {
        Add-Content -LiteralPath $env:GITHUB_STEP_SUMMARY -Value "### $Name failed (exit code $exitCode)`n"
        Add-Content -LiteralPath $env:GITHUB_STEP_SUMMARY -Value ('```' + "`n" + $text + "`n" + '```')
    }
    exit $exitCode
}
