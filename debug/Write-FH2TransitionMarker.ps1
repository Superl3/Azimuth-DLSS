[CmdletBinding()]
param(
    [Parameter(Mandatory=$true)][string]$Output,
    [Parameter(Mandatory=$true)][ValidateRange(1,2147483647)][int]$GameProcessId,
    [Parameter(Mandatory=$true)]
    [ValidateSet('freeroam','loading','cutscene','driving','end','reshade_open','reshade_closed')]
    [string]$Phase,
    [string]$Session,
    [string]$ExpectedProcessName,
    [Nullable[double]]$ObservationUncertaintyMs=$null
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$Phase=$Phase.ToLowerInvariant()
$knownPhases=@('freeroam','loading','cutscene','driving','end','reshade_open','reshade_closed')

# Records an external observer's timestamp only. It never launches, controls,
# pauses, or terminates a game, and does not claim the engine/pixel event time.
function Get-TargetIdentity {
    $target=[Diagnostics.Process]::GetProcessById($GameProcessId)
    try {
        if($target.HasExited){throw 'The target process has exited.'}
        [pscustomobject]@{
            pid=$target.Id
            name=$target.ProcessName
            start=$target.StartTime.ToUniversalTime().ToFileTimeUtc()
        }
    } finally {$target.Dispose()}
}
function Assert-Identity($record,$identity,[long]$frequency,[string]$expectedSession) {
    if([string]$record.session -cne $expectedSession -or [long]$record.pid -ne $identity.pid -or
       [long]$record.processStartFileTime -ne $identity.start -or
       [long]$record.qpcFrequency -ne $frequency -or
       [string]$record.observation -cne 'external_observer'){
        throw 'Marker file session, process identity, clock, or observation source does not match.'
    }
}
if(![Diagnostics.Stopwatch]::IsHighResolution){throw 'A high-resolution QPC clock is required.'}
$frequency=[Diagnostics.Stopwatch]::Frequency
if($frequency -le 0){throw 'Invalid QPC frequency.'}
if($null -ne $ObservationUncertaintyMs){
    $uncertainty=[double]$ObservationUncertaintyMs
    if($uncertainty -lt 0 -or [double]::IsNaN($uncertainty) -or [double]::IsInfinity($uncertainty)){
        throw 'ObservationUncertaintyMs must be finite and nonnegative, or omitted for unknown.'
    }
}
$identity=Get-TargetIdentity
if($ExpectedProcessName -and $identity.name -ine $ExpectedProcessName){throw 'Target process name does not match ExpectedProcessName.'}
$canonicalSession='{0}_{1}' -f $identity.pid,$identity.start
if($Session -and $Session -cne $canonicalSession){throw "Session must match the target process identity: $canonicalSession"}
$Session=$canonicalSession
$outputPath=[IO.Path]::GetFullPath($Output)
if(![IO.Directory]::Exists([IO.Path]::GetDirectoryName($outputPath))){throw 'Output parent directory does not exist.'}
$existed=[IO.File]::Exists($outputPath)
$mode=if($existed){[IO.FileMode]::Open}else{[IO.FileMode]::CreateNew}
# Exclusive writer: competing appends fail without modifying the file.
$stream=[IO.FileStream]::new($outputPath,$mode,[IO.FileAccess]::ReadWrite,[IO.FileShare]::Read)
$utf8=[Text.UTF8Encoding]::new($false,$true)
$reader=$null
try {
    $lastQpc=[long]0
    if($existed){
        if($stream.Length -eq 0){throw 'Existing marker file is empty; use a new output path.'}
        [void]$stream.Seek(-1,[IO.SeekOrigin]::End)
        if($stream.ReadByte() -ne 10){throw 'Marker file ends with an incomplete JSONL record.'}
        [void]$stream.Seek(0,[IO.SeekOrigin]::Begin)
        $reader=[IO.StreamReader]::new($stream,$utf8,$false,4096,$true)
        $header=$reader.ReadLine() | ConvertFrom-Json -ErrorAction Stop
        if([string]$header.event -cne 'clock'){throw 'Marker file must start with one clock record.'}
        Assert-Identity $header $identity $frequency $Session
        $lastQpc=[long]$header.qpc
        if($lastQpc -le 0 -or [long]$header.qpcBegin -le 0 -or [long]$header.qpcBegin -gt [long]$header.qpcEnd -or
           [long]$header.qpcEnd -ne $lastQpc -or [long]$header.utcFileTime -le 0){throw 'Invalid marker clock anchor.'}
        while($null -ne ($line=$reader.ReadLine())){
            $row=$line | ConvertFrom-Json -ErrorAction Stop
            if([string]$row.event -cne 'phase'){throw 'Unexpected marker record type.'}
            Assert-Identity $row $identity $frequency $Session
            if($knownPhases -cnotcontains [string]$row.label){throw 'Unknown phase label in marker file.'}
            if([long]$row.qpc -lt $lastQpc){throw 'Marker QPC order is not monotonic.'}
            $lastQpc=[long]$row.qpc
        }
        $reader.Dispose();$reader=$null
    }
    # Check again immediately before committing bytes, including PID reuse.
    $currentIdentity=Get-TargetIdentity
    if($currentIdentity.pid -ne $identity.pid -or $currentIdentity.start -ne $identity.start){throw 'Target process identity changed.'}
    $records=@()
    if(!$existed){
        $clockBegin=[Diagnostics.Stopwatch]::GetTimestamp()
        $utcFileTime=[DateTime]::UtcNow.ToFileTimeUtc()
        $clockEnd=[Diagnostics.Stopwatch]::GetTimestamp()
        $header=[ordered]@{
            event='clock';session=$Session;pid=$identity.pid;processStartFileTime=$identity.start
            processName=$identity.name;qpcFrequency=$frequency;qpc=$clockEnd;utcFileTime=$utcFileTime
            qpcBegin=$clockBegin;qpcEnd=$clockEnd;observation='external_observer'
        }
        $records+=($header | ConvertTo-Json -Compress)
        $lastQpc=$clockEnd
    }
    $observedQpc=[Diagnostics.Stopwatch]::GetTimestamp()
    if($observedQpc -lt $lastQpc){throw 'Current QPC precedes the existing marker clock.'}
    $marker=[ordered]@{
        event='phase';session=$Session;pid=$identity.pid;processStartFileTime=$identity.start
        qpcFrequency=$frequency;label=$Phase;qpc=$observedQpc;observation='external_observer'
        observationUncertaintyMs=$ObservationUncertaintyMs
    }
    $records+=($marker | ConvertTo-Json -Compress)
    $bytes=$utf8.GetBytes(($records -join "`n")+"`n")
    [void]$stream.Seek(0,[IO.SeekOrigin]::End)
    $stream.Write($bytes,0,$bytes.Length)
    $stream.Flush($true)
    [pscustomobject]$marker
} finally {
    if($null -ne $reader){$reader.Dispose()}
    $stream.Dispose()
}
