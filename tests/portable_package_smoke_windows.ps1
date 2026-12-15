[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$TestRoot,
    [Parameter(Mandatory = $true)][string]$Archive,
    [Parameter(Mandatory = $true)][string]$PackageName,
    [Parameter(Mandatory = $true)][string]$Version
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version Latest

function Invoke-Checked {
    if ($args.Count -eq 0) { throw "Invoke-Checked requires a command." }
    $command = [string]$args[0]
    $arguments = @($args | Select-Object -Skip 1)
    & $command @arguments
    if ($LASTEXITCODE -ne 0) {
        throw "Command failed with exit code ${LASTEXITCODE}: $command"
    }
}

function Remove-SmokeDirectory([string]$Path) {
    for ($attempt = 1; $attempt -le 10; $attempt++) {
        if (-not (Test-Path -LiteralPath $Path)) { return }
        try {
            Remove-Item -LiteralPath $Path -Recurse -Force
            return
        } catch {
            if ($attempt -eq 10) { throw }
            Start-Sleep -Milliseconds 250
        }
    }
}

$TestRoot = [IO.Path]::GetFullPath($TestRoot)
$Archive = [IO.Path]::GetFullPath($Archive)
if (-not (Test-Path -LiteralPath $Archive -PathType Leaf)) {
    throw "Portable archive does not exist: $Archive"
}
Remove-SmokeDirectory $TestRoot
$currentRoot = Join-Path $TestRoot "current"
New-Item -ItemType Directory -Path $currentRoot -Force | Out-Null

$verified = $false
try {
    Push-Location $currentRoot
    try { Invoke-Checked cmake.exe -E tar xf $Archive } finally { Pop-Location }
    $installRoot = Join-Path $currentRoot $PackageName
    if (-not (Test-Path -LiteralPath $installRoot)) {
        throw "Archive does not contain the expected root directory: $PackageName"
    }

    $manifest = Join-Path $installRoot "release-manifest.json"
    $content = [IO.File]::ReadAllText($manifest).Replace(
        '"version": "' + $Version + '"', '"version": "0.1.0"')
    [IO.File]::WriteAllText($manifest, $content, [Text.UTF8Encoding]::new($false))

    $updater = Join-Path $TestRoot "IssueTraceUpdater.exe"
    Copy-Item (Join-Path $installRoot "IssueTraceUpdater.exe") $updater -Force
    $oldExitAfterHealth = $env:ISSUETRACE_EXIT_AFTER_HEALTH
    $oldWorkspace = $env:ISSUETRACE_WORKSPACE
    $oldQpaPlatform = $env:QT_QPA_PLATFORM
    $workspaceCheck = Join-Path $PSScriptRoot "portable_workspace.cmake"
    $cli = Join-Path $installRoot "issuetrace-cli.exe"
    Invoke-Checked cmake.exe "-DSTEP=seed" "-DTEST_ROOT=$TestRoot" "-DCLI=$cli" -P $workspaceCheck
    try {
        $env:ISSUETRACE_EXIT_AFTER_HEALTH = "1"
        $env:ISSUETRACE_WORKSPACE = Join-Path $TestRoot "workspace"
        # Use the same required platform plugin for both launches.
        $platformPlugin = Join-Path $installRoot "plugins\platforms\qwindows.dll"
        if (-not (Test-Path -LiteralPath $platformPlugin -PathType Leaf)) {
            throw "Missing Qt platform plugin: $platformPlugin"
        }
        $env:QT_QPA_PLATFORM = "windows"
        Invoke-Checked $updater --archive $Archive --install-root $installRoot `
            --executable "IssueTrace.exe" --wait-pid "4294967294"
        Remove-Item Env:ISSUETRACE_EXIT_AFTER_HEALTH

        Invoke-Checked cmake.exe "-DROOT=$installRoot" "-DPRODUCT=Desk" -P (Join-Path $PSScriptRoot "..\packaging\check-product.cmake")
        $updatedManifest = [IO.File]::ReadAllText(
            (Join-Path $installRoot "release-manifest.json"))
        $previousManifest = [IO.File]::ReadAllText(
            (Join-Path "$installRoot.previous" "release-manifest.json"))
        if (-not $updatedManifest.Contains('"version": "' + $Version + '"')) {
            throw "Portable package did not install version $Version."
        }
        if (-not $previousManifest.Contains('"version": "0.1.0"')) {
            throw "Portable package did not retain the previous version."
        }

        $cliVersion = & (Join-Path $installRoot "issuetrace-cli.exe") --version
        if ($LASTEXITCODE -ne 0 -or $cliVersion -ne "issuetrace-cli $Version") {
            throw "Packaged CLI could not start with the expected version."
        }

        $desk = Join-Path $installRoot "IssueTrace.exe"
        Invoke-Checked cmake.exe "-DSTEP=verify" "-DTEST_ROOT=$TestRoot" "-DCLI=$cli" `
            "-DDESK=$desk" "-DVERSION=$Version" -P $workspaceCheck
    } finally {
        $env:ISSUETRACE_EXIT_AFTER_HEALTH = $oldExitAfterHealth
        $env:ISSUETRACE_WORKSPACE = $oldWorkspace
        $env:QT_QPA_PLATFORM = $oldQpaPlatform
    }
    $verified = $true
} finally {
    try {
        Remove-SmokeDirectory $TestRoot
    } catch {
        if ($verified) { throw }
        Write-Warning "Could not clean the portable smoke directory: $($_.Exception.Message)"
    }
}
