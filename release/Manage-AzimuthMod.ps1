# Explicit player-candidate installer; no game/runtime/addon changes.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('Install','Uninstall','Status')][string]$Action,
    [Parameter(Mandatory)][string]$GameDir,
    [ValidateSet('Direct','ReShade')][string]$ProxyMode,
    [switch]$ReplaceExistingProjectFiles
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$game=(Get-Item -LiteralPath $GameDir -ErrorAction Stop).FullName
if(!(Test-Path -LiteralPath (Join-Path $game 'azimuth.exe') -PathType Leaf)){throw 'GameDir must contain azimuth.exe'}
$backup=Join-Path $game 'azimuth-mod-backup'
$journal=Join-Path $backup 'install.json'
$dllNames=@('dxgi.dll','dxgi-dlaa.dll','azimuth_ngx.dll','azimuth_streamline_live.dll')
$iniNames=@('azimuth_controls.ini','azimuth_sr.ini','azimuth_owned_play.ini')
function Hash-OrNull([string]$Path){
    if(!(Test-Path -LiteralPath $Path)){return $null}
    $item=Get-Item -LiteralPath $Path -Force
    if($item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)){throw "Not a regular file: $Path"}
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}
function Require-Stopped {
    if(Get-Process -Name azimuth -ErrorAction SilentlyContinue){throw 'Close all Azimuth instances before installation/restoration.'}
}
function Put-File([string]$Source,[string]$Destination,[string]$Expected){
    if((Hash-OrNull $Source) -ne $Expected){throw "Source hash mismatch: $Source"}
    $tmp=Join-Path (Split-Path -Parent $Destination) ('.azimuth-stage-'+[guid]::NewGuid().ToString('N'))
    try {
        Copy-Item -LiteralPath $Source -Destination $tmp
        if((Hash-OrNull $tmp) -ne $Expected){throw "Stage hash mismatch: $Destination"}
        if(Test-Path -LiteralPath $Destination){
            $null=Hash-OrNull $Destination
            [IO.File]::Replace($tmp,$Destination,[NullString]::Value)
        }else{[IO.File]::Move($tmp,$Destination)}
        if((Hash-OrNull $Destination) -ne $Expected){throw "Installed hash mismatch: $Destination"}
    }finally{if(Test-Path -LiteralPath $tmp){Remove-Item -LiteralPath $tmp}}
}
function Save-Journal($Record){
    $Record | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $journal -Encoding UTF8
}
function Read-Journal {
    $b=Get-Item -LiteralPath $backup -Force
    if(!$b.PSIsContainer -or ($b.Attributes -band [IO.FileAttributes]::ReparsePoint)){throw 'Unsafe backup directory'}
    $null=Hash-OrNull $journal
    $r=Get-Content -LiteralPath $journal -Raw | ConvertFrom-Json
    if($r.schema -ne 1 -or $r.game -ne $game -or $r.mode -notin @('Direct','ReShade') -or $r.commit -notmatch '^[0-9a-f]{40}$'){throw 'Invalid installation journal'}
    $proxy=if($r.mode -eq 'Direct'){'dxgi.dll'}else{'dxgi-dlaa.dll'}
    $allowedDlls=@($proxy,'azimuth_ngx.dll','azimuth_streamline_live.dll')
    $seen=@{}
    foreach($e in @($r.entries)){
        if($seen.ContainsKey($e.target) -or $e.target -notin ($allowedDlls+$iniNames)){throw 'Invalid or duplicate journal target'}
        $seen[$e.target]=$true
        if($e.installed -notmatch '^[0-9a-f]{64}$' -or ($null -ne $e.original -and $e.original -notmatch '^[0-9a-f]{64}$')){throw 'Invalid journal hash'}
        if($e.target -in $iniNames -and $null -ne $e.original){throw 'Journal must not replace a pre-existing INI'}
        if($null -ne $e.original -and (Hash-OrNull (Join-Path $backup $e.target)) -ne $e.original){throw "Backup hash mismatch: $($e.target)"}
    }
    foreach($name in $allowedDlls){if(!$seen.ContainsKey($name)){throw "Incomplete journal: $name"}}
    return $r
}
if($Action -eq 'Status'){
    if(Test-Path -LiteralPath $journal){
        $r=Read-Journal
        Write-Host "State=$($r.state) Mode=$($r.mode) Commit=$($r.commit)"
        foreach($e in @($r.entries)){
            $h=Hash-OrNull (Join-Path $game $e.target)
            Write-Host "$($e.target): matchesInstalled=$($h -eq $e.installed)"
        }
    }else{Write-Host 'No complete installer-managed journal. Do not overwrite an incomplete backup.'}
    return
}
Require-Stopped
if($Action -eq 'Install'){
    if(!$ProxyMode){throw 'Select -ProxyMode Direct or ReShade explicitly.'}
    if(Test-Path -LiteralPath $backup){throw 'Existing backup/journal found. Restore or inspect it before another install.'}
    if($ProxyMode -eq 'Direct'){
        if((Test-Path -LiteralPath (Join-Path $game 'dxgi-dlaa.dll')) -or (Test-Path -LiteralPath (Join-Path $game 'ReShade.ini'))){throw 'Existing ReShade config/child; Direct refused.'}
        $proxy='dxgi.dll'
    }else{
        if(!(Hash-OrNull (Join-Path $game 'dxgi.dll')) -or !(Hash-OrNull (Join-Path $game 'dxgi-dlaa.dll'))){throw 'ReShade mode requires an already verified front and child.'}
        $proxy='dxgi-dlaa.dll'
    }
    $manifestPath=Join-Path $PSScriptRoot 'BUILD-MANIFEST.json'
    $null=Hash-OrNull $manifestPath
    $m=Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
    if($m.schema -ne 1 -or $m.source_commit -notmatch '^[0-9a-f]{40}$' -or $m.runtime_dlls_bundled -ne $false){throw 'Invalid candidate manifest'}
    $items=@()
    foreach($source in (@('dxgi.dll','azimuth_ngx.dll','azimuth_streamline_live.dll')+$iniNames)){
        $target=if($source -eq 'dxgi.dll'){$proxy}else{$source}
        $dest=Join-Path $game $target
        $original=Hash-OrNull $dest
        if($source -in $iniNames -and $null -ne $original){Write-Host "Keep existing $target";continue}
        if($source -notin $iniNames -and $null -ne $original -and !$ReplaceExistingProjectFiles){throw "Existing target $target; explicit -ReplaceExistingProjectFiles required after verifying ownership."}
        $property=$m.files.PSObject.Properties[$source]
        if(!$property -or $property.Value.sha256 -notmatch '^[0-9a-f]{64}$'){throw "Manifest entry missing/invalid: $source"}
        $expected=$property.Value.sha256
        if((Hash-OrNull (Join-Path $PSScriptRoot $source)) -ne $expected){throw "Package hash mismatch: $source"}
        $items+=@([pscustomobject]@{source=$source;target=$target;original=$original;installed=$expected})
    }
    New-Item -ItemType Directory -Path $backup | Out-Null
    $r=[ordered]@{schema=1;game=$game;mode=$ProxyMode;commit=$m.source_commit;state='prepared';entries=$items}
    $attempted=@()
    try{
        foreach($e in $items){
            if($null -ne $e.original){
                Copy-Item -LiteralPath (Join-Path $game $e.target) -Destination (Join-Path $backup $e.target)
                if((Hash-OrNull (Join-Path $backup $e.target)) -ne $e.original){throw "Original backup mismatch: $($e.target)"}
            }
        }
        Save-Journal $r
        foreach($e in $items){
            Require-Stopped
            $dest=Join-Path $game $e.target
            if((Hash-OrNull $dest) -ne $e.original){throw "Target changed since preflight: $($e.target)"}
            $attempted+=@($e)
            Put-File (Join-Path $PSScriptRoot $e.source) $dest $e.installed
        }
        $r.state='installed';Save-Journal $r
    }catch{
        $failure=$_
        # Roll back only attempted files still equal to installed bytes.
        # Preserve the journal and backups on any failure.
        foreach($e in $attempted){
            try{
                Require-Stopped
                $dest=Join-Path $game $e.target
                if((Hash-OrNull $dest) -eq $e.installed){
                    if($null -ne $e.original){Put-File (Join-Path $backup $e.target) $dest $e.original}
                    else{Remove-Item -LiteralPath $dest}
                }
            }catch{Write-Warning "Rollback needs manual review: $($e.target)"}
        }
        $r.state='failed';Save-Journal $r
        throw $failure
    }
    Write-Host "Installed candidate $($m.source_commit); backup=$backup"
    Write-Host 'Runtime and game settings were not installed or modified. Read INSTALL.md before launching.'
    return
}
# Uninstall: all DLL and backup checks before any restoration.
$r=Read-Journal
if($r.state -ne 'installed'){throw 'Journal is not in installed state; inspect backup manually.'}
foreach($e in @($r.entries)){
    if($e.target -in $dllNames -and (Hash-OrNull (Join-Path $game $e.target)) -ne $e.installed){throw "DLL changed or missing: $($e.target); no automatic restore."}
}
$r.state='uninstalling';Save-Journal $r
foreach($e in @($r.entries)){
    Require-Stopped
    $dest=Join-Path $game $e.target
    $current=Hash-OrNull $dest
    if($current -ne $e.installed){
        if($e.target -in $iniNames){Write-Host "Preserve changed or removed $($e.target)";continue}
        throw "Target changed during restore: $($e.target)"
    }
    if($null -ne $e.original){Put-File (Join-Path $backup $e.target) $dest $e.original}
    else{Remove-Item -LiteralPath $dest}
}
$r.state='restored';Save-Journal $r
$archive='azimuth-mod-backup-restored-'+[guid]::NewGuid().ToString('N')
Rename-Item -LiteralPath $backup -NewName $archive
Write-Host "Restored installer-managed files; retained backup journal: $archive"
