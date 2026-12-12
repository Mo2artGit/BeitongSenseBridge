param(
    [string]$Zig = "zig",
    [switch]$RunTests
)

$ErrorActionPreference = "Stop"
Push-Location -LiteralPath $PSScriptRoot
try {
    New-Item -ItemType Directory -Force -Path build | Out-Null

    $sources = @(
        "src/main.cpp",
        "src/tray_app.cpp",
        "src/bridge_session.cpp",
        "src/kunpeng_device.cpp",
        "src/hidhide.cpp",
        "src/usb_reconnect.cpp",
        "src/usbip_dualsense.cpp",
        "src/trigger_translation.cpp",
        "src/audio_protection.cpp"
    )

    $libs = @(
        "-lws2_32", "-lsetupapi", "-lcfgmgr32", "-lhid", "-lxinput1_4",
        "-lole32", "-loleaut32", "-luuid", "-lshell32", "-ladvapi32",
        "-lgdi32", "-luser32"
    )

    Write-Host "Building BeitongSenseBridge.exe..."
    & $Zig c++ -target x86_64-windows-gnu -std=c++20 -Oz -flto -DNDEBUG `
        -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections `
        "-Wl,--gc-sections" "-Wl,--subsystem,windows" -s `
        -DWIN32_LEAN_AND_MEAN -DNOMINMAX -DUNICODE -D_UNICODE `
        -Wall -Wextra `
        @sources -o build/BeitongSenseBridge.exe @libs
    if ($LASTEXITCODE -ne 0) { throw "Build failed." }

    $size = (Get-Item build/BeitongSenseBridge.exe).Length
    Write-Host ("Built build/BeitongSenseBridge.exe ({0:N0} bytes / {1:N1} KB)" -f $size, ($size / 1024.0))

    if ($RunTests) {
        Write-Host "Building and running unit tests..."
        & $Zig c++ -target x86_64-windows-gnu -std=c++20 -O2 -DNDEBUG `
            -fno-exceptions -fno-rtti `
            -DWIN32_LEAN_AND_MEAN -DNOMINMAX `
            tests/test_core.cpp src/usbip_dualsense.cpp src/trigger_translation.cpp `
            -o build/test_core.exe -lws2_32 -lsetupapi -lcfgmgr32 -ladvapi32
        if ($LASTEXITCODE -ne 0) { throw "Test build failed." }
        & .\build\test_core.exe
        if ($LASTEXITCODE -ne 0) { throw "Unit tests failed." }
    }
}
finally {
    Pop-Location
}
