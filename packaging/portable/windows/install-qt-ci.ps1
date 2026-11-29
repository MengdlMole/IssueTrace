[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$InstallRoot,
    [Parameter(Mandatory = $true)][string]$Version
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$lockPath = Join-Path $PSScriptRoot '../../dependency-lock.windows-x86_64.json'
$lock = Get-Content -LiteralPath $lockPath -Raw | ConvertFrom-Json -AsHashtable
$archives = @($lock.components | Where-Object { $_.Contains('binary_url') })
if ($archives.Count -ne 4 -or @($archives | Where-Object { $_.version -ne $Version }).Count -ne 0) {
    throw "Windows Qt lock does not match $Version or the four required modules."
}

$sevenZip = Get-Command 7z.exe -ErrorAction SilentlyContinue
$extractor = if ($sevenZip) { $sevenZip.Source } else { Join-Path $env:ProgramFiles '7-Zip/7z.exe' }
if (-not (Test-Path -LiteralPath $extractor -PathType Leaf)) { throw '7-Zip is required.' }

$downloadRoot = Join-Path $InstallRoot 'archives'
$qtRoot = Join-Path $InstallRoot "$Version/mingw_64"
New-Item -ItemType Directory -Path $downloadRoot, $qtRoot -Force | Out-Null
foreach ($module in $archives) {
    $uri = [Uri]$module.binary_url
    $archive = Join-Path $downloadRoot ($uri.Segments[-1])
    Invoke-WebRequest -Uri $uri -OutFile $archive -MaximumRetryCount 3
    $actual = (Get-FileHash -LiteralPath $archive -Algorithm SHA1).Hash
    if ($actual -ne $module.binary_sha1) { throw "Qt archive checksum mismatch: $($module.name)" }
    & $extractor x -y "-o$qtRoot" $archive
    if ($LASTEXITCODE -ne 0) { throw "Cannot extract Qt archive: $($module.name)" }
}

$qtBin = Join-Path $qtRoot 'bin'
Set-Content -LiteralPath (Join-Path $qtBin 'qt.conf') -Encoding ascii -Value @('[Paths]', 'Prefix = ..')
if (-not (Test-Path -LiteralPath (Join-Path $qtRoot 'lib/cmake/Qt6/Qt6Config.cmake') -PathType Leaf)) {
    throw "The selected archives did not build the expected Qt SDK at $qtRoot."
}
