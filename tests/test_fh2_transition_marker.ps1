Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$scriptPath=Join-Path $PSScriptRoot '../debug/Write-FH2TransitionMarker.ps1'
$temp=Join-Path ([IO.Path]::GetTempPath()) ('fh2-marker-test-'+[guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($temp)
$utf8=[Text.UTF8Encoding]::new($false)
$current=[Diagnostics.Process]::GetCurrentProcess()
function Assert($condition,[string]$message){if(!$condition){throw $message}}
function Expect-Failure([scriptblock]$action){
    $failed=$false
    try{& $action | Out-Null}catch{$failed=$true}
    Assert $failed 'Expected rejected marker write.'
}
function Bytes([string]$path){[Convert]::ToBase64String([IO.File]::ReadAllBytes($path))}
function Fixture([string]$name,$header,$marker){
    $path=Join-Path $temp $name
    [IO.File]::WriteAllText($path,($header | ConvertTo-Json -Compress)+"`n"+($marker | ConvertTo-Json -Compress)+"`n",$utf8)
    return $path
}
try {
    $path=Join-Path $temp 'markers.jsonl'
    $first=& $scriptPath -Output $path -GameProcessId $current.Id -Phase freeroam -ExpectedProcessName $current.ProcessName
    $lines=[IO.File]::ReadAllLines($path,$utf8)
    Assert ($lines.Length -eq 2) 'New file must contain clock and first marker.'
    $header=$lines[0] | ConvertFrom-Json
    $marker=$lines[1] | ConvertFrom-Json
    Assert ($header.event -eq 'clock' -and $marker.event -eq 'phase') 'Wrong event schema.'
    Assert ($marker.label -eq 'freeroam' -and $null -eq $marker.observationUncertaintyMs) 'Unknown uncertainty must stay null.'
    Assert ($header.session -ceq ('{0}_{1}' -f $current.Id,$current.StartTime.ToUniversalTime().ToFileTimeUtc())) 'Session identity differs.'
    Assert ($header.qpcFrequency -eq [Diagnostics.Stopwatch]::Frequency -and $header.qpcBegin -le $header.qpcEnd) 'Clock anchor differs.'
    Assert ($marker.qpc -ge $header.qpc -and $marker.observation -eq 'external_observer') 'Marker observation schema differs.'
    $bytes=[IO.File]::ReadAllBytes($path)
    Assert (!($bytes[0] -eq 239 -and $bytes[1] -eq 187 -and $bytes[2] -eq 191)) 'UTF-8 BOM must not be written.'
    $second=& $scriptPath -Output $path -GameProcessId $current.Id -Phase cutscene -Session $first.session -ObservationUncertaintyMs 12.5
    Assert (([IO.File]::ReadAllLines($path,$utf8)).Length -eq 3 -and $second.qpc -ge $first.qpc) 'Append failed.'
    Assert ($second.observationUncertaintyMs -eq 12.5) 'Explicit uncertainty was lost.'
    $before=Bytes $path
    Expect-Failure {& $scriptPath -Output $path -GameProcessId $current.Id -Phase driving -Session 'different'}
    Expect-Failure {& $scriptPath -Output $path -GameProcessId $current.Id -Phase driving -ExpectedProcessName 'not-this-process'}
    Expect-Failure {& $scriptPath -Output $path -GameProcessId $current.Id -Phase driving -ObservationUncertaintyMs -1}
    Expect-Failure {& $scriptPath -Output $path -GameProcessId $current.Id -Phase driving -ObservationUncertaintyMs ([double]::NaN)}
    Assert ((Bytes $path) -ceq $before) 'Rejected writes changed the original file.'

    foreach($field in @('pid','processStartFileTime','qpcFrequency')){
        $badHeader=$lines[0] | ConvertFrom-Json
        $badHeader.$field=[long]$badHeader.$field+1
        $bad=Fixture ($field+'.jsonl') $badHeader $marker
        $before=Bytes $bad
        Expect-Failure {& $scriptPath -Output $bad -GameProcessId $current.Id -Phase driving}
        Assert ((Bytes $bad) -ceq $before) 'Mismatched identity/clock file was modified.'
    }
    $badMarker=$lines[1] | ConvertFrom-Json;$badMarker.session='foreign_session'
    $mixed=Fixture 'mixed.jsonl' $header $badMarker
    $before=Bytes $mixed
    Expect-Failure {& $scriptPath -Output $mixed -GameProcessId $current.Id -Phase driving}
    Assert ((Bytes $mixed) -ceq $before) 'Mixed-session file was modified.'
    $truncated=Join-Path $temp 'truncated.jsonl'
    [IO.File]::WriteAllText($truncated,([IO.File]::ReadAllText($path)).TrimEnd("`n"),$utf8)
    $before=Bytes $truncated
    Expect-Failure {& $scriptPath -Output $truncated -GameProcessId $current.Id -Phase driving}
    Assert ((Bytes $truncated) -ceq $before) 'Truncated file was modified.'
    $empty=Join-Path $temp 'empty.jsonl';[IO.File]::WriteAllText($empty,'',$utf8)
    Expect-Failure {& $scriptPath -Output $empty -GameProcessId $current.Id -Phase driving}
    Assert ((Get-Item -LiteralPath $empty).Length -eq 0) 'Empty existing file was replaced.'

    $ended=Start-Process -FilePath $current.MainModule.FileName -ArgumentList '-NoProfile','-NonInteractive','-Command','exit 0' -PassThru
    try {
        Assert ($ended.WaitForExit(10000)) 'Temporary process failed to exit.'
        $missing=Join-Path $temp 'dead-process.jsonl'
        Expect-Failure {& $scriptPath -Output $missing -GameProcessId $ended.Id -Phase end}
        Assert (![IO.File]::Exists($missing)) 'A dead process produced a marker file.'
    } finally {$ended.Dispose()}
    Write-Host 'PASS FH2 transition marker: QPC/session provenance, append, stale identity, malformed logs and exited target'
} finally {
    $current.Dispose()
    Remove-Item -LiteralPath $temp -Recurse -Force
}
