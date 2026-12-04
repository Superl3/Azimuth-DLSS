$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
$temp=Join-Path ([IO.Path]::GetTempPath()) ('azimuth-release-test-'+[guid]::NewGuid().ToString('N'))
function Check($condition,[string]$message){if(!$condition){throw $message}}
function Expect-Failure([scriptblock]$body){
    $failed=$false
    try{& $body | Out-Null}catch{$failed=$true}
    Check $failed 'expected installer refusal'
}
function Digest($p){(Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLowerInvariant()}
try{
    $pkg=Join-Path $temp 'package'
    $game=Join-Path $temp 'game'
    New-Item -ItemType Directory -Path $pkg,$game -Force | Out-Null
    Copy-Item (Join-Path $root 'release/Manage-AzimuthMod.ps1') $pkg
    $installer=Join-Path $pkg 'Manage-AzimuthMod.ps1'
    Set-Content -LiteralPath (Join-Path $game 'azimuth.exe') -Value 'test-only placeholder'
    $files=[ordered]@{}
    foreach($name in @('dxgi.dll','azimuth_ngx.dll','azimuth_streamline_live.dll','azimuth_controls.ini','azimuth_sr.ini','azimuth_owned_play.ini')){
        $path=Join-Path $pkg $name
        Set-Content -LiteralPath $path -Value "fake candidate $name"
        $files[$name]=@{sha256=(Digest $path)}
    }
    @{schema=1;source_commit=('a'*40);runtime_dlls_bundled=$false;files=$files} | ConvertTo-Json -Depth 4 | Set-Content (Join-Path $pkg 'BUILD-MANIFEST.json')
    & $installer -Action Install -GameDir $game -ProxyMode Direct
    Check ((Digest (Join-Path $game 'dxgi.dll')) -eq $files['dxgi.dll'].sha256) 'direct install mismatch'
    Set-Content (Join-Path $game 'azimuth_controls.ini') 'user edit'
    & $installer -Action Uninstall -GameDir $game
    Check (!(Test-Path (Join-Path $game 'dxgi.dll'))) 'direct proxy not removed'
    Check ((Get-Content (Join-Path $game 'azimuth_controls.ini') -Raw).Trim() -eq 'user edit') 'edited config lost'
    Check (!(Test-Path (Join-Path $game 'azimuth_sr.ini'))) 'unmodified template left'
    Set-Content (Join-Path $game 'dxgi.dll') 'ReShade front'
    Set-Content (Join-Path $game 'dxgi-dlaa.dll') 'old child'
    Set-Content (Join-Path $game 'ReShade.ini') 'existing'
    $front=Digest (Join-Path $game 'dxgi.dll')
    $child=Digest (Join-Path $game 'dxgi-dlaa.dll')
    Expect-Failure {& $installer -Action Install -GameDir $game -ProxyMode Direct -ReplaceExistingProjectFiles}
    Expect-Failure {& $installer -Action Install -GameDir $game -ProxyMode ReShade}
    & $installer -Action Install -GameDir $game -ProxyMode ReShade -ReplaceExistingProjectFiles
    Check ((Digest (Join-Path $game 'dxgi.dll')) -eq $front) 'front proxy was changed'
    Check ((Digest (Join-Path $game 'dxgi-dlaa.dll')) -eq $files['dxgi.dll'].sha256) 'child not installed'
    Set-Content (Join-Path $game 'azimuth_ngx.dll') 'external edit'
    Expect-Failure {& $installer -Action Uninstall -GameDir $game}
    Check ((Digest (Join-Path $game 'dxgi-dlaa.dll')) -eq $files['dxgi.dll'].sha256) 'partial restore on refusal'
    Copy-Item -LiteralPath (Join-Path $pkg 'azimuth_ngx.dll') -Destination (Join-Path $game 'azimuth_ngx.dll') -Force
    & $installer -Action Uninstall -GameDir $game
    Check ((Digest (Join-Path $game 'dxgi.dll')) -eq $front) 'front changed after restore'
    Check ((Digest (Join-Path $game 'dxgi-dlaa.dll')) -eq $child) 'original child not restored'
    Check ((Get-Content (Join-Path $game 'azimuth_controls.ini') -Raw).Trim() -eq 'user edit') 'original config not preserved'
    Set-Content (Join-Path $pkg 'azimuth_streamline_live.dll') 'corrupt package'
    Expect-Failure {& $installer -Action Install -GameDir $game -ProxyMode ReShade -ReplaceExistingProjectFiles}
    Check (!(Test-Path (Join-Path $game 'azimuth-mod-backup'))) 'corrupt package wrote a journal'
    Check ((Digest (Join-Path $game 'dxgi-dlaa.dll')) -eq $child) 'corrupt package modified game'
    Write-Host 'PASS player installer: direct, ReShade, config preservation, hash refusal and restoration'
}finally{if(Test-Path -LiteralPath $temp){Remove-Item -LiteralPath $temp -Recurse -Force}}
