param([string]$Zig = 'zig')
$ErrorActionPreference = 'Stop'
Push-Location -LiteralPath $PSScriptRoot
try {
    $minhook = 'vendor/minhook'
    & $Zig cc -shared -O2 -s -Wall -Wextra "-I$minhook/include" `
        MikuNativeDressing.c NativeTouch.c NativeMarker.c NativeMusic.c NativeDetail.c NativePose.c `
        "$minhook/src/buffer.c" "$minhook/src/hook.c" "$minhook/src/trampoline.c" "$minhook/src/hde/hde64.c" `
        -o ../MikuStage.dll -lshell32 -luser32 -lgdi32 -ld3dcompiler_47 -ldxguid -luuid
    if ($LASTEXITCODE -ne 0) { throw "Zig exited with code $LASTEXITCODE." }
} finally {
    Pop-Location
}
