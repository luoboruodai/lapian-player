[CmdletBinding()]
param([Parameter(Mandatory = $true)][string]$SetupPath)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$setup = (Resolve-Path $SetupPath).Path
$root = Join-Path $env:RUNNER_TEMP 'lapian-installed-smoke'
$installed = Join-Path $root 'app'
$fixtures = Join-Path $root 'fixtures'
New-Item -ItemType Directory -Force -Path $installed, $fixtures | Out-Null

function Run-Checked([string]$exe, [string[]]$arguments, [int]$timeoutSeconds = 120) {
  if (-not (Test-Path -LiteralPath $exe)) { throw "Executable missing: $exe" }
  $start = [System.Diagnostics.ProcessStartInfo]::new($exe)
  $start.WorkingDirectory = $repo
  $start.UseShellExecute = $false
  $start.RedirectStandardOutput = $true
  $start.RedirectStandardError = $true
  foreach ($argument in $arguments) { [void]$start.ArgumentList.Add($argument) }
  $process = [System.Diagnostics.Process]::Start($start)
  $stdout = $process.StandardOutput.ReadToEndAsync()
  $stderr = $process.StandardError.ReadToEndAsync()
  if (-not $process.WaitForExit($timeoutSeconds * 1000)) {
    $process.Kill($true)
    throw "Timed out after ${timeoutSeconds}s: $exe"
  }
  $out = $stdout.GetAwaiter().GetResult()
  $err = $stderr.GetAwaiter().GetResult()
  if ($out) { Write-Host $out }
  if ($err) { Write-Host $err }
  if ($process.ExitCode -ne 0) {
    throw "Exit $($process.ExitCode): $exe $($arguments -join ' ')"
  }
  return ($out + "`n" + $err)
}

Write-Host 'Install candidate into isolated runner directory'
Run-Checked $setup @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/DIR=$installed") 120 | Out-Null
$required = @('lapian.exe', 'lapian_env_check.exe', 'lapian-clip-ffmpeg.exe',
  'Qt6Network.dll', 'tls\qschannelbackend.dll', 'platforms\qwindows.dll',
  'avcodec-61.dll', 'avfilter-10.dll', 'SoundTouch.dll',
  'README.txt', 'PRIVACY.txt', 'licenses\SOURCE-OFFER.md')
foreach ($name in $required) {
  if (-not (Test-Path -LiteralPath (Join-Path $installed $name))) {
    throw "Installed payload missing: $name"
  }
}
Run-Checked (Join-Path $installed 'lapian_env_check.exe') @() | Out-Null
$ffmpeg = Join-Path $installed 'lapian-clip-ffmpeg.exe'
$encoders = Run-Checked $ffmpeg @('-hide_banner', '-encoders')
if ($encoders -notmatch '(?m)^\s*V[^\r\n]*\bh264_mf\b') { throw 'Installed FFmpeg lacks h264_mf encoder' }
$decoders = Run-Checked $ffmpeg @('-hide_banner', '-decoders')
if ($decoders -notmatch '(?m)^\s*V[^\r\n]*\blibdav1d\b') { throw 'Installed FFmpeg lacks dav1d decoder' }

$clip = Join-Path $fixtures 'clip-edit-list.mp4'
Copy-Item -LiteralPath (Join-Path $repo 'tests\fixtures\clip-edit-list.mp4') -Destination $clip
$av1 = Join-Path $fixtures 'av1-soft.mp4'
Copy-Item -LiteralPath (Join-Path $repo 'tests\fixtures\av1-soft.mp4') -Destination $av1
$shotRoot = Join-Path $root 'pictures'

Write-Host 'Open installed player, decode and present the first frame'
Run-Checked (Join-Path $installed 'lapian.exe') @('--file', $clip, '--startup-test') 30 | Out-Null
Run-Checked (Join-Path $installed 'lapian.exe') @('--file', $av1, '--startup-test') 30 | Out-Null
Write-Host 'Capture PNG from installed player during frame navigation and playback'
Run-Checked (Join-Path $installed 'lapian.exe') @('--file', $clip,
  '--snapshot-test', '--snapshot-pictures', $shotRoot) 90 | Out-Null
if (@(Get-ChildItem -LiteralPath (Join-Path $fixtures 'snapshots') -Filter '*.png' -ErrorAction SilentlyContinue).Count -lt 3) {
  throw 'Installed player produced fewer than three PNG snapshots'
}

# Run the existing report and export test executables against the DLLs and
# ffmpeg subprocess from the installed payload, not the build directory.
foreach ($name in @('lapian_report_ai_test.exe', 'lapian_report_pdf_test.exe',
                    'lapian_clip_export_test.exe', 'lapian_video_decoder_test.exe')) {
  $candidates = @(
    (Join-Path $repo "build\release\Release\$name"),
    (Join-Path $repo "build\release\bin\$name"),
    (Join-Path $repo "build\release\tests\Release\$name"),
    (Join-Path $repo "build\release\tests\$name")
  )
  $found = $candidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
  if (-not $found) { throw "Missing built test executable: $name" }
  Copy-Item -LiteralPath $found -Destination $installed
}
Write-Host 'Exercise installed report UI, PDF, AV1 decoder and clip exporter'
Run-Checked (Join-Path $installed 'lapian_report_ai_test.exe') @() 120 | Out-Null
$pdfRoot = Join-Path $root 'pdf'
New-Item -ItemType Directory -Force -Path $pdfRoot | Out-Null
Run-Checked (Join-Path $installed 'lapian_report_pdf_test.exe') @($pdfRoot) 120 | Out-Null
if (@(Get-ChildItem -LiteralPath $pdfRoot -Filter '*.pdf' -Recurse).Count -eq 0) {
  throw 'Installed report test produced no PDF'
}
Run-Checked (Join-Path $installed 'lapian_video_decoder_test.exe') @($av1) 60 | Out-Null
Run-Checked (Join-Path $installed 'lapian_clip_export_test.exe') @() 120 | Out-Null
Run-Checked (Join-Path $installed 'lapian_clip_export_test.exe') @((Join-Path $repo 'tests\fixtures\clip-edit-list.mp4')) 120 | Out-Null
Write-Host '[OK] Installed Windows candidate smoke test passed'
