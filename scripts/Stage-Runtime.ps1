# PowerShell 7. Use fresh build outputs, never an installed or previously run copy.
param(
    [Parameter(Mandatory)][string]$ClientDir,
    [Parameter(Mandatory)][string]$ViewerDir,
    [Parameter(Mandatory)][string]$HostDir,
    [Parameter(Mandatory)][string]$ServiceDir,
    [Parameter(Mandatory)][string]$FeatureDir,
    [Parameter(Mandatory)][string]$Out
)
$ErrorActionPreference = 'Stop'
$ClientDir = (Resolve-Path -LiteralPath $ClientDir).Path
$ViewerDir = (Resolve-Path -LiteralPath $ViewerDir).Path
$HostDir = (Resolve-Path -LiteralPath $HostDir).Path
$ServiceDir = (Resolve-Path -LiteralPath $ServiceDir).Path
$FeatureDir = (Resolve-Path -LiteralPath $FeatureDir).Path
$build = Split-Path $HostDir
$tools = Get-Item -LiteralPath $build
while ($tools -and $tools.Name -ne '.devtools') { $tools = $tools.Parent }
if (!$tools) { throw 'Expected a workspace build under .devtools' }
$qt = "$tools/shared/qt/6.12.0/msvc2022_64/bin"
$vc = "$tools/../../Creations/.devtools/VisualStudio2022/VC/Redist/MSVC"
if (Test-Path -LiteralPath $Out) { throw 'Use a new staging directory' }
# A build folder may itself be linked to a faster drive. Nothing inside may be a link.
foreach ($path in $ServiceDir,$FeatureDir,$ViewerDir,"$HostDir/assets") {
    if ((Get-Item -LiteralPath $path -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw "Unexpected link: $path"
    }
}
$service = @(Get-ChildItem -LiteralPath $ServiceDir -Force)
if ($service.Count -ne 1 -or $service[0].Name -cne 'ChubbyService.exe') {
    throw 'Provide only ChubbyService.exe in the service directory'
}
$header = [IO.File]::ReadAllBytes($service[0].FullName)
if ([BitConverter]::ToUInt16($header, [BitConverter]::ToInt32($header, 60) + 92) -ne 2) {
    throw 'ChubbyService.exe would open a console window'
}

$hostInfo = (Get-Item -LiteralPath "$HostDir/sunshine.exe").VersionInfo
if ($hostInfo.FileDescription -cne 'ChubbyHost' -or $hostInfo.ProductName -cne 'ChubbyHost') {
    throw 'Expected the household host name shown in Windows Firewall'
}

# The host build includes CMake intermediates. Only these three runtime inputs ship.
$hostInputs = '_deps','assets','CMakeFiles','third-party','tools','.ninja_deps',
    '.ninja_log','build.ninja','cmake_install.cmake','CMakeCache.txt','compile_commands.json','CPackConfig.cmake',
    'CPackSourceConfig.cmake','cpm-package-lock.cmake','libsunshine.dll.a','sunshine.exe'
foreach ($item in Get-ChildItem -LiteralPath $HostDir -Force) {
    if ($item.Name -notin $hostInputs) { throw "Unexpected host input $($item.Name)" }
}
foreach ($item in Get-ChildItem -LiteralPath "$HostDir/assets" -Force) {
    if ($item.Name -notin 'apps.json','box.png','desktop-alt.png','desktop.png','steam.png','shaders','web') {
        throw "Unexpected host asset $($item.Name)"
    }
}
$shaders = Get-Item -LiteralPath "$HostDir/assets/shaders"
$expected = [IO.Path]::GetFullPath("$build/src/sunshine/src_assets/windows/assets/shaders")
if (($shaders.Attributes -band [IO.FileAttributes]::ReparsePoint) -and
    ($shaders.LinkType -ne 'Junction' -or $shaders.Target -ne $expected)) { throw 'Unexpected shader link' }
$shaderFiles = Get-ChildItem -LiteralPath $shaders.FullName -Recurse -Force
if (($shaderFiles | Where-Object { !$_.PSIsContainer }).Count -ne 34) { throw 'Expected 34 host shaders' }
# Setup copies everything of a feature only if it was chosen: one file with its name, a folder with its name, or both.
$files = @{
    'ChubbyService.exe' = "$ServiceDir/ChubbyService.exe"
    'features/Host/ChubbyHost.exe' = "$HostDir/sunshine.exe"
    'features/Host/assets/desktop.png' = "$HostDir/assets/desktop.png"
}
foreach ($text in Get-ChildItem "$PSScriptRoot/../licenses/*.txt") { $files["licenses/$($text.Name)"] = $text.FullName }
$features = Get-ChildItem "$PSScriptRoot/../features/*/feature.json" | Get-Content -Raw | ConvertFrom-Json
$built = Get-ChildItem -LiteralPath $FeatureDir -Force
foreach ($feature in $built) { $files["features/$($feature.Name)"] = $feature.FullName }
if ((Compare-Object @($features.name | Where-Object { $_ -notin 'Host','Viewer' }) @($built.BaseName) -CaseSensitive) -or ($built | Where-Object Extension -cnotin '.exe','.dll')) {
    throw "Expected one file for each feature: $($features.name -join ', ')"
}
$ssl = 'libcrypto-3-x64.dll','libssl-3-x64.dll'
$viewer = $ssl + @('Viewer.dll','avcodec-63.dll','avutil-61.dll','dav1d.dll','libplacebo-374.dll','opus.dll','SDL2_ttf.dll','SDL2.dll','SDL3.dll','swscale-10.dll')
if (Compare-Object $viewer @((Get-ChildItem -LiteralPath $ViewerDir -Force).Name)) { throw 'Unexpected or missing viewer file' }
foreach ($name in $viewer) { $files["features/Viewer/$name"] = "$ViewerDir/$name" }
foreach ($entry in $shaderFiles) {
    if ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Unexpected link under shaders' }
    if ($entry.PSIsContainer) { continue }
    $relative = [IO.Path]::GetRelativePath($shaders.FullName, $entry.FullName)
    if ($relative -notmatch '^directx\\(include\\)?[a-z0-9_]+[.]hlsl$') { throw "Unexpected shader file $relative" }
    $files["features/Host/assets/shaders/$relative"] = $entry.FullName
}

# Derive the exact Qt inventory from the same GUI imports used by client.cmd.
$client = Get-ChildItem -LiteralPath $ClientDir -Force -Recurse
if ($client | Where-Object { $_.Attributes -band [IO.FileAttributes]::ReparsePoint }) { throw 'Unexpected client link' }
$qtFiles = & "$qt/windeployqt.exe" --dry-run --list relative --release `
    --qmldir "$build/src/moonlight/app/chubby/ui" --qmlimporttimeout 180000 --no-translations `
    --no-compiler-runtime --no-opengl-sw --no-system-d3d-compiler --no-system-dxc-compiler "$ClientDir/ChubbyLight.exe"
if ($LASTEXITCODE -or 'platforms\qwindows.dll' -notin $qtFiles) { throw 'Qt deployment inventory failed' }
$runtime = 'ChubbyLight.exe','AntiHooking.dll'
foreach ($name in $runtime + $qtFiles) {
    if ($name -notmatch '^(qmltooling|generic)\\|[.]qmltypes$') { $files["client/$name"] = Join-Path $ClientDir $name }
}
foreach ($item in $client) {
    if ($item.PSIsContainer) { continue }
    $name = [IO.Path]::GetRelativePath($ClientDir, $item.FullName)
    if (!$files["client/$name"] -and $name -notin $qtFiles -and $name -ne 'vc_redist.x64.exe') {
        throw "Unexpected client file $name"
    }
}

# Messenger is loaded at runtime, outside the imports scanned by windeployqt.
# Use the native Windows backend so Moonlight keeps its own FFmpeg build.
$media = "$build/deps/qt-media"
foreach ($dll in 'Qt6Multimedia.dll','Qt6MultimediaQuick.dll') { $files["features/Messenger/$dll"] = "$media/bin/$dll" }
$files["features/Messenger/multimedia/windowsmediaplugin.dll"] = "$media/plugins/multimedia/windowsmediaplugin.dll"
foreach ($file in 'qmldir','quickmultimediaplugin.dll','Video.qml') { $files["features/Messenger/qml/QtMultimedia/$file"] = "$media/qml/QtMultimedia/$file" }

# Both OpenSSL DLLs import VCRUNTIME140, even when the service itself uses /MT.
$version = (Get-Item -LiteralPath "$ClientDir/vc_redist.x64.exe").VersionInfo.FileVersion
$crt = Get-Item "$vc/*/x64/Microsoft.VC*.CRT" | Where-Object {
    (Get-Item -LiteralPath "$_/vcruntime140.dll").VersionInfo.FileVersion -eq $version
} | Select-Object -First 1
if (!$crt) { throw "Missing matching Visual C++ runtime $version" }
foreach ($name in 'vcruntime140.dll','vcruntime140_1.dll','msvcp140.dll','msvcp140_1.dll','msvcp140_2.dll') {
    $dll = Get-Item -LiteralPath (Join-Path $crt.FullName $name)
    if ($dll.VersionInfo.FileVersion -ne $version) { throw "Inconsistent Visual C++ runtime $name" }
    $files["client/$name"] = $dll.FullName
}
foreach ($name in $ssl) { $files[$name] = $files["features/Viewer/$name"] }
$files['vcruntime140.dll'] = $files['client/vcruntime140.dll']
foreach ($name in $files.Keys) {
    $file = [IO.FileInfo]::new($files[$name])
    if (!$file.Exists -or ($file.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
        !$file.Length) { throw "Invalid runtime input $name" }
}
$root = (New-Item -ItemType Directory -Path $Out).FullName
foreach ($name in $files.Keys) {
    $dest = Join-Path $root $name
    [IO.Directory]::CreateDirectory((Split-Path $dest)) | Out-Null
    [IO.File]::Copy($files[$name], $dest)
}

# What Setup and Settings say about the features. The signed list covers this file like every other one.
$catalog = foreach ($feature in $features | Sort-Object bit) {
    $size = ($files.Keys | Where-Object { $_ -clike "features/$($feature.name)/*" -or $_ -clike "features/$($feature.name).*" } |
        ForEach-Object { (Get-Item -LiteralPath $files[$_]).Length } | Measure-Object -Sum).Sum
    if (!$size) { throw "Nothing was built for $($feature.name)" }
    $feature | Add-Member -NotePropertyName size -NotePropertyValue ([long]$size) -PassThru
}
ConvertTo-Json @($catalog) -Depth 3 | Set-Content -LiteralPath (Join-Path $root 'features.json') -Encoding utf8NoBOM
