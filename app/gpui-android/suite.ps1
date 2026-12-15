param(
    [ValidateSet('arm64-v8a','x86_64')] [string]$Abi = 'arm64-v8a',
    [switch]$Release,
    [switch]$Distribution,
    [switch]$Install,
    [string]$Serial,
    [switch]$Lab,
    [switch]$DesktopRuntime,
    [string]$Runtime,
    [switch]$Probe
)
$ErrorActionPreference = 'Stop'
function Invoke-Tool($Tool, [string[]]$Arguments) {
    & $Tool @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Tool failed with $LASTEXITCODE" }
}
function Test-HngInventory([IO.Compression.ZipArchive]$Archive, [string]$File, [string]$Additional = '') {
    $pins = Get-Content -LiteralPath $File -Raw | ConvertFrom-Json -AsHashtable
    $verified = [ordered]@{}
    foreach ($name in $pins.Keys) {
        if ($name.EndsWith('.py')) { continue }
        $entry = $Archive.GetEntry($name)
        if (!$entry -or $entry.Length -gt 32MB) { throw "Missing or oversized runtime file $name" }
        $stream = $entry.Open()
        try { $actual = (Get-FileHash -InputStream $stream -Algorithm SHA256).Hash }
        finally { $stream.Dispose() }
        if ($actual -ne $pins[$name]) { throw "Unverified runtime file $name" }
        $verified[$name] = $pins[$name]
    }
    if ($Additional -and !$Archive.GetEntry($Additional)) { throw "Missing $Additional" }
    if ($Archive.Entries.Count -ne ($verified.Count + [int][bool]$Additional)) {
        throw 'Unexpected or duplicate runtime files'
    }
    return $verified
}
function Test-HngNativeLibrary([string]$File) {
    $readelf = "$env:ANDROID_NDK_HOME/toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-readelf.exe"
    $headers = & $readelf --program-headers --wide $File
    if ($LASTEXITCODE) { throw 'Unable to read ELF program headers' }
    $loads = @($headers | Where-Object { $_ -match '^\s*LOAD\s+' })
    if (!$loads.Count) { throw 'No native loadable segments' }
    foreach ($segment in $loads) {
        if ($segment -notmatch '\s+0x([0-9a-fA-F]+)\s*$' -or [Convert]::ToInt64($Matches[1],16) -lt 16384) {
            throw 'Native library needs at least 16 KB alignment'
        }
    }
}
$priorFlags = $env:CARGO_ENCODED_RUSTFLAGS
$priorHubs = $env:HNG_ANDROID_HUBS
$priorStrip = $env:CARGO_PROFILE_RELEASE_STRIP
$storePassword = $env:HNG_ANDROID_STORE_PASSWORD
$keyPassword = $env:HNG_ANDROID_KEY_PASSWORD
Push-Location $PSScriptRoot
try {
    # Cargo build scripts and packaging utilities must never inherit passwords.
    $env:HNG_ANDROID_STORE_PASSWORD = $null
    $env:HNG_ANDROID_KEY_PASSWORD = $null
    if ($Distribution -and (!$Release -or $Lab -or $Probe -or $Install)) {
        throw 'Distribution signing requires -Release and excludes Lab, instrumentation and sideloading.'
    }
    if ($Distribution -and !$DesktopRuntime) {
        throw 'The 4.0.3 integration build is for testing. Distribution signing requires the published -DesktopRuntime.'
    }
    if ($Install -and !$Serial) { throw 'Specify an authorized device with -Serial.' }
    if (!$env:ANDROID_HOME) { $env:ANDROID_HOME = "$env:LOCALAPPDATA/Android/Sdk" }
    if (!$env:ANDROID_NDK_HOME) { $env:ANDROID_NDK_HOME = "$env:ANDROID_HOME/ndk/29.0.13113456" }
    $tools = "$env:ANDROID_HOME/build-tools/35.0.1"
    $platform = "$env:ANDROID_HOME/platforms/android-35/android.jar"
    $key = "$HOME/.android/debug.keystore"
    if ($Distribution) {
        $key = $env:HNG_ANDROID_KEYSTORE
        if (!$key -or !$env:HNG_ANDROID_KEY_ALIAS -or !$storePassword -or !$keyPassword) {
            throw 'Missing Android signing configuration. See SUITE.md.'
        }
        if (!(Test-Path -LiteralPath $key -PathType Leaf) -or
            (Resolve-Path -LiteralPath $key).Path -eq [IO.Path]::GetFullPath((Join-Path $HOME '.android/debug.keystore')) -or
            $env:HNG_ANDROID_KEY_ALIAS -eq 'androiddebugkey') {
            throw 'Distribution signing needs a separate, non-debug signing key.'
        }
        $signing = @('--ks',$key,'--ks-key-alias',$env:HNG_ANDROID_KEY_ALIAS,
                     '--ks-pass','env:HNG_ANDROID_STORE_PASSWORD','--key-pass','env:HNG_ANDROID_KEY_PASSWORD')
    } else {
        if (!(Test-Path -LiteralPath $key)) { throw 'Create an Android debug keystore first. See SUITE.md.' }
        $signing = @('--ks',$key,'--ks-key-alias','androiddebugkey','--ks-pass','pass:android')
    }
    $env:HNG_ANDROID_HUBS = $null
    if ($Release) {
        $env:CARGO_PROFILE_RELEASE_STRIP = 'symbols'
        $root = (Resolve-Path ../..).Path
        $cache = if ($env:CARGO_HOME) { $env:CARGO_HOME } else { Join-Path $HOME '.cargo' }
        $encoded = @()
        if ($priorFlags) { $encoded = @($priorFlags) }
        elseif ($env:RUSTFLAGS) { $encoded = @($env:RUSTFLAGS -split ' +') }
        $env:CARGO_ENCODED_RUSTFLAGS = ($encoded + @(
            "--remap-path-prefix=$cache=/cargo"
            "--remap-path-prefix=$root=/harmony-ng"
            "--remap-path-prefix=$HOME=/home/builder"
        )) -join [char]31
    }
    $adb = "$env:ANDROID_HOME/platform-tools/adb.exe"
    $variant = if ($Release) { "release" } else { "debug" }
    if ($Lab) { $variant += "-lab" }
    if ($DesktopRuntime) { $variant += "-desktop" }
    if ($Distribution) { $variant += "-distribution" }
    $dest = "target/suite-$Abi-$variant"
    $package = "io.github.avias8.harmonyng.android"
    $appVersion = ([xml](Get-Content suite/AndroidManifest.xml -Raw)).manifest.versionName
    foreach ($cargo in 'Cargo.toml','companion/Cargo.toml','setup/Cargo.toml','../desktop/Cargo.toml') {
        if (!$appVersion -or !(Select-String -LiteralPath $cargo -Pattern ('^version = "' + [regex]::Escape($appVersion) + '"$') -Quiet)) {
            throw "Android and Setup versions differ in $cargo"
        }
    }
    if ($DesktopRuntime) {
        $pins = '../desktop/assets'
        $version = (Get-Content "$pins/hub-version.txt" -Raw).Trim()
        if ($version -ne '4.0.2') { throw 'Review the new desktop runtime and its digests first.' }
        $review = Get-Content 'firmware/desktop.json' -Raw | ConvertFrom-Json
    } else {
        $pins = 'firmware/v4.0.3'
        $review = Get-Content "$pins/review.json" -Raw | ConvertFrom-Json
        $version = $review.version
        if ($version -ne '4.0.3' -or (Get-Content ../../VERSION -Raw).Trim() -ne $version) {
            throw 'Review the new Android runtime and its digests first.'
        }
    }
    $expected = $review.runtime_sha256
    $touchDigest = $review.remote_sha256
    if ($review.version -ne $version -or $expected -cnotmatch '^[a-f0-9]{64}$' -or $touchDigest -cnotmatch '^[a-f0-9]{64}$') {
        throw 'Invalid firmware review record.'
    }
    if (!$Runtime) {
        $Runtime = "target/setup-runtime-v$version.zip"
        if (!(Test-Path -LiteralPath $Runtime)) {
            New-Item -ItemType Directory -Path target -Force | Out-Null
            $part = "$Runtime.$([Guid]::NewGuid().ToString('N')).partial"
            try {
                Write-Host "Downloading Setup runtime $version from avias8/harmony-ng"
                Invoke-WebRequest "https://github.com/avias8/harmony-ng/releases/download/setup-runtime-v$version/setup-runtime-v$version.zip" -OutFile $part
                if ((Get-FileHash -LiteralPath $part -Algorithm SHA256).Hash -ne $expected) {
                    throw "Unexpected Setup runtime SHA-256. Refusing to cache it."
                }
                # Never overwrite a file supplied concurrently by another build.
                try { [IO.File]::Move((Resolve-Path -LiteralPath $part).Path, (Join-Path $PWD $Runtime)) }
                catch [IO.IOException] {
                    if (!(Test-Path -LiteralPath $Runtime -PathType Leaf)) { throw }
                }
            } finally {
                if (Test-Path -LiteralPath $part) { Remove-Item -LiteralPath $part }
            }
        }
    }
    if ((Get-FileHash -LiteralPath $Runtime -Algorithm SHA256).Hash -ne $expected) {
        throw 'Unexpected Setup runtime SHA-256. Refusing to package it.'
    }
    $assets = "$dest/assets"
    New-Item -ItemType Directory -Path $assets -Force | Out-Null
    $archive = [IO.Compression.ZipFile]::OpenRead((Resolve-Path -LiteralPath $Runtime))
    try {
        $verified = Test-HngInventory $archive "$pins/hub-files.json" 'remote.zip'
        $stream = $archive.GetEntry("remote.zip").Open()
        try { $remotePin = (Get-FileHash -InputStream $stream -Algorithm SHA256).Hash }
        finally { $stream.Dispose() }
        if ($remotePin -ne $touchDigest) {
            throw 'Unexpected touchscreen archive. Refusing to package it.'
        }
        $remote = [IO.Compression.ZipArchive]::new($archive.GetEntry("remote.zip").Open())
        try { $handset = Test-HngInventory $remote "$pins/remote-files.json" }
        finally { $remote.Dispose() }
        if ($verified.Count -ne $review.hub_files -or $handset.Count -ne $review.touchscreen_files) {
            throw 'Firmware file counts differ from the reviewed inventory.'
        }
        Write-Host "Verified $version with $($verified.Count) Hub files and $($handset.Count) touchscreen files."
        $verified | ConvertTo-Json -Compress | Set-Content -Encoding utf8 "$assets/hub-pins.json"
    } finally { $archive.Dispose() }
    Copy-Item -LiteralPath $Runtime -Destination "$assets/hub.zip"
    if ((Get-FileHash -LiteralPath "$assets/hub.zip" -Algorithm SHA256).Hash -ne $expected -or
        @(Get-ChildItem -LiteralPath $assets -Force).Count -ne 2) {
        throw 'Unexpected or changed APK assets'
    }
    $flags = @('ndk','-t',$Abi,'--platform','29','-o',"$dest/lib",'build','--locked','--features','suite')
    if ($Lab) { $flags[-1] = 'lab' }
    if (!$DesktopRuntime) { $flags[-1] += ',runtime-403' }
    if ($Release) { $flags += '--release' }
    Invoke-Tool cargo $flags
    Test-HngNativeLibrary "$dest/lib/$Abi/libhng_quest.so"
    $resources = "$dest/res/drawable-nodpi"
    New-Item -ItemType Directory -Force -Path $resources | Out-Null
    Copy-Item -LiteralPath '../shell/icons/128x128@2x.png' -Destination "$resources/launcher.png"
    Invoke-Tool "$tools/aapt2.exe" @('compile','--dir',"$dest/res",'-o',"$dest/resources.zip")

    function New-Package([string]$Source, [string]$Output, [string]$Name, [bool]$App) {
        $classes = Join-Path $Output "classes-$([guid]::NewGuid())"
        New-Item -ItemType Directory -Path $classes -Force | Out-Null
        try {
            $sources = @(Get-ChildItem "$Source/java" -Filter '*.java' -Recurse | ForEach-Object FullName)
            Invoke-Tool javac (@('-encoding','UTF-8','--release','11','-cp',$platform,'-d',$classes) + $sources)
            Invoke-Tool jar @('cf',"$Output/classes.jar",'-C',$classes,'.')
            Invoke-Tool java @('-cp',"$tools/lib/d8.jar",'com.android.tools.r8.D8','--min-api','29','--lib',$platform,'--output',$Output,"$Output/classes.jar")
        } finally {
            $resolved = (Resolve-Path -LiteralPath $classes).Path
            $parent = (Resolve-Path -LiteralPath $Output).Path
            if ((Split-Path -Parent $resolved) -eq $parent -and (Split-Path -Leaf $resolved) -like 'classes-*') {
                Remove-Item -LiteralPath $resolved -Force -Recurse
            }
        }
        $manifest = "$Source/AndroidManifest.xml"
        if ($Lab) {
            $xml = (Get-Content -LiteralPath $manifest -Raw).Replace($package, "$package.lab")
            $xml = $xml.Replace('android:name=".HarmonyActivity"', "android:name=`"$package.HarmonyActivity`"")
            $xml = $xml.Replace('android:label="Harmony-NG"', 'android:label="Harmony-NG Lab"')
            $manifest = "$Output/AndroidManifest.xml"
            Set-Content -LiteralPath $manifest -Value $xml -Encoding utf8
        }
        $link = @('link','-I',$platform,'--manifest',$manifest,'-o',"$Output/raw.apk")
        if ($App) { $link += @('-A',$assets,"$dest/resources.zip") }
        Invoke-Tool "$tools/aapt2.exe" $link
        Invoke-Tool jar @('uf',"$Output/raw.apk",'-C',$Output,'classes.dex')
        if ($App) {
            Invoke-Tool jar @('uf',"$Output/raw.apk",'-C',$Output,"lib/$Abi/libhng_quest.so")
        }
        Invoke-Tool "$tools/zipalign.exe" @('-f','-P','16','4',"$Output/raw.apk","$Output/aligned.apk")
        $apk = "$Output/$Name.apk"
        try {
            if ($Distribution) {
                $env:HNG_ANDROID_STORE_PASSWORD = $storePassword
                $env:HNG_ANDROID_KEY_PASSWORD = $keyPassword
            }
            Invoke-Tool java (@('-jar',"$tools/lib/apksigner.jar",'sign') + $signing + @('--out',$apk,"$Output/aligned.apk"))
        } finally {
            $env:HNG_ANDROID_STORE_PASSWORD = $null
            $env:HNG_ANDROID_KEY_PASSWORD = $null
        }
        Invoke-Tool java @('-jar',"$tools/lib/apksigner.jar",'verify','--verbose',$apk)
        Invoke-Tool "$tools/zipalign.exe" @('-c','-P','16','4',$apk)
        $hash = (Get-FileHash -LiteralPath $apk -Algorithm SHA256).Hash.ToLowerInvariant()
        "$hash  $Name.apk" | Set-Content -Encoding ascii "$apk.sha256"
        Write-Host "$apk  $hash"
        if ($Install) { Invoke-Tool $adb @('-s',$Serial,'install','--no-incremental','-r',$apk) }
    }
    $suffix = if ($Lab) { '-lab' } else { '' }
    if ($DesktopRuntime) { $suffix += '-desktop' }
    New-Package 'suite' $dest "Harmony-NG-$appVersion-$Abi$suffix" $true
    if ($Probe) { New-Package 'tests/panel' "$dest/test" 'panel-test' $false }
    if ($Install -and !$Probe) {
        $id = if ($Lab) { "$package.lab" } else { $package }
        Invoke-Tool $adb @('-s',$Serial,'shell','am','start','-W','-n',"$id/$package.HarmonyActivity")
    }
} finally {
    $env:HNG_ANDROID_STORE_PASSWORD = $storePassword
    $env:HNG_ANDROID_KEY_PASSWORD = $keyPassword
    $env:CARGO_PROFILE_RELEASE_STRIP = $priorStrip
    $env:CARGO_ENCODED_RUSTFLAGS = $priorFlags
    $env:HNG_ANDROID_HUBS = $priorHubs
    Pop-Location
}
