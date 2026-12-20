<#
.SYNOPSIS
  Compiles Cinematic Intro with ClibDT, assembles the FOMOD archive and
  optionally deploys an installed copy into an MO2 mod folder.

.PARAMETER Video
  Video shipped in the archive's "Included video" option.

.PARAMETER Deploy
  MO2 mod folder to fill with an installed copy (core + video, plus the
  SkyPrompt option with -SkyPrompt). Files this script does not ship are left
  alone, except a stale SkyPrompt override when -SkyPrompt is not given.

.PARAMETER NoBuild
  Reuse the last ClibDT artifact instead of compiling.

.PARAMETER BinDir
  Folder holding an already built CinematicIntro.dll / .pdb, used instead of
  the ClibDT artifact.

.EXAMPLE
  .\package.ps1 -Deploy "E:\Mod Making Mo2\mods\Cinematic Intro" -SkyPrompt
#>
param(
	[string]$Video = 'D:\Code\backups\CinematicIntro\media\Intro.mp4',
	[string]$Deploy,
	[switch]$SkyPrompt,
	[switch]$NoBuild,
	[switch]$NoArchive,
	[string]$BinDir,
	[string]$ClibDT
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$sevenZip = 'C:\Applications\7-Zip\7z.exe'
$project = Get-Content (Join-Path $root 'clibdt-project.json') -Raw | ConvertFrom-Json
$version = $project.version

if (-not $BinDir) {
	if (-not $NoBuild) {
		if (-not $ClibDT) {
			$ClibDT = Get-ChildItem "$env:USERPROFILE\Downloads" -Directory -Filter 'ClibDT6*' |
				Sort-Object LastWriteTime -Descending |
				ForEach-Object { Join-Path $_.FullName 'ClibDT.exe' } |
				Where-Object { Test-Path $_ } |
				Select-Object -First 1
		}
		if (-not $ClibDT -or -not (Test-Path $ClibDT)) { throw 'ClibDT.exe not found (pass -ClibDT)' }
		& $ClibDT compile $project.name --target ae --release-with-debug-info
		if ($LASTEXITCODE -ne 0) { throw 'ClibDT compile failed' }
	}
	$BinDir = Join-Path $root ".clibdt\artifacts\$version\ae\releasedbg\SKSE\Plugins"
}

$dll = Join-Path $BinDir 'CinematicIntro.dll'
$pdb = Join-Path $BinDir 'CinematicIntro.pdb'
if (-not (Test-Path $dll)) { throw "Missing $dll" }
if (-not (Test-Path $Video)) { throw "Missing video $Video (pass -Video)" }

# Archive layout: fomod\, core\ (= data\ + DLL), skyprompt\, video\
$stage = Join-Path $root 'dist\stage'
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Force $stage | Out-Null
Copy-Item (Join-Path $root 'package\fomod') $stage -Recurse
Copy-Item (Join-Path $root 'data') (Join-Path $stage 'core') -Recurse
Copy-Item (Join-Path $root 'package\skyprompt') $stage -Recurse
Copy-Item $dll (Join-Path $stage 'core\SKSE\Plugins')
if (Test-Path $pdb) { Copy-Item $pdb (Join-Path $stage 'core\SKSE\Plugins') }
$videoDir = Join-Path $stage 'video\Video\CinematicIntro'
New-Item -ItemType Directory -Force $videoDir | Out-Null
Copy-Item $Video $videoDir

if (-not $NoArchive) {
	$archive = Join-Path $root "dist\CinematicIntro-$version.7z"
	if (Test-Path $archive) { Remove-Item $archive -Force }
	Push-Location $stage
	try {
		& $sevenZip a -t7z -mx=5 $archive * | Out-Null
		if ($LASTEXITCODE -ne 0) { throw '7z failed' }
	} finally {
		Pop-Location
	}
	Write-Host "Archive: $archive"
}

if ($Deploy) {
	New-Item -ItemType Directory -Force $Deploy | Out-Null
	Copy-Item (Join-Path $stage 'core\*') $Deploy -Recurse -Force
	Copy-Item (Join-Path $stage 'video\*') $Deploy -Recurse -Force
	$override = Join-Path $Deploy 'SKSE\Plugins\CinematicIntro\SkyPrompt.ini'
	if ($SkyPrompt) {
		Copy-Item (Join-Path $stage 'skyprompt\*') $Deploy -Recurse -Force
	} elseif (Test-Path $override) {
		Remove-Item $override -Force
	}
	Write-Host "Deployed to $Deploy (SkyPrompt option: $([bool]$SkyPrompt))"
}
