param(
    [Parameter(Mandatory)][string]$IdentityFile,
    [Parameter(Mandatory)][string]$DeviceName,
    [Parameter(Mandatory)][uri]$HubUrl,
    [Parameter(Mandatory)][string]$HandsetHost
)

$ErrorActionPreference = 'Stop'
if ($HandsetHost -notmatch '^[A-Za-z0-9][A-Za-z0-9.:-]*$') { throw 'Invalid handset host.' }
$target = "root@$HandsetHost"
function Invoke-Touch([string]$Command) {
    & ssh -o ConnectTimeout=5 -i $IdentityFile $target $Command
    if ($LASTEXITCODE -ne 0) { throw "Touch command failed ($LASTEXITCODE)." }
}

$hub = Invoke-RestMethod ([uri]::new($HubUrl, '/api/devices')) -TimeoutSec 10
$devices = if ($null -ne $hub.devices) { $hub.devices } else { $hub }
$selected = @($devices | Where-Object { $_.name -ceq $DeviceName })
if ($selected.Count -ne 1) { throw 'Expected one Hub device with that exact name.' }
$device = $selected[0]
if ($device.touchLocalIr -isnot [bool]) {
    throw 'No saved Local IR choice. Save the choice in Devices Studio on the updated Hub first.'
}
$configText = (Invoke-Touch 'cat /data/remote_rf_config.json') -join "`n"
$handset = $configText | ConvertFrom-Json
$matched = @($handset.devices | Where-Object { $_.name -ceq $DeviceName })
if ($matched.Count -ne 1) { throw 'Sync the device to the Touch first. Its name must match exactly.' }
$id = [string]$matched[0].id
if ($id -notmatch '^[!-~]{1,7}$') { throw 'Unexpected Touch device ID.' }
$hex = [BitConverter]::ToString([Text.Encoding]::UTF8.GetBytes($id)).Replace('-', '').ToLowerInvariant()
$base = '/data/local-ir/devices'
$profile = "$base/$hex"
if ($device.touchLocalIr -ne $true) {
    Invoke-Touch "rm -f $profile/enabled"
    Write-Output "Hub routing enabled for $DeviceName."
    return
}

if ($device.irRemoteSlot -notin 1..6 -or $device.irRemoteId -notmatch '^[A-Za-z0-9_-]{1,31}$') {
    throw 'Select a specific handset slot in Devices Setup before syncing.'
}
if ([string]::IsNullOrWhiteSpace($handset.remote_id)) {
    throw 'The handset must run the slot-aware IR build and receive a configuration sync first.'
}
if ($handset.remote_id -cne $device.irRemoteId -or $handset.slot -ne $device.irRemoteSlot) {
    # Apply the new routing to the previously used handset by disabling its old profile.
    Invoke-Touch "rm -f $profile/enabled"
    Write-Output "Local IR disabled on this handset. Connect the selected handset in slot $($device.irRemoteSlot) and sync again."
    return
}
$rf = Invoke-RestMethod ([uri]::new($HubUrl, '/api/rf/status')) -TimeoutSec 10
$slots = @($rf.slots | Where-Object { $_.slot -eq $device.irRemoteSlot -and $_.active -and $_.has_screen -and $_.remote_id -ceq $device.irRemoteId })
if ($slots.Count -ne 1) { throw 'The selected handset is no longer paired in that slot. Re-select the IR transmitter.' }

$token = [Guid]::NewGuid().ToString('N')
$work = New-Item -ItemType Directory -Path (Join-Path ([IO.Path]::GetTempPath()) "touch-ir-$token")
$stage = "$base/.stage-$token"
try {
    $hubFile = Join-Path $work.FullName 'device.json'
    $touchFile = Join-Path $work.FullName 'touch.json'
    $safeCommands = @($device.commands | Where-Object { $_.name -notmatch '^(Factory|InStart|InStop|ServiceMenu)$' })
    @{ devices = @(@{ name = $DeviceName; commands = $safeCommands }) } |
        ConvertTo-Json -Depth 20 | Set-Content -Encoding UTF8 $hubFile
    $configText | Set-Content -Encoding UTF8 $touchFile
    & python (Join-Path $PSScriptRoot 'export-touch-local-ir.py') $hubFile $touchFile $id $work.FullName
    if ($LASTEXITCODE -ne 0) { throw 'No compatible IR commands were exported.' }

    Invoke-Touch "test -x /data/local-ir/send && mkdir -p $base && mkdir $stage"
    $frames = @(Get-ChildItem (Join-Path $work.FullName $hex) -Filter '*.bin' -File | Select-Object -ExpandProperty FullName)
    $targetFile = Join-Path $work.FullName 'target.json'
    @{ irRemoteSlot = [int]$device.irRemoteSlot; irRemoteId = [string]$device.irRemoteId } |
        ConvertTo-Json -Compress | Set-Content -Encoding utf8NoBOM $targetFile
    & scp -O -i $IdentityFile @frames $targetFile "${target}:${stage}/"
    if ($LASTEXITCODE -ne 0) { throw 'Upload failed. The existing profile is still active.' }
    $install = @'
set -e
set -- __STAGE__/*.bin
test "$#" -eq __COUNT__
touch __STAGE__/enabled
if [ -d __PROFILE__ ]; then mv __PROFILE__ __STAGE__.previous; fi
if ! mv __STAGE__ __PROFILE__; then
    if [ -d __STAGE__.previous ]; then mv __STAGE__.previous __PROFILE__; fi
    exit 1
fi
sync
'@
    Invoke-Touch ($install.Replace('__STAGE__', $stage).Replace('__PROFILE__', $profile).Replace('__COUNT__', "$($frames.Count)").Replace("`r", ''))
    Write-Output "Local IR enabled for $DeviceName ($($frames.Count) commands)."
} finally {
    $resolved = (Resolve-Path -LiteralPath $work.FullName).Path
    $expected = Join-Path ([IO.Path]::GetTempPath()) "touch-ir-$token"
    if ($resolved -eq $expected) { Remove-Item -LiteralPath $resolved -Recurse -Force }
}
