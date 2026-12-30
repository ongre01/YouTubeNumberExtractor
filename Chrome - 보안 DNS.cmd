@echo off
setlocal EnableExtensions DisableDelayedExpansion
for /f "tokens=2 delims=:" %%C in ('chcp') do set "oldCP=%%C"
chcp 65001 >nul

"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -NonInteractive -Command ^
  "$ErrorActionPreference = 'Stop';" ^
  "$exe = 'Google\Chrome\Application\chrome.exe';" ^
  "$key = '\SOFTWARE\Microsoft\Windows\CurrentVersion\App Paths\chrome.exe';" ^
  "$paths = @(" ^
  "    (Join-Path $env:LOCALAPPDATA $exe);" ^
  "    [Microsoft.Win32.Registry]::GetValue('HKEY_CURRENT_USER' + $key, '', $null);" ^
  "    [Microsoft.Win32.Registry]::GetValue('HKEY_LOCAL_MACHINE' + $key, '', $null);" ^
  "    foreach ($root in $env:ProgramW6432, $env:ProgramFiles, ${env:ProgramFiles(x86)}) { if ($root) { Join-Path $root $exe } }" ^
  ");" ^
  "$chrome = $paths | ForEach-Object { ([string]$_).Trim([char]34) } | Where-Object { [IO.File]::Exists($_) } | Select-Object -First 1;" ^
  "if (-not $chrome) { throw 'Google Chrome을 찾을 수 없습니다. Chrome을 설치한 뒤 다시 실행하세요.' };" ^
  "$dir = Join-Path $env:LOCALAPPDATA 'Google\Chrome\User Data - Secure DNS';" ^
  "[void][IO.Directory]::CreateDirectory($dir);" ^
  "$file = Join-Path $dir 'Local State';" ^
  "$exists = [IO.File]::Exists($file);" ^
  "$invalidState = '전용 Chrome 프로필의 Local State 형식을 읽을 수 없어 설정을 변경하지 않았습니다.';" ^
  "if ($exists) {" ^
  "    $text = [IO.File]::ReadAllText($file);" ^
  "    try { $state = ConvertFrom-Json -InputObject $text } catch [ArgumentException], [InvalidOperationException] { throw $invalidState }" ^
  "} else { $state = [pscustomobject]@{} };" ^
  "$dns = $state.dns_over_https;" ^
  "if ($state -isnot [System.Management.Automation.PSCustomObject] -or ($null -ne $dns -and $dns -isnot [System.Management.Automation.PSCustomObject])) {" ^
  "    throw $invalidState;" ^
  "};" ^
  "$template = 'https://chrome.cloudflare-dns.com/dns-query';" ^
  "if ($dns.mode -cne 'secure' -or $dns.templates -cne $template) {" ^
  "    if (Test-Path -LiteralPath (Join-Path $dir 'lockfile')) { throw '보안 DNS 설정을 위해 전용 Chrome 창을 모두 닫고 다시 실행하세요.' };" ^
  "    if ($null -eq $dns) { $dns = [pscustomobject]@{}; $state | Add-Member -NotePropertyName dns_over_https -NotePropertyValue $dns -Force };" ^
  "    $dns | Add-Member -NotePropertyMembers @{ mode = 'secure'; templates = $template } -Force;" ^
  "    $temp = Join-Path $dir ([IO.Path]::GetRandomFileName());" ^
  "    try {" ^
  "        [IO.File]::WriteAllText($temp, (ConvertTo-Json -InputObject $state -Depth 100 -Compress));" ^
  "        if ($exists) { [IO.File]::Replace($temp, $file, [NullString]::Value) } else { [IO.File]::Move($temp, $file) };" ^
  "    } finally { [IO.File]::Delete($temp) };" ^
  "};" ^
  "$flags = ('--user-data-dir=' + [char]34 + $dir + [char]34), '--no-first-run', '--no-default-browser-check', '--new-window', 'https://onejav.com/';" ^
  "Start-Process -FilePath $chrome -WorkingDirectory ([IO.Path]::GetDirectoryName($chrome)) -ArgumentList $flags"

set "result=%errorlevel%"
if defined oldCP chcp %oldCP% >nul
if not "%result%"=="0" pause
exit /b %result%
