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

function Invoke-DeskCheck([string]$Executable, [string]$Check) {
    $startInfo = [Diagnostics.ProcessStartInfo]::new()
    $startInfo.FileName = $Executable
    $startInfo.UseShellExecute = $false
    $startInfo.ArgumentList.Add($Check)
    $process = [Diagnostics.Process]::Start($startInfo)
    try {
        if (-not $process.WaitForExit(30000)) {
            $process.Kill($true)
            $process.WaitForExit()
            throw "Packaged Desk check timed out: $Check"
        }
        if ($process.ExitCode -ne 0) {
            throw "Packaged Desk check $Check failed with exit code $($process.ExitCode)."
        }
    } finally {
        $process.Dispose()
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
    $oldTestCli = $env:ISSUETRACE_TEST_CLI
    try {
        $env:ISSUETRACE_EXIT_AFTER_HEALTH = "1"
        $env:ISSUETRACE_WORKSPACE = Join-Path $TestRoot "workspace"
        if (Test-Path (Join-Path $installRoot "plugins\platforms\qoffscreen.dll")) {
            $env:QT_QPA_PLATFORM = "offscreen"
        }
        Invoke-Checked $updater --archive $Archive --install-root $installRoot `
            --executable "IssueTrace.exe" --wait-pid "4294967294"
        Remove-Item Env:ISSUETRACE_EXIT_AFTER_HEALTH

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
        $env:ISSUETRACE_WORKSPACE = Join-Path $TestRoot "scroll-workspace"
        Invoke-DeskCheck $desk '--verify-scroll-layout'
        $env:ISSUETRACE_WORKSPACE = Join-Path $TestRoot "status-workspace"
        Invoke-DeskCheck $desk '--verify-status-refresh'
        $env:ISSUETRACE_WORKSPACE = Join-Path $TestRoot "custom-reminder-workspace"
        Invoke-DeskCheck $desk '--verify-custom-reminder'
        $env:ISSUETRACE_WORKSPACE = Join-Path $TestRoot "metadata-save-workspace"
        Invoke-DeskCheck $desk '--verify-explicit-metadata-save'
        $env:ISSUETRACE_WORKSPACE = Join-Path $TestRoot "lifecycle-calendar-workspace"
        Invoke-DeskCheck $desk '--verify-lifecycle-calendar'
        $env:ISSUETRACE_WORKSPACE = Join-Path $TestRoot "material-import-workspace"
        $env:ISSUETRACE_TEST_CLI = Join-Path $installRoot "issuetrace-cli.exe"
        Invoke-DeskCheck $desk '--verify-material-import'
    } finally {
        $env:ISSUETRACE_EXIT_AFTER_HEALTH = $oldExitAfterHealth
        $env:ISSUETRACE_WORKSPACE = $oldWorkspace
        $env:QT_QPA_PLATFORM = $oldQpaPlatform
        $env:ISSUETRACE_TEST_CLI = $oldTestCli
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
