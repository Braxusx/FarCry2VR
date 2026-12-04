# Injects input through an already-running private OpenXR simulator session.
# The game must be on foot. Boat and Wall start at the named fixture locations.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('Crouch','Boat','Wall','Equipment','SteamPause')][string]$Scenario,
    [Parameter(Mandatory)][string]$SimulatorScripts,
    [Parameter(Mandatory)][string]$ControlDir,
    [Parameter(Mandatory)][string]$GameLog,
    [string]$EvidenceDir
)
$ErrorActionPreference='Stop'
$state=Get-Content -LiteralPath (Join-Path $ControlDir 'state.json') -Raw | ConvertFrom-Json
$process=Get-Process -Id $state.pid
$manifest=Get-Content -LiteralPath (Join-Path $ControlDir 'xrsim.json') -Raw | ConvertFrom-Json
if([IO.Path]::GetFileName($manifest.runtime.library_path) -ne 'xrsim.dll' -or $state.runtime -notin 'SteamVR','xrsim' -or $state.reportedProfile -notin 'touch','index' -or
    $process.ProcessName -ne 'FarCry2VR' -or
    (Get-Item $GameLog).Directory.FullName -ne (Get-Item $process.Path).Directory.FullName){
    throw 'Expected a running FC2VR simulator and its matching game log'
}
$sender=(Get-Item -LiteralPath (Join-Path $SimulatorScripts 'xrsim-cmd.ps1')).FullName
function InputBatch([string[]]$lines) {
    $process.Refresh()
    if($process.HasExited){throw 'The simulator game exited'}
    $null=& $sender -Dir $ControlDir -WaitApplied -Quiet @lines
}
function Sample {
    $line=(Get-Content -LiteralPath $GameLog -Tail 240 | Select-String 'controller trace: feet=' | Select-Object -Last 1).Line
    if($line -notmatch 'feet=([-\d.]+),([-\d.]+),([-\d.]+).* forward=([-\d.]+),([-\d.]+).* viewZ=([-\d.]+).* mounted=(\d) climbing=(\d).* nativeYaw=([-\d.]+)'){throw 'Enable ControllerDiagnostics=1 and load the fixture'}
    [pscustomobject]@{X=[double]$Matches[1];Y=[double]$Matches[2];Z=[double]$Matches[3];FX=[double]$Matches[4];FY=[double]$Matches[5];ViewZ=[double]$Matches[6];Mounted=[int]$Matches[7];Climbing=[int]$Matches[8];NativeYaw=[double]$Matches[9]}
}
if($Scenario -in 'Boat','SteamPause' -and (!$EvidenceDir -or !(Test-Path -LiteralPath $EvidenceDir -PathType Container))){
    throw 'Provide an existing evidence directory for this replay'
}
$start=Sample
if($start.Mounted -or $start.Climbing){throw 'Start on foot with hands free'}
if($Scenario -in 'Wall','Boat'){
    $x,$y=if($Scenario -eq 'Boat') {2413.90,2969.51} else {2550.14,2536.22}
    if([math]::Abs($start.X-$x) -gt .65 -or [math]::Abs($start.Y-$y) -gt .65){throw "Load the $Scenario fixture before replay"}
}
try {
    InputBatch @('stick l 0 0','grip l 0','grip r 0','head pose 0 1.6 0 0 0 0')
    Start-Sleep -Milliseconds 1200
    switch ($Scenario) {
        Crouch {
            InputBatch @('head pos 0 1.12 0')
            Start-Sleep -Seconds 16
            InputBatch @('head pos 0 1.60 0')
            Start-Sleep -Seconds 2
        }
        SteamPause {
            if($state.runtime -ne 'SteamVR' -or !$EvidenceDir){throw 'Use the SteamVR-identity simulator profile and an evidence directory'}
            $before=Sample
            InputBatch @('focus lose')
            Start-Sleep -Milliseconds 800
            $visible=Get-Content -LiteralPath (Join-Path $ControlDir 'state.json') -Raw | ConvertFrom-Json
            if($visible.sessionState -ne 'VISIBLE'){throw 'OpenXR focus was not lost'}
            InputBatch @('focus regain')
            Start-Sleep -Milliseconds 800
            $focused=Get-Content -LiteralPath (Join-Path $ControlDir 'state.json') -Raw | ConvertFrom-Json
            if($focused.sessionState -ne 'FOCUSED'){throw 'OpenXR focus did not return'}
            $after=Sample
            $coords='X','Y','Z','FX','FY','ViewZ'
            foreach($field in $coords){
                if([math]::Abs($before.$field-$after.$field) -ge .08){throw "OpenXR focus changed $field"}
            }
            InputBatch @('btn x down','btn a down')
            Start-Sleep -Milliseconds 270
            InputBatch @('btn x up','btn a up')
            Start-Sleep -Milliseconds 1600
            $shot=Join-Path $SimulatorScripts 'xrsim-shot.ps1'
            $null=& $shot -Dir $ControlDir -Out (Join-Path $EvidenceDir 'pause-chord')
            InputBatch @('btn b press 180')
            Start-Sleep -Milliseconds 1700
            $null=& $shot -Dir $ControlDir -Out (Join-Path $EvidenceDir 'resumed-chord')
            $paused=Get-Content -LiteralPath (Join-Path $EvidenceDir 'pause-chord.json') -Raw | ConvertFrom-Json
            $resumed=Get-Content -LiteralPath (Join-Path $EvidenceDir 'resumed-chord.json') -Raw | ConvertFrom-Json
            # The pause notebook sits in front of the stereo world. Its quad
            # turns transparent when the game resumes.
            $pauseQuad=@($paused.layers | Where-Object {$_.type -eq 'quad' -and $_.src[0].alphaPct -gt 50})
            $stillOpen=@($resumed.layers | Where-Object {$_.type -eq 'quad' -and $_.src[0].alphaPct -gt 50})
            if(!$pauseQuad.Count -or $stillOpen.Count -or 'projection' -notin $resumed.layers.type){
                throw 'Expected the opaque pause notebook to appear, then close in stereo'
            }
            $result=@{pid=$process.Id;runtime=$state.runtime;pause='notebook';resume='projection';
                      before=@($coords|ForEach-Object {$before.$_});after=@($coords|ForEach-Object {$after.$_})}
            [IO.File]::WriteAllText((Join-Path $EvidenceDir 'steam-behaviour.json'),($result|ConvertTo-Json))
        }
        Equipment {
            InputBatch @('hand r follow on','hand r offset .02 .24 -.68')
            Start-Sleep -Milliseconds 650
            InputBatch @('grip r 1')
            Start-Sleep -Milliseconds 650
            InputBatch @('hand r offset .36 .05 -.22','hand r point 0 0')
            Start-Sleep -Milliseconds 1200
            InputBatch @('hand r offset .02 .24 -.68')
            Start-Sleep -Milliseconds 450
            InputBatch @('grip r 0')
            Start-Sleep -Milliseconds 900
            InputBatch @('hand r offset .36 .05 -.22','btn y press 205')
            Start-Sleep -Milliseconds 2400
            InputBatch @('btn y press 205')
            Start-Sleep -Milliseconds 1900
        }
        Boat {
            # Board and exit the driver seat. Dunia puts the player at a repeatable
            # point on the deck from which the forward gun is reachable.
            InputBatch @('head rot 145 -8 0')
            Start-Sleep -Milliseconds 650
            InputBatch @('btn a press 200')
            Start-Sleep -Milliseconds 2200
            InputBatch @('btn x press 300','head rot 145 -12 0')
            Start-Sleep -Milliseconds 2200
            InputBatch @('head rot 159 -7 0','stick l 0 .75')
            Start-Sleep -Milliseconds 580
            InputBatch @('stick l 0 0')
            Start-Sleep -Milliseconds 400
            InputBatch @('head rot 126 -10 0')
            Start-Sleep -Milliseconds 650
            InputBatch @('grip l 1','grip r 1')
            Start-Sleep -Seconds 2
            if(!(Sample).Mounted){throw 'Native mounted action map did not take ownership'}
            foreach($degrees in 4,18,-22,-29,12,0){
                InputBatch @("hand l point 0 $degrees","hand r point 0 $degrees")
                Start-Sleep -Milliseconds 750
            }
            $yaw=@{}
            $shifts=[ordered]@{neutral=0;left=-.16;right=.16;left_again=-.16;center=0}
            foreach($step in $shifts.GetEnumerator()){
                $side=$step.Value
                InputBatch @('hand r point 0 0','hand l point 0 0',
                             "hand r offset .36 $($side+.20) -.32","hand l offset .36 $($side-.20) -.32")
                Start-Sleep -Milliseconds 2100
                $point=Sample
                if(!$point.Mounted){throw 'Lost the native gun during the lateral replay'}
                $yaw[$step.Key]=$point.NativeYaw
            }
            $record=@{pid=$process.Id;yaw=$yaw}
            [IO.File]::WriteAllText((Join-Path $EvidenceDir 'rear-handle.json'),($record|ConvertTo-Json))
            InputBatch @('grip l 0','grip r 0')
            Start-Sleep -Milliseconds 1200
            if((Sample).Mounted){
                InputBatch @('grip l 1','grip r 1')
                Start-Sleep -Milliseconds 450
                InputBatch @('grip l 0','grip r 0')
                Start-Sleep -Milliseconds 1000
            }
            if((Sample).Mounted){throw 'The native mounted action map remained active after release'}
        }
        Wall {
            $released=$false
            # Surveyed point and outward normal on the exterior plaster wall.
            foreach($hand in 'l','r'){
                foreach($extra in 0,.045,-.045,.09,-.09,.14,-.14,.21,-.21,.29,-.29){
                    $p=Sample
                    $dx=2550.673-.961*$extra-$p.X
                    $dy=2536.376-.276*$extra-$p.Y
                    $x=$dx*$p.FY-$dy*$p.FX
                    $z=-($dx*$p.FX+$dy*$p.FY)
                    $y=1.60+19.216-$p.Z-1.675
                    $yaw=[math]::Atan2(-.961*$p.FY+.276*$p.FX,.961*$p.FX+.276*$p.FY)*180/[math]::PI
                    InputBatch @("head rot $yaw 0 0")
                    Start-Sleep -Milliseconds 320
                    InputBatch @("hand $hand grip pose $x $y $z $yaw 0 0","hand $hand aim pose $x $y $z $yaw 0 0")
                    Start-Sleep -Milliseconds 400
                    InputBatch @("grip $hand 1")
                    Start-Sleep -Milliseconds 450
                    if((Sample).Climbing){
                        $lower=$y-.46
                        InputBatch @("hand $hand grip pose $x $lower $z $yaw 0 0","hand $hand aim pose $x $lower $z $yaw 0 0")
                        Start-Sleep -Milliseconds 800
                        $top=(Sample).Z
                        InputBatch @("grip $hand 0")
                        Start-Sleep -Milliseconds 2200
                        $end=Sample
                        if(!$end.Climbing -and ($top-$end.Z) -gt .12){$released=$true;break}
                    }
                    InputBatch @("grip $hand 0")
                    Start-Sleep -Milliseconds 400
                }
                if($released){break}
            }
            if(!$released){throw 'No airborne release observed with the movement stick neutral'}
        }
    }
} finally {
    if(!$process.HasExited){InputBatch @('grip l 0','grip r 0','stick l 0 0','hand l follow on','hand r follow on','head pose 0 1.6 0 0 0 0')}
}
