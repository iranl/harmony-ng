param([ValidateSet('arm64-v8a','x86_64')] [string]$Abi='arm64-v8a', [switch]$Smoke, [switch]$PublicDemo)
$ErrorActionPreference = 'Stop'
function Invoke-BuildTool($Tool, [string[]]$Arguments) {
    & $Tool @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Tool failed with $LASTEXITCODE" }
}
$priorHubs = $env:HNG_ANDROID_HUBS
$priorFlags = $env:CARGO_ENCODED_RUSTFLAGS
Push-Location $PSScriptRoot
try {
    if (!$env:ANDROID_HOME) { $env:ANDROID_HOME = "$env:LOCALAPPDATA/Android/Sdk" }
    if (!$env:ANDROID_NDK_HOME) { $env:ANDROID_NDK_HOME = "$env:ANDROID_HOME/ndk/29.0.13113456" }
    $tools = "$env:ANDROID_HOME/build-tools/35.0.1"
    $platform = "$env:ANDROID_HOME/platforms/android-35/android.jar"
    $key = "$HOME/.android/debug.keystore"
    if (!(Test-Path $key)) { throw 'Create an Android debug keystore first. See README.md.' }
    $variant = if ($Smoke) { 'smoke' } else { 'companion' }
    $dest = "target/$variant-$Abi"
    if ($PublicDemo) {
        if ($Smoke) { throw 'Choose either the Companion demo or the input probe.' }
        $env:HNG_ANDROID_HUBS = $null
        $root = (Resolve-Path ../..).Path
        $cache = if ($env:CARGO_HOME) { $env:CARGO_HOME } else { Join-Path $HOME '.cargo' }
        $env:CARGO_ENCODED_RUSTFLAGS = @(
            "--remap-path-prefix=$cache=/cargo"
            "--remap-path-prefix=$root=/harmony-ng"
        ) -join [char]31
        $variant = 'demo'
        $dest = "target/$variant-$Abi"
    }
    $flags = @('ndk','-t',$Abi,'--platform','29','-o',"$dest/lib",'build','--locked')
    if ($Smoke) { $flags += @('--features','smoke') }
    Invoke-BuildTool cargo $flags
    Invoke-BuildTool "$tools/aapt2.exe" @('link','-I',$platform,'--manifest','AndroidManifest.xml','-o',"$dest/raw.apk")
    Invoke-BuildTool jar @('uf',"$dest/raw.apk",'-C',$dest,"lib/$Abi/libhng_quest.so")
    Invoke-BuildTool "$tools/zipalign.exe" @('-f','-P','16','4',"$dest/raw.apk","$dest/aligned.apk")
    $apk = "$dest/Harmony-NG-$variant-$Abi.apk"
    Invoke-BuildTool java @('-jar',"$tools/lib/apksigner.jar",'sign','--ks',$key,'--ks-key-alias','androiddebugkey','--ks-pass','pass:android','--out',$apk,"$dest/aligned.apk")
    Invoke-BuildTool java @('-jar',"$tools/lib/apksigner.jar",'verify','--verbose',$apk)
    Get-FileHash $apk
} finally {
    $env:HNG_ANDROID_HUBS = $priorHubs
    $env:CARGO_ENCODED_RUSTFLAGS = $priorFlags
    Pop-Location
}
