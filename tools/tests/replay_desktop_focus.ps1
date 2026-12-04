# Replay focus notifications and desktop mouse input on a private simulator game window.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Run)
$ErrorActionPreference='Stop'
$owned=Get-Content "$Run/launch.json" -Raw |ConvertFrom-Json
$p=Get-Process -Id $owned.Pid
$session=Get-Content -LiteralPath (Join-Path $Run 'sim/state.json') -Raw | ConvertFrom-Json
if($session.runtime -ne 'xrsim' -or $session.pid -ne $p.Id -or $p.Path -ne $owned.Exe -or $p.ProcessName -ne 'FarCry2VR'){
    throw 'Expected the same live FarCry2VR private simulator process in both receipts'
}
if(-not ('MouseFixture' -as [type])) { Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class MouseFixture { [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hwnd,uint msg,IntPtr w,IntPtr l); }
"@
}
$log=Join-Path (Split-Path $p.Path) 'fc2vr.log'
$hw=$p.MainWindowHandle
if(!$hw){throw 'No game window'}
$last=(Get-Content -LiteralPath $log -Tail 300 | Select-String 'controller trace: feet=' |Select-Object -Last 1).Line
if(!$last){throw 'Missing initial native pose'}
$oldLength=(Get-Item $log).Length
foreach($xy in 0x00010001,0x01ef02bb,0x00100001){
 foreach($pair in @(@(0x1c,0,0),@(0x8,0,0),@(0x1c,1,0),@(0x7,0,0),@(0x200,0,$xy))){
  if(![MouseFixture]::PostMessage($hw,[uint32]$pair[0],[IntPtr]$pair[1],[IntPtr]$pair[2])){throw 'Private game window message failed'}
 }
 Start-Sleep -Milliseconds 700
}
$lines=Get-Content -LiteralPath $log -Tail 300
$after=($lines|Select-String 'controller trace: feet='|Select-Object -Last 1).Line
function Position([string]$line){
 if($line -notmatch 'feet=([-\d.]+),([-\d.]+),([-\d.]+).*?forward=([-\d.]+),([-\d.]+).*? viewZ=([-\d.]+)'){throw 'Missing native pose'}
 return @([double]$Matches[1],[double]$Matches[2],[double]$Matches[3],[double]$Matches[4],[double]$Matches[5],[double]$Matches[6])
}
$beforeValues=Position $last
$afterValues=Position $after
for($i=0;$i -lt 6;$i++){if([Math]::Abs($beforeValues[$i]-$afterValues[$i]) -gt .08){throw "Focus return displaced the pose at component $i"}}
$stream=[IO.File]::Open($log,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::ReadWrite)
try {
    $null=$stream.Seek($oldLength,[IO.SeekOrigin]::Begin)
    $reader=[IO.StreamReader]::new($stream)
    if($reader.ReadToEnd() -notmatch 'VR mouse: discarded desktop look in gameplay'){throw 'No new desktop movement was filtered'}
} finally {$stream.Dispose()}
[IO.File]::WriteAllText("$Run/focus.json",(@{game=$owned.Exe;pid=$owned.Pid;cycles=3;initial=$beforeValues;final=$afterValues} |ConvertTo-Json))
