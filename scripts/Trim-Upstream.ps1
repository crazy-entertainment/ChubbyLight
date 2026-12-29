# Removes folders and loose files the Windows build never reads from upstream/. Run it again after taking over a new
# version of Sunshine or Moonlight, then build both sides. Single unused source files stay, so the rest is easy to compare.
param([switch]$List)  # Only shows what would go
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot/../upstream").Path

# Nobody may pass these on. They belong to LizardByte's paid driver, which we don't use, see "Process boundaries" in docs/ARCHITECTURE.md.
$closed = 'broker','driver','windows_license.cpp','shared/keyboard_protocol.hpp','shared/mouse_protocol.hpp','shared/vhf_input_report_queue.hpp',
    'shared/lvh_windows_broker_config.hpp','shared/lvh_windows_github_actions_evaluation.hpp'
$common = '.github','AGENTS.md','docs','pyproject.toml','renovate.json','scripts','sonar-project.properties','tests',
    'third-party','uv.lock'
$unused = @{
    sunshine = '.dockerignore','.github','.prettierrc.json','.readthedocs.yaml','.rstcheck.cfg','.run','.sonarcloud.properties',
        'AGENTS.md','DOCKER_README.md','branding','crowdin.yml','docker','docker-bake.hcl','docs','gh-pages-template','package-lock.json','package.json',
        'packaging','pyproject.toml','renovate.json','scripts','sonar-project.properties','tests','uv.lock','vite.config.js',
        'src/platform/linux','src/platform/macos','src_assets/bsd','src_assets/linux','src_assets/macos',
        'src_assets/common/assets/web','src_assets/common/assets/steam.png','src_assets/windows/misc'
    'sunshine/third-party' = 'TPCircularBuffer','doxyconfig','glad','nvfbc','plasma-wayland-protocols','tray','wayland-protocols',
        'wlr-protocols','nvapi/Sample_Code','nvapi/amd64','nvapi/docs','nvapi/x86','Simple-Web-Server/docs',
        'Simple-Web-Server/paper','Simple-Web-Server/tests','Simple-Web-Server/web','ViGEmClient/.github'
    'sunshine/third-party/build-deps' = '.github','cmake','patches','renovate.json','sonar-project.properties','third-party'
    'sunshine/third-party/libdisplaydevice' = '.github','AGENTS.md','docs','renovate.json','sonar-project.properties','tests','third-party'
    'sunshine/third-party/libvirtualhid' = '.github','AGENTS.md','docs','examples','gh-pages-template','libvirtualhid-256.png',
        'libvirtualhid-poster-1440x2160.png','libvirtualhid-store-2160.png','libvirtualhid.ico','renovate.json','scripts',
        'sonar-project.properties','tests','third-party/doxyconfig','tools'
    'sunshine/third-party/libvirtualhid/src/platform/windows' = $closed
    'sunshine/third-party/lizardbyte-common' = $common
    'sunshine/third-party/libvirtualhid/third-party/lizardbyte-common' = $common
    'sunshine/third-party/moonlight-common-c' = '.github','enet/.github','enet/docs','enet/m4','nanors/.github','nanors/t'
    moonlight = '.github','qmdnsengine','scripts','wix','app/cli','app/deploy','app/gui','app/languages','app/res','app/qml.qrc',
        'app/resources.qrc','app/moonlight.icns','app/moonlight_wix.png','app/Info.plist','app/backend/autoupdatechecker.cpp',
        'app/backend/autoupdatechecker.h','app/backend/boxartmanager.cpp','app/backend/boxartmanager.h',
        'app/backend/computermanager.cpp','app/backend/computermanager.h','app/backend/computerseeker.cpp',
        'app/backend/computerseeker.h','app/backend/nvpairingmanager.cpp','app/backend/nvpairingmanager.h',
        'app/backend/systemproperties.cpp','app/backend/systemproperties.h'
    'moonlight/moonlight-common-c/moonlight-common-c' = '.github','enet/.github','enet/docs','enet/m4','nanors/.github','nanors/t'
}
foreach ($folder in $unused.Keys | Sort-Object) {
    foreach ($name in $unused[$folder]) {
        $path = [IO.Path]::GetFullPath("$root/$folder/$name")
        if (!$path.StartsWith("$root\") -or !(Test-Path -LiteralPath $path)) { continue }
        [IO.Path]::GetRelativePath($root, $path).Replace('\','/')
        if (!$List) { Remove-Item -LiteralPath $path -Recurse -Force }
    }
}
