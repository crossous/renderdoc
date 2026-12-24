# Run from a VS 2022 x64 developer shell with an OpenGL 4.5 driver.
param(
    [Parameter(Mandatory=$true)][string]$Output,
    [string]$Runtime = "$PSScriptRoot\..\x64\Release"
)
$ErrorActionPreference = 'Stop'
$runtimePath = (Resolve-Path -LiteralPath $Runtime).Path
$root = Split-Path -Parent $PSScriptRoot
$work = [IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $work) { throw "Use a new output directory: $work" }
New-Item -ItemType Directory -Path $work | Out-Null
Push-Location -LiteralPath $work
$oldCapture = $env:WGL_TEST_CAPTURE
$oldLog = $env:WGL_TEST_LOG
try {
    & cl.exe /nologo /EHsc "/I$root" "$PSScriptRoot\wgl_context_regression.cpp" user32.lib gdi32.lib opengl32.lib
    if ($LASTEXITCODE) { throw 'WGL test compilation failed' }
    & .\wgl_context_regression.exe "$runtimePath\renderdoc.dll" "$work\wgl" *> "$work\capture.log"
    if ($LASTEXITCODE) { throw "Live WGL test failed. See $work\capture.log" }
    $frames = @(Get-ChildItem -LiteralPath $work -Filter '*.rdc')
    if ($frames.Count -ne 1) { throw "Expected one capture, found $($frames.Count)" }
    $env:WGL_TEST_CAPTURE = $frames[0].FullName
    $env:WGL_TEST_LOG = "$work\replay.log"
    $replay = Start-Process -FilePath "$runtimePath\q_render_soco_doc.exe" -ArgumentList @(
        '--python', ('"' + $PSScriptRoot + '\check_wgl_context_regression.py"')
    ) -WindowStyle Hidden -PassThru
    if (!$replay.WaitForExit(60000)) { throw "Replay timed out (PID $($replay.Id))" }
    Get-Content -LiteralPath $env:WGL_TEST_LOG
    if ($replay.ExitCode -ne 0 -or (Get-Content -LiteralPath $env:WGL_TEST_LOG -Tail 1) -ne 'PASS') {
        throw 'WGL replay failed'
    }
} finally {
    $env:WGL_TEST_CAPTURE = $oldCapture
    $env:WGL_TEST_LOG = $oldLog
    Pop-Location
}
