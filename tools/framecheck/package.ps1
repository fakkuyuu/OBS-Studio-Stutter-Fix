$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$folder = 'FrameCheck-2.1'
New-Item -ItemType Directory -Path $folder,dist | Out-Null
Copy-Item -Recurse -Path app/*,decoder/* -Destination $folder
foreach ($line in Get-Content "$folder/FFmpeg-info/SHA256SUMS") {
    $digest, $item = $line -split '  ',2
    if ((Get-FileHash "$folder/$item").Hash -ne $digest) {throw "Hash mismatch $item"}
}
$version = & "./$folder/ffmpeg.exe" -version
if ($LASTEXITCODE -ne 0 -or $version[0] -notmatch 'ffmpeg version 8\.1\.4') {throw 'Check FFmpeg version'}
$version | Set-Content "$folder/FFmpeg-info/VERSION.txt"
$license = & "./$folder/ffmpeg.exe" -L 2>&1 | Out-String
if ($license -notmatch 'Lesser General Public License') {throw 'Check FFmpeg license'}
$decoders = & "./$folder/ffmpeg.exe" -hide_banner -decoders | Out-String
foreach ($name in 'h264','hevc','ffv1','vp9') {
    if ($decoders -notmatch "\s$name\s") {throw "Missing decoder $name"}
}
$csc = "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
& $csc /nologo /target:winexe /platform:x64 /optimize+ /codepage:65001 "/out:$folder\FrameCheck.exe" "$folder\src\FrameCheck.cs"
if ($LASTEXITCODE) {throw 'Compile failed'}
& $csc /nologo /target:exe /platform:x64 /optimize+ /codepage:65001 "/out:$folder\CheckOffline.exe" "/reference:$folder\FrameCheck.exe" CheckOffline.cs
if ($LASTEXITCODE) {throw 'Test compile failed'}
& "./$folder\CheckOffline.exe" (Resolve-Path $folder).Path $PSScriptRoot
if ($LASTEXITCODE) {throw 'Demo checks failed'}
Remove-Item -LiteralPath "$folder\CheckOffline.exe"
$name = 'FrameCheck-2.1-Windows-x64-FFmpeg-8.1.4.zip'
Compress-Archive -Path $folder -DestinationPath "dist/$name" -CompressionLevel Optimal
$hash = (Get-FileHash "dist/$name").Hash.ToLowerInvariant()
"$hash  $name" | Set-Content "dist/$name.sha256" -Encoding ascii
